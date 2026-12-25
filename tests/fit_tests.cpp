#include <QtTest>
#include <algorithm>
#include <cmath>
#include <random>

#include "expression.h"
#include "fit.h"

namespace {

const QSizeF canvas(989, 676);

struct Extent {
    double min = qInf(), max = -qInf();
};

PlotCurve curve(const QString &text) {
    const Expression expression = Expression::parse(text);
    if (!expression.isValid())
        qFatal("Not an expression: %s", qPrintable(text));
    return {[expression](double x) { return expression.evaluate(x); }, Qt::red};
}

PlotView fitted(const QStringList &texts, double xMin = -10, double xMax = 10) {
    QList<PlotCurve> curves;
    for (const QString &text : texts)
        curves << curve(text);
    return fitView({xMin, xMax, -7, 7}, curves, canvas);
}

double height(const PlotView &view) { return view.yMax - view.yMin; }

// Measured here rather than by the code under test. The very edges are left
// out, where floor(x) has a value of its own that is never drawn.
Extent extent(const QString &text, const PlotView &view) {
    const PlotCurve drawn = curve(text);
    Extent extent;
    for (int i = 0; i < 5000; ++i) {
        const double y = drawn.function(view.xMin + (i + .5) / 5000 * (view.xMax - view.xMin));
        if (std::isfinite(y))
            extent = {std::min(extent.min, y), std::max(extent.max, y)};
    }
    return extent;
}

bool showsWhole(const PlotView &view, const QString &text) {
    const Extent y = extent(text, view);
    return y.min >= view.yMin && y.max <= view.yMax;
}

// How far the curve goes past each edge, in heights of the view.
double pastTheBottom(const PlotView &view, const QString &text) { return (view.yMin - extent(text, view).min) / height(view); }
double pastTheTop(const PlotView &view, const QString &text) { return (extent(text, view).max - view.yMax) / height(view); }

// How much of the height the curve takes up.
double share(const PlotView &view, const QString &text) {
    const Extent y = extent(text, view);
    return (y.max - y.min) / height(view);
}

QString describe(const QStringList &texts, const PlotView &view) {
    return QString("%1 on %2..%3: %4..%5").arg(texts.join(" ; ")).arg(view.xMin).arg(view.xMax).arg(view.yMin).arg(view.yMax);
}

} // namespace

class FitTests : public QObject {
    Q_OBJECT

private slots:
    void fits_data() {
        QTest::addColumn<QStringList>("whole");  // shown whole
        QTest::addColumn<QStringList>("beyond"); // runs far off the edge
        QTest::addColumn<double>("xMin");
        QTest::addColumn<double>("xMax");
        auto row = [](const char *name, const QStringList &whole, const QStringList &beyond, double xMin = -10, double xMax = 10) {
            QTest::newRow(name) << whole << beyond << xMin << xMax;
        };
        row("a wave beside e^x", {"sin(x)"}, {"e^x"});
        row("four ordinary curves and e^x", {"x^2/4 - 6", "4 sin(x)/x", "e^(-x^2)*5", "sin(x)*3"}, {"e^x"});
        row("smaller is not dwarfed", {"x^2", "sin(x)", "x"}, {});
        row("a wave is not cut to strokes", {"100 sin(x)", "sin(x)"}, {});
        row("unless most curves are small", {"sin(x)", "cos(x)"}, {"1000 sin(x)"});
        row("a tiny one among several", {"0.01 sin(x)", "sin(x)", "x", "x^2/4", "cos(x)*3", "|x|"}, {});
        row("powers", {"x^2", "x", "sin(x)"}, {"x^3"});
        row("a cubic", {"sin(x)"}, {"x^3"});
        row("a high power", {"sin(x)"}, {"x^10"});
        row("e^x both ways", {"sin(x)"}, {"e^x", "e^(-x)"});
        row("e^x barely in view", {"sin(x)"}, {"e^x"}, 0, 20);
        row("e^x beside a constant", {"3"}, {"e^x"});
        row("e^x while it is small", {"sin(x)", "e^x"}, {}, -3, 3);
        row("a parabola and a constant", {"x^2", "1"}, {});
        row("a far constant", {"sin(x)", "cos(x)"}, {"1000"});
        row("a line and a steep one", {"x", "100x"}, {}, -10, 30);
        row("alone", {"e^x"}, {});
    }
    void fits() {
        QFETCH(QStringList, whole);
        QFETCH(QStringList, beyond);
        QFETCH(double, xMin);
        QFETCH(double, xMax);
        const PlotView view = fitted(whole + beyond, xMin, xMax);
        const QByteArray what = describe(whole + beyond, view).toUtf8();
        for (const QString &text : whole)
            QVERIFY2(showsWhole(view, text), what + ", cuts " + text.toUtf8());
        for (const QString &text : beyond)
            QVERIFY2(std::max(pastTheTop(view, text), pastTheBottom(view, text)) > .9, what + ", keeps " + text.toUtf8());
        // Nothing but the curves shown whole decides the size, give or take
        // what brings the others into view.
        double most = 0;
        for (const QString &text : whole)
            most = std::max(most, share(view, text));
        QVERIFY2(most > .4 || whole == QStringList{"3"}, what);
    }

