#include "plot.h"

#include <QBuffer>
#include <QFileInfo>
#include <QFontMetricsF>
#include <QImageWriter>
#include <QPaintEngine>
#include <QPainter>
#include <QPainterPath>
#include <QSaveFile>
#include <QSvgGenerator>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <vector>

namespace {

// ---- Colors

QColor blend(const QColor &from, const QColor &to, double amount) {
    auto mix = [amount](double a, double b) { return float(a + (b - a) * amount); };
    return QColor::fromRgbF(mix(from.redF(), to.redF()), mix(from.greenF(), to.greenF()),
                            mix(from.blueF(), to.blueF()));
}

std::array<double, 3> linearRgb(const QColor &c) {
    auto linear = [](double v) { return v <= .04045 ? v / 12.92 : std::pow((v + .055) / 1.055, 2.4); };
    return {linear(c.redF()), linear(c.greenF()), linear(c.blueF())};
}

// WCAG contrast ratio, from 1 to 21.
double contrast(const QColor &a, const QColor &b) {
    auto luminance = [](const QColor &c) {
        const auto [r, g, bl] = linearRgb(c);
        return .2126 * r + .7152 * g + .0722 * bl;
    };
    const double x = luminance(a), y = luminance(b);
    return (std::max(x, y) + .05) / (std::min(x, y) + .05);
}

// Distance in OKLab, where equal distances look about equally different.
double colorDistance(const QColor &a, const QColor &b) {
    auto lab = [](const QColor &c) -> std::array<double, 3> {
        const auto [r, g, bl] = linearRgb(c);
        const double l = std::cbrt(.4122214708 * r + .5363325363 * g + .0514459929 * bl);
        const double m = std::cbrt(.2119034982 * r + .6806995451 * g + .1073969566 * bl);
        const double s = std::cbrt(.0883024619 * r + .2817188376 * g + .6299787005 * bl);
        return {.2104542553 * l + .7936177850 * m - .0040720468 * s,
                1.9779984951 * l - 2.4285922050 * m + .4505937099 * s,
                .0259040371 * l + .7827717662 * m - .8086757660 * s};
    };
    const auto x = lab(a), y = lab(b);
    return std::hypot(x[0] - y[0], x[1] - y[1], x[2] - y[2]);
}

// Neighbors in this order are far apart in hue, since most graphs hold only
// the first few.
const QStringList curveKeys{"accent", "blue", "red", "green", "magenta", "orange", "cyan", "yellow"};

QList<QColor> usableCurveColors(const QList<QColor> &candidates, const QColor &background) {
    QList<QColor> usable;
    for (const QColor &color : candidates) {
        if (!color.isValid() || contrast(color, background) < 2.2)
            continue;
        if (std::none_of(usable.begin(), usable.end(),
                         [&](const QColor &taken) { return colorDistance(color, taken) < .07; }))
            usable.append(color);
    }
    return usable;
}

PlotStyle builtIn(const QHash<QString, QColor> &colors) {
    PlotStyle style;
    style.background = colors.value("background");
    style.foreground = colors.value("foreground");
    style.font.setPixelSize(12);
    QList<QColor> candidates;
    for (const QString &key : curveKeys)
        candidates.append(colors.value(key));
    style.curveColors = usableCurveColors(candidates, style.background);
    return style;
}

// ---- The visible range

bool drawable(double min, double max) {
    const double span = max - min, reach = std::max(std::abs(min), std::abs(max));
    // Rounding may leave a span at the limit a hair past it. The reach keeps
    // a few hundred representable numbers inside each pixel.
    return std::isfinite(min) && std::isfinite(max) && span >= PlotView::minimumSpan * (1 - 1e-6)
        && span <= PlotView::maximumSpan * (1 + 1e-6) && reach <= 1e12 && reach * 1e-11 <= span;
}

// ---- Sampling

struct Sample {
    double x;     // in graph units
    double pixel; // the same, in pixels
    double y;     // in pixels, NaN where undefined
    bool defined() const { return !std::isnan(y); }
};

// Walks the curve a pixel column at a time. Most columns need two evaluations;
// one where they don't line up is looked at closer.
class Sampler {
public:
    Sampler(const std::function<double(double)> &function, const PlotView &view, const QSizeF &size)
        : m_function(function), m_view(view), m_size(size),
          // What is far outside the view only needs to stay outside it, and
          // QPainter misdraws very large coordinates.
          m_margin(std::min(size.height() + 64, 5e4)) {}

