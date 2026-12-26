#include <QDir>
#include <QFile>
#include <QPainter>
#include <QSvgRenderer>
#include <QTemporaryDir>
#include <QXmlStreamReader>
#include <QtTest>
#include <cmath>
#include <ctime>
#include <limits>

#include "plot.h"

namespace {

using Function = std::function<double(double)>;

const QSizeF canvas(800, 600);
const QLocale english(QLocale::English, QLocale::UnitedStates);
const QLocale danish(QLocale::Danish, QLocale::Denmark);
const double pi = std::acos(-1);

PlotScene sceneOf(const QList<Function> &functions, const QSizeF &size = canvas, PlotStyle style = PlotStyle::dark()) {
    PlotScene scene;
    scene.view = PlotView::initial(size);
    scene.style = style;
    scene.locale = english;
    for (const Function &function : functions)
        scene.curves.append({function, style.curveColors.at(scene.curves.size() % style.curveColors.size()), false});
    return scene;
}

QList<QPolygonF> sampled(const Function &function, const PlotView &view = PlotView::initial(canvas)) {
    return sampleCurve(function, view, canvas);
}

// The milliseconds of a processor this process has used. Unlike a clock it stands
// still while other programs have their turn, so that a busy machine is not taken
// for slow painting.
double processorTime() {
    return 1000. * std::clock() / CLOCKS_PER_SEC;
}

// The tallest single stroke that crosses the middle of the view.
double tallestStroke(const QList<QPolygonF> &lines) {
    double tallest = 0;
    for (const QPolygonF &line : lines)
        for (int i = 1; i < line.size(); ++i)
            if (std::min(line[i - 1].y(), line[i].y()) < 0 && std::max(line[i - 1].y(), line[i].y()) > canvas.height())
                tallest = std::max(tallest, std::abs(line[i].y() - line[i - 1].y()));
    return tallest;
}

int count(const QImage &image, const QColor &color) {
    int found = 0;
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
            found += image.pixelColor(x, y) == color;
    return found;
}

} // namespace

class PlotTests : public QObject {
    Q_OBJECT

private slots:
    void ticksStepByOneTwoFive_data();
    void ticksStepByOneTwoFive();
    void ticksAreExactAndCoverTheRange();
    void ticksOfAnImpossibleRangeAreEmpty();
    void tickLabels_data();
    void tickLabels();
    void coordinatesRoundToThePixel();
    void coordinatesAreNeverZeroUnlessTheyAre();
    void labelsNeverOverlapOrLeaveTheView();
    void zeroIsShownOnce();
    void pixelsAndValuesRoundTrip();
    void initialViewIsSquare();
    void zoomKeepsItsAnchor();
    void zoomRespectsItsLimits();
    void panFollowsThePointer();
    void resizeKeepsTheScale();
    void breaksAtAsymptotes();
    void neverCrossesAPole();
    void neverCrossesAPoleOfTheCosecant();
    void breaksAtSteepSawteeth();
    void denseBranchesFillTheColumn();
    void breaksAtSteps();
    void steepCurvesStayConnected_data();
    void steepCurvesStayConnected();
    void reachesTheEdgeOfTheDomain();
    void aMissingPointIsNoGap();
    void fastOscillationFillsABand();
    void anOscillationTallerThanTheViewIsNoPole();
    void coordinatesStayFiniteAndSmall();
    void curveColorsAreReadableAndDistinct();
    void selectedCurveIsHeavierAndOnTop();
    void traceMarksThePointInsideTheView();
    void exportsPng();
    void exportsSvg();
    void failedExportLeavesNothingBehind();
    void failedExportKeepsTheOldFile();
    void refusesOtherSuffixesAndSizes();
    void manyBranchesLookAsQtDrawsThem();
    void paintsQuickly();
    void paintsManyBranchesQuickly();
    void looks();
};

void PlotTests::ticksStepByOneTwoFive_data() {
    QTest::addColumn<double>("min");
    QTest::addColumn<double>("max");
    QTest::addColumn<double>("pixels");
    QTest::addColumn<double>("step");
    QTest::newRow("ones") << -10. << 10. << 2000. << 1.;
    QTest::newRow("twos") << -10. << 10. << 1000. << 2.;
    QTest::newRow("fives") << -10. << 10. << 400. << 5.;
    QTest::newRow("tenths") << 0. << 1. << 1000. << .1;
    QTest::newRow("tiny") << 0. << 1e-9 << 1000. << 1e-10;
    QTest::newRow("huge") << -5e8 << 5e8 << 1000. << 1e8;
}

void PlotTests::ticksStepByOneTwoFive() {
    QFETCH(double, min);
    QFETCH(double, max);
    QFETCH(double, pixels);
    QTEST(plotTicks(min, max, pixels).step, "step");
}

void PlotTests::ticksAreExactAndCoverTheRange() {
    const PlotTicks ticks = plotTicks(-.25, .4, 650);
    QCOMPARE(ticks.major, QList<double>({-.2, -.1, 0, .1, .2, .3, .4}));
    QVERIFY(!std::signbit(ticks.major.at(2)));
    QVERIFY(ticks.minor.contains(.05));
    QVERIFY(ticks.minor.contains(-.25));
    for (double tick : ticks.major)
        QVERIFY(!ticks.minor.contains(tick));
    // Whatever the zoom, lines are neither crowded nor sparse.
    for (double span = 1e-9; span < 1e9; span *= 1.37) {
        const double spacing = plotTicks(0, span, 1000).step / span * 1000;
        QVERIFY2(spacing > 60 && spacing < 160, qPrintable(QString::number(spacing)));
    }
}

void PlotTests::ticksOfAnImpossibleRangeAreEmpty() {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    for (const PlotTicks &ticks : {plotTicks(1, 1, 100), plotTicks(2, 1, 100), plotTicks(nan, 1, 100), plotTicks(0, 1, 0)})
        QVERIFY(ticks.major.isEmpty() && ticks.minor.isEmpty());
}

