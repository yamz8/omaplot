#include <QDir>
#include <QFile>
#include <QNativeGestureEvent>
#include <QPointingDevice>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QtTest>

#include <cmath>

#include "app.h"
#include "backend.h"
#include "curvepick.h"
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

const QSizeF kSize(600, 400); // 30 pixels to a unit, at first

bool near(double a, double b, double by = 1e-9) { return std::abs(a - b) <= by; }
bool near(const QPointF &a, const QPointF &b, double by = 1e-9) { return near(a.x(), b.x(), by) && near(a.y(), b.y(), by); }
bool near(const PlotView &a, const PlotView &b, double by = 1e-9) {
    return near(a.xMin, b.xMin, by) && near(a.xMax, b.xMax, by) && near(a.yMin, b.yMin, by) && near(a.yMax, b.yMax, by);
}
double width(const PlotView &view) { return view.xMax - view.xMin; }
double height(const PlotView &view) { return view.yMax - view.yMin; }

} // namespace

// How the graph moves, and what the pointer finds on it. Time is a number the
// test sets, so nothing here depends on how fast the machine is.
class GraphTests : public QObject {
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
        m_translator.reset();
        m_theme.reset();
        QVERIFY2(m_warnings.isEmpty(), qPrintable(m_warnings.join('\n')));
    }

    // ---- What is in between two views

    void aZoomLooksLikeOne() {
        const PlotView from = PlotView::initial(kSize);
        const QPointF anchor(150, 100);
        const PlotView to = from.zoomed(4, anchor, kSize);
        for (double share : {.1, .25, .5, .9}) {
            const PlotView view = ViewEase::between(from, to, share);
            // Everything grows by the same factor, about a point that stays put.
            QVERIFY(near(width(from) / width(view), std::pow(4, share)));
            QVERIFY(near(height(from) / height(view), std::pow(4, share)));
            QVERIFY(near(view.toValue(anchor, kSize), from.toValue(anchor, kSize)));
        }
        QVERIFY(near(ViewEase::between(from, to, 0), from));
        QVERIFY(near(ViewEase::between(from, to, 1), to));
    }

    void aPanGoesStraightThere() {
        const PlotView from = PlotView::initial(kSize), to = from.panned({90, -30}, kSize);
        QVERIFY(near(ViewEase::between(from, to, .5), from.panned({45, -15}, kSize)));
    }

    // ---- Keys

    void keysAreEased() {
        create();
        const PlotView home = m_backend->view();
        for (const auto &press : QList<std::function<void()>>{
                 [&] { m_backend->zoom(1.25); }, [&] { m_backend->pan(50, 0); }, [&] { m_backend->fitFunctions(); },
                 [&] { m_backend->resetView(); }}) {
            const PlotView from = m_item->shownView();
            press();
            const PlotView target = m_backend->view();
            QVERIFY(target != from);
            // The backend is there already, and the picture sets out.
            QVERIFY(near(m_item->shownView(), from));
            QVERIFY(m_backend->scene().view == target);
            m_now += ViewEase::kDuration / 2;
            m_item->advance();
            // Eased out: well past the middle at half time.
            QVERIFY(near(m_item->shownView(), ViewEase::between(from, target, .875)));
            QVERIFY(m_item->scene().view == m_item->shownView());
            m_now += ViewEase::kDuration / 2;
            m_item->advance();
            QVERIFY(m_item->shownView() == target);
        }
        QVERIFY(m_backend->view() == home);
    }

    void aSlowFrameArrivesOnTime() {
        create();
        m_backend->zoom(3);
        m_now += 5000;
        m_item->advance();
        QVERIFY(m_item->shownView() == m_backend->view());
        // And stays there.
        m_now = 1001;
        m_item->advance();
        QVERIFY(m_item->shownView() == m_backend->view());
    }

    void itArrivesByItself() {
        // By the item's own clock and ticks, with nobody calling advance().
        m_backend.reset(new Backend(m_theme.get(), &m_picker, m_dir->filePath("session.json")));
        m_backend->setGraphSize(kSize);
        m_item.reset(new GraphItem);
        m_item->setSize(kSize);
        m_item->setBackend(m_backend.get());
        m_backend->zoom(2);
        QVERIFY(m_item->shownView() != m_backend->view());
        QTRY_VERIFY(m_item->shownView() == m_backend->view());
    }

    void aHeldKeyKeepsMoving() {
        create();
        const PlotView home = m_backend->view();
        double before = width(home);
        for (int i = 0; i < 12; ++i) {
            const PlotView shown = m_item->shownView();
            m_backend->zoom(1.25);
            // From where the picture is, not from where it was going.
            QVERIFY(near(m_item->shownView(), shown));
            for (int frame = 0; frame < 3; ++frame) {
                m_now += 11;
                m_item->advance();
                const PlotView view = m_item->shownView();
                QVERIFY(width(view) < before);
                QVERIFY(near(width(view) / height(view), width(home) / height(home)));
                before = width(view);
            }
            // Never more than a few steps behind.
            QVERIFY(width(m_item->shownView()) < width(m_backend->view()) * std::pow(1.25, 2));
        }
        QVERIFY(near(width(m_backend->view()), width(home) / std::pow(1.25, 12)));
        // There is no queue: one duration after the last press it is there.
        m_now += ViewEase::kDuration;
        m_item->advance();
        QVERIFY(m_item->shownView() == m_backend->view());
    }

    void anotherKeyChangesCourse() {
        create();
        const PlotView home = m_backend->view();
        m_backend->pan(300, 0);
        m_now += 60;
        m_item->advance();
        const PlotView turned = m_item->shownView();
        m_backend->resetView();
        m_now += 60;
        m_item->advance();
        QVERIFY(m_item->shownView().xMin > turned.xMin && m_item->shownView().xMin < home.xMin);
        m_now += ViewEase::kDuration;
        m_item->advance();
        QVERIFY(m_item->shownView() == home);
    }

    void nothingMovesWithAnimationsOff() {
        const QString hyprctl = m_dir->filePath("hyprctl");
        QVERIFY(write(hyprctl, "#!/bin/bash\nprintf '{\"int\": 0}\\n\\n\\n{\"bool\": false}\\n'\n"));
        QFile::setPermissions(hyprctl, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        m_theme.reset(new Theme(m_dir->path(), nullptr, hyprctl));
        QTRY_VERIFY(!m_theme->animations());
        create();
        const PlotView home = m_backend->view();
        m_backend->zoom(2);
        QVERIFY(m_backend->view() != home);
        QVERIFY(m_item->shownView() == m_backend->view());
        m_backend->fitFunctions();
        QVERIFY(m_item->shownView() == m_backend->view());
        m_backend->resetView();
        QVERIFY(m_item->shownView() == home);
    }

    // ---- The hand

    void theHandIsNeverEased() {
        create();
        m_backend->drag(30, 10);
        QVERIFY(m_item->shownView() == m_backend->view());
        m_backend->zoomAt(1.5, 100, 100);
        QVERIFY(m_item->shownView() == m_backend->view());
        m_item->setSize({500, 500});
        QVERIFY(m_item->shownView() == m_backend->view());
    }

    void theHandStaysOnAMovingGraph() {
        create();
        m_backend->zoom(3);
        m_now += 40;
        m_item->advance();
        // What was under the pointer stays under it, and nothing jumps.
        const QPointF at(420, 130), moved(445, 118);
        QPointF held = m_item->shownView().toValue(at, kSize);
        m_backend->drag(25, -12);
        QVERIFY(near(m_item->shownView().toValue(moved, kSize), held));
        const double before = width(m_item->shownView());
        m_backend->zoomAt(1.2, moved.x(), moved.y());
        QVERIFY(near(m_item->shownView().toValue(moved, kSize), held));
        QVERIFY(near(width(m_item->shownView()), before / 1.2));
        // The rest of the zoom still arrives.
        m_now += ViewEase::kDuration;
        m_item->advance();
        QVERIFY(m_item->shownView() == m_backend->view());
    }

    void theWindowsMouseIsImmediateAndItsKeysAreNot() {
        open({"x"});
        const QPoint at = scenePoint({200, 150});
        // Dragging, step by step.
        QTest::mousePress(m_window, Qt::LeftButton, {}, at);
        for (int step : {2, 3, 10, 40}) {
            const PlotView before = m_backend->view();
            QTest::mouseMove(m_window, at + QPoint(step, 0));
            // Up to a few pixels it may still turn out to be a click.
            QCOMPARE(m_backend->view() != before, step > 3);
            QVERIFY(plot()->shownView() == m_backend->view());
        }
        QTest::mouseRelease(m_window, Qt::LeftButton, {}, at + QPoint(40, 0));
        const auto moves = [&](const std::function<void()> &act) {
            const PlotView before = m_backend->view();
            act();
            return m_backend->view() != before;
        };
        for (const QPoint angle : {QPoint(0, 120), QPoint(120, 0)}) {
            QVERIFY(moves([&] {
                QWheelEvent event(at, m_window->mapToGlobal(at), {}, angle, Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
                QCoreApplication::sendEvent(m_window, &event);
            }));
            QVERIFY(plot()->shownView() == m_backend->view());
        }
        // A touchpad's pinch.
        const QPointingDevice touchpad("touchpad", 7, QInputDevice::DeviceType::TouchPad, QPointingDevice::PointerType::Finger,
                                       QInputDevice::Capability::Position, 5, 0);
        const auto pinch = [&](Qt::NativeGestureType type, qreal value) {
            QNativeGestureEvent event(type, &touchpad, 2, at, at, m_window->mapToGlobal(at), value, {});
            QCoreApplication::sendEvent(m_window, &event);
        };
        QVERIFY(moves([&] {
            pinch(Qt::BeginNativeGesture, 0);
            pinch(Qt::ZoomNativeGesture, .2);
            pinch(Qt::ZoomNativeGesture, .2);
        }));
        QVERIFY(plot()->shownView() == m_backend->view());
        pinch(Qt::EndNativeGesture, 0);

        for (const Qt::Key key : {Qt::Key_Plus, Qt::Key_Minus, Qt::Key_Left, Qt::Key_Up, Qt::Key_F, Qt::Key_0}) {
            const PlotView before = plot()->shownView();
            QVERIFY2(moves([&] { QTest::keyClick(m_window, key); }), qPrintable(QString::number(key)));
            QVERIFY(near(plot()->shownView(), before));
            m_now += ViewEase::kDuration;
            plot()->advance();
            QVERIFY(plot()->shownView() == m_backend->view());
        }
    }

    // ---- What is under the pointer

    void picksASteepCurve() {
        create({"tan(x)", "100x"});
        // 3000 pixels up for each one across, passed 5 pixels to its left.
        QCOMPARE(m_item->functionAt({295, 100}), 1);
        QCOMPARE(m_item->functionAt({288, 100}), -1);
        // tan(x) near the top of the view, a quarter turn from the middle.
        const double x = std::atan(5);
        const QPointF on = m_backend->view().toPixel({x, 5}, kSize);
        QCOMPARE(m_item->functionAt(on + QPointF(-6, 0)), 0);
        // A line that would join its branches isn't drawn, so it isn't there.
        const QPointF pole = m_backend->view().toPixel({M_PI / 2, 0}, kSize);
        QCOMPARE(m_item->functionAt(pole), -1);
    }

    void picksTheNearerOfTwo() {
        create({"0", "0.4", "-3"}); // The first two are 12 pixels apart.
        QCOMPARE(m_item->functionAt({50, 199}), 0);
        QCOMPARE(m_item->functionAt({50, 195}), 0);
        QCOMPARE(m_item->functionAt({50, 193}), 1);
        QCOMPARE(m_item->functionAt({50, 189}), 1);
        QCOMPARE(m_item->functionAt({50, 179}), -1);
        QCOMPARE(m_item->functionAt({50, 207.5}), 0);
        QCOMPARE(m_item->functionAt({50, 209}), -1);
        QCOMPARE(m_item->functionAt({50, 290}), 2);
        // At the very edges too.
        QCOMPARE(m_item->functionAt({0, 200}), 0);
        QCOMPARE(m_item->functionAt({600, 200}), 0);
    }

    void neverPicksWhatIsNotDrawn() {
        create({"0", "sin(", "0x", "sqrt(x)"});
        // Two in one place: the selected one is on top.
        m_backend->select(2);
        QCOMPARE(m_item->functionAt({50, 200}), 2);
        m_backend->select(0);
        QCOMPARE(m_item->functionAt({50, 200}), 0);
        m_backend->toggleFunction(0);
        QCOMPARE(m_item->functionAt({50, 200}), 2);
        m_backend->toggleFunction(2);
        QCOMPARE(m_item->functionAt({50, 200}), -1);
        QCOMPARE(m_item->functionAt({330, 170}), 3);
    }

    void picksWhereThePictureIs() {
        create({"0"});
        m_backend->pan(0, 100);
        QCOMPARE(m_item->functionAt({50, 200}), 0);
        QCOMPARE(m_item->functionAt({50, 300}), -1);
        m_now += ViewEase::kDuration;
        m_item->advance();
        QCOMPARE(m_item->functionAt({50, 200}), -1);
        QCOMPARE(m_item->functionAt({50, 300}), 0);
    }

    void clickingACurveSelectsIt() {
        open({"x", "100x", "-2"});
        QCOMPARE(m_backend->selected(), 2);
        const auto at = [&](double x, double y) {
            return scenePoint(m_backend->view().toPixel({x, y}, plot()->size()));
        };
        const PlotView home = m_backend->view();
        QTest::mouseClick(m_window, Qt::LeftButton, {}, at(4, 4));
        QCOMPARE(m_backend->selected(), 0);
        QTest::mouseClick(m_window, Qt::LeftButton, {}, at(0, 5) + QPoint(5, 0));
        QCOMPARE(m_backend->selected(), 1);
        // Nothing there.
        QTest::mouseClick(m_window, Qt::LeftButton, {}, at(-5, 5));
        QCOMPARE(m_backend->selected(), 1);
        QVERIFY(m_backend->view() == home);

        // A hand that trembles still clicks, and the graph stays.
        QTest::mousePress(m_window, Qt::LeftButton, {}, at(5, -2));
        QTest::mouseMove(m_window, at(5, -2) + QPoint(2, 1));
        QTest::mouseRelease(m_window, Qt::LeftButton, {}, at(5, -2) + QPoint(2, 1));
        QCOMPARE(m_backend->selected(), 2);
        QVERIFY(m_backend->view() == home);

        // A drag selects nothing, even when it ends where it began.
        const QPoint start = at(4, 4);
        QTest::mousePress(m_window, Qt::LeftButton, {}, start);
        QTest::mouseMove(m_window, start + QPoint(30, 0));
        QTest::mouseMove(m_window, start);
        QTest::mouseRelease(m_window, Qt::LeftButton, {}, start);
        QCOMPARE(m_backend->selected(), 2);
        QVERIFY(near(m_backend->view(), home));

        // Hidden curves can't be clicked.
        m_backend->toggleFunction(0);
        QTest::mouseClick(m_window, Qt::LeftButton, {}, at(4, 4));
        QCOMPARE(m_backend->selected(), 2);
        // Out of a field, straight to a curve.
        QTest::keyClick(m_window, Qt::Key_Return);
        QVERIFY(m_window->property("typing").toBool());
        QTest::mouseClick(m_window, Qt::LeftButton, {}, at(0, 5));
        QCOMPARE(m_backend->selected(), 1);
        QVERIFY(!m_window->property("typing").toBool());
    }

    // ---- The read-out

    void readsTheCurveUnderThePointer() {
        create({"0", "sin(", "3", "100x"});
        m_backend->select(0);
        m_item->setTracing(true);
        // Near none: straight below, on the selected one, as ever.
        m_item->setPointer({450, 50});
        QCOMPARE(m_item->scene().trace->curve, 0);
        QVERIFY(near(m_item->scene().trace->x, 5));
        // Row 2 is the second curve drawn.
        m_item->setPointer({450, 105});
        QCOMPARE(m_item->scene().trace->curve, 1);
        QVERIFY(near(m_item->scene().trace->x, 5));
        // On a steep one the mark is beside the pointer, not off above it.
        m_item->setPointer({304, 60});
        const PlotScene scene = m_item->scene();
        QCOMPARE(scene.trace->curve, 2);
        const double x = scene.trace->x;
        QVERIFY(near(scene.view.toPixel({x, scene.curves.at(2).function(x)}, kSize), {300, 60}, 2));
        // Its function hidden, there is nothing here but the selected one.
        m_backend->toggleFunction(3);
        QCOMPARE(m_item->scene().trace->curve, 0);
        // And with that hidden too, nothing at all.
        m_backend->toggleFunction(0);
        QVERIFY(!m_item->scene().trace);
        m_item->setPointer({450, 105});
        QCOMPARE(m_item->scene().trace->curve, 0);
        m_item->setTracing(false);
        QVERIFY(!m_item->scene().trace);
    }

    void theReadOutHoldsOn() {
        create({"0", "5"});
        m_backend->select(1);
        m_item->setTracing(true);
        const auto curveAt = [&](double y) {
            m_item->setPointer({100, y});
            return m_item->scene().trace->curve;
        };
        // Trembling at the edge of the reach, 8 pixels off.
        QCOMPARE(curveAt(209), 1);
        QCOMPARE(curveAt(207), 0);
        for (double y : {209., 207., 211., 208., 210.})
            QCOMPARE(curveAt(y), 0);
        QCOMPARE(curveAt(213), 1);
        QCOMPARE(curveAt(210), 1);
    }

    void theReadOutKeepsToOneCurveThroughACrossing() {
        create({"x", "-x"});
        m_backend->select(0);
        m_item->setTracing(true);
        // Along each curve in turn, with a pixel's tremble to either side.
        for (int curve : {0, 1}) {
            const int down = curve ? 1 : -1;
            for (int i = -60; i <= 60; ++i) {
                m_item->setPointer({300. + i, 200. + down * i + (i % 2 ? 1 : -1)});
                QCOMPARE(m_item->scene().trace->curve, curve);
            }
        }
        // Trembling between the two, right beside the crossing.
        m_item->setPointer({306, 199});
        const int held = m_item->scene().trace->curve;
        for (double y : {201., 199., 201.5, 198.5, 200.}) {
            m_item->setPointer({306, y});
            QCOMPARE(m_item->scene().trace->curve, held);
        }
    }

    void theReadOutIsOfWhatIsOnScreen() {
        create({"0", "-8"});
        m_item->setTracing(true);
        m_item->setPointer({450, 200});
        QCOMPARE(m_item->scene().trace->curve, 0);
        QVERIFY(near(m_item->scene().trace->x, 5));
        m_backend->pan(-150, 100);
        QCOMPARE(m_item->scene().trace->curve, 0);
        QVERIFY(near(m_item->scene().trace->x, 5));
        m_now += ViewEase::kDuration / 2;
        m_item->advance();
        // The curve has slid away, and is read where the pointer is now.
        QCOMPARE(m_item->scene().trace->curve, 0);
        QVERIFY(near(m_item->scene().trace->x, 5 + .875 * 5));
        QVERIFY(near(m_item->scene().trace->x, m_item->shownView().toValue({450, 0}, kSize).x()));
        m_now += ViewEase::kDuration;
        m_item->advance();
        QVERIFY(near(m_item->scene().trace->x, 10));
    }

    void theReadOutKeepsItsFunctionThroughAKey() {
        create({"0", "3", "x^3"});
        m_backend->select(0);
        m_item->setTracing(true);
        // On the second one, and the first one slides to where the pointer is.
        m_item->setPointer({100, 112});
        QCOMPARE(m_item->scene().trace->curve, 1);
        const double x = m_item->scene().trace->x;
        const auto ease = [&](int curve) {
            for (int frame = 0; frame < 20; ++frame) {
                m_now += 10;
                m_item->advance();
                QCOMPARE(m_item->scene().trace->curve, curve);
                // Straight above or below the pointer.
                QVERIFY(near(m_item->shownView().toPixel({m_item->scene().trace->x, 0}, kSize).x(), 100, 1));
            }
            QVERIFY(m_item->shownView() == m_backend->view());
        };
        m_backend->pan(0, -90);
        ease(1);
        QVERIFY(near(m_item->scene().trace->x, x));
        // Now the pointer is on the first one, which it stays off until it moves.
        QCOMPARE(m_item->functionAt({100, 112}), 0);
        m_item->setTracing(false);
        QVERIFY(!m_item->scene().trace);
        m_item->setTracing(true);
        QCOMPARE(m_item->scene().trace->curve, 1);
        m_item->setPointer({101, 112});
        QCOMPARE(m_item->scene().trace->curve, 0);

        // The same with F, whose view has nothing in common with this one.
        m_item->setPointer({100, 22});
        QCOMPARE(m_item->scene().trace->curve, 1);
        m_backend->fitFunctions();
        ease(1);
        QVERIFY(near(m_item->scene().trace->x, x));

        // On no curve it reads the selected one, whatever comes by.
        m_backend->resetView();
        m_now += ViewEase::kDuration;
        m_item->advance();
        m_item->setPointer({100, 300});
        QCOMPARE(m_item->scene().trace->curve, 0);
        m_backend->pan(0, 188);
        ease(0);
        QCOMPARE(m_item->functionAt({100, 300}), 1);
        m_item->setPointer({100, 301});
        QCOMPARE(m_item->scene().trace->curve, 1);
    }

    void theReadOutFollowsItsFunctionInTheList() {
        create({"0", "3", "-3"});
        m_backend->select(0);
        m_item->setTracing(true);
        m_item->setPointer({100, 110});
        QCOMPARE(m_item->scene().trace->curve, 1);
        m_backend->pan(0, 60);
        m_now += ViewEase::kDuration;
        m_item->advance();
        QCOMPARE(m_item->scene().trace->curve, 1);
        m_backend->removeFunction(0);
        const PlotScene scene = m_item->scene();
        QCOMPARE(scene.trace->curve, 0);
        QCOMPARE(scene.curves.at(0).function(0), 3.);
        // Gone itself, there is only what the pointer is on, or the selected one.
        m_backend->removeFunction(0);
        QCOMPARE(m_item->scene().trace->curve, 0);
        QCOMPARE(m_item->scene().curves.at(0).function(0), -3.);
    }

    void nothingJumpsToAnotherCurveWithAnimationsOff() {
        const QString hyprctl = m_dir->filePath("hyprctl");
        QVERIFY(write(hyprctl, "#!/bin/bash\nprintf '{\"int\": 0}\\n\\n\\n{\"bool\": false}\\n'\n"));
        QFile::setPermissions(hyprctl, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        m_theme.reset(new Theme(m_dir->path(), nullptr, hyprctl));
        QTRY_VERIFY(!m_theme->animations());
        create({"0", "3"});
        m_item->setTracing(true);
        m_item->setPointer({100, 110});
        QCOMPARE(m_item->scene().trace->curve, 1);
        m_backend->pan(0, -90);
        QCOMPARE(m_item->functionAt({100, 110}), 0);
        QCOMPARE(m_item->scene().trace->curve, 1);
    }

    void theReadOutStaysOnWhatIsDragged() {
        open({"100x", "3"});
        // Beside a steep curve, and farther at once than it reaches.
        const QPoint at = scenePoint(m_backend->view().toPixel({0, 5}, plot()->size())) + QPoint(5, 0);
        QTest::mouseMove(m_window, at);
        QCOMPARE(plot()->scene().trace->curve, 0);
        const double x = plot()->scene().trace->x;
        QTest::mousePress(m_window, Qt::LeftButton, {}, at);
        for (int by : {40, 90, 20}) {
            QTest::mouseMove(m_window, at + QPoint(by, 0));
            QCOMPARE(plot()->scene().trace->curve, 0);
            QVERIFY(near(plot()->scene().trace->x, x, 1e-3));
        }
        QTest::mouseRelease(m_window, Qt::LeftButton, {}, at + QPoint(20, 0));
    }

    void theReadOutHidesUntilThePointerMoves() {
        create({"0"});
        m_item->setTracing(true);
        m_item->setPointer({100, 200});
        QVERIFY(m_item->scene().trace);
        m_item->hideTrace();
        QVERIFY(!m_item->scene().trace);
        m_backend->pan(10, 10);
        m_item->setPointer({100, 200});
        QVERIFY(!m_item->scene().trace);
        m_item->setPointer({101, 200});
        QVERIFY(m_item->scene().trace);
    }

    void onlyRoundingReadsAsZero() {
        const auto read = [](const std::function<double(double)> &function, double x, double top = 9.7) {
            PlotScene scene;
            scene.style = PlotStyle::dark();
            scene.locale = QLocale(QLocale::English, QLocale::UnitedStates);
            // Off the whole pixels, where the box would round to either side.
            scene.view = {-10.3, 10, -1.03 * top, top};
            scene.curves = {{function, Qt::red}};
            scene.trace = PlotTrace{0, x};
            return renderPlot(kSize.toSize(), scene);
        };
        // What a pixel's x misses a round one by never shows, in x or in y.
        const auto parabola = [](double x) { return x * x - 4; };
        QCOMPARE(read(parabola, std::nextafter(2., 3.)), read(parabola, 2));
        const auto line = [](double x) { return x; };
        QCOMPARE(read(line, 1.7e-15), read(line, 0));
        // A value that is small in earnest does.
        const auto falling = [](double x) { return std::exp(x) / 1e3; };
        QVERIFY(read(falling, -9, 1e4) != read([](double) { return 0.; }, -9, 1e4));
        // To look at, as in the window's own tests.
        if (const QString looks = qEnvironmentVariable("OMAPLOT_LOOKS"); !looks.isEmpty())
            read([](double x) { return std::exp(x); }, -4.341, 12000).save(looks + "/tiny.png");
    }

private:
    // The graph alone, without a window.
    void create(const QStringList &expressions = {"x^2"}) {
        m_backend.reset(new Backend(m_theme.get(), &m_picker, m_dir->filePath("session.json")));
        m_backend->addExpressions(expressions);
        m_item.reset(new GraphItem);
        m_item->setClock([this] { return m_now; });
        m_item->setSize(kSize);
        m_item->setBackend(m_backend.get());
        m_backend->settleView();
    }

    // The real window.
    void open(const QStringList &expressions) {
        m_translator.reset(new Translator(m_dir->filePath("language")));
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
        QVERIFY(plot());
        plot()->setClock([this] { return m_now; });
    }

    GraphItem *plot() const { return m_window->findChild<GraphItem *>("graphItem"); }
    QPoint scenePoint(const QPointF &onGraph) const { return plot()->mapToScene(onGraph).toPoint(); }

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

QTEST_MAIN(GraphTests)
#include "graph_tests.moc"