    QList<QPolygonF> run() {
        // Two columns beyond each edge, so a line's end cap is never in view.
        const int columns = int(std::ceil(m_size.width())) + 4;
        std::vector<Sample> edges;
        edges.reserve(columns + 1);
        for (int i = 0; i <= columns; ++i)
            edges.push_back(atPixel(i - 2));

        std::vector<Column> details(columns);
        for (int i = 0; i < columns; ++i) {
            // Off center, so that an oscillation in step with the columns
            // isn't in step with this too.
            const Sample probe = atPixel(i - 2 + .382);
            details[i].rough = !linesUp(edges[i], probe, edges[i + 1]);
        }
        for (int i = 0; i < columns; ++i) {
            // One column of an oscillation may line up by chance.
            const bool between = i > 0 && i + 1 < columns && details[i - 1].rough && details[i + 1].rough;
            if (details[i].rough || between)
                examine(details[i], i - 2, edges[i], edges[i + 1]);
        }

        for (int i = 0; i < columns; ++i) {
            const Column &column = details[i];
            const Sample &from = edges[i], &to = edges[i + 1];
            if (column.band) {
                // Samples miss the exact peaks, by a different amount in each
                // column. The neighbors' peaks even that out.
                double low = column.low, high = column.high;
                for (int j : {i - 1, i + 1}) {
                    if (j >= 0 && j < columns && details[j].band) {
                        low = std::min(low, details[j].low);
                        high = std::max(high, details[j].high);
                    }
                }
                const double middle = i - 1.5;
                const bool lowFirst = m_line.isEmpty() || std::abs(m_line.last().y() - low) < std::abs(m_line.last().y() - high);
                add(QPointF(middle, lowFirst ? low : high));
                add(QPointF(middle, lowFirst ? high : low));
                if (i + 1 < columns && details[i + 1].band)
                    continue;
                if (to.defined())
                    add(to);
                else
                    finish();
                continue;
            }
            const Sample *previous = &from;
            for (const Sample &sample : column.inner) {
                connect(*previous, sample);
                previous = &sample;
            }
            if (column.inner.empty() && from.defined() && to.defined()) {
                if (m_line.isEmpty())
                    add(from);
                add(to);
            } else {
                connect(*previous, to);
            }
        }
        finish();
        // A lone point (a function defined at a single x) has no line to draw.
        m_lines.erase(std::remove_if(m_lines.begin(), m_lines.end(), [](const QPolygonF &line) { return line.size() < 2; }),
                      m_lines.end());
        for (QPolygonF &line : m_lines)
            line = thinned(line);
        return m_lines;
    }

private:
    struct Column {
        bool rough = false;
        bool band = false;
        double low = 0, high = 0;  // of a band
        std::vector<Sample> inner; // of a rough column that isn't one
    };

    Sample at(double x) const {
        const double width = m_size.width(), height = m_size.height();
        const double value = m_function(x);
        double y = std::numeric_limits<double>::quiet_NaN();
        if (std::isfinite(value))
            y = std::clamp((m_view.yMax - value) / (m_view.yMax - m_view.yMin) * height, -m_margin, height + m_margin);
        return {x, (x - m_view.xMin) / (m_view.xMax - m_view.xMin) * width, y};
    }

    Sample atPixel(double pixel) const {
        return at(m_view.xMin + pixel * ((m_view.xMax - m_view.xMin) / m_size.width()));
    }

    static bool linesUp(const Sample &a, const Sample &middle, const Sample &b) {
        if (a.defined() != b.defined() || a.defined() != middle.defined())
            return false;
        if (!a.defined())
            return true;
        const double along = (middle.pixel - a.pixel) / (b.pixel - a.pixel);
        return std::abs(a.y + (b.y - a.y) * along - middle.y) <= .25;
    }

    // Leaves out the points a straight line passes anyway, which is most of
    // them on a gentle curve, and with them most of the time a stroke takes.
    static QPolygonF thinned(const QPolygonF &line) {
        constexpr int reach = 24;
        constexpr double tolerance = .04; // of a pixel, well below what antialiasing shows
        auto passes = [&](int from, int to) {
            const QPointF along = line.at(to) - line.at(from);
            const double length = QPointF::dotProduct(along, along);
            for (int i = from + 1; i < to; ++i) {
                const QPointF offset = line.at(i) - line.at(from);
                const double part = length > 0 ? std::clamp(QPointF::dotProduct(offset, along) / length, 0., 1.) : 0;
                const QPointF away = offset - along * part;
                if (QPointF::dotProduct(away, away) > tolerance * tolerance)
                    return false;
            }
            return true;
        };
        QPolygonF kept{line.first()};
        for (int from = 0; from + 1 < line.size();) {
            int to = from + 1;
            while (to + 1 < line.size() && to - from < reach && passes(from, to + 1))
                ++to;
            kept.append(line.at(to));
            from = to;
        }
        return kept;
    }