void PlotTests::tickLabels_data() {
    QTest::addColumn<double>("value");
    QTest::addColumn<double>("step");
    QTest::addColumn<QLocale>("locale");
    QTest::addColumn<QString>("label");
    QTest::newRow("whole") << 5. << 1. << english << "5";
    QTest::newRow("negative") << -2.5 << .5 << english << "-2.5";
    QTest::newRow("trimmed") << 1. << .05 << english << "1";
    QTest::newRow("inner zero kept") << 100. << 20. << english << "100";
    QTest::newRow("rounding noise") << .1 + .2 << .1 << english << "0.3";
    QTest::newRow("negative zero") << -0. << 1. << english << "0";
    QTest::newRow("almost zero") << -1e-17 << .1 << english << "0";
    QTest::newRow("danish") << 2.5 << .5 << danish << "2,5";
    QTest::newRow("danish thousands") << 2000. << 1000. << danish << "2000";
    QTest::newRow("large") << 2.5e8 << 5e7 << english << QStringLiteral("2.5×10⁸");
    QTest::newRow("small") << -2e-7 << 1e-7 << english << QStringLiteral("-2×10⁻⁷");
    QTest::newRow("danish small") << 1.2e-6 << 1e-7 << danish << QStringLiteral("1,2×10⁻⁶");
    QTest::newRow("far from zero") << 1.0000002 << 1e-7 << english << "1.0000002";
}

void PlotTests::tickLabels() {
    QFETCH(double, value);
    QFETCH(double, step);
    QFETCH(QLocale, locale);
    QTEST(plotTickLabel(value, step, locale), "label");
    // The locale's own digits, wherever they differ.
    QCOMPARE(plotTickLabel(5, 1, QLocale(QLocale::Persian, QLocale::Iran)), QStringLiteral("۵"));
}

void PlotTests::coordinatesRoundToThePixel() {
    QCOMPARE(plotCoordinate(pi / 2, 20. / 1600, english), "1.571");
    QCOMPARE(plotCoordinate(pi / 2, 20. / 1600, danish), "1,571");
    QCOMPARE(plotCoordinate(.99999, 20. / 1600, english), "1");
    QCOMPARE(plotCoordinate(-4.34123456, 20. / 1600, english), "-4.341");
    QCOMPARE(plotCoordinate(1234.5678, 20. / 1600, english), "1234.568");
    QCOMPARE(plotCoordinate(1.5e12, 1, english), QStringLiteral("1.5×10¹²"));
    QCOMPARE(plotCoordinate(-2.34567e8, 1e8, english), QStringLiteral("-2.35×10⁸"));
}

void PlotTests::coordinatesAreNeverZeroUnlessTheyAre() {
    QCOMPARE(plotCoordinate(0, 20. / 1600, english), "0");
    QCOMPARE(plotCoordinate(-0., 20. / 1600, english), "0");
    // e^-4.341 on a graph that is 25000 high.
    const double small = std::exp(-4.341);
    QCOMPARE(plotCoordinate(small, 40, english), "0.013");
    QCOMPARE(plotCoordinate(.0130456, 40, english), "0.013");
    QCOMPARE(plotCoordinate(.0137456, 40, english), "0.0137");
    QCOMPARE(plotCoordinate(-.0137456, 40, english), "-0.0137");
    QCOMPARE(plotCoordinate(.0137456, 40, danish), "0,0137");
    QCOMPARE(plotCoordinate(13.7456, 400, english), "13.7");
    // As before where the pixels are fine enough, and more where they are not.
    QCOMPARE(plotCoordinate(.0137456, 1e-5, english), "0.013746");
    QCOMPARE(plotCoordinate(.0137456, .01, english), "0.0137");
    QCOMPARE(plotCoordinate(-.0000123456, 20. / 1600, english), QStringLiteral("-1.23×10⁻⁵"));
    QCOMPARE(plotCoordinate(.0000123456, 20. / 1600, danish), QStringLiteral("1,23×10⁻⁵"));
    QCOMPARE(plotCoordinate(1e-300, 40, english), QStringLiteral("1×10⁻³⁰⁰"));
    for (const double value : {5e-324, 1e-20, 9.99e-5, .00099999, .5, 7.})
        for (const double pixel : {1e-9, .01, 40., 1e9})
            for (const double sign : {1., -1.})
                QVERIFY(plotCoordinate(sign * value, pixel, english) != "0");
}

void PlotTests::labelsNeverOverlapOrLeaveTheView() {
    const QList<PlotView> views{
        PlotView::initial(canvas), {2, 22, 3, 18}, {-22, -2, -18, -3}, {-19.9, .1, -14.9, .1}, {-.1, 19.9, -.1, 14.9},
        {1, 1 + 1e-9, 1, 1 + 1e-9}, {-5e8, 5e8, -5e8, 5e8}, {1e6, 1e6 + 1, -1e-7, 1e-7}, {-1e11, -1e11 + 2, 5, 6},
    };
    for (const QLocale &locale : {english, danish, QLocale(QLocale::Arabic, QLocale::Egypt)}) {
        for (const PlotView &view : views) {
            for (const QSizeF &size : {canvas, QSizeF(1600, 1000), QSizeF(240, 160)}) {
                PlotScene scene = sceneOf({});
                scene.view = view;
                scene.locale = locale;
                const auto labels = plotAxisLabels(size, scene);
                if (size == canvas)
                    QVERIFY(labels.size() >= 4);
                for (int i = 0; i < labels.size(); ++i) {
                    QVERIFY(QRectF(QPointF(), size).contains(labels[i].rect));
                    for (int j = 0; j < i; ++j)
                        QVERIFY2(!labels[i].rect.intersects(labels[j].rect), qPrintable(labels[i].text + " " + labels[j].text));
                }
            }
        }
    }
}

