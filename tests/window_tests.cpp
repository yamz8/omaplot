#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QQmlApplicationEngine>
#include <QQmlContext>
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

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

// The items with this objectName, in order. What a ListView makes isn't a
// QObject child of the window, so findChild never finds it; walk the items
// instead. Popups aren't items: find those with findChild.
QList<QQuickItem *> items(QQuickItem *from, const QString &name) {
    QList<QQuickItem *> found;
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            found << child;
        found += items(child, name);
    }
    return found;
}

int pixelsNear(const QImage &image, const QColor &color) {
    int count = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            const QColor pixel = image.pixelColor(x, y);
            count += qAbs(pixel.red() - color.red()) + qAbs(pixel.green() - color.green())
                         + qAbs(pixel.blue() - color.blue()) < 12;
        }
    }
    return count;
}

// Never opens a dialog on the desktop the tests run on.
class FakeFilePicker : public FilePicker {
public:
    QList<QUrl> asked;
    void exportImage(const QUrl &suggestedUrl) override { asked << suggestedUrl; }
};

} // namespace

// Drives the real window, with nothing of the desktop's own: a theme, a
// language, and a session in a temp directory.
class WindowTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }

    void init() {
        m_dir.reset(new QTemporaryDir);
        QVERIFY(QDir(m_dir->path()).mkpath("theme"));
        m_translator.reset(new Translator(m_dir->filePath("language")));
        QCoreApplication::installTranslator(m_translator.get());
        m_theme.reset(new Theme(m_dir->path()));
        m_picker.reset(new FakeFilePicker);
        m_warnings.clear();
    }

    void cleanup() {
        m_engine.reset();
        m_backend.reset();
        m_picker.reset();
        m_theme.reset();
        m_translator.reset();
        QLocale::setDefault(QLocale(QLocale::English, QLocale::UnitedStates));
        QGuiApplication::setLayoutDirection(Qt::LeftToRight);
        QVERIFY2(m_warnings.isEmpty(), qPrintable(m_warnings.join('\n')));
    }

    void anEmptyListInvites() {
        open();
        QVERIFY(item("invitation")->isVisible());
        look("empty");
        key(Qt::Key_Delete);
        key(Qt::Key_Backspace);
        key(Qt::Key_Escape);
        QVERIFY(!typing());
        QCOMPARE(count(), 0);

        // And with the mouse.
        click(item("invitationTitle"));
        QVERIFY(typing());
        QCOMPARE(count(), 1);
        QCOMPARE(text(0), QString());
        QVERIFY(!item("invitation")->isVisible());
        look("typing-blank");
        type("x");
        click(items("remove").first());
        QCOMPARE(count(), 0);
        QVERIFY(!typing());
        QVERIFY(item("invitation")->isVisible());
    }

    void theFirstFunctionTakesTheInvitationsPlace() {
        open();
        const auto middle = [this](const QString &name) { return item(name)->mapToScene({0, item(name)->height() / 2}).y(); };
        // One way in is said at a time, and nothing is there that would move.
        QVERIFY(!item("addButton")->isVisible());
        const double invited = middle("invitationTitle");
        look("first");
        click(items("example").at(1));
        QVERIFY(!item("invitation")->isVisible());
        QVERIFY(item("addButton")->isVisible());
        QVERIFY2(qAbs(middle("expression") - invited) <= 2, qPrintable(QString("%1 %2").arg(middle("expression")).arg(invited)));
        QVERIFY(middle("addButton") > middle("expression"));
        look("second");
        const double button = middle("addButton");
        // From then on only another function moves it.
        key(Qt::Key_Return);
        QCOMPARE(middle("addButton"), button);
        key(Qt::Key_Return);
        click(item("addButton"));
        QVERIFY(typing());
        QCOMPARE(count(), 2);
        QTRY_VERIFY(middle("addButton") > button);
        key(Qt::Key_Escape);
        QTRY_COMPARE(count(), 1);
        key(Qt::Key_Delete);
        QVERIFY(!item("addButton")->isVisible());
        QCOMPARE(middle("invitationTitle"), invited);
        m_window->resize(640, 460);
        QTRY_COMPARE(m_window->height(), 460);
        const auto examples = items("example");
        QVERIFY(examples.last()->mapToScene({0, examples.last()->height()}).y() < item("hint")->mapToScene({}).y());
        look("first-small");
    }

    void examplesByMouse() {
        open();
        const auto examples = items("example");
        QVERIFY(examples.size() >= 3);
        for (auto *example : examples) {
            const QString text = example->property("text").toString();
            QVERIFY2(Expression::parse(text).isValid(), qPrintable(text));
        }
        click(examples.at(2));
        QCOMPARE(count(), 1);
        QCOMPARE(text(0), examples.at(2)->property("text").toString());
        QCOMPARE(m_backend->selected(), 0);
        QVERIFY(!typing());
        QVERIFY(!item("invitation")->isVisible());
        QVERIFY(pixelsNear(grabGraph(), m_backend->curveColors().first().value<QColor>()) > 200);
        look("example");
        // One step, whose undoing offers them again.
        QTest::keyClick(m_window, Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(count(), 0);
        QVERIFY(item("invitation")->isVisible());
        // Typing works from there, too.
        type("x");
        QVERIFY(typing());
        QCOMPARE(text(0), QString("x"));
    }

    void examplesByKeyboard() {
        open();
        const auto examples = items("example");
        const auto current = [&] {
            for (int i = 0; i < examples.size(); ++i)
                if (examples.at(i)->property("highlighted").toBool())
                    return i;
            return -1;
        };
        QCOMPARE(current(), 0);
        key(Qt::Key_Tab);
        QCOMPARE(current(), 1);
        QCOMPARE(examples.at(1)->property("key").toString(), QString("Return"));
        QCOMPARE(examples.at(2)->property("key").toString(), QString("Tab"));
        // Around the ends.
        QTest::keyClick(m_window, Qt::Key_Backtab, Qt::ShiftModifier);
        QTest::keyClick(m_window, Qt::Key_Backtab, Qt::ShiftModifier);
        QCOMPARE(current(), int(examples.size()) - 1);
        QCOMPARE(examples.first()->property("key").toString(), QString("Tab"));
        look("example-last");
        QCOMPARE(count(), 0);
        key(Qt::Key_Return);
        QCOMPARE(count(), 1);
        QCOMPARE(text(0), examples.last()->property("text").toString());
        QVERIFY(!typing());
        QVERIFY(!item("invitation")->isVisible());
        // Return edits again, now that there is something to edit.
        key(Qt::Key_Return);
        QVERIFY(typing());
        QCOMPARE(count(), 1);
        // Emptied, the list offers them from the first.
        key(Qt::Key_Escape);
        key(Qt::Key_Delete);
        QVERIFY(item("invitation")->isVisible());
        QCOMPARE(current(), 0);
    }

    void typingStartsTheFirstFunction_data() {
        QTest::addColumn<QByteArray>("typed");
        for (const char *typed : {"sin(x)", "e^(-x^2)", "exp(x)", "f(x) = x^2", "floor(x)", "hypot(x, 2)", "0.5x", "-x^2", "+x",
                                  "(x+1)(x-1)", "|x| / 2", "2x^2 - 3x + 1", ".5x", "y = x", "x"})
            QTest::newRow(typed) << QByteArray(typed);
    }
    void typingStartsTheFirstFunction() {
        QFETCH(QByteArray, typed);
        open();
        const PlotView view = m_backend->view();
        type(typed);
        QVERIFY(typing());
        QCOMPARE(count(), 1);
        QCOMPARE(text(0), QString(typed));
        QCOMPARE(items("expression").first()->property("text").toString(), QString(typed));
        QVERIFY(m_backend->functions()->functions().first().expression.isValid());
        QVERIFY(!item("invitation")->isVisible());
        QVERIFY(m_backend->view() == view);
        QVERIFY(m_picker->asked.isEmpty());
        // The first character is as much a part of the typing as the rest: it is
        // one step to undo.
        key(Qt::Key_Return);
        QTest::keyClick(m_window, Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(count(), 0);
        QTest::keyClick(m_window, Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
        QCOMPARE(text(0), QString(typed));
    }

    void theFirstCharacterCanBeTakenBack() {
        open();
        type("s");
        QCOMPARE(items("expression").first()->property("cursorPosition").toInt(), 1);
        key(Qt::Key_Backspace);
        QVERIFY(typing());
        QCOMPARE(text(0), QString());
        key(Qt::Key_Escape);
        QTRY_COMPARE(count(), 0);
        QVERIFY(item("invitation")->isVisible());
        // The field's own undo knows of it as well.
        type("s");
        QTest::keyClick(m_window, Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(items("expression").first()->property("text").toString(), QString());
        QCOMPARE(text(0), QString());
        QVERIFY(typing());
    }

    void keysThatKeepTheirMeaningInAnEmptyList() {
        open();
        QSignalSpy quits(m_engine.get(), &QQmlEngine::quit);
        key(Qt::Key_Q);
        QCOMPARE(quits.count(), 1);
        QTest::keyClick(m_window, Qt::Key_Q, Qt::ControlModifier);
        QCOMPARE(quits.count(), 2);
        for (const Qt::Key help_ : {Qt::Key_Question, Qt::Key_F1}) {
            key(help_);
            QTRY_VERIFY(help()->property("opened").toBool());
            // Nothing is typed behind it.
            type("x");
            QCOMPARE(count(), 0);
            key(Qt::Key_Escape);
            QTRY_VERIFY(!help()->property("visible").toBool());
        }
        QTest::keyClick(m_window, Qt::Key_E, Qt::ControlModifier);
        QCOMPARE(m_picker->asked.size(), 1);
        QCOMPARE(item("exportButton")->property("key").toString(), QString("Ctrl+E"));
        const PlotView home = m_backend->view();
        key(Qt::Key_Right);
        QVERIFY(m_backend->view().xMin > home.xMin);
        key(Qt::Key_Home);
        QVERIFY(m_backend->view() == home);
        // With Alt or Ctrl it isn't typing.
        QTest::keyClick(m_window, Qt::Key_X, Qt::AltModifier);
        QTest::keyClick(m_window, Qt::Key_X, Qt::ControlModifier);
        // Nor can a function begin with these.
        type(")*/^,=Q");
        QCOMPARE(count(), 0);
        key(Qt::Key_Space);
        QCOMPARE(count(), 1);
        QCOMPARE(text(0), QString());
        QVERIFY(typing());
    }

    void lettersAreShortcutsOnceThereIsAFunction() {
        open();
        type("x");
        key(Qt::Key_Return);
        QCOMPARE(item("exportButton")->property("key").toString(), QString("Ctrl+E"));
        const PlotView home = m_backend->view();
        key(Qt::Key_H);
        QVERIFY(!m_backend->functions()->functions().first().visible);
        key(Qt::Key_H);
        key(Qt::Key_Minus);
        QVERIFY(m_backend->view().xMax > home.xMax);
        key(Qt::Key_0);
        QVERIFY(m_backend->view() == home);
        key(Qt::Key_Plus);
        QVERIFY(m_backend->view() != home);
        key(Qt::Key_0);
        key(Qt::Key_Equal);
        QVERIFY(m_backend->view() != home);
        key(Qt::Key_0);
        key(Qt::Key_F);
        QVERIFY(!typing());
        QCOMPARE(count(), 1);
        QCOMPARE(text(0), QString("x"));
        // The last one gone, a letter begins a function again.
        key(Qt::Key_Delete);
        type("h");
        QCOMPARE(count(), 1);
        QCOMPARE(text(0), QString("h"));
        // Also when it went by its own button, with the cursor in it.
        click(items("remove").first());
        QCOMPARE(count(), 0);
        type("cos(x)");
        QCOMPARE(text(0), QString("cos(x)"));
    }

    void typingStartsAnotherFunction_data() {
        QTest::addColumn<QByteArray>("typed");
        for (const char *typed : {"cos(x)", "e^x", "exp(x)", "x^2", "(x+1)", "2x", "|x|", "sin 2x", ".5x", "9 - x", "S", "E^x"})
            QTest::newRow(typed) << QByteArray(typed);
    }
    void typingStartsAnotherFunction() {
        QFETCH(QByteArray, typed);
        // Right after a start with a function on the command line.
        open({"x / 3"});
        const PlotView view = m_backend->view();
        type(typed);
        QVERIFY(typing());
        QCOMPARE(count(), 2);
        QCOMPARE(text(0), QString("x / 3"));
        QCOMPARE(text(1), QString(typed));
        QCOMPARE(m_backend->selected(), 1);
        auto *field = items("expression").at(1);
        QVERIFY(field->hasActiveFocus());
        QCOMPARE(field->property("text").toString(), QString(typed));
        QCOMPARE(field->property("cursorPosition").toInt(), int(typed.size()));
        QVERIFY(m_picker->asked.isEmpty());
        QVERIFY(m_backend->view() == view);
        // The next one, too, and each is one step to undo.
        key(Qt::Key_Return);
        type(typed);
        QCOMPARE(count(), 3);
        QCOMPARE(text(2), QString(typed));
        key(Qt::Key_Return);
        QTest::keyClick(m_window, Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(count(), 2);
        QTest::keyClick(m_window, Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(count(), 1);
    }

    void commandsStayCommandsBesideAFunction() {
        open({"x"});
        QSignalSpy quits(m_engine.get(), &QQmlEngine::quit);
        const auto visible = [this] { return m_backend->functions()->functions().first().visible; };
        const PlotView home = m_backend->view();
        for (const Qt::KeyboardModifiers held : {Qt::NoModifier, Qt::ShiftModifier}) {
            QTest::keyClick(m_window, Qt::Key_H, held);
            QVERIFY(!visible());
            QTest::keyClick(m_window, Qt::Key_H, held);
            QVERIFY(visible());
            m_backend->zoomAt(2, 0, 0);
            const PlotView zoomed = m_backend->view();
            QTest::keyClick(m_window, Qt::Key_F, held);
            QVERIFY(m_backend->view() != zoomed);
            const int before = quits.count();
            QTest::keyClick(m_window, Qt::Key_Q, held);
            QCOMPARE(quits.count(), before + 1);
            key(Qt::Key_0);
            QVERIFY(m_backend->view() == home);
        }
        for (const Qt::Key zoom : {Qt::Key_Plus, Qt::Key_Minus, Qt::Key_Equal}) {
            key(zoom);
            QVERIFY(m_backend->view() != home);
            key(Qt::Key_0);
        }
        // Nor do these begin anything, or these with Ctrl or Alt.
        type(")*/^,");
        QTest::sendKeyEvent(QTest::Click, m_window, Qt::Key_unknown, QStringLiteral("\u2212"), Qt::NoModifier);
        QTest::keyClick(m_window, Qt::Key_X, Qt::AltModifier);
        QTest::keyClick(m_window, Qt::Key_X, Qt::ControlModifier);
        QCOMPARE(count(), 1);
        QVERIFY(!typing());
        QVERIFY(m_picker->asked.isEmpty());
        QTest::keyClick(m_window, Qt::Key_E, Qt::ControlModifier);
        QCOMPARE(m_picker->asked.size(), 1);
        QCOMPARE(count(), 1);

        // Behind the help nothing starts.
        for (const Qt::Key opens : {Qt::Key_Question, Qt::Key_F1}) {
            key(opens);
            type("x2e");
            QVERIFY(help()->property("opened").toBool());
            key(Qt::Key_Escape);
            QCOMPARE(count(), 1);
        }
        // In a field it is typed there.
        key(Qt::Key_Return);
        type("+e2");
        QCOMPARE(count(), 1);
        QCOMPARE(text(0), QString("x+e2"));
        QCOMPARE(m_picker->asked.size(), 1);
    }

    void typingAnotherInOtherLanguages() {
        QVERIFY(write(m_dir->filePath("language"), "da\n"));
        open({"x"});
        QTRY_COMPARE(item("hint")->property("text").toString(), QString("Skriv: tilføj, Return: redigér, Tab: næste"));
        look("one-da");
        type("e^x");
        QCOMPARE((QStringList{text(0), text(1)}), (QStringList{"x", "e^x"}));
        key(Qt::Key_F1);
        m_window->resize(640, 460);
        QTRY_COMPARE(m_window->height(), 460);
        look("help-da-small");
        for (int i = 0; i < 40; ++i)
            key(Qt::Key_Down);
        look("help-da-small-end");
        auto *flick = help()->property("contentItem").value<QQuickItem *>();
        QCOMPARE(flick->property("contentY").toReal(), flick->property("contentHeight").toReal() - flick->height());
        key(Qt::Key_F1);
        key(Qt::Key_Return);
        QVERIFY(write(m_dir->filePath("language"), "ar\n"));
        QTRY_VERIFY(item("sidebar")->mapToScene({}).x() > item("graph")->mapToScene({}).x());
        type("|x|");
        QVERIFY(typing());
        QCOMPARE(count(), 3);
        QCOMPARE(text(2), QString("|x|"));
        look("another-ar");
    }

    void typingInOtherLanguages() {
        QVERIFY(write(m_dir->filePath("language"), "da\n"));
        open();
        QTRY_COMPARE(item("invitationTitle")->property("text").toString(), QString("Skriv en funktion for at tegne den"));
        look("empty-da");
        type("e^x");
        QCOMPARE(text(0), QString("e^x"));
        look("typed-da");
        click(items("remove").first());
        QVERIFY(write(m_dir->filePath("language"), "ar\n"));
        QTRY_VERIFY(item("sidebar")->mapToScene({}).x() > item("graph")->mapToScene({}).x());
        look("empty-ar");
        // The cursor runs rightward from the first character, even one that has
        // no direction of its own.
        type("-");
        auto *field = items("expression").first();
        const auto cursor = [&] { return field->property("cursorRectangle").toRectF().x(); };
        const auto start = [&] {
            QRectF at;
            QMetaObject::invokeMethod(field, "positionToRectangle", qReturnArg(at), 0);
            return at.x();
        };
        QVERIFY2(cursor() > start(), qPrintable(QString("%1 %2").arg(cursor()).arg(start())));
        look("typed-ar-minus");
        type("(2x + 1)|x|");
        QCOMPARE(text(0), QString("-(2x + 1)|x|"));
        QVERIFY(cursor() > start());
        look("typed-ar");
    }

    void typingAFunctionDrawsIt() {
        open();
        const QColor color = m_backend->curveColors().first().value<QColor>();
        QCOMPARE(pixelsNear(grabGraph(), color), 0);
        key(Qt::Key_Space);
        QVERIFY(typing());
        type("sin(x) / x");
        QCOMPARE(text(0), QString("sin(x) / x"));
        QVERIFY(m_backend->functions()->functions().first().expression.isValid());
        look("typing");
        QVERIFY(pixelsNear(grabGraph(), color) > 200);
        key(Qt::Key_Return);
        QVERIFY(!typing());
        QCOMPARE(text(0), QString("sin(x) / x"));
        // The keys belong to the graph again.
        key(Qt::Key_H);
        QCOMPARE(pixelsNear(grabGraph(), color), 0);
        key(Qt::Key_H);
        QVERIFY(pixelsNear(grabGraph(), color) > 200);
    }

    void shortcutLettersAreTypedInAField() {
        open({"x"});
        const PlotView view = m_backend->view();
        key(Qt::Key_Return);
        QVERIFY(typing());
        const QByteArray typed = " + hqef0-=?";
        type(typed);
        key(Qt::Key_Home);
        key(Qt::Key_Delete);
        key(Qt::Key_End);
        key(Qt::Key_Backspace);
        key(Qt::Key_Left);
        QCOMPARE(text(0), QString(typed.chopped(1)));
        QCOMPARE(count(), 1);
        QVERIFY(m_picker->asked.isEmpty());
        QVERIFY(!help()->property("opened").toBool());
        QVERIFY(m_backend->functions()->functions().first().visible);
        QVERIFY(m_backend->view() == view);

        // The field's own undo, not the list's.
        QTest::keyClick(m_window, Qt::Key_Z, Qt::ControlModifier);
        QVERIFY(typing());
        QCOMPARE(count(), 1);
        QVERIFY(text(0) != QString(typed.chopped(1)));
        QCOMPARE(items("expression").first()->property("text").toString(), text(0));

        // Export and help work from here too, and the cursor stays or returns.
        QTest::keyClick(m_window, Qt::Key_E, Qt::ControlModifier);
        QCOMPARE(m_picker->asked.size(), 1);
        QVERIFY(typing());
        key(Qt::Key_F1);
        QTRY_VERIFY(help()->property("opened").toBool());
        key(Qt::Key_Escape);
        QTRY_VERIFY(!help()->property("visible").toBool());
        QTRY_VERIFY(typing());
    }

    void theGraphKeys() {
        open({"x", "x^2", "x^3"});
        QCOMPARE(m_backend->selected(), 2);
        key(Qt::Key_Tab);
        QCOMPARE(m_backend->selected(), 0);
        key(Qt::Key_Tab);
        QCOMPARE(m_backend->selected(), 1);
        QTest::keyClick(m_window, Qt::Key_Backtab, Qt::ShiftModifier);
        QCOMPARE(m_backend->selected(), 0);
        QVERIFY(!typing());

        key(Qt::Key_H);
        QVERIFY(!m_backend->functions()->functions().at(0).visible);
        key(Qt::Key_H);
        QVERIFY(m_backend->functions()->functions().at(0).visible);

        const PlotView home = m_backend->view();
        key(Qt::Key_Right);
        QVERIFY(m_backend->view().xMin > home.xMin);
        key(Qt::Key_Left);
        key(Qt::Key_Left);
        QVERIFY(m_backend->view().xMin < home.xMin);
        key(Qt::Key_0);
        QVERIFY(m_backend->view() == home);
        key(Qt::Key_Up);
        QVERIFY(m_backend->view().yMin > home.yMin);
        key(Qt::Key_Down);
        key(Qt::Key_Down);
        QVERIFY(m_backend->view().yMin < home.yMin);
        key(Qt::Key_Home);
        QVERIFY(m_backend->view() == home);

        // x^2 and x^3 leave the first view through its top.
        key(Qt::Key_F);
        QVERIFY(m_backend->view().yMax > home.yMax);
        QCOMPARE(m_backend->view().xMin, home.xMin);
        QCOMPARE(m_backend->view().xMax, home.xMax);
        key(Qt::Key_0);
        QVERIFY(m_backend->view() == home);

        const auto span = [this] { return m_backend->view().xMax - m_backend->view().xMin; };
        for (const auto &[in, modifiers] : {std::pair{Qt::Key_Plus, Qt::NoModifier}, {Qt::Key_Equal, Qt::NoModifier},
                                            {Qt::Key_Plus, Qt::KeypadModifier}}) {
            const double before = span();
            QTest::keyClick(m_window, in, modifiers);
            QVERIFY2(span() < before, qPrintable(QString("%1 %2").arg(in).arg(modifiers)));
        }
        double before = span();
        key(Qt::Key_Minus);
        QVERIFY(span() > before);
        before = span();
        QTest::keyClick(m_window, Qt::Key_Minus, Qt::KeypadModifier);
        QVERIFY(span() > before);

        QTest::keyClick(m_window, Qt::Key_E, Qt::ControlModifier);
        QCOMPARE(m_picker->asked.size(), 1);

        key(Qt::Key_Delete);
        QCOMPARE(count(), 2);
        key(Qt::Key_Backspace);
        QCOMPARE(count(), 1);
        QCOMPARE(text(0), QString("x^3"));
        QTest::keyClick(m_window, Qt::Key_Z, Qt::ControlModifier);
        QTest::keyClick(m_window, Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(count(), 3);
        QCOMPARE(m_backend->selected(), 0);
        QTest::keyClick(m_window, Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
        QCOMPARE(count(), 2);

        key(Qt::Key_Return);
        QVERIFY(typing());
        type("+1");
        QCOMPARE(text(0), QString("x^2+1"));
        key(Qt::Key_Escape);
        QVERIFY(!typing());
        QTest::keyClick(m_window, Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(items("expression").first()->property("text").toString(), QString("x^2"));
    }

    void quitting() {
        open({"x"});
        const auto quits = [this] {
            // What Qt.quit() asks the engine for.
            return std::make_unique<QSignalSpy>(m_engine.get(), &QQmlEngine::quit);
        };
        auto spy = quits();
        key(Qt::Key_Q);
        QCOMPARE(spy->count(), 1);
        QTest::keyClick(m_window, Qt::Key_Q, Qt::ControlModifier);
        QCOMPARE(spy->count(), 2);
        key(Qt::Key_Return);
        key(Qt::Key_Q);
        QCOMPARE(spy->count(), 2);
        QTest::keyClick(m_window, Qt::Key_Q, Qt::ControlModifier);
        QCOMPARE(spy->count(), 3);
        key(Qt::Key_F1);
        QTRY_VERIFY(help()->property("opened").toBool());
        QTest::keyClick(m_window, Qt::Key_Q, Qt::ControlModifier);
        QCOMPARE(spy->count(), 4);
    }

    void helpAppearsAndGoesAtOnce() {
        open({"x"});
        const auto shown = [this] {
            auto *page = help()->property("contentItem").value<QQuickItem *>()->parentItem();
            return help()->property("opened").toBool() && help()->property("visible").toBool() && page->isVisible()
                   && page->opacity() == 1 && page->scale() == 1;
        };
        const auto gone = [this] { return !help()->property("opened").toBool() && !help()->property("visible").toBool(); };
        // No QTRY_ here: nothing may be left for a later turn of the event loop.
        const auto check = [&](const std::function<void()> &in, const std::function<void()> &out, bool clicked) {
            QVERIFY(gone());
            const QImage before = m_window->grabWindow();
            in();
            QVERIFY(shown());
            const QImage opened = m_window->grabWindow();
            QVERIFY(opened != before);
            out();
            QVERIFY(gone());
            const QImage closed = m_window->grabWindow();
            // Neither picture was on its way to another one.
            QTest::qWait(100);
            QVERIFY(gone());
            // The pointer stays on a button that was clicked, and when the window
            // notices and lights the button is up to the frame, not to the help.
            // So the pictures are compared only where a key did it.
            if (!clicked)
                QCOMPARE(m_window->grabWindow(), closed);
            in();
            QTest::qWait(300);
            if (!clicked)
                QCOMPARE(m_window->grabWindow(), opened);
            out();
        };
        for (const auto &[in, out] : {std::pair{Qt::Key_Question, Qt::Key_Question}, {Qt::Key_F1, Qt::Key_F1},
                                      {Qt::Key_Question, Qt::Key_Escape}})
            check([&, in = in] { key(in); }, [&, out = out] { key(out); }, false);
        check([this] { click(item("helpButton")); }, [this] { key(Qt::Key_Escape); }, true);
        // A click beside it closes it as well.
        check([this] { click(item("helpButton")); }, [this] { QTest::mouseClick(m_window, Qt::LeftButton, {}, {5, 5}); },
              true);
        // From a field, the cursor is back at once.
        key(Qt::Key_Return);
        key(Qt::Key_F1);
        QVERIFY(shown());
        key(Qt::Key_F1);
        QVERIFY(gone());
        QVERIFY(typing());
    }

    void helpOpensAndCloses() {
        open({"x"});
        for (const auto &[in, out] : {std::pair{Qt::Key_Question, Qt::Key_Question}, {Qt::Key_F1, Qt::Key_F1},
                                      {Qt::Key_Question, Qt::Key_Escape}}) {
            key(in);
            QTRY_VERIFY(help()->property("opened").toBool());
            // The keys behind it are off.
            key(Qt::Key_Delete);
            key(Qt::Key_Space);
            QCOMPARE(count(), 1);
            key(out);
            QTRY_VERIFY(!help()->property("visible").toBool());
        }
        click(item("helpButton"));
        QTRY_VERIFY(help()->property("opened").toBool());
        look("help");

        // The smallest window shows it all by scrolling.
        m_window->resize(640, 460);
        auto *flick = help()->property("contentItem").value<QQuickItem *>();
        QTRY_VERIFY(flick->height() <= 460 && flick->property("contentHeight").toReal() > flick->height());
        for (int i = 0; i < 40; ++i)
            key(Qt::Key_Down);
        look("help-small-end");
        QCOMPARE(flick->property("contentY").toReal(), flick->property("contentHeight").toReal() - flick->height());
        key(Qt::Key_Escape);
        QTRY_VERIFY(!help()->property("visible").toBool());
        key(Qt::Key_Space);
        QCOMPARE(count(), 2);
    }

    void aMistakeIsExplained() {
        open();
        key(Qt::Key_Space);
        type("foo(");
        auto *error = items("error").first();
        QElapsedTimer pause;
        pause.start();
        type("x)");
        // Not on every keystroke, only after a pause, which a busy machine may
        // have made by now.
        QVERIFY(!error->isVisible() || pause.elapsed() >= 500);
        QTRY_VERIFY(error->isVisible());
        QCOMPARE(error->property("text").toString(), m_backend->functions()->functions().first().expression.errorText());
        QCOMPARE(error->property("color").value<QColor>(), m_theme->errorText());
        look("typing-error");
        // Fixed, it goes at once.
        QTest::keyClick(m_window, Qt::Key_A, Qt::ControlModifier);
        type("x");
        QVERIFY(!error->isVisible());

        // Leaving with a mistake in it shows it, too.
        type("^");
        key(Qt::Key_Return);
        QTRY_VERIFY(error->isVisible());
    }

    void aBlankRowDisappears() {
        open({"x"});
        key(Qt::Key_Space);
        QCOMPARE(count(), 2);
        key(Qt::Key_Escape);
        QTRY_COMPARE(count(), 1);
        QVERIFY(!typing());
        QCOMPARE(m_backend->selected(), 0);

        // Also when the cursor goes to another row or the graph is clicked.
        key(Qt::Key_Space);
        type("  ");
        key(Qt::Key_Up);
        QTRY_COMPARE(count(), 1);
        QVERIFY(typing());
        key(Qt::Key_Return);
        key(Qt::Key_Space);
        QTest::mouseClick(m_window, Qt::LeftButton, {}, center(item("graph")));
        QVERIFY(!typing());
        QTRY_COMPARE(count(), 1);

        // Asking for help is no reason to lose it.
        key(Qt::Key_Space);
        key(Qt::Key_F1);
        QTRY_VERIFY(help()->property("opened").toBool());
        QTest::qWait(50);
        key(Qt::Key_Escape);
        QTRY_VERIFY(!help()->property("visible").toBool());
        QTRY_VERIFY(typing());
        QCOMPARE(count(), 2);
    }

    void upAndDownBetweenFields() {
        open({"1", "2", "3"});
        key(Qt::Key_Return);
        type("a");
        key(Qt::Key_Up);
        type("b");
        key(Qt::Key_Up);
        type("c");
        key(Qt::Key_Up);
        type("d");
        key(Qt::Key_Down);
        type("e");
        QCOMPARE((QStringList{text(0), text(1), text(2)}), (QStringList{"1cd", "2be", "3a"}));
        QCOMPARE(m_backend->selected(), 1);
        // A click moves it as well, and one on the row beside the field ends it.
        click(items("expression").at(2));
        QCOMPARE(m_backend->selected(), 2);
        QVERIFY(typing());
        click(items("dot").at(0));
        QVERIFY(!m_backend->functions()->functions().at(0).visible);
        QVERIFY(typing());

        // A row cleared out goes when the cursor moves on, which stays put in
        // the row that moves up.
        key(Qt::Key_Up);
        QTest::keyClick(m_window, Qt::Key_A, Qt::ControlModifier);
        key(Qt::Key_Delete);
        key(Qt::Key_Down);
        QTRY_COMPARE(count(), 2);
        QVERIFY(typing());
        type("f");
        QCOMPARE(text(1), QString("3af"));
        QCOMPARE(m_backend->selected(), 1);
        key(Qt::Key_Return);
        // Undone, it is back with what it said.
        QTest::keyClick(m_window, Qt::Key_Z, Qt::ControlModifier);
        QTest::keyClick(m_window, Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(text(1), QString("2be"));
        QCOMPARE(m_backend->selected(), 1);
        QTRY_COMPARE(item("list")->property("currentIndex").toInt(), 1);
    }

    void aLongListScrollsToTheCursor() {
        QStringList many;
        for (int i = 1; i <= 40; ++i)
            many << QString("x + %1").arg(i);
        open(many);
        const auto seen = [this] { return selectedRowSeen(); };
        QTRY_VERIFY(seen());
        key(Qt::Key_Tab);
        QCOMPARE(m_backend->selected(), 0);
        QTRY_VERIFY(seen());
        key(Qt::Key_Space);
        QVERIFY(typing());
        QCOMPARE(m_backend->selected(), 40);
        QTRY_VERIFY(seen());
        type("x");
        QCOMPARE(text(40), QString("x"));
        // An error makes the last row taller, and is still seen whole.
        type("^");
        QTRY_VERIFY(items("error").last()->isVisible());
        QTRY_VERIFY(seen());
        look("long-list");
    }

    void anErrorIsSeenInTheSmallestWindow() {
        QStringList many;
        for (int i = 1; i <= 7; ++i)
            many << QString("x + %1").arg(i);
        open(many << "verylongnamethatisunknown(x) + 1");
        QTRY_VERIFY(selectedRowSeen());
        // The window shrinks around it.
        m_window->resize(640, 460);
        QTRY_VERIFY(item("list")->height() < 340);
        QTRY_VERIFY(selectedRowSeen());
        QVERIFY(items("error").last()->isVisible());
        // It is selected from elsewhere.
        key(Qt::Key_Tab);
        QCOMPARE(m_backend->selected(), 0);
        QTRY_VERIFY(selectedRowSeen());
        QTest::keyClick(m_window, Qt::Key_Backtab, Qt::ShiftModifier);
        QCOMPARE(m_backend->selected(), 7);
        QTRY_VERIFY(selectedRowSeen());
        look("small-error");
        // The error goes and comes back.
        key(Qt::Key_Return);
        QTest::keyClick(m_window, Qt::Key_A, Qt::ControlModifier);
        type("x");
        QTRY_VERIFY(!items("error").last()->isVisible());
        QTRY_VERIFY(selectedRowSeen());
        type("^");
        QTRY_VERIFY(items("error").last()->isVisible());
        QTRY_VERIFY(selectedRowSeen());
    }

    void scrollBarsShowOnlyWhenThereIsMore() {
        open({"1", "2", "3"});
        auto *list = item("list"), *bar = item("listScrollBar");
        QVERIFY(bar);
        QTRY_VERIFY(!bar->isVisible());
        QStringList many;
        for (int i = 1; i <= 16; ++i)
            many << QString("x + %1").arg(i);
        m_backend->addExpressions(many);
        QTRY_VERIFY(bar->isVisible());
        QVERIFY(bar->width() <= 8);
        // Beside the rows rather than over them.
        QTRY_VERIFY(bar->mapToScene({}).x() >= list->mapToScene({list->width(), 0}).x());
        look("many");
        QVERIFY(write(m_dir->filePath("language"), "ar\n"));
        QTRY_VERIFY(item("sidebar")->mapToScene({}).x() > item("graph")->mapToScene({}).x());
        QTRY_VERIFY(bar->mapToScene({bar->width(), 0}).x() <= list->mapToScene({}).x());
        look("many-ar");
        // It can be dragged.
        key(Qt::Key_Tab);
        QTRY_COMPARE(list->property("contentY").toReal(), list->property("originY").toReal());
        const QPoint top = bar->mapToScene({bar->width() / 2, 20}).toPoint();
        QTest::mousePress(m_window, Qt::LeftButton, {}, top);
        QTest::mouseMove(m_window, top + QPoint(0, 40));
        QTest::mouseMove(m_window, top + QPoint(0, 400));
        QTest::mouseRelease(m_window, Qt::LeftButton, {}, top + QPoint(0, 400));
        QTRY_VERIFY(list->property("atYEnd").toBool());
        QCOMPARE(m_backend->selected(), 0);
    }

    void aLongFunctionShowsItsStart() {
        const QString long_ = "sqrt(abs(sin(x)^2 - cos(3x)/4 + 1.2345678)) + ln(x^2+1)/7";
        open({long_, "x"});
        auto *field = items("expression").first(), *resting = items("resting").first();
        const auto atRest = [&] {
            return resting->isVisible() && resting->property("truncated").toBool()
                   && resting->property("text").toString() == long_ && field->property("cursorPosition").toInt() == 0
                   && field->property("color").value<QColor>().alpha() == 0;
        };
        QTRY_VERIFY(atRest());
        QVERIFY(!items("resting").at(1)->property("truncated").toBool());
        look("long");
        // A click puts the cursor where the text is seen.
        QTest::mouseClick(m_window, Qt::LeftButton, {}, field->mapToScene({12, field->height() / 2}).toPoint());
        QVERIFY(typing());
        QVERIFY(!resting->isVisible());
        QCOMPARE(field->property("color").value<QColor>().alpha(), 255);
        QVERIFY2(field->property("cursorPosition").toInt() <= 1, qPrintable(field->property("cursorPosition").toString()));
        key(Qt::Key_Return);
        QTRY_VERIFY(atRest());
        // From the keyboard it starts at the end, and the help keeps it there.
        key(Qt::Key_Return);
        QCOMPARE(field->property("cursorPosition").toInt(), long_.size());
        look("long-typing");
        key(Qt::Key_F1);
        QTRY_VERIFY(help()->property("opened").toBool());
        key(Qt::Key_Escape);
        QTRY_VERIFY(typing());
        QCOMPARE(field->property("cursorPosition").toInt(), long_.size());
        type("+1");
        key(Qt::Key_Return);
        QCOMPARE(text(0), long_ + "+1");
        // Undone from outside the field.
        QTest::keyClick(m_window, Qt::Key_Z, Qt::ControlModifier);
        QTRY_VERIFY(atRest());
    }

    void theKeysForAnyTime() {
        open({"x"});
        QSignalSpy quits(m_engine.get(), &QQmlEngine::quit);
        const auto opened = [this] { return help()->property("opened").toBool(); };
        // Exporting closes the help, and everything else stays as it is.
        const auto check = [&](bool cursor) {
            const int asked = m_picker->asked.size(), quit = quits.count();
            QCOMPARE(typing(), cursor);
            QTest::keyClick(m_window, Qt::Key_Q, Qt::ControlModifier);
            QCOMPARE(quits.count(), quit + 1);
            QTest::keyClick(m_window, Qt::Key_E, Qt::ControlModifier);
            QCOMPARE(m_picker->asked.size(), asked + 1);
            QCOMPARE(typing(), cursor);
            key(Qt::Key_F1);
            QTRY_VERIFY(opened());
            QTest::keyClick(m_window, Qt::Key_Q, Qt::ControlModifier);
            QCOMPARE(quits.count(), quit + 2);
            QVERIFY(opened());
            key(Qt::Key_F1);
            QTRY_VERIFY(!help()->property("visible").toBool());
            key(Qt::Key_F1);
            QTRY_VERIFY(opened());
            QTest::keyClick(m_window, Qt::Key_E, Qt::ControlModifier);
            QCOMPARE(m_picker->asked.size(), asked + 2);
            QTRY_VERIFY(!help()->property("visible").toBool());
            QTRY_COMPARE(typing(), cursor);
        };
        check(false);
        key(Qt::Key_Return);
        check(true);
        emit m_picker->failed("No portal");
        QVERIFY(item("notice")->isVisible());
        check(true);
        key(Qt::Key_Return);
        check(false);
        QVERIFY(item("notice")->isVisible());
    }

    // Offscreen, Qt counts Ctrl+Y among the standard keys, which it doesn't on
    // the desktop: QT_QPA_PLATFORMTHEME=gtk3 is what shows it missing here.
    void ctrlYRedoes() {
        open({"x", "x^2"});
        key(Qt::Key_Delete);
        QTest::keyClick(m_window, Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(count(), 2);
        QTest::keyClick(m_window, Qt::Key_Y, Qt::ControlModifier);
        QCOMPARE(count(), 1);
        // In a field, what was typed there.
        key(Qt::Key_Return);
        type("+1");
        QTest::keyClick(m_window, Qt::Key_Z, Qt::ControlModifier);
        const QString undone = text(0);
        QVERIFY(undone != "x+1");
        QTest::keyClick(m_window, Qt::Key_Y, Qt::ControlModifier);
        QCOMPARE(text(0), QString("x+1"));
        QVERIFY(typing());
    }

    void tabBetweenFields() {
        open({"1", "2", "3"});
        key(Qt::Key_Return);
        QTest::keyClick(m_window, Qt::Key_Backtab, Qt::ShiftModifier);
        type("a");
        key(Qt::Key_Tab);
        type("b");
        // Around the ends.
        key(Qt::Key_Tab);
        type("c");
        QTest::keyClick(m_window, Qt::Key_Backtab, Qt::ShiftModifier);
        type("d");
        QCOMPARE((QStringList{text(0), text(1), text(2)}), (QStringList{"1c", "2a", "3bd"}));
        key(Qt::Key_Return);
        // From one just added and left blank, which goes.
        key(Qt::Key_Space);
        key(Qt::Key_Tab);
        QTRY_COMPARE(count(), 3);
        QVERIFY(typing());
        QCOMPARE(m_backend->selected(), 0);
    }

    void cornersFollowTheWindows() {
        // A Hyprland that rounds its windows.
        const QString hyprctl = m_dir->filePath("hyprctl");
        QVERIFY(write(hyprctl, "#!/bin/bash\necho '{\"int\": 10}'\n"));
        QFile::setPermissions(hyprctl, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        m_theme.reset(new Theme(m_dir->path(), nullptr, hyprctl));
        open({"x^2", "cos(x"});
        QTRY_COMPARE(m_theme->radius(), 10);
        QCOMPARE(m_backend->scene().style.radius, 10);
        QCOMPARE(item("notice")->property("radius").toReal(), 10.);
        emit m_picker->failed("No portal");
        key(Qt::Key_Return);
        look("rounded");
    }

    void theMouseMovesTheGraph() {
        open({"x"});
        key(Qt::Key_Return);
        auto *graph = item("graph");
        const QPoint start = center(graph);
        const PlotView home = m_backend->view();
        const double unit = 20 / graph->width();
        QTest::mousePress(m_window, Qt::LeftButton, {}, start);
        QVERIFY(!typing());
        QTest::mouseMove(m_window, start + QPoint(30, 0));
        QTest::mouseMove(m_window, start + QPoint(80, 40));
        QTest::mouseRelease(m_window, Qt::LeftButton, {}, start + QPoint(80, 40));
        QVERIFY(qAbs(m_backend->view().xMin - (home.xMin - 80 * unit)) < 1e-9);
        QVERIFY(qAbs(m_backend->view().yMin - (home.yMin + 40 * unit)) < 1e-9);

        const QPoint at = start + QPoint(70, -50);
        const QPointF local = graph->mapFromScene(at);
        const auto under = [&] { return m_backend->view().toValue(local, m_backend->graphSize()); };
        const auto wheel = [&](Qt::KeyboardModifiers modifiers, QPoint angle = {0, 120}, QPoint pixels = {}) {
            QWheelEvent event(at, m_window->mapToGlobal(at), pixels, angle, Qt::NoButton, modifiers, Qt::NoScrollPhase, false);
            QCoreApplication::sendEvent(m_window, &event);
        };
        const QPointF value = under();
        PlotView before = m_backend->view();
        wheel({});
        QVERIFY(m_backend->view().xMax - m_backend->view().xMin < before.xMax - before.xMin);
        QVERIFY(m_backend->view().yMax - m_backend->view().yMin < before.yMax - before.yMin);
        before = m_backend->view();
        wheel(Qt::ShiftModifier);
        QVERIFY(m_backend->view().xMin != before.xMin);
        QCOMPARE(m_backend->view().yMin, before.yMin);
        before = m_backend->view();
        wheel(Qt::ControlModifier);
        QCOMPARE(m_backend->view().xMin, before.xMin);
        QVERIFY(m_backend->view().yMin != before.yMin);
        QVERIFY(qAbs(under().x() - value.x()) < 1e-9 && qAbs(under().y() - value.y()) < 1e-9);

        // Sideways it moves the graph the way the fingers go, and never zooms.
        const auto moved = [&](double pixels) {
            const PlotView now = m_backend->view();
            const double span = before.xMax - before.xMin;
            return qAbs(now.xMin - (before.xMin - pixels * span / graph->width())) < 1e-9
                   && qAbs(now.xMax - now.xMin - span) < 1e-9 && now.yMin == before.yMin && now.yMax == before.yMax;
        };
        before = m_backend->view();
        wheel({}, {-240, 24}, {-20, 2});
        QVERIFY(moved(-20));
        before = m_backend->view();
        wheel({}, {120, 0});
        QVERIFY(moved(50));
        // The other way about, the little that is sideways doesn't count.
        before = m_backend->view();
        wheel({}, {24, 240}, {2, 20});
        QVERIFY(m_backend->view().xMax - m_backend->view().xMin < before.xMax - before.xMin);
        QVERIFY(m_backend->view().yMax - m_backend->view().yMin < before.yMax - before.yMin);
        // From a mouse that turns the wheel sideways when Shift is held.
        before = m_backend->view();
        wheel(Qt::ShiftModifier, {120, 0});
        QVERIFY(m_backend->view().xMax - m_backend->view().xMin < before.xMax - before.xMin);
        QCOMPARE(m_backend->view().yMin, before.yMin);
        // Fingers coming down or letting go.
        before = m_backend->view();
        wheel({}, {});
        QVERIFY(m_backend->view() == before);
    }

    void thePointerTraces() {
        open({"x / 2", "x^"});
        auto *graph = qobject_cast<GraphItem *>(item("graphItem"));
        QVERIFY(graph);
        const QPoint at = center(graph) + QPoint(100, 60);
        QTest::mouseMove(m_window, at);
        // The selected one has a mistake in it, so there is nothing to follow.
        QVERIFY(!graph->scene().trace);
        key(Qt::Key_Tab);
        QTRY_VERIFY(graph->scene().trace);
        const PlotScene scene = graph->scene();
        QCOMPARE(scene.trace->curve, 0);
        QVERIFY(qAbs(scene.view.toPixel({scene.trace->x, 0}, graph->size()).x() - graph->mapFromScene(at).x()) < 1e-6);
        look("trace");
        QTest::mouseMove(m_window, center(item("list")));
        QTRY_VERIFY(!graph->scene().trace);
    }

    void theReadOutIsAwayWhileTyping() {
        open({"x / 2"});
        auto *graph = qobject_cast<GraphItem *>(item("graphItem"));
        const QPoint at = center(graph) + QPoint(100, 60);
        const auto move = [&](int by) { QTest::mouseMove(m_window, at + QPoint(by, 0)); };
        const auto read = [&] { return graph->scene().trace.has_value(); };
        move(0);
        QVERIFY(read());
        key(Qt::Key_Return);
        QVERIFY(typing());
        QVERIFY(!read());
        type("+1");
        QVERIFY(!read());
        look("typing-parked");
        // The mouse asks for it, and typing on sends it away again.
        move(1);
        QVERIFY(typing());
        QVERIFY(read());
        type("+1");
        QVERIFY(!read());
        // Help in between is no move of the mouse.
        key(Qt::Key_F1);
        QTest::qWait(50);
        key(Qt::Key_F1);
        QTest::qWait(50);
        QVERIFY(typing());
        QVERIFY(!read());
        // Neither is the end of typing.
        key(Qt::Key_Return);
        QVERIFY(!typing());
        QVERIFY(!read());
        move(2);
        QVERIFY(read());
        // A new function, and from one field to another.
        key(Qt::Key_Space);
        QVERIFY(!read());
        type("x");
        move(3);
        QVERIFY(read());
        key(Qt::Key_Up);
        QVERIFY(typing());
        QVERIFY(!read());
    }

    void exportReachesThePicker() {
        open({"x"});
        click(item("exportButton"));
        QCOMPARE(m_picker->asked, QList<QUrl>{QUrl::fromLocalFile("graph.png")});
        // No answer came, and asking again still works.
        QTest::keyClick(m_window, Qt::Key_E, Qt::ControlModifier);
        QCOMPARE(m_picker->asked.size(), 2);

        auto *notice = item("notice");
        QVERIFY(!notice->isVisible());
        emit m_picker->exportSelected(QUrl::fromLocalFile(m_dir->filePath("graph.png")));
        QVERIFY(notice->isVisible());
        look("exported");
        QImage image(m_dir->filePath("graph.png"));
        QCOMPARE(image.size(), (item("graph")->size() * m_window->effectiveDevicePixelRatio()).toSize());
        key(Qt::Key_Escape);
        QVERIFY(!notice->isVisible());

        key(Qt::Key_Return);
        click(item("exportButton"));
        emit m_picker->exportSelected(
            QUrl::fromLocalFile(m_dir->filePath("a folder that is not there/with a rather long name to see it wrap in the window.png")));
        QVERIFY(notice->isVisible());
        QVERIFY(typing());
        look("export-failed");
        click(item("dismiss"));
        QVERIFY(!notice->isVisible());
        QVERIFY(typing());
    }

    void aMessageFitsANarrowWindow() {
        open({"x"});
        emit m_picker->failed("The file chooser that was asked is not available on this desktop");
        auto *notice = item("notice");
        const auto inside = [&] {
            const QRectF at = notice->mapRectToScene(QRectF({}, notice->size()));
            return notice->isVisible() && QRectF(0, 0, 420, 520).contains(at) && at.height() < 200;
        };
        // As a tiling compositor does, whatever the window asks for.
        m_window->setMinimumSize({1, 1});
        m_window->resize(420, 520);
        QTRY_VERIFY(inside());
        look("narrow-message");
        QVERIFY(write(m_dir->filePath("language"), "ar\n"));
        QTRY_VERIFY(item("sidebar")->mapToScene({}).x() > 0);
        QTRY_VERIFY(inside());
        look("narrow-message-ar");
        click(item("dismiss"));
        QVERIFY(!notice->isVisible());
    }

    void followsTheLanguage() {
        open({"x", "foo(x)"});
        auto *error = items("error").at(1);
        QTRY_VERIFY(error->isVisible());
        const QString english = error->property("text").toString();
        QCOMPARE(item("exportButton")->property("text").toString(), QString("Export image"));
        QVERIFY(write(m_dir->filePath("language"), "da\n"));
        QTRY_COMPARE(item("exportButton")->property("text").toString(), QString("Eksportér billede"));
        QVERIFY(error->property("text").toString() != english);
        QVERIFY(error->property("text").toString().startsWith("Ukendt"));
        // Decimal commas on the axes.
        QCOMPARE(qobject_cast<GraphItem *>(item("graphItem"))->scene().locale.decimalPoint(), QString(","));
    }

    void rightToLeftMirrorsTheSidebarOnly() {
        open({"x"});
        const QColor color = m_backend->curveColors().first().value<QColor>();
        QVERIFY(item("sidebar")->mapToScene({}).x() < item("graph")->mapToScene({}).x());
        const QImage before = grabGraph();
        QVERIFY(write(m_dir->filePath("language"), "ar\n"));
        QTRY_VERIFY(item("sidebar")->mapToScene({}).x() > item("graph")->mapToScene({}).x());
        QTRY_VERIFY(items("dot").first()->mapToScene({}).x() > items("expression").first()->mapToScene({}).x());
        QCOMPARE(item("graph")->mapToScene({}).x(), 0.);
        // y = x still rises to the right.
        const QImage after = grabGraph();
        QCOMPARE(after.size(), before.size());
        const QRect corner(after.width() * 3 / 4, 0, after.width() / 4, after.height() / 2);
        QVERIFY(pixelsNear(after.copy(corner), color) > 50);
        QCOMPARE(pixelsNear(after.copy(corner.translated(-corner.left(), 0)), color), 0);
    }

    void followsTheTheme() {
        open({"x"});
        QVERIFY(write(m_dir->filePath("theme/colors.toml"),
                      "mode = \"light\"\naccent = \"#8811aa\"\nbackground = \"#fafafa\"\nforeground = \"#202020\"\n"
                      "blue = \"#1144cc\"\nred = \"#cc1122\"\ngreen = \"#117722\"\n"));
        QTRY_COMPARE(m_window->color(), QColor("#fafafa"));
        const QColor color = m_backend->curveColors().first().value<QColor>();
        const QImage image = grabGraph();
        QVERIFY(pixelsNear(image, QColor("#fafafa")) > image.width() * image.height() / 2);
        QVERIFY(pixelsNear(image, color) > 100);
    }

private:
    void open(const QStringList &expressions = {}) {
        m_backend.reset(new Backend(m_theme.get(), m_picker.get(), m_dir->filePath("session.json")));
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
        // The content shows once the size has settled.
        QTRY_VERIFY(item("sidebar")->parentItem()->parentItem()->opacity() == 1);
    }

    QQuickItem *item(const QString &name) const { return items(name).value(0); }
    // From the top down: a list view's own order is the one it made them in.
    QList<QQuickItem *> items(const QString &name) const {
        QList<QQuickItem *> found = ::items(m_window->contentItem(), name);
        std::stable_sort(found.begin(), found.end(),
                         [](QQuickItem *a, QQuickItem *b) { return a->mapToScene({}).y() < b->mapToScene({}).y(); });
        return found;
    }
    QObject *help() const { return m_window->findChild<QObject *>("help"); }
    int count() const { return m_backend->functions()->count(); }
    QString text(int row) const { return m_backend->functions()->functions().at(row).text(); }
    bool typing() const { return m_window->property("typing").toBool(); }

    void key(Qt::Key key) { QTest::keyClick(m_window, key); }
    void type(const QByteArray &text) {
        for (const char c : text)
            QTest::keyClick(m_window, c);
    }
    // With the error below it, if it has one.
    bool selectedRowSeen() const {
        auto *list = item("list"), *current = list->property("currentItem").value<QQuickItem *>();
        const QRectF at = current->mapRectToItem(list, QRectF({}, current->size()));
        return list->property("currentIndex").toInt() == m_backend->selected() && at.top() >= -1
               && at.bottom() <= list->height() + 1;
    }
    static QPoint center(QQuickItem *item) {
        return item->mapToScene({item->width() / 2, item->height() / 2}).toPoint();
    }
    void click(QQuickItem *item) { QTest::mouseClick(m_window, Qt::LeftButton, {}, center(item)); }

    QImage grabGraph() const {
        auto *graph = item("graph");
        const qreal ratio = m_window->effectiveDevicePixelRatio();
        const QRectF at = graph->mapRectToScene(QRectF({}, graph->size()));
        return m_window->grabWindow().copy(QRectF(at.topLeft() * ratio, at.size() * ratio).toRect());
    }

    // With OMAPLOT_LOOKS set to a directory, saves the window as it is now, for
    // the moments a command can't reach, such as the cursor being in a field.
    void look(const QString &name) const {
        const QString directory = qEnvironmentVariable("OMAPLOT_LOOKS");
        if (directory.isEmpty())
            return;
        QTest::qWait(400); // Let what is moving arrive.
        m_window->grabWindow().save(directory + "/" + name + ".png");
    }

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<Translator> m_translator;
    std::unique_ptr<Theme> m_theme;
    std::unique_ptr<FakeFilePicker> m_picker;
    std::unique_ptr<Backend> m_backend;
    std::unique_ptr<QQmlApplicationEngine> m_engine;
    QQuickWindow *m_window = nullptr;
    QStringList m_warnings;
};

QTEST_MAIN(WindowTests)
#include "window_tests.moc"