    void examine(Column &column, double left, const Sample &from, const Sample &to) const {
        constexpr int count = 8;
        std::vector<Sample> inner;
        inner.reserve(count);
        for (int i = 0; i < count; ++i) // unevenly, again so as not to fall in step
            inner.push_back(atPixel(left + (i + .5 + (i % 3 - 1) * .21) / count));

        // Both a peak and a trough within one pixel can't be drawn as a line. What the
        // eye would see is everything between the lowest and highest point.
        int turns = 0;
        double last = from.y, direction = 0, low = std::numeric_limits<double>::infinity(), high = -low;
        auto visit = [&](const Sample &sample) {
            if (!sample.defined())
                return;
            const double change = sample.y - last;
            if (std::abs(change) > .5) {
                turns += change * direction < 0;
                direction = change;
            }
            last = sample.y;
            low = std::min(low, sample.y);
            high = std::max(high, sample.y);
        };
        visit(from);
        for (const Sample &sample : inner)
            visit(sample);
        visit(to);
        if (turns < 2) {
            column.inner = std::move(inner);
            return;
        }
        // Multiples of the golden ratio spread evenly without repeating.
        double lowAt = left, highAt = left;
        for (int i = 1; i <= 12; ++i) {
            const Sample sample = atPixel(left + std::fmod(i * .6180339887, 1));
            if (!sample.defined())
                continue;
            if (sample.y <= low)
                lowAt = sample.pixel;
            if (sample.y >= high)
                highAt = sample.pixel;
            visit(sample);
        }
        for (const Sample &sample : inner) {
            if (sample.y == low)
                lowAt = sample.pixel;
            if (sample.y == high)
                highAt = sample.pixel;
        }
        // Climb to the top of the nearest wave, or the band's edge is ragged.
        for (double step = 1. / 24; step > 1. / 400; step /= 2) {
            for (double side : {-step, step}) {
                const Sample lower = atPixel(lowAt + side), higher = atPixel(highAt + side);
                if (lower.y < low) {
                    low = lower.y;
                    lowAt = lower.pixel;
                }
                if (higher.y > high) {
                    high = higher.y;
                    highAt = higher.pixel;
                }
            }
        }
        column.band = true;
        column.low = low;
        column.high = high;
    }

    // Draws from one sample to the next, unless the curve is broken between them.
    void connect(const Sample &from, const Sample &to) {
        if (!from.defined() && !to.defined())
            return;
        if (!to.defined()) {
            if (m_line.isEmpty())
                add(from);
            add(domainEdge(from, to));
            finish();
            return;
        }
        if (!from.defined()) {
            finish();
            add(domainEdge(to, from));
            add(to);
            return;
        }
        if (m_line.isEmpty())
            add(from);
        if (std::abs(from.y - to.y) > 1.5) {
            // Halve toward the steepest part. A continuous curve flattens out
            // as the steps shrink, however steep; a jump stays as tall as it is.
            Sample left = from, right = to;
            for (int i = effort(40, 14); i > 0 && std::abs(left.y - right.y) > 1; --i) {
                const double x = left.x + (right.x - left.x) / 2;
                if (x <= left.x || x >= right.x)
                    break;
                const Sample middle = at(x);
                if (!middle.defined()) {
                    connect(left, middle);
                    connect(middle, right);
                    add(to);
                    return;
                }
                (std::abs(left.y - middle.y) > std::abs(middle.y - right.y) ? right : left) = middle;
            }
            if (std::abs(left.y - right.y) > 1) {
                ++m_breaks;
                add(left);
                finish();
                add(right);
            }
        }
        add(to);
    }

    // The last defined point on the way to an undefined one, so that sqrt(x)
    // reaches zero and ln(x) dives. Halving x itself, not its pixel, keeps
    // resolving long after the pixel stops changing.
    Sample domainEdge(Sample defined, Sample undefined) {
        ++m_breaks;
        for (int i = effort(60, 16); i > 0; --i) {
            const Sample middle = at(defined.x + (undefined.x - defined.x) / 2);
            if (middle.x == defined.x || middle.x == undefined.x)
                break;
            (middle.defined() ? defined : undefined) = middle;
        }
        return defined;
    }

    // A curve in hundreds of pieces has them too close together for the exact
    // place of each to matter, and finding it would make panning stutter.
    int effort(int full, int reduced) const { return m_breaks < 100 ? full : reduced; }

    void add(const Sample &sample) { add(QPointF(sample.pixel, sample.y)); }

    void add(const QPointF &point) {
        // A single missing point (sin(x)/x at 0) is a hole too small to see,
        // so carry on with the line that ended there.
        if (m_line.isEmpty() && !m_lines.isEmpty()) {
            const QPointF end = m_lines.last().last();
            if (std::abs(end.x() - point.x()) < 1e-6 && std::abs(end.y() - point.y()) < .5)
                m_line = m_lines.takeLast();
        }
        const auto count = m_line.size();
        if (count && m_line.last() == point)
            return;
        if (count > 1 && m_line.at(count - 1).y() == point.y() && m_line.at(count - 2).y() == point.y())
            m_line.last() = point; // a level stretch needs only its ends
        else
            m_line.append(point);
    }

    void finish() {
        if (!m_line.isEmpty())
            m_lines.append(m_line);
        m_line.clear();
    }