void PlotTests::zeroIsShownOnce() {
    PlotScene scene = sceneOf({});
    // Both axes in view, then only the y axis, then only the x axis.
    for (const PlotView &view : {scene.view, PlotView{-10, 10, 5, 20}, PlotView{5, 25, -7, 8}}) {
        scene.view = view;
        int zeros = 0;
        for (const PlotLabel &label : plotAxisLabels(canvas, scene))
            zeros += label.text == "0";
        QCOMPARE(zeros, 1);
    }
}

void PlotTests::pixelsAndValuesRoundTrip() {
    const PlotView view{-3, 5, 2, 4};
    QCOMPARE(view.toPixel({-3, 4}, canvas), QPointF(0, 0));
    QCOMPARE(view.toPixel({5, 2}, canvas), QPointF(800, 600));
    const QPointF pixel(123.5, 456.25), back = view.toPixel(view.toValue(pixel, canvas), canvas);
    QVERIFY(std::abs(back.x() - pixel.x()) < 1e-9 && std::abs(back.y() - pixel.y()) < 1e-9);
}

void PlotTests::initialViewIsSquare() {
    QCOMPARE(PlotView::initial(canvas), (PlotView{-10, 10, -7.5, 7.5}));
    QVERIFY(PlotView::initial({}).isValid());
}

void PlotTests::zoomKeepsItsAnchor() {
    const PlotView view = PlotView::initial(canvas);
    const QPointF anchor(200, 100), value = view.toValue(anchor, canvas);
    const PlotView zoomed = view.zoomed(2, anchor, canvas);
    QCOMPARE(zoomed.xMax - zoomed.xMin, 10.);
    QCOMPARE(zoomed.yMax - zoomed.yMin, 7.5);
    const QPointF after = zoomed.toValue(anchor, canvas);
    QVERIFY(std::abs(after.x() - value.x()) < 1e-12 && std::abs(after.y() - value.y()) < 1e-12);

    const PlotView wide = view.zoomed(2, anchor, canvas, true, false);
    QCOMPARE(wide.xMax - wide.xMin, 10.);
    QCOMPARE(wide.yMin, view.yMin);
    QCOMPARE(wide.yMax, view.yMax);
    const PlotView tall = view.zoomed(2, anchor, canvas, false, true);
    QCOMPARE(tall.xMin, view.xMin);
    QCOMPARE(tall.yMax - tall.yMin, 7.5);
}

void PlotTests::zoomRespectsItsLimits() {
    const PlotView start = PlotView::initial(canvas);
    for (double factor : {1.2, 1 / 1.2}) {
        for (const QPointF &anchor : {QPointF(400, 300), QPointF(13, 580)}) {
            PlotView view = start;
            for (int i = 0; i < 500; ++i) {
                view = view.zoomed(factor, anchor, canvas);
                QVERIFY(view.isValid());
            }
            QCOMPARE(view.zoomed(factor, anchor, canvas), view);
            QVERIFY(view.zoomed(1 / factor, anchor, canvas) != view);
        }
    }
    for (double factor : {0., -1., std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(), 1e300, 1e-300})
        QCOMPARE(start.zoomed(factor, {1, 1}, canvas), start);
    QCOMPARE(start.zoomed(2, {1, 1}, {}), start);
    QVERIFY(!(PlotView{1, -1, 0, 1}).isValid());
    QVERIFY(!(PlotView{0, std::numeric_limits<double>::quiet_NaN(), 0, 1}).isValid());

    // Growing the window at the farthest zoom passes the limit, but isn't a trap.
    const PlotView past = PlotView{-5e8, 5e8, -4e8, 4e8}.resized(canvas, canvas * 2);
    QVERIFY(past.zoomed(1.2, {400, 300}, canvas) != past);
    QCOMPARE(past.zoomed(.9, {400, 300}, canvas), past);
}

void PlotTests::panFollowsThePointer() {
    const PlotView view = PlotView::initial(canvas);
    const PlotView panned = view.panned({40, 20}, canvas);
    const QPointF before = view.toValue({100, 100}, canvas), after = panned.toValue({140, 120}, canvas);
    QVERIFY(std::abs(after.x() - before.x()) < 1e-12 && std::abs(after.y() - before.y()) < 1e-12);
    QCOMPARE(view.panned({1e300, 0}, canvas), view);
    QCOMPARE(view.panned({std::numeric_limits<double>::quiet_NaN(), 0}, canvas), view);
    QCOMPARE(view.panned({5, 5}, {}), view);
}

void PlotTests::resizeKeepsTheScale() {
    const PlotView view{0, 8, 0, 6};
    QCOMPARE(view.resized(canvas, {400, 1200}), (PlotView{2, 6, -3, 9}));
    QCOMPARE(view.resized(canvas, {}), view);
    QCOMPARE(view.resized({}, canvas), PlotView::initial(canvas));
}

void PlotTests::breaksAtAsymptotes() {
    // With the pole on a sample, and between two.
    for (const PlotView &view : {PlotView::initial(canvas), PlotView{-10.003, 9.99, -7, 7}}) {
        const auto lines = sampled([](double x) { return 1 / x; }, view);
        QCOMPARE(lines.size(), 2);
        QVERIFY(lines.at(0).last().y() > canvas.height()); // each side leaves the view
        QVERIFY(lines.at(1).first().y() < 0);
    }
    const auto tangent = sampled([](double x) { return std::tan(x); });
    QCOMPARE(tangent.size(), 7); // six poles between -10 and 10
    QCOMPARE(tallestStroke(tangent), 0.);
}

// Whether a pole falls inside a column, and where, depends on the exact bounds,
// so these go through many views rather than a few round ones.
QList<PlotView> manyViews(const QSizeF &size) {
    QList<PlotView> views;
    for (double zoom : {.13, .41, .77, 1., 1.3, 2.44140625, 4.7})
        for (double pan : {0., .37, 3.0171})
            views.append(PlotView{-10 * zoom + pan, 10 * zoom + pan, -10 * zoom * size.height() / size.width(),
                                  10 * zoom * size.height() / size.width()});
    return views;
}

