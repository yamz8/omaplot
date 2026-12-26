// One window per session: launches that find it open hand over to it. The windows
// here are the built omaplot, offscreen, in folders of the test's own.

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>

#include <csignal>
#include <memory>
#include <vector>

#include "instance.h"
#include "session.h"

class InstanceTests : public QObject {
    Q_OBJECT

private slots:
    void init() {
        m_dir = std::make_unique<QTemporaryDir>();
        QVERIFY(m_dir->isValid());
        for (const char *folder : {"home", "runtime", "state"})
            QVERIFY(QDir().mkpath(path(folder)));
        QVERIFY(QFile::setPermissions(path("runtime"), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        // For the instances in this process as well as the ones it starts.
        for (const char *name : {"WAYLAND_DISPLAY", "DISPLAY", "HYPRLAND_INSTANCE_SIGNATURE", "XDG_ACTIVATION_TOKEN",
                                 "OMARCHY_LOOK_SCREENSHOT", "OMARCHY_LOOK_KEYS", "OMARCHY_LOOK_SIZE"})
            qunsetenv(name);
        qputenv("QT_QPA_PLATFORM", "offscreen");
        qputenv("QT_FORCE_STDERR_LOGGING", "1");
        // Qt has something to say about a locale without UTF-8, as a build may have.
        qputenv("LC_ALL", "C.UTF-8");
        qputenv("HOME", path("home").toUtf8());
        qputenv("XDG_CONFIG_HOME", path("home/.config").toUtf8());
        qputenv("XDG_DATA_HOME", path("home/.local/share").toUtf8());
        qputenv("XDG_CACHE_HOME", path("home/.cache").toUtf8());
        qputenv("XDG_STATE_HOME", path("state").toUtf8());
        qputenv("XDG_RUNTIME_DIR", path("runtime").toUtf8());
        QCOMPARE(Session::defaultPath(), path("state/omaplot/session.json"));
    }

    void cleanup() {
        for (const auto &process : m_processes) {
            process->kill();
            process->waitForFinished();
        }
        m_processes.clear();
    }

    // ---- The window

    void secondLaunchHandsOver() {
        QProcess *first = start({"open", "x+111"});
        QTRY_COMPARE(saved(), QStringList{"x+111"});

        // Handing over takes little longer than any launch does, here and now.
        QElapsedTimer time;
        time.start();
        QProcess *alone = start({"--version"});
        QTRY_COMPARE(alone->state(), QProcess::NotRunning);
        const qint64 launch = time.restart();
        QProcess *second = start({"open", "x+222", "x+111", "-x"});
        QTRY_COMPARE(second->state(), QProcess::NotRunning);
        QVERIFY2(time.elapsed() < 3000 + 20 * launch, qPrintable(QString("%1 %2").arg(time.elapsed()).arg(launch)));
        QCOMPARE(second->exitStatus(), QProcess::NormalExit);
        QCOMPARE(second->exitCode(), 0);
        QCOMPARE(second->readAllStandardError(), QByteArray());
        QTRY_COMPARE(saved(), (QStringList{"x+111", "x+222", "-x"}));

        // The launcher's entry has nothing to add.
        QProcess *third = start({});
        QTRY_COMPARE(third->state(), QProcess::NotRunning);
        QCOMPARE(third->exitCode(), 0);
        QCOMPARE(first->state(), QProcess::Running);
        QCOMPARE(first->readAllStandardError(), QByteArray());
        QCOMPARE(saved(), (QStringList{"x+111", "x+222", "-x"}));
    }

    void sessionsAreIndependent() {
        start({"open", "x+1"});
        QTRY_COMPARE(saved(), QStringList{"x+1"});
        qputenv("XDG_STATE_HOME", path("other").toUtf8());
        QProcess *other = start({"open", "x+2"});
        QTRY_COMPARE(saved("other"), QStringList{"x+2"});
        QCOMPARE(other->state(), QProcess::Running);
        QCOMPARE(saved(), QStringList{"x+1"});
    }

    void recoversFromACrash() {
        QProcess *first = start({"open", "x+1"});
        QTRY_COMPARE(saved(), QStringList{"x+1"});
        first->kill();
        QTRY_COMPARE(first->state(), QProcess::NotRunning);
        // What it left behind is what this is about.
        const Instance instance(Session::defaultPath());
        QVERIFY(QFile::exists(instance.socketPath()));
        QVERIFY(QFile::exists(instance.lockPath()));

        QProcess *second = start({"open", "x+2"});
        QTRY_COMPARE(saved(), (QStringList{"x+1", "x+2"}));
        QCOMPARE(second->state(), QProcess::Running);
        QProcess *third = start({"open", "x+3"});
        QTRY_COMPARE(third->state(), QProcess::NotRunning);
        QTRY_COMPARE(saved(), (QStringList{"x+1", "x+2", "x+3"}));
    }

    // Also over what a crash left, which every one of them finds at once.
    void simultaneousLaunchesOpenOneWindow_data() {
        QTest::addColumn<bool>("crashed");
        QTest::newRow("fresh") << false;
        QTest::newRow("after a crash") << true;
    }
    void simultaneousLaunchesOpenOneWindow() {
        QFETCH(bool, crashed);
        if (crashed) {
            QProcess *first = start({"open", "0"});
            QTRY_COMPARE(saved(), QStringList{"0"});
            first->kill();
            QTRY_COMPARE(first->state(), QProcess::NotRunning);
            m_processes.clear();
        }
        QStringList expected = crashed ? QStringList{"0"} : QStringList();
        for (int i = 1; i <= 8; ++i) {
            expected << QString("x+%1").arg(i);
            start({"open", expected.last()});
        }
        const auto running = [this] {
            return std::count_if(m_processes.cbegin(), m_processes.cend(),
                                 [](const auto &process) { return process->state() != QProcess::NotRunning; });
        };
        QTRY_COMPARE(running(), 1);
        for (const auto &process : m_processes)
            QVERIFY(process->state() == QProcess::Running || (process->exitStatus() == QProcess::NormalExit && process->exitCode() == 0));
        const auto sorted = [this] { QStringList all = saved(); all.sort(); return all; };
        QTRY_COMPARE(sorted(), expected);
    }

    void replacesAHungWindow() {
        QProcess *hung = start({"open", "x+1"});
        QTRY_COMPARE(saved(), QStringList{"x+1"});
        QCOMPARE(::kill(pid_t(hung->processId()), SIGSTOP), 0);

        Instance instance(Session::defaultPath());
        instance.setPatience(400);
        QCOMPARE(instance.claim({{"x+2"}, {}}), Instance::Owner);
        QTRY_COMPARE(hung->state(), QProcess::NotRunning);
        QCOMPARE(saved(), QStringList{"x+1"});
    }

    // ---- Who doesn't ask

    void commandsLeaveTheWindowAlone() {
        Instance owner(Session::defaultPath());
        QCOMPARE(owner.claim({}), Instance::Owner);
        int requests = 0;
        owner.serve([&](const Instance::Request &) { return ++requests > 0; });
        for (const QStringList &arguments : {QStringList{"check", "x"}, {"eval", "x", "--x", "1"},
                                             {"render", "x", "-o", path("x.png")}, {"skill"}, {"help"}, {"--help"},
                                             {"--version"}, {"open", "--help"}}) {
            QProcess *process = start(arguments);
            QTRY_COMPARE(process->state(), QProcess::NotRunning);
            QVERIFY2(process->exitCode() == 0, qPrintable(arguments.join(' ') + process->readAllStandardError()));
        }
        QCOMPARE(requests, 0);
        // The count would see one.
        start({});
        QTRY_COMPARE(requests, 1);
    }

    void screenshotsDrawTheirOwnWindow() {
        QVERIFY(Session().save({{"functions", QJsonArray{QJsonObject{{"text", "x+1"}}}}}));
        const QByteArray before = read(Session::defaultPath());
        Instance owner(Session::defaultPath());
        QCOMPARE(owner.claim({}), Instance::Owner);
        int requests = 0;
        owner.serve([&](const Instance::Request &) { return ++requests > 0; });

        qputenv("OMARCHY_LOOK_SCREENSHOT", path("shot.png").toUtf8());
        QProcess *process = start({"open", "x+2"});
        QTRY_COMPARE(process->state(), QProcess::NotRunning);
        QCOMPARE(process->exitCode(), 0);
        QVERIFY(!QImage(path("shot.png")).isNull());
        QCOMPARE(requests, 0);
        // The window that owns the session is the only one to write it.
        QCOMPARE(read(Session::defaultPath()), before);
    }

    // ---- The handover

    void passesTheRequestOn() {
        Instance owner(Session::defaultPath());
        QCOMPARE(owner.claim({}), Instance::Owner);
        QProcess *process = nullptr;
        const QStringList expressions{"sin(x)\n+ 1", "π·x", "\"", QString(100000, 'x')};
        qputenv("XDG_ACTIVATION_TOKEN", "a token");
        process = start(QStringList{"open"} + expressions);
        // Requests wait for a window that is still starting.
        QTest::qWait(300);
        QCOMPARE(process->state(), QProcess::Running);
        QList<Instance::Request> requests;
        owner.serve([&](const Instance::Request &request) { requests << request; return true; });
        QTRY_COMPARE(process->state(), QProcess::NotRunning);
        QCOMPARE(process->exitCode(), 0);
        QCOMPARE(requests.size(), 1);
        QCOMPARE(requests[0].expressions, expressions);
        QCOMPARE(requests[0].activationToken, QString("a token"));
    }

    // A window that is closing turns the launch away, and it opens its own.
    void takesOverFromAClosingWindow() {
        auto owner = std::make_unique<Instance>(Session::defaultPath());
        QCOMPARE(owner->claim({}), Instance::Owner);
        int requests = 0;
        owner->serve([&](const Instance::Request &) { ++requests; return false; });
        QProcess *process = start({"open", "x+1"});
        QTRY_VERIFY(requests > 1);
        QCOMPARE(process->state(), QProcess::Running);
        owner.reset();
        QTRY_COMPARE(saved(), QStringList{"x+1"});
        QCOMPARE(process->state(), QProcess::Running);
    }

    // The owner has the session but no socket, as with another runtime folder.
    void givesUpWithoutASecondWindow() {
        Instance owner(Session::defaultPath());
        QCOMPARE(owner.claim({}), Instance::Owner);
        QVERIFY(QLocalServer::removeServer(owner.socketPath()));
        Instance second(Session::defaultPath());
        second.setPatience(100);
        QCOMPARE(second.claim({{"x"}, {}}), Instance::Unreachable);
    }

    void knowsASessionThroughALink() {
        QVERIFY(QFile::link(path("state"), path("link")));
        Instance owner(Session::defaultPath());
        QCOMPARE(owner.claim({}), Instance::Owner);
        int requests = 0;
        owner.serve([&](const Instance::Request &) { return ++requests > 0; });
        qputenv("XDG_STATE_HOME", path("link").toUtf8());
        QProcess *process = start({});
        QTRY_COMPARE(process->state(), QProcess::NotRunning);
        QCOMPARE(requests, 1);
    }

    // Nothing can be saved there, and the window says so itself.
    void opensWhereThereCanBeNoLock() {
        QFile file(path("state/omaplot"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        Instance instance(Session::defaultPath());
        QCOMPARE(instance.claim({}), Instance::Owner);
    }

private:
    QString path(const QString &name) const { return m_dir->filePath(name); }

    static QByteArray read(const QString &path) {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }

    // The functions in a session, which a window writes soon after a change.
    QStringList saved(const QString &state = "state") const {
        QStringList texts;
        const QJsonObject session = QJsonDocument::fromJson(read(path(state + "/omaplot/session.json"))).object();
        for (const QJsonValue &function : session["functions"].toArray())
            texts << function["text"].toString();
        return texts;
    }

    // Runs beside the test, which may have to answer it. cleanup() ends it.
    QProcess *start(const QStringList &arguments) {
        m_processes.push_back(std::make_unique<QProcess>());
        QProcess *process = m_processes.back().get();
        process->start(OMAPLOT_BINARY, arguments);
        return process;
    }

    std::unique_ptr<QTemporaryDir> m_dir;
    std::vector<std::unique_ptr<QProcess>> m_processes;
};

QTEST_GUILESS_MAIN(InstanceTests)
#include "instance_tests.moc"
