#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QtTest>

#include "app.h"
#include "backend.h"
#include "filepicker.h"
#include "graphitem.h"
#include "theme.h"
#include "translator.h"
#include "viewease.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

class FakeFilePicker : public FilePicker {
public:
    void exportImage(const QUrl &) override {}
};

const QString kMinus = QStringLiteral("\u2212");

} // namespace

// Functions that begin with a character that is a command beside a function,
// typed into the real window. The pause that tells the two apart is an hour here,
// and passes when a test says so, so nothing depends on how fast the machine is.
class CommandTextTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }

    void init() {
        m_dir.reset(new QTemporaryDir);
        QVERIFY(QDir(m_dir->path()).mkpath("theme"));
        m_theme.reset(new Theme(m_dir->path()));
        m_now = 1000;
    }

    void cleanup() {
        close();
        m_theme.reset();
        QLocale::setDefault(QLocale(QLocale::English, QLocale::UnitedStates));
        QGuiApplication::setLayoutDirection(Qt::LeftToRight);
        QVERIFY2(m_warnings.isEmpty(), qPrintable(m_warnings.join('\n')));
    }

    void theWholeFunctionIsTyped_data() {
        QTest::addColumn<QString>("typed");
        QTest::addColumn<bool>("moved");
        for (const QString &typed : QStringList{"-x^2", "floor(x)", "f(x) = x^2", "hypot(x, 3)", "0.5x", "-0.5x", "-floor(x)",
                                                "-f(x)", "+x", "=x^2", kMinus + "x", kMinus + "0.5x", "Floor(x)", "Hypot(x, 3)",
                                                "-(x+1)", "-|x|"})
            for (const bool moved : {false, true})
                QTest::addRow("%s%s", qPrintable(typed), moved ? ", moved" : "") << typed << moved;
    }
    void theWholeFunctionIsTyped() {
        QFETCH(QString, typed);
        QFETCH(bool, moved);
        open({"x^2", "x / 3"});
        if (moved) {
            m_backend->pan(70, 20);
            m_backend->zoom(1.25);
        }
        const PlotView view = m_backend->view();
        const QJsonObject before = saved();
        type(typed);
        QVERIFY(typing());
        QCOMPARE(texts(), (QStringList{"x^2", "x / 3", typed}));
        QCOMPARE(field()->property("text").toString(), typed);
        QCOMPARE(field()->property("cursorPosition").toInt(), int(typed.size()));
        // Neither reads by itself, beside a function or not.
        if (typed != "=x^2" && typed != "-f(x)")
            QVERIFY(functions().last().expression.isValid());
        QVERIFY(m_backend->view() == view);
        QVERIFY(functions().at(1).visible);
        QCOMPARE(m_backend->selected(), 2);

        // One step, with none of the command left before or behind it.
        key(Qt::Key_Return);
        undo();
        QCOMPARE(texts(), (QStringList{"x^2", "x / 3"}));
        QVERIFY(m_backend->view() == view);
        QCOMPARE(saved(), before);
        redo();
        QCOMPARE(texts().last(), typed);
        QVERIFY(m_backend->view() == view);
        QVERIFY(!list()->canRedo());
        undo();
        undo();
        QCOMPARE(texts(), QStringList{"x^2"});
    }

    void theFirstCharactersArriveTogether() {
        open({"x"});
        type("-");
        QVERIFY(!typing());
        type("0");
        QVERIFY(!typing());
        type(".");
        QCOMPARE(texts().last(), QString("-0."));
        QCOMPARE(field()->property("cursorPosition").toInt(), 3);
        // Backspace is all it takes when it was not meant.
        key(Qt::Key_Home);
        key(Qt::Key_Delete);
        QCOMPARE(texts().last(), QString("0."));
    }

    void aHiddenFunctionStaysHidden() {
        open({"x"});
        type("h");
        pausePasses();
        QVERIFY(!functions().first().visible);
        type("h");
        QVERIFY(functions().first().visible);
        type("y");
        QCOMPARE(texts().last(), QString("hy"));
        QVERIFY(!functions().first().visible);
    }

    void afterThePauseItIsACommand() {
        open({"x"});
        QCOMPARE(m_pause, 750);
        const PlotView home = m_backend->view();
        type("-");
        const PlotView out = m_backend->view();
        QVERIFY(out != home);
        pausePasses();
        type("x");
        QCOMPARE(texts(), (QStringList{"x", "x"}));
        QVERIFY(m_backend->view() == out);
        // A pause within a run leaves the earlier command alone.
        key(Qt::Key_Return);
        type("-");
        const PlotView further = m_backend->view();
        pausePasses();
        type("0.");
        QCOMPARE(texts().last(), QString("0."));
        QVERIFY(m_backend->view() == further);
    }

    void repeatsAreCommands_data() {
        QTest::addColumn<QString>("typed");
        QTest::addColumn<QString>("text");
        QTest::addColumn<int>("zooms"); // In, or out below zero.
        QTest::newRow("- - x") << "--x" << "x" << -2;
        QTest::newRow("- - - x") << "---x" << "x" << -3;
        QTest::newRow("- - - - x") << "----x" << "x" << -4;
        QTest::newRow("+ + x") << "++x" << "x" << 2;
        QTest::newRow("+ - + x") << "+-+x" << "x" << 1;
        // Only what comes after the zooming is the beginning of something.
        QTest::newRow("- - floor(x)") << "--floor(x)" << "floor(x)" << -2;
        QTest::newRow("- - 0.5x") << "--0.5x" << "0.5x" << -2;
    }
    void repeatsAreCommands() {
        QFETCH(QString, typed);
        QFETCH(QString, text);
        QFETCH(int, zooms);
        open({"x^2"});
        const double home = span();
        type(typed);
        QCOMPARE(texts(), (QStringList{"x^2", text}));
        QVERIFY(qAbs(span() / (home * std::pow(1.25, -zooms)) - 1) < 1e-9);
    }

    void pressingAgainTakesNothingBack() {
        open({"x^2"});
        type("hh");
        QVERIFY(functions().first().visible);
        type("hx");
        QVERIFY(!functions().first().visible);
        QCOMPARE(texts().last(), QString("x"));
        key(Qt::Key_Return);
        const PlotView home = m_backend->view();
        // Shift makes it no other key.
        type("fFx");
        QCOMPARE(texts().last(), QString("x"));
        QVERIFY(m_backend->view() != home);
        key(Qt::Key_Return);
        type("00x");
        QCOMPARE(texts().last(), QString("x"));
        QVERIFY(m_backend->view() == home);
    }

    void aHeldKeyIsACommand() {
        open({"x"});
        double before = span();
        hold(Qt::Key_Minus, "-", 3);
        QVERIFY(qAbs(span() / (before * std::pow(1.25, 4)) - 1) < 1e-9);
        before = span();
        type("x");
        QCOMPARE(texts().last(), QString("x"));
        QCOMPARE(span(), before);
        // A tap after it is more of the same.
        key(Qt::Key_Return);
        hold(Qt::Key_Minus, "-", 2);
        type("-");
        before = span();
        type("x");
        QCOMPARE(texts().last(), QString("x"));
        QCOMPARE(span(), before);
        // Held keys whose command does not repeat, too.
        key(Qt::Key_Return);
        hold(Qt::Key_H, "h", 2);
        type("x");
        QCOMPARE(texts().last(), QString("x"));
        QVERIFY(!functions().at(2).visible);
    }

    void otherKeysEndIt() {
        open({"x^2", "x"});
        const auto isCommand = [this](const std::function<void()> &between) {
            type("-");
            between();
            const PlotView view = m_backend->view();
            type("x");
            const bool kept = texts().last() == "x" && m_backend->view() == view;
            key(Qt::Key_Escape);
            return kept;
        };
        for (const Qt::Key other : {Qt::Key_Left, Qt::Key_Tab, Qt::Key_Escape, Qt::Key_Delete, Qt::Key_Home, Qt::Key_Asterisk})
            QVERIFY2(isCommand([&] { key(other); }), qPrintable(QString::number(other, 16)));
        QVERIFY(isCommand([&] { undo(); }));
        QVERIFY(isCommand([&] { QTest::keyClick(m_window, Qt::Key_X, Qt::AltModifier); }));
        QVERIFY(isCommand([&] {
            key(Qt::Key_Space);
            key(Qt::Key_Escape);
        }));
        QVERIFY(isCommand([&] {
            key(Qt::Key_Return);
            key(Qt::Key_Return);
        }));
        // What was done by other means is not to be taken back.
        QVERIFY(isCommand([&] { m_backend->drag(30, 0); }));
        QVERIFY(isCommand([&] { m_backend->select(0); }));
        QVERIFY(isCommand([&] { m_backend->addExpressions({"x + 7"}); }));
        // Shift by itself is on the way to a character.
        type("-");
        QTest::keyClick(m_window, Qt::Key_Shift);
        type("(");
        QCOMPARE(texts().last(), QString("-("));
    }

    void nothingIsLeftToUndoOrRedo_data() {
        QTest::addColumn<QString>("typed");
        for (const char *typed : {"-x^2", "floor(x)", "0.5x", "hypot(x, 3)", "-0.5x", "-floor(x)"})
            QTest::newRow(typed) << QString(typed);
    }
    // The same is done with the function typed cold and with Space pressed first,
    // where nothing was ever a command, and nothing may tell the two apart.
    void nothingIsLeftToUndoOrRedo() {
        QFETCH(QString, typed);
        QList<QList<QJsonObject>> seen;
        for (const bool cold : {true, false}) {
            open({"e^x", "x"});
            m_backend->pan(33, 21);
            m_backend->fitFunctions();
            m_backend->pan(10, 0);
            m_backend->toggleFunction(0);
            if (!cold)
                key(Qt::Key_Space);
            type(typed);
            key(Qt::Key_Return);
            QList<QJsonObject> states{saved()};
            while (list()->canUndo()) {
                undo();
                states << saved();
            }
            while (list()->canRedo()) {
                redo();
                states << saved();
            }
            seen << states;
            close();
            QFile::remove(m_dir->filePath("session.json"));
        }
        QCOMPARE(seen.at(0).size(), seen.at(1).size());
        QCOMPARE(seen.at(0), seen.at(1));
    }

    void thePictureTurnsBackWithoutAJump() {
        open({"x^2"});
        auto *plot = m_window->findChild<GraphItem *>("graphItem");
        plot->setClock([this] { return m_now; });
        const PlotView home = m_backend->view();
        type("-");
        const PlotView out = m_backend->view();
        m_now += ViewEase::kDuration / 3;
        plot->advance();
        const PlotView shown = plot->shownView();
        QVERIFY(shown != home && shown != out);
        type("x");
        QVERIFY(m_backend->view() == home);
        QVERIFY(plot->shownView() == shown);
        m_now += ViewEase::kDuration;
        plot->advance();
        QVERIFY(plot->shownView() == home);
    }

    void withoutAnimationsItIsBackAtOnce() {
        const QString hyprctl = m_dir->filePath("hyprctl");
        QVERIFY(write(hyprctl, "#!/bin/bash\nprintf '{\"int\": 0}\\n\\n\\n{\"bool\": false}\\n'\n"));
        QFile::setPermissions(hyprctl, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        m_theme.reset(new Theme(m_dir->path(), nullptr, hyprctl));
        QTRY_VERIFY(!m_theme->animations());
        open({"x^2"});
        auto *plot = m_window->findChild<GraphItem *>("graphItem");
        const PlotView home = m_backend->view();
        type("-");
        QVERIFY(plot->shownView() == m_backend->view());
        QVERIFY(plot->shownView() != home);
        type("x");
        QVERIFY(plot->shownView() == home);
    }

    void inOtherLanguages() {
        for (const char *language : {"da", "ar"}) {
            QVERIFY(write(m_dir->filePath("language"), QByteArray(language) + "\n"));
            open({"x"});
            QTRY_COMPARE(QGuiApplication::layoutDirection() == Qt::RightToLeft, language == QByteArray("ar"));
            const PlotView home = m_backend->view();
            type("-floor(x)");
            QCOMPARE(texts(), (QStringList{"x", "-floor(x)"}));
            QCOMPARE(field()->property("cursorPosition").toInt(), 9);
            QVERIFY(m_backend->view() == home);
            close();
            QFile::remove(m_dir->filePath("session.json"));
        }
    }

    void anEmptyListIsAsBefore() {
        open({});
        const PlotView home = m_backend->view();
        type("--x");
        QCOMPARE(texts(), QStringList{"--x"});
        QVERIFY(m_backend->view() == home);
        key(Qt::Key_Return);
        key(Qt::Key_Delete);
        // "=" begins nothing there, and zooms.
        type("=x");
        QCOMPARE(texts(), QStringList{"x"});
        QVERIFY(m_backend->view() != home);
    }

private:
    void open(const QStringList &expressions) {
        m_translator.reset(new Translator(m_dir->filePath("language")));
        QCoreApplication::installTranslator(m_translator.get());
        m_backend.reset(new Backend(m_theme.get(), &m_picker, m_dir->filePath("session.json")));
        m_backend->addExpressions(expressions);
        m_engine.reset(new QQmlApplicationEngine);
        connect(m_engine.get(), &QQmlEngine::warnings, this, [this](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                m_warnings << error.toString();
        });
        prepareEngine(*m_engine, *m_translator, *m_theme, *m_backend);
        m_engine->load(QUrl("qrc:/Main.qml"));
        QVERIFY2(!m_engine->rootObjects().isEmpty(), qPrintable(m_warnings.join('\n')));
        m_window = qobject_cast<QQuickWindow *>(m_engine->rootObjects().first());
        QVERIFY(m_window);
        QVERIFY(QTest::qWaitForWindowExposed(m_window));
        m_window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(m_window));
        m_backend->settleView();
        m_pause = m_window->property("typingPause").toInt();
        m_window->setProperty("typingPause", kHour);
    }
    void close() {
        m_engine.reset();
        m_backend.reset();
        if (m_translator)
            QCoreApplication::removeTranslator(m_translator.get());
        m_translator.reset();
    }

    void pausePasses() {
        auto *run = m_window->findChild<QObject *>("run");
        QVERIFY(run && run->property("running").toBool());
        m_window->setProperty("typingPause", 1);
        QTRY_VERIFY(!run->property("running").toBool());
        m_window->setProperty("typingPause", kHour);
    }

    FunctionList *list() const { return m_backend->functions(); }
    const QList<FunctionList::Function> &functions() const { return list()->functions(); }
    QStringList texts() const {
        QStringList texts;
        for (const auto &function : functions())
            texts << function.text();
        return texts;
    }
    bool typing() const { return m_window->property("typing").toBool(); }
    QQuickItem *field() const { return m_window->activeFocusItem(); }
    double span() const { return m_backend->view().xMax - m_backend->view().xMin; }
    QJsonObject saved() const {
        m_backend->flush();
        QFile file(m_dir->filePath("session.json"));
        return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
    }

    void key(Qt::Key key) { QTest::keyClick(m_window, key); }
    void undo() { QTest::keyClick(m_window, Qt::Key_Z, Qt::ControlModifier); }
    void redo() { QTest::keyClick(m_window, Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier); }
    void type(const QString &text) {
        for (const QChar c : text) {
            // Shift is pressed by itself first, as it is by hand.
            if (c.isUpper() || QStringLiteral("(|+^").contains(c))
                QTest::keyPress(m_window, Qt::Key_Shift);
            if (c.unicode() < 128)
                QTest::keyClick(m_window, c.toLatin1(), c.isUpper() ? Qt::ShiftModifier : Qt::NoModifier);
            else
                QTest::sendKeyEvent(QTest::Click, m_window, Qt::Key_unknown, QString(c), Qt::NoModifier);
        }
    }
    void hold(Qt::Key key, const QString &text, int repeats) {
        for (int i = 0; i <= repeats; ++i)
            QTest::simulateEvent(m_window, true, key, Qt::NoModifier, text, i > 0);
        QTest::simulateEvent(m_window, false, key, Qt::NoModifier, text, false);
    }

    static constexpr int kHour = 60 * 60 * 1000;
    int m_pause = 0;
    qint64 m_now = 0;
    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<Theme> m_theme;
    std::unique_ptr<Translator> m_translator;
    FakeFilePicker m_picker;
    std::unique_ptr<Backend> m_backend;
    std::unique_ptr<QQmlApplicationEngine> m_engine;
    QQuickWindow *m_window = nullptr;
    QStringList m_warnings;
};

QTEST_MAIN(CommandTextTests)
#include "commandtext_tests.moc"