void PlotTests::neverCrossesAPole() {
    int crossings = 0, segments = 0;
    QString first;
    for (const QSizeF &size : {QSizeF(989, 676), QSizeF(640, 460), QSizeF(1920, 1080)}) {
        for (const PlotView &view : manyViews(size)) {
            const double unitsPerPixel = (view.xMax - view.xMin) / size.width();
            for (double k : {.5, 1., 2., 3., 5., 7., 10., 13.7, 25., 50.}) {
                for (const QPolygonF &line : sampleCurve([k](double x) { return std::tan(k * x); }, view, size)) {
                    for (int i = 1; i < line.size(); ++i) {
                        const QPointF from = line.at(i - 1), to = line.at(i);
                        if (std::abs(from.y() - to.y()) < 8)
                            continue;
                        // A vertical down the middle of a pixel column stands for all of
                        // it. Any other line may end on a pole, give or take rounding.
                        const bool column = from.x() == to.x() && from.x() - std::floor(from.x()) == .5;
                        const double half = column ? .5 : -1e-6;
                        auto branch = [&](double pixel) { return std::floor((view.xMin + pixel * unitsPerPixel) * k / pi + .5); };
                        // Between two poles a branch covers every y there is,
                        // so only a column with a single one has to have a gap.
                        ++segments;
                        if (branch(std::max(from.x(), to.x()) + half) - branch(std::min(from.x(), to.x()) - half) == 1) {
                            if (!crossings++)
                                first = QString("tan(%1x) at %2 from x = %3 to %4").arg(k).arg(from.x()).arg(view.xMin).arg(view.xMax);
                        }
                    }
                }
            }
        }
    }
    QVERIFY2(crossings == 0, qPrintable(QString("%1 of %2, first %3").arg(crossings).arg(segments).arg(first)));
}

void PlotTests::neverCrossesAPoleOfTheCosecant() {
    // It has no values between -1 and 1, so however dense its branches are,
    // nothing may be drawn through zero.
    int crossings = 0;
    QString first;
    for (const QSizeF &size : {QSizeF(989, 676), QSizeF(640, 460), QSizeF(1920, 1080)}) {
        for (const PlotView &view : manyViews(size)) {
            for (double k : {1., 7., 50., 333., 1000., 12345.}) {
                const double zero = view.toPixel({0, 0}, size).y();
                bool above = false, below = false;
                for (const QPolygonF &line : sampleCurve([k](double x) { return 1 / std::sin(k * x); }, view, size)) {
                    for (int i = 1; i < line.size(); ++i) {
                        const bool crosses = (line.at(i - 1).y() < zero) != (line.at(i).y() < zero);
                        if (crosses && !crossings++)
                            first = QString("1/sin(%1x) at %2 from x = %3 to %4").arg(k).arg(line.at(i).x()).arg(view.xMin).arg(view.xMax);
                        above |= line.at(i).y() < zero;
                        below |= line.at(i).y() > zero;
                    }
                }
                QVERIFY(above && below);
            }
        }
    }
    QVERIFY2(crossings == 0, qPrintable(QString("%1, first %2").arg(crossings).arg(first)));

    // A pole in the middle of a fast oscillation is still one.
    for (double pan : {0., .003, .0071, .0119}) {
        const auto lines = sampled([](double x) { return std::sin(1000 * x) / 2 + 1 / x; }, {-10 + pan, 10 + pan, -7.5, 7.5});
        QCOMPARE(tallestStroke(lines), 0.);
    }
}

void PlotTests::breaksAtSteepSawteeth() {
    // A jump of a finite height, on a curve steep enough to be seen moving
    // on both sides of it within one column.
    for (double pan : {0., .0037, .0121, .0193}) {
        const PlotView view{-1 + pan, 1 + pan, -1, 21};
        for (const QPolygonF &line : sampled([](double x) { return 20 * (5 * x - std::floor(5 * x)); }, view))
            for (int i = 1; i < line.size(); ++i)
                QVERIFY2(line.at(i).y() < line.at(i - 1).y() + 1, qPrintable(QString::number(line.at(i).x())));
    }
}

void PlotTests::denseBranchesFillTheColumn() {
    // Several whole branches in every column pass through every y there.
    for (double frequency : {1000., 1234.5, 20000.}) {
        const PlotScene scene = sceneOf({[=](double x) { return std::tan(frequency * x); }});
        const QImage image = renderPlot(canvas.toSize(), scene);
        for (int row : {40, 250, 520})
            for (int x = 0; x < 380; ++x)
                QVERIFY2(image.pixelColor(x, row) == scene.curves.first().color,
                         qPrintable(QString("tan(%1x) at %2, %3").arg(frequency).arg(x).arg(row)));
    }
    // Only a few branches to a column, in a view so tall that they are rarely
    // sampled near its top, must not leave slits either.
    PlotScene tall = sceneOf({[](double x) { return std::tan(50 * x); }}, {480, 330});
    for (double pan : {0., .37, 3.0171}) {
        tall.view = {-47 + pan, 47 + pan, -30, 30};
        const QImage image = renderPlot({480, 330}, tall);
        for (int row = 20; row < 310; row += 10)
            for (int x = 0; x < 200; ++x)
                if (row < 170 || row > 190) // clear of the numbers
                    QVERIFY2(image.pixelColor(x, row) == tall.curves.first().color, qPrintable(QString("%1, %2").arg(x).arg(row)));
    }
}

