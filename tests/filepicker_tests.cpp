#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusContext>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QFile>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include <csignal>
#include <cstdio>
#include <memory>
#include <sys/prctl.h>

#include "filepicker.h"
#include "portalfilepicker.h"

// The fake portal follows the one in Omacut's tests/omacut_tests.cpp
// (https://github.com/omacom/omacut), Copyright (c) 2026 David Heinemeier
// Hansson, MIT License (see LICENSE).

namespace {

const QString portalService = QStringLiteral("org.freedesktop.portal.Desktop");
const QString portalPath = QStringLiteral("/org/freedesktop/portal/desktop");

// The first pattern of a filter as it crossed the bus: (sa(us)).
QString firstPattern(const QVariant &filter) {
    const auto argument = filter.value<QDBusArgument>();
    QString name, pattern;
    uint type = 1;
    argument.beginStructure();
    argument >> name;
    argument.beginArray();
    argument.beginStructure();
    argument >> type >> pattern;
    argument.endStructure();
    argument.endArray();
    argument.endStructure();
    return type == 0 ? pattern : QString();
}

QString signature(const QVariant &value) {
    return value.value<QDBusArgument>().currentSignature();
}

} // namespace

// A fake org.freedesktop.portal.Request: only Close() matters here.
class FakePortalRequest : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.portal.Request")

public:
    int *closeCounter = nullptr;

public slots:
    void Close() { ++*closeCounter; }
};

// A fake org.freedesktop.portal.Desktop whose FileChooser hands back a request
// path and then answers only when the test says so.
class FakePortalService : public QObject, protected QDBusContext {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.portal.FileChooser")

public:
    int saveCalls = 0;
    int closeCalls = 0;
    bool refuse = false;
    // Answer on a path of its own, as old portals do.
    bool ownPath = false;
    QString currentPath;
    QVariantMap lastOptions;

    void respond(uint response, const QVariantMap &results = {}) {
        QDBusMessage message = QDBusMessage::createSignal(
            currentPath, QStringLiteral("org.freedesktop.portal.Request"), QStringLiteral("Response"));
        message << response << results;
        QDBusConnection::sessionBus().send(message);
    }

    // Answers with a file, and the filter picked in the dialog if one is given.
    void choose(const QString &path, const QVariant &filter = {}) {
        QVariantMap results{{QStringLiteral("uris"), QStringList{QUrl::fromLocalFile(path).toString()}}};
        if (filter.isValid())
            results.insert(QStringLiteral("current_filter"), filter);
        respond(0, results);
    }

public slots:
    QDBusObjectPath SaveFile(const QString &, const QString &, const QVariantMap &options) {
        ++saveCalls;
        lastOptions = options;
        if (refuse) {
            sendErrorReply(QDBusError::Failed, QStringLiteral("no dialogs today"));
            return {};
        }
        QString sender = message().service().mid(1);
        sender.replace(QLatin1Char('.'), QLatin1Char('_'));
        currentPath = QStringLiteral("/org/freedesktop/portal/desktop/request/%1/%2")
                          .arg(sender, ownPath ? QStringLiteral("own")
                                               : options.value(QStringLiteral("handle_token")).toString());
        auto *request = new FakePortalRequest;
        request->closeCounter = &closeCalls;
        request->setParent(this);
        QDBusConnection::sessionBus().registerObject(currentPath, request, QDBusConnection::ExportAllSlots);
        return QDBusObjectPath(currentPath);
    }
};

// What a test hands the backend in place of a PortalFilePicker: it records the
// request, and the test answers by emitting the signals.
class FakeFilePicker : public FilePicker {
    Q_OBJECT

public:
    int exportCount = 0;
    QUrl lastSuggestedUrl;

    void exportImage(const QUrl &suggestedUrl) override {
        ++exportCount;
        lastSuggestedUrl = suggestedUrl;
    }
};

class FilePickerTests : public QObject {
    Q_OBJECT

private:
    QTemporaryDir m_dir;
    std::unique_ptr<FakePortalService> m_portal;

    QString path(const QString &name) const { return m_dir.filePath(name); }
    QUrl url(const QString &name) const { return QUrl::fromLocalFile(path(name)); }

private slots:
    void initTestCase() {
        QVERIFY(m_dir.isValid());
        QVERIFY(QDBusConnection::sessionBus().isConnected());
    }

    void init() {
        m_portal = std::make_unique<FakePortalService>();
        QVERIFY(QDBusConnection::sessionBus().registerService(portalService));
        QVERIFY(QDBusConnection::sessionBus().registerObject(portalPath, m_portal.get(),
                                                             QDBusConnection::ExportAllSlots));
    }

    void cleanup() {
        QDBusConnection::sessionBus().unregisterObject(portalPath);
        QDBusConnection::sessionBus().unregisterService(portalService);
        m_portal.reset();
    }

