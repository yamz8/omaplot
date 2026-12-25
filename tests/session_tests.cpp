#include "session.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

class SessionTests : public QObject {
    Q_OBJECT

private:
    std::unique_ptr<QTemporaryDir> m_dir;

    QString path(const QString &name = "session.json") const { return m_dir->filePath(name); }

    static void write(const QString &path, const QByteArray &bytes) {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(bytes), bytes.size());
    }

    static QByteArray read(const QString &path) {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("(unreadable)");
    }

private slots:
    void init() {
        m_dir = std::make_unique<QTemporaryDir>();
        QVERIFY(m_dir->isValid());
    }

    void roundTrip() {
        const QJsonObject state{{"functions", QJsonArray{"sin(x)", "π"}}, {"xMin", -10.25}};
        // Creates the folders too.
        Session session(path("a/b/session.json"));
        QVERIFY(session.save(state));
        QCOMPARE(Session(session.path()).load(), state);
        QVERIFY(session.save({{"xMin", 1}}));
        QCOMPARE(Session(session.path()).load(), (QJsonObject{{"xMin", 1}}));
        QCOMPARE(QDir(path("a/b")).entryList(QDir::Files | QDir::Hidden), QStringList{"session.json"});
    }

    void aMissingFileIsEmpty() {
        Session session(path());
        QVERIFY(session.load().isEmpty());
        QVERIFY(QDir(m_dir->path()).isEmpty());
    }

    void anUnusableFileIsKeptAside_data() {
        QTest::addColumn<QByteArray>("bytes");
        QTest::newRow("cut short") << QByteArray("{\"version\": 1, \"functions\": [");
        QTest::newRow("empty") << QByteArray();
        QTest::newRow("not an object") << QByteArray("[1]");
        QTest::newRow("no version") << QByteArray("{\"functions\": []}");
        QTest::newRow("newer") << QByteArray("{\"version\": 2, \"functions\": []}");
    }

    void anUnusableFileIsKeptAside() {
        QFETCH(QByteArray, bytes);
        write(path(), bytes);
        write(path("session.json.bad"), "older");
        Session session(path());
        QVERIFY(session.load().isEmpty());
        QCOMPARE(read(session.setAsidePath()), bytes);
        QVERIFY(session.save({{"xMin", 1}}));
        QCOMPARE(read(session.setAsidePath()), bytes);
        QCOMPARE(Session(path()).load(), (QJsonObject{{"xMin", 1}}));
    }

    void anUnusableFileThatCannotMoveIsNotOverwritten() {
        write(path(), "precious");
        QVERIFY(QDir().mkpath(path("session.json.bad/in the way")));
        Session session(path());
        QVERIFY(session.load().isEmpty());
        QString error;
        QVERIFY(!session.save({}, &error));
        QVERIFY(!error.isEmpty());
        QCOMPARE(read(path()), "precious");

        QVERIFY(QDir(path("session.json.bad")).removeRecursively());
        QVERIFY(session.save({}));
        QCOMPARE(read(session.setAsidePath()), "precious");
    }

    void aFailedSaveLeavesTheOldFile() {
        // Room for the file's own name but not for the temporary one beside it,
        // which fails for root as well, unlike a folder without write permission.
        Session session(path(QString(255, 'a')));
        write(session.path(), "{\"version\": 1, \"xMin\": 1}");
        const QByteArray before = read(session.path());
        QString error;
        QVERIFY(!session.save({{"xMin", 2}}, &error));
        QVERIFY(!error.isEmpty());
        QCOMPARE(read(session.path()), before);
    }

    void anUnwritableFolderFailsTheSave() {
        Session session(path("locked/session.json"));
        QVERIFY(session.save({{"xMin", 1}}));
        const QByteArray before = read(session.path());
        QVERIFY(QFile::setPermissions(path("locked"), QFile::ReadOwner | QFile::ExeOwner));
        const bool locked = !QFile(path("locked/probe")).open(QIODevice::WriteOnly);
        QString error;
        const bool saved = session.save({{"xMin", 2}}, &error);
        const QByteArray after = read(session.path());
        // Before any check can return, or the temporary folder can't be deleted.
        QVERIFY(QFile::setPermissions(path("locked"), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        if (!locked)
            QSKIP("Root can write anywhere; aFailedSaveLeavesTheOldFile covers it.");
        QVERIFY(!saved);
        QVERIFY(!error.isEmpty());
        QCOMPARE(after, before);
    }

    void aFolderThatCannotBeMadeFailsTheSave() {
        write(path("file"), "");
        QString error;
        QVERIFY(!Session(path("file/session.json")).save({}, &error));
        QVERIFY(!error.isEmpty());
    }

    void theDefaultPathFollowsXdgStateHome() {
        const bool wasSet = qEnvironmentVariableIsSet("XDG_STATE_HOME");
        const QByteArray old = qgetenv("XDG_STATE_HOME");
        qputenv("XDG_STATE_HOME", QFile::encodeName(m_dir->path()));
        const QString moved = Session::defaultPath();
        qunsetenv("XDG_STATE_HOME");
        const QString usual = Session::defaultPath();
        if (wasSet)
            qputenv("XDG_STATE_HOME", old);
        QCOMPARE(moved, path("omaplot/session.json"));
        QCOMPARE(usual, QDir::homePath() + "/.local/state/omaplot/session.json");
    }
};

QTEST_MAIN(SessionTests)
#include "session_tests.moc"