    const std::function<double(double)> &m_function;
    const PlotView m_view;
    const QSizeF m_size;
    const double m_margin;
    int m_breaks = 0;
    QPolygonF m_line;
    QList<QPolygonF> m_lines;
};

// ---- Numbers

// Plain decimals, no more than given and without trailing zeros. Digits aren't
// grouped: beside a decimal comma, 1.000 is too easily read as one.
QString decimal(double value, int decimals, QLocale locale) {
    locale.setNumberOptions(QLocale::OmitGroupSeparator);
    decimals = std::clamp(decimals, 0, 17);
    // The digits are trimmed as a C number, whose zeros and point are known.
    QByteArray digits = QByteArray::number(value, 'f', decimals);
    if (decimals > 0) {
        while (digits.endsWith('0')) {
            digits.chop(1);
            --decimals;
        }
    }
    const double rounded = digits.toDouble();
    return locale.toString(rounded == 0 ? 0. : rounded, 'f', decimals); // never "-0"
}

QString scientific(double value, int digits, const QLocale &locale) {
    // Formatting rounds, which may carry into another power of ten.
    const QByteArray text = QByteArray::number(value, 'e', std::clamp(digits, 0, 15));
    const auto split = text.indexOf('e');
    const int exponent = text.mid(split + 1).toInt();
    const QString mantissa = decimal(text.left(split).toDouble(), digits, locale);
    // Superscripts exist only for the European digits.
    if (locale.zeroDigit() != "0")
        return mantissa + locale.exponential() + locale.toString(exponent);
    static const QString superscripts = QStringLiteral("⁰¹²³⁴⁵⁶⁷⁸⁹");
    QString power;
    for (const QChar c : QString::number(exponent))
        power += c == '-' ? QChar(0x207B) : superscripts.at(c.digitValue());
    return mantissa + QStringLiteral("×10") + power;
}

// The power of ten at or below a value, forgiving 0.1 + 0.2 style rounding.
int magnitude(double value) {
    return int(std::floor(std::log10(value) + 1e-9));
}

// ---- Axes

constexpr double labelGap = 5;   // between an axis and its numbers
constexpr double edgeMargin = 3; // between any label and the edge of the view

struct Axes {
    PlotTicks x, y;
};

Axes axesFor(const QSizeF &size, const PlotScene &scene, const QFontMetricsF &metrics) {
    const PlotView &view = scene.view;
    Axes axes{plotTicks(view.xMin, view.xMax, size.width()), plotTicks(view.yMin, view.yMax, size.height())};
    // Far from zero or zoomed far in, the numbers grow wider than the usual
    // spacing, so space the vertical lines to fit them.
    for (double spacing = 160; spacing < size.width() && axes.x.step > 0; spacing *= 1.5) {
        double widest = 0;
        for (double tick : std::as_const(axes.x.major))
            widest = std::max(widest, metrics.horizontalAdvance(plotTickLabel(tick, axes.x.step, scene.locale)));
        if (widest + 16 <= axes.x.step / (view.xMax - view.xMin) * size.width())
            break;
        axes.x = plotTicks(view.xMin, view.xMax, size.width(), spacing);
    }
    return axes;
}

QList<PlotLabel> layOutLabels(const QSizeF &size, const PlotScene &scene, const Axes &axes, const QFontMetricsF &metrics) {
    const PlotView &view = scene.view;
    const QPointF origin = view.toPixel({0, 0}, size);
    const double height = metrics.height();
    const bool originVisible = origin.x() >= 0 && origin.x() <= size.width() && origin.y() >= 0 && origin.y() <= size.height();

    // Below the x axis, or above it where there is no room. Both meet the edge
    // of the view as the axis leaves it, so the numbers stay put from there.
    const bool below = origin.y() + labelGap + height + edgeMargin <= size.height();
    const double rowTop = below ? std::max(origin.y(), 0.) + labelGap
                                : std::min(origin.y(), size.height()) - labelGap - height;

    // Left of the y axis, or right of it where the widest doesn't fit.
    QList<PlotLabel> column;
    double widest = 0;
    for (double tick : axes.y.major) {
        const QString text = plotTickLabel(tick, axes.y.step, scene.locale);
        const double width = metrics.horizontalAdvance(text);
        widest = std::max(widest, width);
        column.append({text, QRectF(0, view.toPixel({0, tick}, size).y() - height / 2, width, height)});
    }
    const bool leftward = origin.x() - labelGap - widest - edgeMargin >= 0;
    auto columnLeft = [&](double width) {
        return leftward ? std::min(origin.x(), size.width()) - labelGap - width : std::max(origin.x(), 0.) + labelGap;
    };

    QList<PlotLabel> labels;
    const QRectF inside = QRectF(QPointF(), size).adjusted(edgeMargin, edgeMargin, -edgeMargin, -edgeMargin);
    auto place = [&](const PlotLabel &label) {
        if (!inside.contains(label.rect))
            return;
        const QRectF room = label.rect.adjusted(-4, -1, 4, 1);
        if (std::none_of(labels.begin(), labels.end(), [&](const PlotLabel &other) { return other.rect.intersects(room); }))
            labels.append(label);
    };

    // Where the axes cross, one zero in the corner serves both.
    if (originVisible) {
        const QString zero = plotTickLabel(0, axes.x.step, scene.locale);
        const double width = metrics.horizontalAdvance(zero);
        place({zero, QRectF(columnLeft(width), rowTop, width, height)});
    }
    for (double tick : axes.x.major) {
        if (tick == 0 && originVisible)
            continue;
        const QString text = plotTickLabel(tick, axes.x.step, scene.locale);
        const double width = metrics.horizontalAdvance(text);
        place({text, QRectF(view.toPixel({tick, 0}, size).x() - width / 2, rowTop, width, height)});
    }
    for (int i = 0; i < column.size(); ++i) {
        if (axes.y.major.at(i) == 0 && originVisible)
            continue;
        column[i].rect.moveLeft(columnLeft(column[i].rect.width()));
        place(column[i]);
    }
    return labels;
}

// ---- Painting

// Straight lines a whole number of device pixels wide, on whole device pixels,
// so they are equally crisp at any display scale.
class LinePainter {
public:
    LinePainter(QPainter &painter, const QSizeF &size) : m_painter(painter), m_size(size) {
        const QTransform transform = painter.deviceTransform();
        m_scale = QPointF(transform.m11() > 0 ? transform.m11() : 1, transform.m22() > 0 ? transform.m22() : 1);
        m_offset = QPointF(transform.dx(), transform.dy());
    }
    void vertical(double x, const QColor &color) {
        const auto [left, width] = snap(x, m_scale.x(), m_offset.x());
        m_painter.fillRect(QRectF(left, 0, width, m_size.height()), color);
    }
    void horizontal(double y, const QColor &color) {
        const auto [top, height] = snap(y, m_scale.y(), m_offset.y());
        m_painter.fillRect(QRectF(0, top, m_size.width(), height), color);
    }

private:
    static std::pair<double, double> snap(double position, double scale, double offset) {
        const double width = std::max(1., std::round(scale));
        return {(std::round(position * scale + offset - width / 2) - offset) / scale, width / scale};
    }

