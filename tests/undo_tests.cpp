#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRandomGenerator>
#include <QTemporaryDir>
#include <QtTest>

#include <cmath>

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

QStringList texts(const FunctionList &list) {
    QStringList texts;
    for (const auto &function : list.functions())
        texts << function.text();
    return texts;
}

class FakeFilePicker : public FilePicker {
public:
    void exportImage(const QUrl &) override {}
};

const QSizeF kSize(600, 400);

} // namespace

// The one history that the functions and the jumps of the view share.
class UndoTests : public QObject {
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
        m_item.reset();
        m_engine.reset();
        m_backend.reset();
        if (m_translator)
            QCoreApplication::removeTranslator(m_translator.get());
        m_translator.reset();
        m_theme.reset();
        QVERIFY2(m_warnings.isEmpty(), qPrintable(m_warnings.join('\n')));
    }

    // ---- The backend

    void aJumpIsUndoneAloneAndRedone() {
        create({"e^x", "x"});
        m_backend->select(0);
        m_backend->pan(30, 40);
        for (const auto &jump : QList<std::function<void()>>{[&] { m_backend->fitFunctions(); }, [&] { m_backend->resetView(); }}) {
            const PlotView before = m_backend->view();
            jump();
            const PlotView after = m_backend->view();
            QVERIFY(after != before);
            QSignalSpy changed(list(), &FunctionList::changed);
            list()->undo();
            QVERIFY(m_backend->view() == before);
            QVERIFY(list()->canRedo());
            list()->redo();
            QVERIFY(m_backend->view() == after);
            QVERIFY(!list()->canRedo());
            // The functions and which one is selected are left alone.
            QCOMPARE(changed.count(), 0);
            QCOMPARE(texts(*list()), (QStringList{"e^x", "x"}));
            QCOMPARE(m_backend->selected(), 0);
        }
    }

    void stepsAreInTheOrderTheyWereDone() {
        create({});
        QList<State> states{state()};
        const auto did = [&] { states << state(); };
        m_backend->addExpressions({"e^x"});
        did();
        m_backend->fitFunctions();
        did();
        list()->setText(0, "e^x + 1");
        list()->endEdit();
        did();
        m_backend->resetView();
        did();
        walk(states);
    }

    void aJumpThatChangesNothingIsNoStep() {
        create({"x^2"});
        const int steps = undoSteps();
        m_backend->resetView();
        QCOMPARE(undoSteps(), steps);
        m_backend->fitFunctions();
        m_backend->fitFunctions();
        QCOMPARE(undoSteps(), steps + 1);
        m_backend->resetView();
        m_backend->resetView();
        QCOMPARE(undoSteps(), steps + 2);
        // Away and back leaves a rounding error that nobody can see.
        for (int i = 0; i < 7; ++i)
            m_backend->pan(33.3, 7.7);
        for (int i = 0; i < 7; ++i)
            m_backend->pan(-33.3, -7.7);
        m_backend->resetView();
        QCOMPARE(undoSteps(), steps + 2);
        // And with nothing to fit to.
        m_backend->toggleFunction(0);
        m_backend->fitFunctions();
        QCOMPARE(undoSteps(), steps + 3);
    }

    void aJumpThatChangesNothingKeepsTheRedoSteps() {
        create({"x^2"});
        m_backend->fitFunctions();
        list()->undo();
        m_backend->resetView();
        QVERIFY(list()->canRedo());
    }

    void aNewActionDropsTheRedoStepsOfBothKinds() {
        const auto undone = [&] {
            create({"x^2"});
            m_backend->fitFunctions();
            m_backend->toggleFunction(0);
            list()->undo();
            list()->undo();
            QVERIFY(list()->canRedo());
        };
        // A change to the functions.
        undone();
        PlotView view = m_backend->view();
        m_backend->addExpressions({"x"});
        QVERIFY(!list()->canRedo());
        list()->redo();
        QVERIFY(m_backend->view() == view);
        // A jump.
        undone();
        m_backend->pan(50, 0);
        m_backend->resetView();
        QVERIFY(!list()->canRedo());
        view = m_backend->view();
        list()->redo();
        QVERIFY(m_backend->view() == view);
        QVERIFY(list()->functions().first().visible);
    }

    void rewindingLeavesNoTrace() {
        create({"x^2", "x"});
        m_backend->pan(30, 40);
        m_backend->fitFunctions();
        m_backend->toggleFunction(0);
        list()->undo();
        const PlotView view = m_backend->view();
        const auto everything = [&] {
            m_backend->flush();
            return saved();
        };
        const QJsonObject before = everything();
        const QList<std::function<void()>> keys{[&] { m_backend->zoom(1.25); }, [&] { m_backend->resetView(); },
                                                [&] { m_backend->fitFunctions(); }, [&] { m_backend->toggleFunction(1); }};
        // Each alone, and then all of them.
        for (int i = 0; i <= keys.size(); ++i) {
            m_backend->mark();
            for (int j = 0; j < keys.size(); ++j)
                if (i == j || i == keys.size())
                    keys.at(j)();
            m_backend->rewind();
            QVERIFY(m_backend->view() == view);
            QCOMPARE(everything(), before);
            // Both what can be undone and what could be redone.
            list()->redo();
            QVERIFY(!list()->canRedo());
            QVERIFY(!list()->functions().at(0).visible);
            list()->undo();
            list()->undo();
            QVERIFY(m_backend->view() != view);
            list()->redo();
            QVERIFY(m_backend->view() == view);
        }
    }

    void rewindingAFullHistoryLosesNoStep() {
        create({"x"});
        for (int i = 0; i < FunctionList::kHistoryLimit + 5; ++i)
            m_backend->toggleFunction(0);
        const int steps = undoSteps();
        QCOMPARE(steps, FunctionList::kHistoryLimit);
        m_backend->mark();
        m_backend->toggleFunction(0);
        m_backend->rewind();
        QCOMPARE(undoSteps(), steps);
    }

    void rewindingAnUntouchedViewLeavesItUntouched() {
        create({"x"});
        m_backend->mark();
        m_backend->zoom(1.25);
        m_backend->rewind();
        m_backend->flush();
        QVERIFY(!saved().contains("view"));
        // Also when the window has another size by then.
        m_backend->pan(40, 0);
        const PlotView view = m_backend->view();
        m_backend->mark();
        m_backend->zoom(1.25);
        m_backend->setGraphSize({300, 500});
        m_backend->rewind();
        QVERIFY(m_backend->view() == view.resized(kSize, {300, 500}));
        m_backend->setGraphSize(kSize);
        QVERIFY(near(m_backend->view(), view));
    }

    void movingByHandIsNoStep() {
        create({"x^2"});
        m_backend->pan(20, 30);
        const PlotView before = m_backend->view();
        m_backend->fitFunctions();
        const PlotView after = m_backend->view();
        const int steps = undoSteps();
        m_backend->pan(50, 0);
        m_backend->zoom(1.25);
        m_backend->drag(10, 10);
        m_backend->zoomAt(2, 100, 100);
        QCOMPARE(undoSteps(), steps);
        // Back to before the jump, wherever the hand has gone since.
        list()->undo();
        QVERIFY(m_backend->view() == before);
        // Nor does it drop what can be redone, which is the jump itself.
        m_backend->pan(-90, 5);
        QVERIFY(list()->canRedo());
        list()->redo();
        QVERIFY(m_backend->view() == after);
    }

    void eachJumpGoesBackToWhereItSetOut() {
        create({"x^2"});
        const PlotView home = m_backend->view();
        m_backend->fitFunctions();
        m_backend->drag(70, 0);
        const PlotView moved = m_backend->view();
        m_backend->resetView();
        list()->undo();
        QVERIFY(m_backend->view() == moved);
        list()->undo();
        QVERIFY(m_backend->view() == home);
    }

    void aJumpInTheMiddleOfAnEditDividesIt() {
        create({"x"});
        QList<State> states{state()};
        list()->setText(0, "x+");
        list()->setText(0, "x+1");
        states << state();
        m_backend->fitFunctions();
        states << state();
        list()->setText(0, "x+12");
        list()->setText(0, "x+123");
        list()->endEdit();
        states << state();
        walk(states);
    }

    // Undo must never stop at a blank row, which the window would clear away.
    void aJumpWhileARowIsBlank() {
        create({"x^2"});
        const int blank = m_backend->addFunction();
        m_backend->fitFunctions();
        list()->setText(blank, "2");
        list()->setText(blank, "2x");
        list()->endEdit();
        list()->undo();
        QCOMPARE(texts(*list()), (QStringList{"x^2", "2x"}));
        list()->undo();
        QCOMPARE(texts(*list()), QStringList{"x^2"});
        list()->redo();
        QCOMPARE(texts(*list()), (QStringList{"x^2", "2x"}));
        list()->redo();
        QVERIFY(!list()->canRedo());

        // The same for one that was cleared.
        list()->setText(blank, "");
        m_backend->resetView();
        list()->setText(blank, "3");
        list()->undo();
        list()->undo();
        QCOMPARE(texts(*list()), (QStringList{"x^2", "2x"}));

        // Left blank, the row goes without a trace and the jump stays.
        const int steps = undoSteps();
        const PlotView before = m_backend->view();
        const int left = m_backend->addFunction();
        m_backend->pan(0, 90);
        m_backend->resetView();
        m_backend->removeBlankRows();
        QCOMPARE(list()->count(), left);
        QCOMPARE(undoSteps(), steps + 1);
        QVERIFY(m_backend->view() != before);
    }

    // Everything the list can do with jumps in between: undone all the way and
    // redone all the way, it passes the same places.
    void randomHistoriesHoldTogether() {
        QRandomGenerator random(1);
        const QStringList choices{"", " ", "x", "2x", "sin("};
        for (int run = 0; run < 500; ++run) {
            FunctionList list;
            int view = 0, views = 0;
            bool inOrder = true;
            list.fromJson({QJsonObject{{"text", "a"}}, QJsonObject{{"text", "b"}}});
            const auto now = [&] { return QJsonArray{list.toJson(), view}; };
            const auto start = now();
            for (int i = 0; i < 60; ++i) {
                const int row = random.bounded(list.count() + 1);
                switch (random.bounded(10)) {
                case 0: list.add(); break;
                case 1: list.add("x"); break;
                case 2: list.remove(row); break;
                case 3:
                case 4: list.setText(row, choices.at(random.bounded(choices.size()))); break;
                case 5: list.setVisible(row, random.bounded(2)); break;
                case 6: list.endEdit(); break;
                case 7: random.bounded(2) ? list.undo() : list.redo(); break;
                default: {
                    const int from = view, to = ++views;
                    view = to;
                    list.recordJump([&, from, to](bool forward) {
                        // Each is taken back from where it went, and only from there.
                        inOrder &= view == (forward ? from : to);
                        view = forward ? to : from;
                    });
                }
                }
            }
            // The last thing done may have been an undo.
            while (list.canRedo())
                list.redo();
            QList<QJsonArray> passed{now()};
            while (list.canUndo()) {
                list.undo();
                passed << now();
            }
            QCOMPARE(now(), start);
            while (list.canRedo()) {
                QCOMPARE(now(), passed.takeLast());
                list.redo();
            }
            QCOMPARE(passed.size(), 1);
            QCOMPARE(now(), passed.first());
            QVERIFY(inOrder);
        }
    }

    void theLimitCountsBothKinds() {
        create({"x^2"});
        for (int i = 0; i < FunctionList::kHistoryLimit; ++i) {
            m_backend->toggleFunction(0);
            m_backend->pan(10, 0);
            m_backend->resetView();
        }
        QCOMPARE(undoSteps(), FunctionList::kHistoryLimit);
        while (list()->canUndo())
            list()->undo();
        // Half of them were jumps, so the function was never taken away.
        QCOMPARE(list()->count(), 1);
    }

    void aResizeInBetweenKeepsTheScale() {
        create({"x^2"});
        m_backend->zoom(2); // 10 across, in 600 pixels.
        const PlotView before = m_backend->view();
        m_backend->resetView();
        const PlotView after = m_backend->view();
        m_backend->setGraphSize({1200, 400});
        list()->undo();
        QCOMPARE(m_backend->view().xMin, before.xMin * 2);
        QCOMPARE(m_backend->view().xMax, before.xMax * 2);
        QCOMPARE(m_backend->view().yMax, before.yMax);
        m_backend->setGraphSize(kSize);
        list()->redo();
        QVERIFY(m_backend->view() == after);
    }

    // ---- The session

    void theSessionHasTheViewThatUndoLeft() {
        create({"x^2"});
        m_backend->pan(60, 20);
        const PlotView moved = m_backend->view();
        m_backend->resetView();
        m_backend->flush();
        QVERIFY(!saved().contains("view"));
        list()->undo();
        m_backend->flush();
        QCOMPARE(saved()["view"].toObject()["xMin"].toDouble(), moved.xMin);
        list()->redo();
        // By itself, after a moment.
        QTRY_VERIFY(!saved().contains("view"));
        list()->undo();
        m_item.reset();
        m_backend.reset();

        Backend again(m_theme.get(), &m_picker, m_dir->filePath("session.json"));
        again.setGraphSize(kSize);
        QVERIFY(again.view() == moved);
        QCOMPARE(texts(*again.functions()), QStringList{"x^2"});
        QVERIFY(!again.functions()->canUndo());
        QVERIFY(!again.functions()->canRedo());
    }

    void undoingTheFirstJumpLeavesTheViewLikeNew() {
        create({"x^2"});
        const PlotView home = m_backend->view();
        m_backend->fitFunctions();
        m_backend->flush();
        QVERIFY(saved().contains("view"));
        list()->undo();
        QVERIFY(m_backend->view() == home);
        m_backend->flush();
        // As if the user had never moved it, which is when none is saved.
        QVERIFY(!saved().contains("view"));

        // Also when the hand had found the way back already.
        m_backend->fitFunctions();
        m_backend->zoomAt((m_backend->view().yMax - m_backend->view().yMin) / (home.yMax - home.yMin), 0, 0, false);
        m_backend->pan(0, (home.yMax - m_backend->view().yMax) * kSize.height() / (home.yMax - home.yMin));
        m_backend->flush();
        QVERIFY(saved().contains("view"));
        list()->undo();
        m_backend->flush();
        QVERIFY(!saved().contains("view"));
    }

    // ---- How it looks

    void undoAndRedoAreEased() {
        create({"x^2"});
        m_backend->fitFunctions();
        arrive();
        for (const auto &move : QList<std::function<void()>>{[&] { list()->undo(); }, [&] { list()->redo(); }}) {
            const PlotView from = m_item->shownView();
            move();
            const PlotView target = m_backend->view();
            QVERIFY(target != from);
            QVERIFY(near(m_item->shownView(), from));
            m_now += ViewEase::kDuration / 2;
            m_item->advance();
            QVERIFY(near(m_item->shownView(), ViewEase::between(from, target, .875)));
            arrive();
            QVERIFY(m_item->shownView() == target);
        }
    }

    void undoAndRedoAreImmediateWithAnimationsOff() {
        const QString hyprctl = m_dir->filePath("hyprctl");
        QVERIFY(write(hyprctl, "#!/bin/bash\nprintf '{\"int\": 0}\\n\\n\\n{\"bool\": false}\\n'\n"));
        QFile::setPermissions(hyprctl, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        m_theme.reset(new Theme(m_dir->path(), nullptr, hyprctl));
        QTRY_VERIFY(!m_theme->animations());
        create({"x^2"});
        const PlotView home = m_backend->view();
        m_backend->fitFunctions();
        const PlotView fitted = m_backend->view();
        list()->undo();
        QVERIFY(m_item->shownView() == home);
        list()->redo();
        QVERIFY(m_item->shownView() == fitted);
    }

    // ---- The window

    void theWindowsKeysWalkBackAndForth() {
        open();
        QList<State> states{state()};
        const auto did = [&] { states << state(); };
        key(Qt::Key_Space);
        type("e^x");
        key(Qt::Key_Return);
        did();
        key(Qt::Key_F);
        did();
        key(Qt::Key_Return);
        type("+1");
        key(Qt::Key_Return);
        did();
        key(Qt::Key_0);
        did();
        for (int i = 1; i < states.size(); ++i)
            QVERIFY(!(states.at(i) == states.at(i - 1)));

        for (const bool withY : {false, true}) {
            for (int i = states.size() - 2; i >= 0; --i) {
                undoKey();
                QVERIFY2(state() == states.at(i), qPrintable(QString::number(i)));
            }
            for (int i = 1; i < states.size(); ++i) {
                withY ? QTest::keyClick(m_window, Qt::Key_Y, Qt::ControlModifier)
                      : QTest::keyClick(m_window, Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
                QVERIFY2(state() == states.at(i), qPrintable(QString::number(i)));
            }
        }
        QVERIFY(!list()->canRedo());
    }

    // What a tester and a critic both lost a function to.
    void undoAfterAJumpKeepsTheFunction() {
        for (const Qt::Key jump : {Qt::Key_F, Qt::Key_0, Qt::Key_Home}) {
            m_engine.reset();
            open();
            key(Qt::Key_Space);
            type("e^x");
            key(Qt::Key_Return);
            key(Qt::Key_Right);
            const PlotView before = m_backend->view();
            key(jump);
            QVERIFY(m_backend->view() != before);
            // Moving on by every other way there is.
            for (const Qt::Key move : {Qt::Key_Left, Qt::Key_Up, Qt::Key_Plus, Qt::Key_Minus, Qt::Key_Plus})
                key(move);
            const QPoint at = plot()->mapToScene({200, 150}).toPoint();
            QTest::mousePress(m_window, Qt::LeftButton, {}, at);
            QTest::mouseMove(m_window, at + QPoint(40, 10));
            QTest::mouseRelease(m_window, Qt::LeftButton, {}, at + QPoint(40, 10));
            QWheelEvent wheel(at, m_window->mapToGlobal(at), {}, {0, 120}, Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
            QCoreApplication::sendEvent(m_window, &wheel);
            undoKey();
            QVERIFY(m_backend->view() == before);
            QCOMPARE(texts(*list()), QStringList{"e^x"});
            // The picture gets there too.
            m_now += ViewEase::kDuration;
            plot()->advance();
            QVERIFY(plot()->shownView() == before);
            undoKey();
            QCOMPARE(list()->count(), 0);
            QVERIFY(m_backend->view() == before);
            QVERIFY(QFile::remove(m_dir->filePath("session.json")) || !QFile::exists(m_dir->filePath("session.json")));
        }
    }

    void undoInAFieldIsTheFieldsOwn() {
        open();
        key(Qt::Key_Space);
        type("e^x");
        key(Qt::Key_Return);
        key(Qt::Key_F);
        const PlotView fitted = m_backend->view();
        key(Qt::Key_Return);
        QVERIFY(m_window->property("typing").toBool());
        type("+1");
        undoKey();
        QVERIFY(texts(*list()).first() != "e^x+1");
        // However often it is pressed, the view is not the field's to undo.
        for (int i = 0; i < 5; ++i)
            undoKey();
        QVERIFY(m_window->property("typing").toBool());
        QVERIFY(m_backend->view() == fitted);
        QCOMPARE(list()->count(), 1);
        for (int i = 0; i < 5; ++i)
            QTest::keyClick(m_window, Qt::Key_Y, Qt::ControlModifier);
        QCOMPARE(texts(*list()), QStringList{"e^x+1"});
        QVERIFY(m_backend->view() == fitted);
    }

    void withNoFunctionsThereIsStillAViewToUndo() {
        open();
        key(Qt::Key_Right);
        const PlotView moved = m_backend->view();
        key(Qt::Key_Home);
        QVERIFY(m_backend->view() != moved);
        undoKey();
        QVERIFY(m_backend->view() == moved);
        QCOMPARE(list()->count(), 0);
        QCOMPARE(m_backend->selected(), -1);
    }

private:
    struct State {
        QJsonArray functions;
        PlotView view;
        bool operator==(const State &other) const { return functions == other.functions && view == other.view; }
    };
    State state() const { return {m_backend->functions()->toJson(), m_backend->view()}; }
    FunctionList *list() const { return m_backend->functions(); }

    // Undoes back to the first of these, one by one, and redoes to the last.
    void walk(const QList<State> &states) {
        for (int i = 1; i < states.size(); ++i)
            QVERIFY(!(states.at(i) == states.at(i - 1)));
        for (int i = states.size() - 2; i >= 0; --i) {
            list()->undo();
            QVERIFY2(state() == states.at(i), qPrintable(QString::number(i)));
        }
        for (int i = 1; i < states.size(); ++i) {
            list()->redo();
            QVERIFY2(state() == states.at(i), qPrintable(QString::number(i)));
        }
        QVERIFY(!list()->canRedo());
    }

    // Counts by undoing, and puts everything back.
    int undoSteps() const {
        int steps = 0;
        for (; list()->canUndo(); ++steps)
            list()->undo();
        for (int i = 0; i < steps; ++i)
            list()->redo();
        return steps;
    }

    static bool near(const PlotView &a, const PlotView &b) {
        return std::abs(a.xMin - b.xMin) < 1e-9 && std::abs(a.xMax - b.xMax) < 1e-9 && std::abs(a.yMin - b.yMin) < 1e-9
               && std::abs(a.yMax - b.yMax) < 1e-9;
    }

    QJsonObject saved() const {
        QFile file(m_dir->filePath("session.json"));
        return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
    }

    // The graph alone, without a window, starting from nothing.
    void create(const QStringList &expressions) {
        m_item.reset();
        m_backend.reset();
        QFile::remove(m_dir->filePath("session.json"));
        m_backend.reset(new Backend(m_theme.get(), &m_picker, m_dir->filePath("session.json")));
        m_backend->addExpressions(expressions);
        m_item.reset(new GraphItem);
        m_item->setClock([this] { return m_now; });
        m_item->setSize(kSize);
        m_item->setBackend(m_backend.get());
        m_backend->settleView();
    }
    void arrive() {
        m_now += ViewEase::kDuration;
        m_item->advance();
    }

    // The real window.
    void open() {
        m_translator.reset(new Translator(m_dir->filePath("language")));
        m_backend.reset(new Backend(m_theme.get(), &m_picker, m_dir->filePath("session.json")));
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
        QVERIFY(plot());
        plot()->setClock([this] { return m_now; });
    }

    GraphItem *plot() const { return m_window->findChild<GraphItem *>("graphItem"); }
    void key(Qt::Key key) { QTest::keyClick(m_window, key); }
    void undoKey() { QTest::keyClick(m_window, Qt::Key_Z, Qt::ControlModifier); }
    void type(const QByteArray &text) {
        for (const char character : text)
            QTest::keyClick(m_window, character);
    }

    qint64 m_now = 0;
    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<Theme> m_theme;
    std::unique_ptr<Translator> m_translator;
    FakeFilePicker m_picker;
    std::unique_ptr<Backend> m_backend;
    std::unique_ptr<QQmlApplicationEngine> m_engine;
    std::unique_ptr<GraphItem> m_item;
    QQuickWindow *m_window = nullptr;
    QStringList m_warnings;
};

QTEST_MAIN(UndoTests)
#include "undo_tests.moc"