void PlotTests::breaksAtSteps() {
    const auto lines = sampled([](double x) { return std::floor(x); });
    QVERIFY(lines.size() >= 20 && lines.size() <= 22);
    for (const QPolygonF &line : lines) {
        QVERIFY(line.boundingRect().height() < 1e-9);
        if (line.first().x() > 0 && line.last().x() < canvas.width())
            QVERIFY(std::abs(line.boundingRect().width() - 40) < .01); // each step runs its whole width
    }
}

void PlotTests::steepCurvesStayConnected_data() {
    QTest::addColumn<Function>("function");
    QTest::newRow("x^9") << Function([](double x) { return std::pow(x, 9); });
    QTest::newRow("exp") << Function([](double x) { return std::exp(x); });
    QTest::newRow("sin 50x") << Function([](double x) { return std::sin(50 * x); });
    QTest::newRow("steep line") << Function([](double x) { return 1e6 * x; });
    QTest::newRow("steep tanh") << Function([](double x) { return std::tanh(1e5 * (x - .0123)); });
    QTest::newRow("cube root") << Function([](double x) { return std::cbrt(x); });
    QTest::newRow("corner") << Function([](double x) { return std::abs(x - .123) * 40; });
}

void PlotTests::steepCurvesStayConnected() {
    QFETCH(Function, function);
    const auto lines = sampled(function);
    QCOMPARE(lines.size(), 1);
    QVERIFY(lines.first().first().x() <= 0 && lines.first().last().x() >= canvas.width());
}

void PlotTests::reachesTheEdgeOfTheDomain() {
    for (const PlotView &view : {PlotView::initial(canvas), PlotView{-10.003, 9.99, -7, 7}}) {
        const auto root = sampled([](double x) { return std::sqrt(x); }, view);
        QCOMPARE(root.size(), 1);
        const QPointF gap = root.first().first() - view.toPixel({0, 0}, canvas);
        QVERIFY2(std::hypot(gap.x(), gap.y()) < .01, qPrintable(QString::number(std::hypot(gap.x(), gap.y()))));

        const auto logarithm = sampled([](double x) { return std::log(x); }, view);
        QCOMPARE(logarithm.size(), 1);
        QVERIFY(logarithm.first().first().y() > canvas.height());
    }
    const auto arc = sampled([](double x) { return std::sqrt(4 - x * x); });
    QCOMPARE(arc.size(), 1);
    QVERIFY(std::abs(arc.first().first().x() - 320) < .01 && std::abs(arc.first().last().x() - 480) < .01);
    QVERIFY(sampled([](double) { return std::numeric_limits<double>::quiet_NaN(); }).isEmpty());
    QVERIFY(sampled({}).isEmpty());
}

void PlotTests::aMissingPointIsNoGap() {
    QCOMPARE(sampled([](double x) { return std::sin(x) / x; }).size(), 1);
}

void PlotTests::fastOscillationFillsABand() {
    // The second is in step with the pixel columns, so one sample in each sees a flat line.
    for (double frequency : {1000., 2 * pi * 40}) {
        const auto lines = sampled([=](double x) { return 3 * std::sin(frequency * x); });
        QCOMPARE(lines.size(), 1);
        // Every stretch of a few columns reaches both the top and the bottom.
        for (double left = 0; left < 800; left += 4) {
            double low = 1e9, high = -1e9;
            for (const QPointF &point : lines.first()) {
                if (point.x() >= left && point.x() < left + 4) {
                    low = std::min(low, point.y());
                    high = std::max(high, point.y());
                }
            }
            QVERIFY2(low < 180 + 5 && high > 420 - 5, qPrintable(QString("%1: %2 %3").arg(left).arg(low).arg(high)));
        }
    }
    // It is painted a column at a time, which must leave no seams at any display scale.
    const PlotScene scene = sceneOf({[](double x) { return 3 * std::sin(1000 * x); }});
    for (double scale : {1., 1.25, 1.6, 2.}) {
        const QImage image = renderPlot(canvas.toSize(), scene, scale);
        const int row = int(250 * scale); // clear of the numbers
        for (int x = 0; x < 380 * scale; ++x)
            QCOMPARE(image.pixelColor(x, row), scene.curves.first().color);
    }
}

void PlotTests::anOscillationTallerThanTheViewIsNoPole() {
    // It is hardly ever sampled inside the view, but passes through all of it.
    for (double scale : {1e-9, 1e-6}) {
        const PlotView view{-10 * scale, 10 * scale, -7.5 * scale, 7.5 * scale};
        for (const Function &function : {Function([](double x) { return std::sin(1 / x); }), Function([=](double x) { return std::sin(1000 / scale * x); })}) {
            int crossing = 0;
            for (const QPolygonF &line : sampled(function, view))
                for (int i = 1; i < line.size(); ++i)
                    crossing += (line.at(i - 1).y() < 300) != (line.at(i).y() < 300);
            QVERIFY2(crossing > 600, qPrintable(QString::number(crossing)));
        }
    }
}

void PlotTests::coordinatesStayFiniteAndSmall() {
    const QList<Function> functions{
        [](double x) { return std::exp(x * x); }, [](double x) { return 1 / x; }, [](double x) { return std::tan(x); },
        [](double x) { return std::pow(x, 99); }, [](double x) { return std::sin(1 / x) / x; },
        [](double x) { return std::log(std::sin(300 * x)); }, [](double) { return std::numeric_limits<double>::max(); },
        [](double) { return -std::numeric_limits<double>::infinity(); },
    };
    for (const Function &function : functions)
        for (const PlotView &view : {PlotView::initial(canvas), PlotView{-1e-9, 1e-9, -1e-9, 1e-9}, PlotView{-5e8, 5e8, -5e8, 5e8}})
            for (const QPolygonF &line : sampled(function, view))
                for (const QPointF &point : line)
                    QVERIFY(std::isfinite(point.x()) && std::abs(point.x()) < 1e5 && std::isfinite(point.y()) && std::abs(point.y()) < 1e5);
}