    void aCurveThatStartsJustOutsideIsBroughtIn() {
        // e^x + 5 is never below 5, and the sine never above 1.
        const PlotView view = fitted({"e^x + 5", "sin(x)"});
        QVERIFY(view.yMax > 5 && view.yMax < 12);
        QVERIFY(showsWhole(view, "sin(x)") && share(view, "sin(x)") > .15);
        // And below: the foot of e^x is only a little lower than these.
        const PlotView foot = fitted({"e^x", "x^2/4 + 5", "3 sin(x) + 8"});
        QVERIFY(foot.yMin < 0 && foot.yMax < 60);
    }

    void aPoleIsNoReasonToFlatten() {
        for (const char *steep : {"e^x", "x^3"}) {
            const PlotView view = fitted({"tan(x)", "1/x", steep});
            QVERIFY2(height(view) < 60, qPrintable(describe({"tan(x)", "1/x", steep}, view)));
        }
    }

    void aSmallPanKeepsTheSameCurves_data() {
        QTest::addColumn<QStringList>("texts");
        QTest::newRow("e^x") << QStringList{"sin(x)", "e^x"};
        QTest::newRow("five") << QStringList{"x^2/4 - 6", "4 sin(x)/x", "e^(-x^2)*5", "sin(x)*3", "e^x"};
        QTest::newRow("parabola") << QStringList{"x^2", "sin(x)", "x"};
        QTest::newRow("waves") << QStringList{"100 sin(x)", "sin(x)"};
        QTest::newRow("tiny") << QStringList{"0.01 sin(x)", "sin(x)", "x", "x^2/4", "cos(x)*3", "|x|"};
        QTest::newRow("cubic") << QStringList{"sin(x)", "x^3"};
        QTest::newRow("lone") << QStringList{"e^x"};
    }
    void aSmallPanKeepsTheSameCurves() {
        QFETCH(QStringList, texts);
        const PlotView home = fitted(texts);
        for (double pan = -1; pan <= 1; pan += .125) {
            const PlotView view = fitted(texts, -10 + pan, 10 + pan);
            for (const QString &text : texts)
                QVERIFY2(showsWhole(view, text) == showsWhole(home, text), qPrintable(describe(texts, view) + ": " + text));
        }
    }

    // Whatever the curves, no matter how they were drawn from the pool.
    void anyCurves() {
        const QStringList bounded{"sin(x)", "3 sin(x)", "sin(5x)", "0.01 sin(x)", "100 sin(x)", "1000 sin(x)", "x", "100x", "0.01x",
                                  "x^2", "x^2/4 - 6", "-x^2", "x^3 - 4x", "x^4", "e^x", "-e^x", "e^x + 5", "e^x sin(x)", "x sin(x)",
                                  "e^(-x^2)", "50e^(-x^2)", "sqrt(x)", "floor(x)", "2", "-3", "0", "1000", "sin(x) + 1000"};
        const QStringList pool = bounded + QStringList{"1/x", "100/x", "1/x^2", "tan(x)", "ln(x)"};
        const QList<QPair<double, double>> ranges{{-10, 10}, {-5, 5}, {-2, 2}, {0, 10}, {0, 15}, {5, 8}};
        std::mt19937 random(1); // the same sets every time
        for (int round = 0; round < 300; ++round) {
            QStringList texts;
            for (int count = 1 + random() % 6; count > 0; --count)
                texts << pool[random() % pool.size()];
            const auto range = ranges[random() % ranges.size()];
            const PlotView view = fitted(texts, range.first, range.second);
            const QByteArray what = describe(texts, view).toUtf8();
            QVERIFY2(view.isValid(), what);

            // Whole, or clearly gone. A pole has no peak to slice off.
            for (const QString &text : texts)
                if (bounded.contains(text))
                    for (const double past : {pastTheTop(view, text), pastTheBottom(view, text)})
                        QVERIFY2(past < 1e-6 || past > .9, what + ", slices " + text.toUtf8());

            QList<PlotCurve> curves, backwards;
            for (const QString &text : texts) {
                curves.append(curve(text));
                backwards.prepend(curve(text));
            }
            QVERIFY2(fitView(view, curves, canvas) == view, what);
            QVERIFY2(fitView(view, backwards, canvas) == view, what);
        }
    }
};

QTEST_GUILESS_MAIN(FitTests)
#include "fit_tests.moc"