    void aFakeStandsInForThePortal() {
        FakeFilePicker fake;
        FilePicker *picker = &fake;
        QSignalSpy selected(picker, &FilePicker::exportSelected);
        picker->exportImage(url("graph.png"));
        QCOMPARE(fake.exportCount, 1);
        QCOMPARE(fake.lastSuggestedUrl, url("graph.png"));
        emit fake.exportSelected(url("other.svg"));
        QCOMPARE(selected.count(), 1);
    }

    void asksForAnImage_data() {
        QTest::addColumn<QString>("name");
        QTest::addColumn<QString>("pattern");
        QTest::newRow("png") << "graph.png" << "*.png";
        QTest::newRow("svg") << "graph.svg" << "*.svg";
    }

    void asksForAnImage() {
        QFETCH(QString, name);
        QFETCH(QString, pattern);
        PortalFilePicker picker;
        picker.exportImage(url(name));
        QTRY_COMPARE(m_portal->saveCalls, 1);
        const QVariantMap &options = m_portal->lastOptions;
        QCOMPARE(options.value("current_name").toString(), name);
        QCOMPARE(options.value("current_folder").toByteArray(), QFile::encodeName(m_dir.path()) + '\0');
        QCOMPARE(signature(options.value("filters")), QString("a(sa(us))"));
        QCOMPARE(signature(options.value("current_filter")), QString("(sa(us))"));
        QCOMPARE(firstPattern(options.value("current_filter")), pattern);
    }

    void opensInARealFolder() {
        PortalFilePicker picker;
        const QByteArray gone = QFile::encodeName(path("gone")) + '\0';
        for (const QUrl &suggested : {url("gone/graph.png"), QUrl::fromLocalFile("graph.png")}) {
            const int calls = m_portal->saveCalls;
            picker.exportImage(suggested);
            QTRY_COMPARE(m_portal->saveCalls, calls + 1);
            const QByteArray folder = m_portal->lastOptions.value("current_folder").toByteArray();
            QVERIFY(folder != gone);
            QVERIFY(folder.startsWith('/') && folder.endsWith('\0'));
            QVERIFY(QFileInfo(QFile::decodeName(folder.chopped(1))).isDir());
            QCOMPARE(m_portal->lastOptions.value("current_name").toString(), QString("graph.png"));
        }
    }

    void answersWithAnImageName_data() {
        QTest::addColumn<QString>("chosen");
        QTest::addColumn<QString>("filter"); // the suggestion whose filter comes back
        QTest::addColumn<QString>("expected");
        QTest::newRow("as suggested") << "a b.png" << "png" << "a b.png";
        QTest::newRow("no filter in the answer") << "a.png" << "" << "a.png";
        QTest::newRow("typed another format") << "a.svg" << "png" << "a.svg";
        QTest::newRow("capitals") << "a.PNG" << "png" << "a.PNG";
        QTest::newRow("picked another format") << "a.png" << "svg" << "a.svg";
        QTest::newRow("no suffix") << "a" << "png" << "a.png";
        QTest::newRow("no suffix, no filter") << "a" << "" << "a.png";
        QTest::newRow("no suffix, other format") << "a" << "svg" << "a.svg";
        QTest::newRow("a dot in the name") << "x^2.5" << "png" << "x^2.5.png";
        QTest::newRow("replacing what the dialog asked about") << "taken.png" << "png" << "taken.png";
        QTest::newRow("replacing what it didn't, suffix added") << "taken" << "png" << "";
        QTest::newRow("replacing what it didn't, suffix changed") << "taken.png" << "svg" << "";
    }

