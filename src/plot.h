#pragma once

#include <QColor>
#include <QFont>
#include <QHash>
#include <QImage>
#include <QList>
#include <QLocale>
#include <QPointF>
#include <QPolygonF>
#include <QRectF>
#include <QSizeF>
#include <QString>
#include <functional>
#include <optional>

class QPainter;

// Drawing the graph. The window, the image export, and the command line all
// paint through paintPlot(), so what is exported is exactly what is seen.

struct PlotCurve {
    // y for x, NaN or infinite where undefined. Deliberately not tied to the parser.
    std::function<double(double)> function;
    QColor color;
    bool selected = false; // drawn a little heavier, and on top
    bool ghost = false;    // drawn dimmed: stands in for text being typed that can't be read yet
};

struct PlotStyle {
    QColor background, foreground;
    QList<QColor> curveColors; // the order new functions take their colors in, never empty
    QFont font;                // the caller passes the application font at its pixel size
    int radius = 0;            // corner radius of small boxes (the read-out), from the theme

    // Everything else is the foreground blended into the background, so any
    // theme works, and changing either color changes these with it.
    QColor minorGrid() const;
    QColor majorGrid() const;
    QColor axis() const;
    QColor label() const;

    // Keys as Theme gives them, any of which may be missing. Leaves font and
    // radius for the caller to set.
    static PlotStyle fromPalette(const QHash<QString, QColor> &colors, bool light);
    static PlotStyle dark();  // for when there is no theme: the same colors as Theme's fallback
    static PlotStyle light(); // its paper-white counterpart
};

// The visible range, in graph units; y points up.
struct PlotView {
    // Spans stay within what a graph can mean and doubles can resolve.
    static constexpr double minimumSpan = 1e-9;
    static constexpr double maximumSpan = 1e9;

    double xMin = -10, xMax = 10, yMin = -10, yMax = 10;

    static PlotView initial(const QSizeF &size); // x from -10 to 10, origin centered, square units

    // Whether a range that came from outside (typed, or on a command line) can
    // be drawn: finite, the right way round, and within the limits above.
    bool isValid() const;
    // Whether it is one that resizing can make of a valid one.
    bool isWithinResize() const;

    QPointF toPixel(const QPointF &value, const QSizeF &size) const;
    QPointF toValue(const QPointF &pixel, const QSizeF &size) const;

    // The content follows the pointer: a positive x delta moves the graph right.
    // An axis that would leave the drawable range stays where it is.
    PlotView panned(const QPointF &pixelDelta, const QSizeF &size) const;
    // A factor above 1 zooms in. Returns the view unchanged at the limits.
    PlotView zoomed(double factor, const QPointF &anchorPixel, const QSizeF &size, bool x = true, bool y = true) const;
    // Keeps the center and the units per pixel. From an empty size, which has
    // no units per pixel, it is the initial view.
    PlotView resized(const QSizeF &from, const QSizeF &to) const;

    bool operator==(const PlotView &other) const;
    bool operator!=(const PlotView &other) const { return !(*this == other); }
};

// A marked point on one curve. Its y is the curve's own function at x, so the
// mark can't come away from the curve. Not drawn where that is undefined.
struct PlotTrace {
    int curve = 0; // index into PlotScene::curves
    double x = 0;
    // For the box with the numbers, which makes way for the pointer. Where it goes
    // depends on where it was, so that it doesn't flicker between two corners:
    // plotReadOut() tells the corner to pass in the next time.
    std::optional<QPointF> pointer = {}; // in pixels
    std::optional<Qt::Corner> corner = {};
};

struct PlotScene {
    PlotView view;
    QList<PlotCurve> curves;
    PlotStyle style;
    QLocale locale; // for the numbers on the axes
    std::optional<PlotTrace> trace;
};

void paintPlot(QPainter &painter, const QSizeF &size, const PlotScene &scene);

// A gigabyte of them. The system hands out more memory than it has, and then
// ends some program to make good on it, so asking and seeing is no test.
constexpr double maximumPixels = 1 << 28;

// The image is size * scale pixels, with scale as its device pixel ratio.
// Null when the size is empty or too large to allocate.
QImage renderPlot(const QSize &size, const PlotScene &scene, qreal scale = 1);

struct PlotExportResult {
    enum Error {
        NoError,
        UnknownFormat, // the path ends in neither .png nor .svg
        InvalidSize,   // empty, or too large to allocate
        CannotRender,  // Qt failed to encode the picture
        CannotWrite,   // the file couldn't be created or written; detail says why
    };
    Error error = NoError;
    QString detail; // Qt's own errorString(), when it has one
    explicit operator bool() const { return error == NoError; }
};

// .png or .svg by the path's suffix, written atomically: a failure leaves
// whatever was at the path as it was. The scale multiplies a PNG's pixels and
// means nothing to an SVG.
PlotExportResult exportPlot(const QString &path, const QSize &size, const PlotScene &scene, qreal scale = 1);

// The pieces below are exposed because they are worth testing on their own.

// The curve as unbroken lines in pixels, broken where it is undefined or jumps.
QList<QPolygonF> sampleCurve(const std::function<double(double)> &function, const PlotView &view, const QSizeF &size);

struct PlotTicks {
    double step = 0; // between major ticks: 1, 2, or 5 times a power of ten
    QList<double> major;
    QList<double> minor; // halfway between two major ones
};

// Major ticks as near to spacing pixels apart as 1-2-5 steps allow.
PlotTicks plotTicks(double min, double max, double pixels, double spacing = 100);
QString plotTickLabel(double value, double step, const QLocale &locale);

// A coordinate read off the graph, to about a tenth of a pixel, or to three
// digits when it is smaller than that would show. Only zero itself reads as 0.
QString plotCoordinate(double value, double unitsPerPixel, const QLocale &locale);

struct PlotLabel {
    QString text;
    QRectF rect;
};

// The numbers beside the axes, where paintPlot() puts them. In a narrow graph the
// read-out can have nowhere to go but over one, which is then left out.
QList<PlotLabel> plotAxisLabels(const QSizeF &size, const PlotScene &scene);

// The box in a corner of the graph with the numbers at the trace, where
// paintPlot() puts it. Its size depends on the function and the view, and not on
// the point being read, so it stands still while the pointer moves.
struct PlotReadOut {
    QRectF box;
    Qt::Corner corner;
};
// Nothing where there is no trace, or no number to show.
std::optional<PlotReadOut> plotReadOut(const QSizeF &size, const PlotScene &scene);