    QPainter &m_painter;
    QSizeF m_size;
    QPointF m_scale, m_offset;
};

void paintText(QPainter &painter, const QRectF &rect, const QString &text, const QFontMetricsF &metrics) {
    painter.drawText(QPointF(rect.left(), rect.top() + metrics.ascent()), text);
}

void paintCurve(QPainter &painter, const QSizeF &size, const PlotView &view, const PlotCurve &curve) {
    const double width = curve.selected ? 3 : 2;
    painter.setPen(QPen(curve.color, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.setBrush(Qt::NoBrush);
    const QList<QPolygonF> lines = sampleCurve(curve.function, view, size);

    // A file keeps each curve whole, as one path to pick up and edit.
    if (painter.paintEngine()->type() == QPaintEngine::SVG) {
        QPainterPath path;
        for (const QPolygonF &line : lines)
            path.addPolygon(line);
        if (!path.isEmpty())
            painter.drawPath(path);
        return;
    }

    // The time a stroke takes grows with the square of its length, so pixels
    // are painted in short runs, whose round ends join them unseen. The exact
    // verticals that fill a band, one to a pixel column, are plain rectangles
    // side by side, which cost far less.
    constexpr int run = 8;
    for (const QPolygonF &line : lines) {
        int start = 0;
        auto stroke = [&](int end) {
            if (end > start)
                painter.drawPolyline(line.constData() + start, end - start + 1);
            start = end;
        };
        for (int i = 1; i < line.size(); ++i) {
            const QPointF &from = line.at(i - 1), &to = line.at(i);
            if (from.x() == to.x() && std::abs(from.y() - to.y()) > 2 * width) {
                stroke(i - 1);
                painter.setRenderHint(QPainter::Antialiasing, false);
                painter.fillRect(QRectF(from.x() - .5, std::min(from.y(), to.y()), 1, std::abs(from.y() - to.y())), curve.color);
                painter.setRenderHint(QPainter::Antialiasing);
                start = i;
            } else if (i - start == run) {
                stroke(i);
            }
        }
        stroke(int(line.size()) - 1);
    }
}

void paintTrace(QPainter &painter, const QSizeF &size, const PlotScene &scene, const QFontMetricsF &metrics) {
    const PlotTrace &trace = *scene.trace;
    if (trace.curve < 0 || trace.curve >= scene.curves.size() || !scene.curves.at(trace.curve).function)
        return;
    const PlotCurve &curve = scene.curves.at(trace.curve);
    const double y = curve.function(trace.x);
    if (!std::isfinite(y) || !(trace.x >= scene.view.xMin && trace.x <= scene.view.xMax))
        return;
    const PlotStyle &style = scene.style;
    QPointF point = scene.view.toPixel({trace.x, y}, size);
    if (point.y() >= 0 && point.y() <= size.height()) {
        painter.setPen(QPen(style.background, 2));
        painter.setBrush(curve.color);
        painter.drawEllipse(point, 6, 6);
    }
    // Where the curve has left the view, the numbers wait at the edge it left by.
    point.setY(std::clamp(point.y(), 0., size.height()));

    const QString text = QStringLiteral("x = %1   y = %2")
                             .arg(plotCoordinate(trace.x, (scene.view.xMax - scene.view.xMin) / size.width(), scene.locale),
                                  plotCoordinate(y, (scene.view.yMax - scene.view.yMin) / size.height(), scene.locale));
    QRectF box(0, 0, std::ceil(metrics.horizontalAdvance(text)) + 16, std::ceil(metrics.height()) + 8);
    constexpr double away = 12, margin = 6;
    // Up and to the right of the point, or on whichever side has the room.
    box.moveLeft(point.x() + away + box.width() + margin <= size.width() ? point.x() + away : point.x() - away - box.width());
    box.moveTop(point.y() - away - box.height() >= margin ? point.y() - away - box.height() : point.y() + away);
    box.moveLeft(std::max(margin, std::min(box.left(), size.width() - margin - box.width())));
    box.moveTop(std::max(margin, std::min(box.top(), size.height() - margin - box.height())));
    // On half pixels, where a one pixel outline is crisp.
    box.moveTopLeft(QPointF(std::floor(box.left()) + .5, std::floor(box.top()) + .5));

    painter.setPen(QPen(blend(style.background, style.foreground, .3), 1));
    painter.setBrush(blend(style.background, style.foreground, .08));
    const double radius = std::clamp(style.radius, 0, 4);
    if (radius > 0)
        painter.drawRoundedRect(box, radius, radius);
    else
        painter.drawRect(box);
    painter.setPen(style.foreground);
    paintText(painter, box.adjusted(8, 4, -8, -4), text, metrics);
}

} // namespace

// ---- PlotStyle

QColor PlotStyle::minorGrid() const { return blend(background, foreground, .05); }
QColor PlotStyle::majorGrid() const { return blend(background, foreground, .13); }
QColor PlotStyle::axis() const { return blend(background, foreground, .45); }
QColor PlotStyle::label() const { return blend(background, foreground, .7); }

PlotStyle PlotStyle::dark() {
    // Theme keeps its fallback to itself, so these repeat it.
    return builtIn({{"accent", QColor("#FFD60A")}, {"background", QColor("#0e0e10")}, {"foreground", QColor("#e6e6e9")},
                    {"red", QColor("#f7768e")}, {"green", QColor("#9ece6a")}, {"yellow", QColor("#e0af68")},
                    {"orange", QColor("#ff9e64")}, {"blue", QColor("#7aa2f7")}, {"magenta", QColor("#bb9af7")},
                    {"cyan", QColor("#7dcfff")}});
}

PlotStyle PlotStyle::light() {
    return builtIn({{"accent", QColor("#1f66d1")}, {"background", QColor("#fcfbf8")}, {"foreground", QColor("#26262b")},
                    {"red", QColor("#cf3036")}, {"green", QColor("#2f8a3c")}, {"yellow", QColor("#967200")},
                    {"orange", QColor("#d9660b")}, {"blue", QColor("#1f66d1")}, {"magenta", QColor("#8a3fc0")},
                    {"cyan", QColor("#0b8494")}});
}

PlotStyle PlotStyle::fromPalette(const QHash<QString, QColor> &colors, bool light) {
    PlotStyle style = light ? PlotStyle::light() : PlotStyle::dark();
    const QList<QColor> spare = style.curveColors;
    style.background = colors.value("background", style.background);
    style.foreground = colors.value("foreground", style.foreground);
    QList<QColor> candidates;
    for (const QString &key : curveKeys)
        candidates.append(colors.value(key));
    style.curveColors = usableCurveColors(candidates, style.background);
    // A theme in shades of one color leaves too few to tell curves apart.
    if (style.curveColors.size() < 6)
        style.curveColors = usableCurveColors(style.curveColors + spare, style.background);
    if (style.curveColors.isEmpty())
        style.curveColors.append(style.foreground);
    return style;
}

// ---- PlotView

PlotView PlotView::initial(const QSizeF &size) {
    PlotView view;
    if (!size.isEmpty()) {
        view.yMax = 10 * size.height() / size.width();
        view.yMin = -view.yMax;
    }
    return view;
}

bool PlotView::isValid() const { return drawable(xMin, xMax) && drawable(yMin, yMax); }

QPointF PlotView::toPixel(const QPointF &value, const QSizeF &size) const {
    return {(value.x() - xMin) / (xMax - xMin) * size.width(), (yMax - value.y()) / (yMax - yMin) * size.height()};
}

QPointF PlotView::toValue(const QPointF &pixel, const QSizeF &size) const {
    if (size.isEmpty())
        return {(xMin + xMax) / 2, (yMin + yMax) / 2};
    return {xMin + pixel.x() / size.width() * (xMax - xMin), yMax - pixel.y() / size.height() * (yMax - yMin)};
}

PlotView PlotView::panned(const QPointF &pixelDelta, const QSizeF &size) const {
    PlotView view = *this;
    if (size.isEmpty())
        return view;
    const double dx = pixelDelta.x() / size.width() * (xMax - xMin), dy = pixelDelta.y() / size.height() * (yMax - yMin);
    if (drawable(xMin - dx, xMax - dx)) {
        view.xMin = xMin - dx;
        view.xMax = xMax - dx;
    }
    if (drawable(yMin + dy, yMax + dy)) {
        view.yMin = yMin + dy;
        view.yMax = yMax + dy;
    }
    return view;
}

PlotView PlotView::zoomed(double factor, const QPointF &anchorPixel, const QSizeF &size, bool x, bool y) const {
    if (!std::isfinite(factor) || factor <= 0 || size.isEmpty())
        return *this;
    PlotView view = *this;
    const QPointF anchor = toValue(anchorPixel, size);
    if (x) {
        view.xMin = anchor.x() - (anchor.x() - xMin) / factor;
        view.xMax = anchor.x() + (xMax - anchor.x()) / factor;
    }
    if (y) {
        view.yMin = anchor.y() - (anchor.y() - yMin) / factor;
        view.yMax = anchor.y() + (yMax - anchor.y()) / factor;
    }
    // Both axes stop together, so the limit never changes their proportion.
    // A resize can carry a view just past a limit; zooming back is allowed.
    auto allowed = [factor](double min, double max) {
        if (drawable(min, max))
            return true;
        const double span = max - min;
        return std::isfinite(span) && span > 0 && std::max(std::abs(min), std::abs(max)) <= 1e12
            && (factor > 1 ? span > maximumSpan : span < minimumSpan);
    };
    if ((x && !allowed(view.xMin, view.xMax)) || (y && !allowed(view.yMin, view.yMax)))
        return *this;
    return view;
}

PlotView PlotView::resized(const QSizeF &from, const QSizeF &to) const {
    if (to.isEmpty())
        return *this;
    if (from.isEmpty())
        return initial(to);
    const double x = (xMin + xMax) / 2, y = (yMin + yMax) / 2;
    const double halfWidth = (xMax - xMin) / 2 * (to.width() / from.width());
    const double halfHeight = (yMax - yMin) / 2 * (to.height() / from.height());
    return {x - halfWidth, x + halfWidth, y - halfHeight, y + halfHeight};
}

bool PlotView::operator==(const PlotView &other) const {
    return xMin == other.xMin && xMax == other.xMax && yMin == other.yMin && yMax == other.yMax;
}

// ---- Ticks and numbers

PlotTicks plotTicks(double min, double max, double pixels, double spacing) {
    PlotTicks ticks;
    const double ideal = (max - min) / pixels * spacing;
    if (!std::isfinite(min) || !std::isfinite(max) || !(max > min) || !(pixels > 0) || !(ideal > 0) || !std::isfinite(ideal))
        return ticks;

    // The step nearest the ideal by ratio.
    const int exponent = int(std::floor(std::log10(ideal)));
    const double fraction = ideal / std::pow(10, exponent);
    const int mantissa = fraction < std::sqrt(2) ? 1 : fraction < std::sqrt(10) ? 2 : fraction < std::sqrt(50) ? 5 : 10;
    // Dividing by a whole power of ten rounds once, so 3 steps of 0.1 are the
    // double nearest 0.3 rather than 0.30000000000000004.
    const double power = std::pow(10, std::abs(exponent));
    auto multiple = [&](double count) { return exponent < 0 ? count / power : count * power; };
    ticks.step = multiple(mantissa);

    const int parts = mantissa == 2 ? 4 : 5;
    const double first = std::ceil(min / ticks.step * parts - 1e-6), last = std::floor(max / ticks.step * parts + 1e-6);
    for (double i = first; i <= last && last - first < 1e5; ++i) {
        if (std::fmod(i, parts) == 0)
            ticks.major.append(multiple(i / parts * mantissa) + 0.); // adding zero turns -0 into 0
        else
            ticks.minor.append(multiple(i * mantissa / parts));
    }
    return ticks;
}

QString plotTickLabel(double value, double step, const QLocale &locale) {
    if (!(step > 0) || std::abs(value) < step * 1e-6)
        return decimal(0, 0, locale);
    // The step decides the form, so an axis doesn't change it halfway along.
    // Where telling neighbors apart takes many digits anyway, a power of ten
    // on the end only makes them longer.
    const int place = magnitude(step), digits = std::max(0, magnitude(std::abs(value)) - place);
    if ((place >= 5 || place < -4) && digits <= 3)
        return scientific(value, digits, locale);
    return decimal(value, -place, locale);
}

QString plotCoordinate(double value, double unitsPerPixel, const QLocale &locale) {
    if (!(unitsPerPixel > 0) || !std::isfinite(value))
        return {};
    const int place = magnitude(unitsPerPixel) - 1;
    if (std::abs(value) < std::pow(10, place) / 2)
        return decimal(0, 0, locale);
    const int size = magnitude(std::abs(value));
    if (size >= 6 || size < -4)
        return scientific(value, std::clamp(size - place, 0, 6), locale);
    return decimal(value, std::max(0, -place), locale);
}

QList<PlotLabel> plotAxisLabels(const QSizeF &size, const PlotScene &scene) {
    const QFontMetricsF metrics(scene.style.font);
    return layOutLabels(size, scene, axesFor(size, scene, metrics), metrics);
}

// ---- Curves, painting, and files

QList<QPolygonF> sampleCurve(const std::function<double(double)> &function, const PlotView &view, const QSizeF &size) {
    if (!function || size.isEmpty() || !(view.xMax > view.xMin) || !(view.yMax > view.yMin))
        return {};
    return Sampler(function, view, size).run();
}

void paintPlot(QPainter &painter, const QSizeF &size, const PlotScene &scene) {
    if (size.isEmpty())
        return;
    const PlotStyle &style = scene.style;
    const PlotView &view = scene.view;
    const QRectF whole(QPointF(), size);
    painter.save();
    // The graph runs left to right in every language, as mathematics does.
    painter.setLayoutDirection(Qt::LeftToRight);
    painter.setClipRect(whole, Qt::IntersectClip);
    painter.setFont(style.font);
    painter.fillRect(whole, style.background);

    const QFontMetricsF metrics(style.font);
    const Axes axes = axesFor(size, scene, metrics);
    LinePainter lines(painter, size);
    for (double x : axes.x.minor)
        lines.vertical(view.toPixel({x, 0}, size).x(), style.minorGrid());
    for (double y : axes.y.minor)
        lines.horizontal(view.toPixel({0, y}, size).y(), style.minorGrid());
    for (double x : axes.x.major)
        lines.vertical(view.toPixel({x, 0}, size).x(), style.majorGrid());
    for (double y : axes.y.major)
        lines.horizontal(view.toPixel({0, y}, size).y(), style.majorGrid());
    const QPointF origin = view.toPixel({0, 0}, size);
    if (origin.x() >= 0 && origin.x() <= size.width())
        lines.vertical(origin.x(), style.axis());
    if (origin.y() >= 0 && origin.y() <= size.height())
        lines.horizontal(origin.y(), style.axis());

    // The background goes behind each number so no grid line strikes it out,
    // but under the curves; the number itself goes over them.
    const QList<PlotLabel> labels = layOutLabels(size, scene, axes, metrics);
    for (const PlotLabel &label : labels)
        painter.fillRect(label.rect.adjusted(-2, 0, 2, 0), style.background);

    painter.setRenderHint(QPainter::Antialiasing);
    for (bool selected : {false, true})
        for (const PlotCurve &curve : scene.curves)
            if (curve.selected == selected)
                paintCurve(painter, size, view, curve);

    // A thin outline of background keeps a number readable on top of a curve.
    const QPen outline(style.background, 3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    for (const PlotLabel &label : labels) {
        QPainterPath glyphs;
        glyphs.addText(label.rect.left(), label.rect.top() + metrics.ascent(), style.font, label.text);
        painter.strokePath(glyphs, outline);
    }
    painter.setPen(style.label());
    for (const PlotLabel &label : labels)
        paintText(painter, label.rect, label.text, metrics);
    if (scene.trace)
        paintTrace(painter, size, scene, metrics);
    painter.restore();
}

QImage renderPlot(const QSize &size, const PlotScene &scene, qreal scale) {
    if (size.isEmpty() || !(scale > 0))
        return {};
    const QSizeF pixels = QSizeF(size) * scale;
    if (pixels.width() > 32767 || pixels.height() > 32767) // as far as QPainter reaches
        return {};
    QImage image(pixels.toSize().expandedTo({1, 1}), QImage::Format_ARGB32_Premultiplied);
    if (image.isNull())
        return {};
    image.setDevicePixelRatio(scale);
    image.fill(scene.style.background);
    QPainter painter(&image);
    paintPlot(painter, size, scene);
    return image;
}

PlotExportResult exportPlot(const QString &path, const QSize &size, const PlotScene &scene, qreal scale) {
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix != "png" && suffix != "svg")
        return {PlotExportResult::UnknownFormat, suffix};
    if (size.isEmpty())
        return {PlotExportResult::InvalidSize, {}};

    // The picture is finished in memory before the file is touched.
    QByteArray contents;
    QBuffer buffer(&contents);
    buffer.open(QIODevice::WriteOnly);
    if (suffix == "png") {
        const QImage image = renderPlot(size, scene, scale);
        if (image.isNull())
            return {PlotExportResult::InvalidSize, {}};
        QImageWriter writer(&buffer, "png");
        if (!writer.write(image))
            return {PlotExportResult::CannotRender, writer.errorString()};
    } else {
        QSvgGenerator generator;
        generator.setOutputDevice(&buffer);
        generator.setSize(size);
        generator.setViewBox(QRect(QPoint(), size));
        QPainter painter;
        if (!painter.begin(&generator))
            return {PlotExportResult::CannotRender, {}};
        paintPlot(painter, size, scene);
        if (!painter.end())
            return {PlotExportResult::CannotRender, {}};
        // The generator writes its size in millimeters, which every viewer
        // turns back into pixels by its own idea of a screen.
        const QByteArray start = "<svg width=\"";
        const auto from = contents.indexOf(start), to = contents.indexOf("viewBox", from);
        if (from >= 0 && to > from)
            contents.replace(from, to - from, start + QByteArray::number(size.width()) + "\" height=\""
                                                  + QByteArray::number(size.height()) + "\" ");
    }
    buffer.close();

    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly) || file.write(contents) != contents.size() || !file.commit())
        return {PlotExportResult::CannotWrite, file.errorString()};
    return {};
}