void PlotTests::curveColorsAreReadableAndDistinct() {
    QVERIFY(PlotStyle::dark().curveColors.size() >= 6);
    QVERIFY(PlotStyle::light().curveColors.size() >= 6);
    QCOMPARE(PlotStyle::dark().curveColors.first(), QColor("#FFD60A"));

    const PlotStyle style = PlotStyle::fromPalette({{"background", QColor("#ffffff")}, {"foreground", QColor("#222222")},
                                                    {"accent", QColor("#1e66f5")}, {"blue", QColor("#1e66f6")},
                                                    {"yellow", QColor("#ffff99")}, {"red", QColor("#d20f39")}}, true);
    QCOMPARE(style.background, QColor("#ffffff"));
    QCOMPARE(style.curveColors.mid(0, 2), QList<QColor>({QColor("#1e66f5"), QColor("#d20f39")}));
    QVERIFY(!style.curveColors.contains(QColor("#1e66f6")));
    QVERIFY(!style.curveColors.contains(QColor("#ffff99")));
    QVERIFY(style.curveColors.size() >= 5); // filled up from the built-in ones

    QVERIFY(!PlotStyle::fromPalette({}, false).curveColors.isEmpty());
    QCOMPARE(PlotStyle::fromPalette({}, true).background, PlotStyle::light().background);
}

void PlotTests::selectedCurveIsHeavierAndOnTop() {
    // Half a pixel off a boundary, so a heavier line covers more whole pixels.
    auto flat = [](double) { return 1.0125; };
    PlotScene scene = sceneOf({flat, flat});
    QCOMPARE(count(renderPlot(canvas.toSize(), scene), scene.curves.at(0).color), 0); // covered by the second
    const int thin = count(renderPlot(canvas.toSize(), scene), scene.curves.at(1).color);
    scene.curves[0].selected = true;
    QVERIFY(count(renderPlot(canvas.toSize(), scene), scene.curves.at(0).color) > thin);
}

void PlotTests::traceMarksThePointInsideTheView() {
    PlotScene scene = sceneOf({[](double x) { return x * x; }});
    const QImage plain = renderPlot(canvas.toSize(), scene);
    scene.trace = PlotTrace{0, 2};
    const QImage traced = renderPlot(canvas.toSize(), scene);
    QVERIFY(traced != plain);
    QCOMPARE(traced.pixelColor(480, 140), scene.curves.first().color);
    // Nothing to mark: no such curve, or a point out of view.
    for (const PlotTrace &trace : {PlotTrace{5, 2}, PlotTrace{-1, 2}, PlotTrace{0, 50}, PlotTrace{0, std::nan("")}}) {
        scene.trace = trace;
        QCOMPARE(renderPlot(canvas.toSize(), scene), plain);
    }
}

void PlotTests::exportsPng() {
    QTemporaryDir directory;
    const QString path = directory.filePath("graph.PNG");
    const PlotScene scene = sceneOf({[](double x) { return std::sin(x); }});
    const PlotExportResult result = exportPlot(path, {640, 480}, scene);
    QVERIFY2(result, qPrintable(result.detail));
    const QImage image(path);
    QCOMPARE(image.size(), QSize(640, 480));
    QVERIFY(count(image, scene.curves.first().color) > 200);
    QVERIFY(exportPlot(path, {640, 480}, scene, 2));
    QCOMPARE(QImage(path).size(), QSize(1280, 960));
    QCOMPARE(QDir(directory.path()).entryList(QDir::Files | QDir::Hidden).size(), 1);
}

void PlotTests::exportsSvg() {
    QTemporaryDir directory;
    const QString path = directory.filePath("graph.svg");
    PlotScene scene = sceneOf({[](double x) { return std::sin(x); }, [](double x) { return 1 / x; }});
    scene.trace = PlotTrace{0, 1};
    QVERIFY(exportPlot(path, {640, 480}, scene));
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QXmlStreamReader xml(&file);
    int paths = 0;
    while (!xml.atEnd())
        if (xml.readNext() == QXmlStreamReader::StartElement)
            paths += xml.name() == QLatin1String("path");
    QVERIFY2(!xml.hasError(), qPrintable(xml.errorString()));
    QVERIFY(paths >= 2);

    // It draws the same picture, not only a valid one.
    QSvgRenderer renderer(path);
    QCOMPARE(renderer.defaultSize(), QSize(640, 480));
    QImage image(640, 480, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    renderer.render(&painter);
    painter.end();
    QCOMPARE(image.pixelColor(3, 3), renderPlot({640, 480}, scene).pixelColor(3, 3));
    QVERIFY(count(image, scene.curves.first().color) > 200);
}

void PlotTests::failedExportLeavesNothingBehind() {
    QTemporaryDir directory;
    const PlotScene scene = sceneOf({});
    const PlotExportResult missing = exportPlot(directory.filePath("nowhere/graph.png"), {64, 48}, scene);
    QCOMPARE(missing.error, PlotExportResult::CannotWrite);
    QVERIFY(!missing.detail.isEmpty());
    QVERIFY(!QFile::exists(directory.filePath("nowhere")));

    // A directory in the file's place fails even for root, whom permissions don't stop.
    QVERIFY(QDir(directory.path()).mkdir("graph.svg"));
    QCOMPARE(exportPlot(directory.filePath("graph.svg"), {64, 48}, scene).error, PlotExportResult::CannotWrite);
    QCOMPARE(QDir(directory.path()).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot), QStringList("graph.svg"));
}