    void answersWithAnImageName() {
        QFETCH(QString, chosen);
        QFETCH(QString, filter);
        QFETCH(QString, expected);
        for (const QString &name : {QString("taken.png"), QString("taken.svg")}) {
            QFile file(path(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
        }

        PortalFilePicker picker;
        QSignalSpy selected(&picker, &FilePicker::exportSelected);
        QSignalSpy canceled(&picker, &FilePicker::canceled);
        QSignalSpy failed(&picker, &FilePicker::failed);

        // A filter as the portal would return it: the one a request offered.
        QVariant answer;
        if (!filter.isEmpty()) {
            picker.exportImage(url("any." + filter));
            QTRY_COMPARE(m_portal->saveCalls, 1);
            answer = m_portal->lastOptions.value("current_filter");
        }
        const int calls = m_portal->saveCalls;
        picker.exportImage(url("graph.png"));
        QTRY_COMPARE(m_portal->saveCalls, calls + 1);
        m_portal->choose(path(chosen), answer);

        QTRY_COMPARE(selected.count() + failed.count(), 1);
        QCOMPARE(canceled.count(), 0);
        if (expected.isEmpty())
            QCOMPARE(failed.count(), 1);
        else
            QCOMPARE(selected.value(0).value(0).toUrl(), url(expected));
    }

    void saysWhenCanceled() {
        PortalFilePicker picker;
        QSignalSpy selected(&picker, &FilePicker::exportSelected);
        QSignalSpy canceled(&picker, &FilePicker::canceled);
        QSignalSpy failed(&picker, &FilePicker::failed);
        picker.exportImage(url("graph.png"));
        QTRY_COMPARE(m_portal->saveCalls, 1);
        m_portal->respond(1);
        QTRY_COMPARE(canceled.count(), 1);
        QCOMPARE(selected.count(), 0);
        QCOMPARE(failed.count(), 0);
    }

    void saysWhenThePortalRefuses() {
        m_portal->refuse = true;
        PortalFilePicker picker;
        QSignalSpy failed(&picker, &FilePicker::failed);
        picker.exportImage(url("graph.png"));
        QTRY_COMPARE(failed.count(), 1);
        QVERIFY(failed.first().first().toString().contains("no dialogs today"));
    }

    void saysWhenThereIsNoPortal() {
        QDBusConnection::sessionBus().unregisterService(portalService);
        PortalFilePicker picker;
        QSignalSpy failed(&picker, &FilePicker::failed);
        picker.exportImage(url("graph.png"));
        QCOMPARE(failed.count(), 1);
    }

    void followsAPortalThatPicksItsOwnRequestPath() {
        m_portal->ownPath = true;
        PortalFilePicker picker;
        QSignalSpy selected(&picker, &FilePicker::exportSelected);
        picker.exportImage(url("graph.png"));
        QTRY_COMPARE(m_portal->saveCalls, 1);
        // Nothing shows when the picker has moved over, so answer until it hears.
        QTRY_VERIFY((m_portal->choose(path("graph.png")), !selected.isEmpty()));
        QCOMPARE(selected.count(), 1);
    }

    void replacesAnUnansweredRequest() {
        PortalFilePicker picker;
        QSignalSpy selected(&picker, &FilePicker::exportSelected);
        QSignalSpy canceled(&picker, &FilePicker::canceled);
        QSignalSpy failed(&picker, &FilePicker::failed);

        // The first request is never answered, as if the portal died with the
        // dialog up. Asking again must close it and open a fresh dialog
        // instead of dropping the request on the floor.
        picker.exportImage(url("graph.png"));
        QTRY_COMPARE(m_portal->saveCalls, 1);
        picker.exportImage(url("graph.png"));
        QTRY_COMPARE(m_portal->saveCalls, 2);
        QTRY_COMPARE(m_portal->closeCalls, 1);
        QCOMPARE(failed.count(), 0);
        QCOMPARE(canceled.count(), 0);

        // The replacement dialog's answer is picked up normally.
        m_portal->choose(path("graph.png"));
        QTRY_COMPARE(selected.count(), 1);
        QCOMPARE(selected.first().first().toUrl(), url("graph.png"));
    }

    void closesTheDialogWhenDestroyed() {
        {
            PortalFilePicker picker;
            picker.exportImage(url("graph.png"));
            QTRY_COMPARE(m_portal->saveCalls, 1);
        }
        QTRY_COMPARE(m_portal->closeCalls, 1);
    }
};

// These tests own the portal's name on the session bus, so they run on a
// private bus, where the desktop's real portal can neither be reached nor
// started. Qt connects to the bus the environment names on first use, so that
// is settled before there is an application.
int main(int argc, char **argv) {
    QTemporaryDir busDir;
    const QString socket = busDir.filePath("bus.sock");
    const QString config = busDir.filePath("bus.conf");
    QFile file(config);
    if (!busDir.isValid() || !file.open(QIODevice::WriteOnly)) {
        std::fputs("cannot write the private bus's configuration\n", stderr);
        return 1;
    }
    file.write("<!DOCTYPE busconfig PUBLIC \"-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN\" "
               "\"http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd\">\n"
               "<busconfig><type>session</type>"
               "<listen>unix:path=" + QFile::encodeName(socket) + "</listen><auth>EXTERNAL</auth>"
               "<policy context=\"default\"><allow user=\"*\"/><allow own=\"*\"/>"
               "<allow send_destination=\"*\" eavesdrop=\"true\"/>"
               "<allow receive_sender=\"*\" eavesdrop=\"true\"/></policy></busconfig>\n");
    file.close();

    QProcess daemon;
    // The bus goes when the tests do, even if they crash.
    daemon.setChildProcessModifier([] { prctl(PR_SET_PDEATHSIG, SIGTERM); });
    daemon.start("dbus-daemon", {"--config-file", config, "--nofork", "--print-address=1"});
    if (!daemon.waitForStarted() || !daemon.waitForReadyRead(10000)) {
        std::fprintf(stderr, "dbus-daemon did not start: %s\n%s\n", qPrintable(daemon.errorString()),
                     daemon.readAllStandardError().constData());
        return 1;
    }
    qputenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=" + QFile::encodeName(socket));

    int result;
    {
        QCoreApplication app(argc, argv);
        FilePickerTests tests;
        result = QTest::qExec(&tests, argc, argv);
    }
    daemon.terminate();
    daemon.waitForFinished();
    return result;
}

#include "filepicker_tests.moc"