void PlotTests::failedExportKeepsTheOldFile() {
    QTemporaryDir directory;
    const QString path = directory.filePath("graph.png");
    QFile old(path);
    QVERIFY(old.open(QIODevice::WriteOnly) && old.write("old") == 3);
    old.close();
    QVERIFY(QFile::setPermissions(directory.path(), QFile::ReadOwner | QFile::ExeOwner));
    // Root (in a CI container) writes to a read-only directory regardless.
    const bool enforced = !QFile(directory.filePath("probe")).open(QIODevice::WriteOnly);
    const PlotExportResult result = exportPlot(path, {64, 48}, sceneOf({}));
    QFile::setPermissions(directory.path(), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    if (!enforced)
        QSKIP("Permissions don't apply to this user");
    QCOMPARE(result.error, PlotExportResult::CannotWrite);
    QVERIFY(old.open(QIODevice::ReadOnly));
    QCOMPARE(old.readAll(), "old");
    QCOMPARE(QDir(directory.path()).entryList(QDir::Files | QDir::Hidden), QStringList("graph.png"));
}

void PlotTests::refusesOtherSuffixesAndSizes() {
    QTemporaryDir directory;
    for (const char *name : {"graph.jpg", "graph", "png"})
        QCOMPARE(exportPlot(directory.filePath(name), {64, 48}, sceneOf({})).error, PlotExportResult::UnknownFormat);
    for (const QSize &size : {QSize(), QSize(0, 48), QSize(1000000, 1000000)})
        QCOMPARE(exportPlot(directory.filePath("graph.png"), size, sceneOf({})).error, PlotExportResult::InvalidSize);
    QVERIFY(QDir(directory.path()).isEmpty());
}

void PlotTests::manyBranchesLookAsQtDrawsThem() {
    // A curve with many steep strokes isn't drawn by QPainter, which would take
    // too long over it, but must not look any different for that.
    const QSize size(800, 600);
    for (const Function &function : {Function([](double x) { return std::tan(5 * x); }), Function([](double x) { return 1 / std::cos(7 * x); })}) {
        for (const double scale : {1., 1.25, 2.}) {
            for (const bool selected : {false, true}) {
                PlotScene scene = sceneOf({function});
                scene.style.foreground = scene.style.background; // no grid to be seen
                scene.curves.first().selected = selected;
                const QImage image = renderPlot(size, scene, scale);

                QImage expected(image.size(), image.format());
                expected.setDevicePixelRatio(scale);
                expected.fill(scene.style.background);
                QPainter painter(&expected);
                painter.setRenderHint(QPainter::Antialiasing);
                painter.setPen(QPen(scene.curves.first().color, selected ? 3 : 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                for (const QPolygonF &line : sampleCurve(function, scene.view, size))
                    for (int i = 0; i + 1 < line.size(); i += 8)
                        painter.drawPolyline(line.constData() + i, std::min(9, int(line.size()) - i));
                // The numbers have an outline that covers the curve.
                for (const PlotLabel &label : plotAxisLabels(size, scene))
                    painter.fillRect(label.rect.adjusted(-4, -4, 4, 4), scene.style.background);
                painter.end();

                const auto labels = plotAxisLabels(size, scene);
                int most = 0;
                double sum = 0;
                for (int y = 0; y < image.height(); ++y) {
                    for (int x = 0; x < image.width(); ++x) {
                        const QRgb a = image.pixel(x, y), b = expected.pixel(x, y);
                        const QPointF point(x / scale, y / scale);
                        const int apart = std::max({std::abs(qRed(a) - qRed(b)), std::abs(qGreen(a) - qGreen(b)), std::abs(qBlue(a) - qBlue(b))});
                        if (!apart)
                            continue;
                        if (std::any_of(labels.begin(), labels.end(), [&](const PlotLabel &label) { return label.rect.adjusted(-5, -5, 5, 5).contains(point); }))
                            continue;
                        most = std::max(most, apart);
                        sum += apart;
                    }
                }
                // Of 255. The few pixels furthest apart are where strokes join.
                const QString found = QString("%1 at most, %2 on average, at scale %3").arg(most).arg(sum / image.width() / image.height()).arg(scale);
                QVERIFY2(most < 64 && sum < .5 * image.width() * image.height(), qPrintable(found));
                QVERIFY2(most > 0, "This was drawn by QPainter after all, so it tests nothing");
            }
        }
    }
}

void PlotTests::paintsQuickly() {
    const QSize size(1600, 1000);
    auto measure = [&](const char *name, const PlotScene &scene) {
        renderPlot(size, scene); // fonts load on the first
        QImage image(size, QImage::Format_ARGB32_Premultiplied);
        double best = 1e9;
        for (int i = 0; i < 10; ++i) {
            QPainter painter(&image);
            const double start = processorTime();
            paintPlot(painter, size, scene);
            best = std::min(best, processorTime() - start);
        }
        qInfo("%s: %.1f ms", name, best);
        return best;
    };
    const PlotScene usual = sceneOf({[](double x) { return std::sin(x); }, [](double x) { return x * x - 3; },
                                     [](double x) { return std::sin(x) / x; }, [](double x) { return std::exp(x); },
                                     [](double x) { return std::tan(x); }, [](double x) { return 1 / x; },
                                     [](double x) { return std::sqrt(x); }, [](double x) { return std::floor(x); }}, size);
    // Finding the points, apart from painting them.
    auto measureSampling = [&](const char *name, const Function &function) {
        double best = 1e9;
        for (int i = 0; i < 10; ++i) {
            const double start = processorTime();
            sampleCurve(function, PlotView::initial(size), size);
            best = std::min(best, processorTime() - start);
        }
        qInfo("sampling %s: %.2f ms", name, best);
        return best;
    };
    measureSampling("sin(x)", [](double x) { return std::sin(x); });
    measureSampling("x^2 - 3", [](double x) { return x * x - 3; });
    measureSampling("tan(x)", [](double x) { return std::tan(x); });
    measureSampling("tan(10x)", [](double x) { return std::tan(10 * x); });
    measureSampling("1/sin(50x)", [](double x) { return 1 / std::sin(50 * x); });
    measureSampling("sin(50x)", [](double x) { return std::sin(50 * x); });
    measureSampling("sin(1000x)", [](double x) { return std::sin(1000 * x); });
    const double worst = std::max(measureSampling("tan(1000x)", [](double x) { return std::tan(1000 * x); }),
                                  measureSampling("1/sin(1000x)", [](double x) { return 1 / std::sin(1000 * x); }));
    QVERIFY(worst < 200);
    measure("grid alone", sceneOf({}, size));
    const double time = measure("eight curves", usual);
    const double band = measure("full-height band", sceneOf({[](double x) { return 9 * std::sin(1000 * x); }}, size));
    // Far above what it takes, so only a gross slowdown fails on a busy machine.
    QVERIFY(time < 100);
    QVERIFY(band < 200);
}

void PlotTests::paintsManyBranchesQuickly() {
    // Hundreds of strokes from the bottom of the view to the top. Each frame
    // took 75 to 230 ms on a quiet two-core laptop, and takes 20 to 25 now. It
    // is held up against a band that fills the same pixels with plain
    // rectangles, so that a slow or busy machine is slow at both. What took 4 to
    // 16 times as long as the band takes less than twice as long.
    const QSize size(1600, 1000);
    QImage image(size, QImage::Format_ARGB32_Premultiplied);
    auto frame = [&](const PlotScene &scene) {
        QPainter painter(&image);
        const double start = processorTime();
        paintPlot(painter, size, scene);
        return processorTime() - start;
    };
    PlotScene zoomedOut = sceneOf({[](double x) { return std::tan(x); }}, size);
    zoomedOut.view = {-1000, 1000, -625, 625};
    const QList<std::pair<const char *, PlotScene>> scenes{
        {"tan(100x)", sceneOf({[](double x) { return std::tan(100 * x); }}, size)},
        {"1/sin(50x)", sceneOf({[](double x) { return 1 / std::sin(50 * x); }}, size)},
        {"tan(x), zoomed out", zoomedOut},
    };
    for (auto [name, scene] : scenes) {
        for (const bool selected : {false, true}) {
            scene.curves.first().selected = selected;
            const PlotScene filled = sceneOf({[](double x) { return 9 * std::sin(1000 * x); }}, size);
            // In turns, so that what slows the machine down for a while slows both.
            double band = 1e9, time = 1e9;
            for (int i = 0; i < 10; ++i) {
                band = std::min(band, frame(filled));
                time = std::min(time, frame(scene));
            }
            qInfo("%s%s: %.1f ms, a band %.1f ms", name, selected ? ", selected" : "", time, band);
            QVERIFY2(time < 3 * band, name);
        }
    }
}

// Tests can't judge a drawing. With OMAPLOT_LOOKS set to a directory, this
// writes the scenes worth looking at after a change to the painting.
void PlotTests::looks() {
    const QString directory = qEnvironmentVariable("OMAPLOT_LOOKS");
    if (directory.isEmpty())
        return;
    QVERIFY(QDir().mkpath(directory));
    const QSize size(1000, 640);
    auto save = [&](const QString &name, const PlotScene &scene, qreal scale = 1) {
        QVERIFY(exportPlot(directory + "/" + name, size, scene, scale));
    };
    const QList<Function> usual{[](double x) { return std::sin(x) / x * 4; }, [](double x) { return x * x / 4 - 3; },
                                [](double x) { return std::sqrt(x); }, [](double x) { return std::cos(x) - 4; },
                                [](double x) { return -x / 2 + 1; }, [](double x) { return std::log(x); }};
    for (const bool light : {false, true}) {
        PlotScene scene = sceneOf(usual, size, light ? PlotStyle::light() : PlotStyle::dark());
        scene.curves[0].selected = true;
        scene.trace = PlotTrace{0, 1.2};
        scene.style.radius = 8;
        save(light ? "light.png" : "dark.png", scene);
        save(light ? "light.svg" : "dark.svg", scene);
    }
    PlotScene latte = sceneOf(usual, size, PlotStyle::fromPalette({
        {"accent", QColor("#1e66f5")}, {"background", QColor("#eff1f5")}, {"foreground", QColor("#4c4f69")},
        {"red", QColor("#d20f39")}, {"green", QColor("#40a02b")}, {"yellow", QColor("#df8e1d")},
        {"blue", QColor("#1e66f5")}, {"magenta", QColor("#ea76cb")}, {"cyan", QColor("#179299")}}, true));
    save("latte.png", latte, 1.5);

    PlotScene breaks = sceneOf({[](double x) { return std::tan(x); }, [](double x) { return 1 / x; },
                                [](double x) { return std::floor(x); }}, size);
    save("breaks.png", breaks);

    PlotScene band = sceneOf({[](double x) { return std::sin(1 / x); }, [](double x) { return 2 + std::sin(1000 * x) / 2; }}, size);
    band.view = {-.5, .5, -1.5, 3};
    save("band.png", band);

    PlotScene away = sceneOf(usual, size);
    away.view = {3, 11, 1, 6};
    away.locale = danish;
    away.trace = PlotTrace{2, 10.95};
    save("away-danish.png", away);

    PlotScene out = sceneOf(usual, size);
    out.view = {-4e7, 6e7, -3e7, 3.4e7};
    save("zoomed-out.png", out);

    PlotScene in = sceneOf({[](double x) { return x * x; }}, size, PlotStyle::light());
    in.view = {1 - 4e-8, 1 + 6e-8, 1 - 3e-8, 1 + 3.4e-8};
    in.trace = PlotTrace{0, 1 + 1.63e-8};
    save("zoomed-in.png", in);

    PlotScene arabic = sceneOf(usual, size);
    arabic.view = {-19, 1, -12, .3};
    arabic.locale = QLocale(QLocale::Arabic, QLocale::Egypt);
    arabic.trace = PlotTrace{4, -18.5};
    save("arabic-edge.png", arabic);
}

QTEST_MAIN(PlotTests)
#include "plot_tests.moc"
