#include "plot.h"

#include <QBuffer>
#include <QFileInfo>
#include <QFontMetricsF>
#include <QImageWriter>
#include <QPaintEngine>
#include <QPainter>
#include <QPainterPath>
#include <QPainterPathStroker>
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

// A resize changes the spans but not the scale, so it may take them past their
// limits, by no more than one window is larger than another: the leeway.
constexpr double resizeLeeway = 100;

bool drawable(double min, double max, double leeway = 1) {
    const double span = max - min, reach = std::max(std::abs(min), std::abs(max));
    // Rounding may leave a span at the limit a hair past it. The reach keeps
    // a few hundred representable numbers inside each pixel.
    return std::isfinite(min) && std::isfinite(max) && span * leeway >= PlotView::minimumSpan * (1 - 1e-6)
        && span <= PlotView::maximumSpan * (1 + 1e-6) * leeway && reach <= 1e12 && reach * 1e-11 <= span * leeway;
}

// ---- Sampling

struct Sample {
    double x;     // in graph units
    double pixel; // the same, in pixels
    double y;     // in pixels, NaN where undefined, and kept near the view
    double value; // in graph units, as the function gave it
    // How many halvings showed that the curve doesn't jump between the sample
    // before this one and this, or 0 where that isn't known.
    int settled = 0;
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
            const bool between = (i == 0 || details[i - 1].rough) && (i + 1 == columns || details[i + 1].rough);
            if (details[i].rough || between)
                examine(details[i], i - 2, edges[i], edges[i + 1]);
        }

        for (int i = 0; i < columns; ++i) {
            const Column &column = details[i];
            const Sample &from = edges[i], &to = edges[i + 1];
            if (column.band) {
                // Samples miss the exact peaks, by a different amount in each
                // column. The neighbors' peaks even that out.
                double low = column.low, high = column.high, gapLow = column.gapLow, gapHigh = column.gapHigh;
                for (int j : {i - 1, i + 1}) {
                    if (j >= 0 && j < columns && details[j].band) {
                        low = std::min(low, details[j].low);
                        high = std::max(high, details[j].high);
                        if (details[j].gap && details[j].gapLow < gapHigh && details[j].gapHigh > gapLow) {
                            gapLow = std::max(gapLow, details[j].gapLow);
                            gapHigh = std::min(gapHigh, details[j].gapHigh);
                        }
                    }
                }
                const double middle = i - 1.5;
                if (column.jumping) {
                    // Which branch a neighbor would join is unknowable, so the
                    // column stands alone, in two parts where the curve never
                    // has the values between them.
                    const bool gap = column.gap && gapLow < gapHigh;
                    finish();
                    add(QPointF(middle, low));
                    if (gap) {
                        add(QPointF(middle, gapLow));
                        finish();
                        add(QPointF(middle, gapHigh));
                    }
                    add(QPointF(middle, high));
                    finish();
                    continue;
                }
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
            // Three samples can line up across a pole by chance, so a tall step
            // is always checked for one.
            if (column.inner.empty() && from.defined() && to.defined() && std::abs(from.y - to.y) < 8) {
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
        double low = std::numeric_limits<double>::infinity(), high = -low; // of a band
        bool jumping = false; // of a band, whether branches end inside it
        bool gap = false;     // in a jumping band, between gapLow and gapHigh
        double gapLow = 0, gapHigh = 0;
        std::vector<Sample> inner; // of a rough column that isn't one
    };

    Sample at(double x) const {
        const double width = m_size.width(), height = m_size.height();
        const double value = m_function(x);
        double y = std::numeric_limits<double>::quiet_NaN();
        if (std::isfinite(value))
            y = std::clamp((m_view.yMax - value) / (m_view.yMax - m_view.yMin) * height, -m_margin, height + m_margin);
        return {x, (x - m_view.xMin) / (m_view.xMax - m_view.xMin) * width, y, value};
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

    // Halves toward the steepest part between two defined samples. A continuous
    // curve flattens out as the steps shrink, however steep; a jump stays as
    // tall as it is. Stops at an undefined point, and returns it. Leaves in steps
    // how many it had to spare.
    std::optional<Sample> narrow(Sample &left, Sample &right, int &steps) const {
        for (; steps > 0 && std::abs(left.y - right.y) > 1; --steps) {
            const double x = left.x + (right.x - left.x) / 2;
            if (x <= left.x || x >= right.x)
                break;
            const Sample middle = at(x);
            if (!middle.defined())
                return middle;
            (std::abs(left.y - middle.y) > std::abs(middle.y - right.y) ? right : left) = middle;
        }
        return {};
    }

    // Notes how far the curve gets on both sides of the jump, which the samples
    // around it fall short of.
    bool jumpsBetween(Sample left, Sample right, Column &column, int &settled) {
        if (!left.defined() || !right.defined() || std::abs(left.y - right.y) <= 1.5)
            return false;
        const int most = m_jumps < 100 ? 40 : 24;
        int steps = most;
        const bool jumps = narrow(left, right, steps) || std::abs(left.y - right.y) > 1;
        if (!jumps)
            settled = most - steps;
        if (jumps) {
            ++m_jumps;
            column.jumping = true;
            column.low = std::min({column.low, left.y, right.y});
            column.high = std::max({column.high, left.y, right.y});
        }
        return jumps;
    }

    // Whether a column that turns more than once does so only by jumping, so
    // that the few branches in it can be drawn as the lines they are. The curve
    // rises to a pole, drops, and rises again, without ever turning back.
    bool isFewBranches(std::vector<Sample> &samples, Column &column) {
        int jumps = 0, turns = 0;
        bool turning = false;
        double direction = 0;
        for (int i = 1; i < int(samples.size()); ++i) {
            const Sample &from = samples[i - 1];
            Sample &to = samples[i];
            to.settled = 0; // it may have had another before it
            const double change = to.y - from.y;
            // An oscillation is known for one after a few samples. From there
            // on only a jump tall enough to show, sin(1000x) + 1/x at 0, matters.
            if (turning && !(std::abs(change) > m_size.height() / 4))
                continue;
            if (jumpsBetween(from, to, column, to.settled)) {
                // With more than this the samples no longer tell the branches apart.
                if (++jumps > 2)
                    return false;
                turns = 0;
                direction = 0;
            } else if (std::abs(change) > .5) {
                turns += change * direction < 0;
                direction = change;
                turning |= turns > 1;
            }
        }
        return !turning;
    }

    // Where the curve passes through this height, or nothing if it only leaps
    // over it at poles. Between a sample above and one below there is one or
    // the other, and halving finds it even where branches are far too dense to
    // follow. One place to pass through is enough, but tan(x) has them only on
    // the way up and leaps on the way down, so both ways are tried.
    std::optional<Sample> passesThrough(double level, std::vector<Sample> samples) const {
        const double height = m_view.yMax - level / m_size.height() * (m_view.yMax - m_view.yMin);
        int leaps[2] = {0, 0};
        double pole = 0;
        const Sample *previous = nullptr;
        for (const Sample &sample : samples) {
            if (!sample.defined())
                continue;
            const bool below = sample.y > level;
            if (previous && (previous->y > level) != below && leaps[below] < 5) {
                Sample left = *previous, right = sample;
                // Both ends stay out of view at a pole, but also for long in an
                // oscillation much taller than the view. Only at a pole does the
                // nearer of them keep getting farther away. A step, or a curve
                // that couldn't be followed, counts as passing.
                auto distance = [&] { return std::min(std::abs(left.value - height), std::abs(right.value - height)); };
                int outside = 0;
                double before = 0;
                bool leap = false;
                for (int i = 0; i < 40 && outside < 13 && !leap && std::abs(left.y - right.y) > 1; ++i) {
                    const Sample middle = at(left.x + (right.x - left.x) / 2);
                    if (!middle.defined()) {
                        leap = true; // on the pole itself
                        break;
                    }
                    ((middle.y > level) == below ? right : left) = middle;
                    const auto [top, bottom] = std::minmax(left.y, right.y);
                    outside = top < 0 && bottom > m_size.height() ? outside + 1 : 0;
                    if (outside == 5)
                        before = distance();
                    leap = outside == 13 && distance() > 32 * before;
                }
                if (!leap)
                    return left;
                ++leaps[below];
                pole = left.x;
            }
            previous = &sample;
        }
        if (leaps[0] && leaps[1])
            return {};
        // One way only means a single leap, with everything before it on one
        // side and everything after it on the other. If the curve came back it
        // would stay about as long as it did here, cut short by the edge of the
        // column, so steps of half that length can't miss it.
        const double first = samples.front().x, last = samples.back().x;
        const bool longAfter = last - pole > pole - first;
        const double brief = longAfter ? pole - first : last - pole, rest = longAfter ? last - pole : pole - first;
        if (!(brief * 32 > rest)) { // too brief to say
            Sample unknown = at(pole);
            unknown.y = level;
            return unknown;
        }
        const int steps = int(std::ceil(2 * rest / brief));
        std::vector<Sample> strays;
        for (int i = 0; i < steps; ++i) {
            const Sample sample = at((longAfter ? pole : first) + rest * (i + .5) / steps);
            // Only the way down, leaps[1], has the higher side before it.
            if (sample.defined() && (sample.y > level) != (longAfter == bool(leaps[1])))
                strays.push_back(sample);
        }
        if (strays.empty())
            return {};
        samples.insert(samples.end(), strays.begin(), strays.end());
        std::sort(samples.begin(), samples.end(), [](const Sample &a, const Sample &b) { return a.x < b.x; });
        return passesThrough(level, std::move(samples));
    }

    // 1/sin(x) has no values between -1 and 1, and a band of it none either.
    void findGap(Column &column, double left, const std::vector<Sample> &samples) {
        std::vector<Sample> byHeight;
        for (const Sample &sample : samples)
            if (sample.defined())
                byHeight.push_back(sample);
        auto higher = [](const Sample &a, const Sample &b) { return a.y < b.y; };
        std::sort(byHeight.begin(), byHeight.end(), higher);
        // A gap goes on from one column to the next, so the last one is the
        // first guess, and where there was none the search is short.
        const int tries = m_gapless ? 4 : 12;
        std::optional<double> guess = m_gapLevel;
        m_gapless = true;
        m_gapLevel.reset();
        for (int i = 0; i < tries; ++i) {
            // Any stretch in view without a sample could be it. The likeliest is
            // tall and has as many samples above it as below.
            double likeliest = 0;
            int at = 0;
            for (int i = 1; i < int(byHeight.size()); ++i) {
                const double height = std::min(byHeight[i].y, m_size.height()) - std::max(byHeight[i - 1].y, 0.);
                const double balance = std::min(i, int(byHeight.size()) - i);
                const double likely = height * balance * balance;
                if (height > 2 && likely > likeliest) {
                    likeliest = likely;
                    at = i;
                }
            }
            if (guess) {
                const auto next = std::find_if(byHeight.begin(), byHeight.end(), [&](const Sample &sample) { return sample.y > *guess; });
                if (next != byHeight.begin() && next != byHeight.end())
                    at = int(next - byHeight.begin());
                guess.reset();
            }
            if (!at)
                return;
            Sample above = byHeight[at - 1], below = byHeight[at];
            const double level = (std::max(above.y, 0.) + std::min(below.y, m_size.height())) / 2;
            std::optional<Sample> passing = passesThrough(level, samples);
            if (!passing) {
                // A few samples can miss the places it passes through, so look at more.
                std::vector<Sample> more = samples;
                for (int i = 13; i <= 28; ++i)
                    more.push_back(atPixel(left + std::fmod(i * .6180339887, 1)));
                std::sort(more.begin(), more.end(), [](const Sample &a, const Sample &b) { return a.x < b.x; });
                passing = passesThrough(level, more);
            }
            if (passing) {
                byHeight.insert(std::upper_bound(byHeight.begin(), byHeight.end(), *passing, higher), *passing);
                continue;
            }
            for (double step = 1. / 24; step > 1. / 400; step /= 2) {
                for (double side : {-step, step}) {
                    const Sample lower = atPixel(above.pixel + side), upper = atPixel(below.pixel + side);
                    if (lower.y > above.y && lower.y < level)
                        above = lower;
                    if (upper.y < below.y && upper.y > level)
                        below = upper;
                }
            }
            column.gap = column.jumping = true;
            column.gapLow = above.y;
            column.gapHigh = below.y;
            m_gapless = false;
            m_gapLevel = level;
            return;
        }
    }

    void examine(Column &column, double left, const Sample &from, const Sample &to) {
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
        // Unless it is plainly simple it is looked at closer still, since a few
        // samples of many branches can line up by chance.
        if (turns < 2 && !(high - low > (turns ? 8 : m_size.height()))) {
            column.inner = std::move(inner);
            return;
        }
        std::vector<Sample> samples;
        samples.reserve(count + 14);
        samples.push_back(from);
        samples.insert(samples.end(), inner.begin(), inner.end());
        samples.push_back(to);
        const bool fewBranches = isFewBranches(samples, column);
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
            samples.push_back(sample);
        }
        std::sort(samples.begin(), samples.end(), [](const Sample &a, const Sample &b) { return a.x < b.x; });
        if (fewBranches && isFewBranches(samples, column)) {
            column.inner.assign(samples.begin() + 1, samples.end() - 1);
            return;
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
        column.low = std::min(column.low, low);
        column.high = std::max(column.high, high);
        // Beyond a gap on either side the curve runs off to a pole. Next to a
        // column with one, that the samples met no pole here is only chance.
        if (m_gapLevel || (column.jumping && column.low < 0 && column.high > m_size.height()))
            findGap(column, left, samples);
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
        // Examining the column has mostly settled it already, and looking again
        // for every sample would take longer than all the rest.
        int steps = effort(40, 14);
        if (std::abs(from.y - to.y) > 1.5 && !(to.settled && to.settled <= steps)) {
            Sample left = from, right = to;
            if (const auto hole = narrow(left, right, steps)) {
                connect(left, *hole);
                connect(*hole, right);
                add(to);
                return;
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
    int m_breaks = 0; // drawn so far
    int m_jumps = 0;  // met while examining columns, before any is drawn
    bool m_gapless = false;           // whether the last band searched for a gap had none
    std::optional<double> m_gapLevel; // a height inside the one it had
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

// Without the numbers the read-out has to cover, which would stick out from under it.
QList<PlotLabel> clearOf(const QRectF &readOut, QList<PlotLabel> labels) {
    labels.removeIf([&](const PlotLabel &label) { return label.rect.adjusted(-2, 0, 2, 0).intersects(readOut); });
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

// Strokes many lines of one color in time that grows with the pixels they cover.
// QPainter's own antialiased fill grows with the square of a slanted shape's
// height, which a branch of tan(x) crossing the view feels and hundreds of them
// turn into a stall. The outlines and the rounding are QPainter's, so that a
// curve looks no different when it changes from one to the other.
class SteepStroker {
public:
    // The area is in device pixels, and nothing outside it is drawn.
    SteepStroker(const QPen &pen, const QTransform &toDevice, const QRect &area)
        : m_stroker(pen), m_width(pen.widthF()), m_toDevice(toDevice), m_area(area), m_mask(area.size(), QImage::Format_Alpha8) {
        m_mask.fill(0);
        m_pixels = m_mask.bits();
    }

    bool isValid() const { return !m_mask.isNull(); }

    void stroke(const QPointF *points, int count) {
        QPainterPath path(points[0]);
        for (int i = 1; i < count; ++i)
            path.lineTo(points[i]);
        const QPainterPath outline = m_toDevice.map(m_stroker.createStroke(path));
        const QRect reach = outline.controlPointRect().toAlignedRect().adjusted(-1, -1, 1, 1) & m_area;
        if (reach.isEmpty())
            return;
        m_reach = reach.translated(-m_area.topLeft());
        // One more than the pixels, where the last one's remainder goes.
        m_stride = m_reach.width() + 1;
        m_cells.resize(std::max(m_cells.size(), std::size_t(m_stride) * m_reach.height()));
        m_rows.resize(std::max(m_rows.size(), std::size_t(m_reach.height())));

        m_done.clear();
        for (int i = 1; i < count; ++i)
            fillAlone(points, count, i);
        std::sort(m_done.begin(), m_done.end());
        fillRest(outline);
        for (int y = 0; y < m_reach.height(); ++y)
            blend(y);
    }

    void paint(QPainter &painter, const QColor &color) const {
        std::array<QRgb, 256> shades;
        for (int alpha = 0; alpha < 256; ++alpha)
            shades[alpha] = qPremultiply(qRgba(color.red(), color.green(), color.blue(), alpha * color.alpha() / 255));
        painter.save();
        // Whole device pixels, whatever the display scale is.
        painter.setWorldTransform(painter.deviceTransform().inverted() * painter.worldTransform());
        // A strip at a time, which needs little memory beside the mask.
        constexpr int height = 64;
        QImage strip(m_area.width(), height, QImage::Format_ARGB32_Premultiplied);
        for (int top = 0; top < m_area.height(); top += height) {
            const int rows = std::min(height, m_area.height() - top);
            for (int y = 0; y < rows; ++y) {
                const uchar *mask = m_pixels + (top + y) * m_mask.bytesPerLine();
                auto *pixels = reinterpret_cast<QRgb *>(strip.scanLine(y));
                for (int x = 0; x < m_area.width(); ++x)
                    pixels[x] = shades[mask[x]];
            }
            painter.drawImage(m_area.topLeft() + QPoint(0, top), strip, QRect(0, 0, m_area.width(), rows));
        }
        painter.restore();
    }

private:
    static constexpr int fraction = 16;
    static constexpr int whole = 1 << fraction; // a pixel, and the coverage of one

    struct Row {
        int left = std::numeric_limits<int>::max(), right = -1; // the cells in use
    };

    // Where an edge is as it goes down a row at a time. The step is kept finer
    // than the position, so that a tall edge still ends where it should.
    class Descent {
    public:
        // The points are in pixels of the reach, the first above the second.
        Descent(const QPointF &from, const QPointF &to)
            : m_from(from), m_slope((to.x() - from.x()) / (to.y() - from.y())), m_step(std::llround(m_slope * whole * (1 << finer))) {}
        qint64 across(double y) const { return std::llround((m_from.x() + (y - m_from.y()) * m_slope) * whole); }
        void start(int y) { m_x = across(y) * (1 << finer); }
        void next() { m_x += m_step; }
        qint64 enter() const { return m_x >> finer; }
        qint64 leave() const { return (m_x + m_step) >> finer; }
        qint64 middle() const { return (m_x + m_step / 2) >> finer; }
        // For how many rows it stays within the pixel it is in.
        qint64 staying() const {
            const qint64 pixel = m_x >> (finer + fraction) << (finer + fraction);
            if (m_step == 0)
                return std::numeric_limits<int>::max();
            return m_step > 0 ? (pixel + (qint64(1) << (finer + fraction)) - 1 - m_x) / m_step : (m_x - pixel) / -m_step;
        }

    private:
        static constexpr int finer = 16;
        QPointF m_from;
        double m_slope;
        qint64 m_step, m_x = 0;
    };

    // In whole 64ths of a pixel, as QPainter does it.
    QPointF inReach(const QPointF &point) const {
        auto rounded = [](double position) { return std::trunc(position * 64) / 64; };
        return QPointF(rounded(point.x()), rounded(point.y())) - m_area.topLeft() - m_reach.topLeft();
    }

    static void lay(uchar &pixel, int alpha) {
        if (alpha > 254)
            pixel = 255;
        else
            pixel = uchar(pixel + (unsigned(255 - pixel) * alpha + 127) / 255);
    }

    uchar *maskRow(int y) { return m_pixels + (m_reach.top() + y) * m_mask.bytesPerLine() + m_reach.left(); }

    // Most of a tall line is rows with nothing in them but the two sides of one
    // of its segments, away from its joins and ends. Those are filled at once.
    void fillAlone(const QPointF *points, int count, int segment) {
        QPointF from = points[segment - 1], to = points[segment];
        if (from.y() > to.y())
            std::swap(from, to);
        double top = from.y() + m_width / 2, bottom = to.y() - m_width / 2;
        for (int i = 1; i < count; ++i) {
            if (i == segment)
                continue;
            const double high = std::min(points[i - 1].y(), points[i].y()), low = std::max(points[i - 1].y(), points[i].y());
            // The rest of the line is above this segment, or below it.
            if (low + high < from.y() + to.y())
                top = std::max(top, low + m_width / 2);
            else
                bottom = std::min(bottom, high - m_width / 2);
        }
        const double origin = m_area.top() + m_reach.top();
        const int first = std::max(int(std::ceil(m_toDevice.map(QPointF(0, top)).y() - origin)) + 1, 0);
        const int last = std::min(int(std::floor(m_toDevice.map(QPointF(0, bottom)).y() - origin)) - 1, m_reach.height());
        if (last - first < 4)
            return;
        const QPointF along = to - from;
        const QPointF aside = QPointF(along.y(), -along.x()) * (m_width / 2 / std::hypot(along.x(), along.y()));
        Descent left(inReach(m_toDevice.map(from - aside)), inReach(m_toDevice.map(to - aside)));
        Descent right(inReach(m_toDevice.map(from + aside)), inReach(m_toDevice.map(to + aside)));
        left.start(first);
        right.start(first);
        for (int y = first; y < last;) {
            const qint64 start = left.enter() >> fraction, end = right.enter() >> fraction;
            const int rows = int(std::min<qint64>({left.staying(), right.staying(), last - y}));
            if (rows == 0 || start < 0 || start >= end || end >= m_reach.width()) {
                cross(y, left.enter(), left.leave(), whole);
                cross(y, right.enter(), right.leave(), -whole);
                left.next();
                right.next();
                ++y;
                continue;
            }
            // A steep side stays within one pixel for many rows.
            const auto line = m_mask.bytesPerLine();
            uchar *mask = maskRow(y);
            for (int i = 0; i < rows; ++i, mask += line, left.next()) {
                lay(mask[start], int((start + 1) * whole - left.middle()) >> (fraction - 8));
                for (qint64 x = start + 1; x < end; ++x)
                    mask[x] = 255;
            }
            mask = maskRow(y);
            for (int i = 0; i < rows; ++i, mask += line, right.next())
                lay(mask[end], int(right.middle() - end * whole) >> (fraction - 8));
            y += rows;
        }
        m_done.emplace_back(first, last);
    }

    // The outline may overlap itself.
    void fillRest(const QPainterPath &outline) {
        QPointF start, from;
        for (int i = 0; i < outline.elementCount(); ++i) {
            const QPainterPath::Element element = outline.elementAt(i);
            if (element.isMoveTo()) {
                edge(from, start);
                start = from = element;
            } else if (element.isLineTo()) {
                edge(from, element);
                from = element;
            } else { // a curve, whose other two points follow it
                const QPointF a = element, b = outline.elementAt(i + 1), to = outline.elementAt(i + 2);
                i += 2;
                // The round joins and ends are a few pixels across at most, and
                // most joins turn so little that they are as good as straight.
                const int steps = (to - from).manhattanLength() < .5 ? 1 : 6;
                QPointF last = from;
                for (int step = 1; step <= steps; ++step) {
                    const double t = double(step) / steps, u = 1 - t;
                    const QPointF next = from * (u * u * u) + a * (3 * u * u * t) + b * (3 * u * t * t) + to * (t * t * t);
                    edge(last, next);
                    last = next;
                }
                from = to;
            }
        }
        edge(from, start);
    }

    // Adds what an edge does to the coverage of the pixels it passes: summed up
    // from the left, the cells of a row give how much of each pixel is inside.
    void edge(QPointF from, QPointF to) {
        from = inReach(from);
        to = inReach(to);
        if (from.y() == to.y())
            return;
        const int sign = from.y() < to.y() ? 1 : -1;
        if (sign < 0)
            std::swap(from, to);
        Descent descent(from, to);
        double top = std::max(from.y(), 0.);
        const double bottom = std::min(to.y(), double(m_reach.height()));
        for (const auto &[first, last] : m_done) {
            edge(descent, top, std::min(bottom, double(first)), sign);
            top = std::max(top, double(last));
        }
        edge(descent, top, bottom, sign);
    }

    void edge(Descent &descent, double top, double bottom, int sign) {
        if (top >= bottom)
            return;
        const int first = int(top), last = int(bottom);
        auto part = [&](int y, double from, double to) {
            if (from < to)
                cross(y, descent.across(from), descent.across(to), sign * int((to - from) * whole));
        };
        part(first, top, std::min(bottom, first + 1.));
        descent.start(first + 1);
        for (int y = first + 1; y < last; ++y, descent.next())
            cross(y, descent.enter(), descent.leave(), sign * whole);
        if (last > first)
            part(last, last, bottom);
    }

    // An edge within one row, which goes down by this much of it.
    void cross(int y, qint64 from, qint64 to, int down) {
        if (from > to)
            std::swap(from, to);
        // Rounding may leave an edge a hair outside its own bounds.
        const int end = m_reach.width() - 1;
        const int left = std::clamp(int(from / whole), 0, end), right = std::clamp(int(to / whole), left, end);
        int *cells = m_cells.data() + y * m_stride;
        Row &row = m_rows[y];
        row.left = std::min(row.left, left);
        row.right = std::max(row.right, right + 1);
        int before = 0; // how far down the edge has gone where it leaves a pixel
        for (int x = left; x <= right; ++x) {
            const qint64 corner = x * qint64(whole), enter = std::max(from, corner), leave = std::min(to, corner + whole);
            const int gone = x == right ? down : int(down * (leave - from) / (to - from));
            const int beyond = int((gone - before) * ((enter + leave) / 2 - corner) / whole);
            cells[x] += gone - before - beyond;
            cells[x + 1] += beyond;
            before = gone;
        }
    }

    // Lays the finished row over what is there, as painting it would.
    void blend(int y) {
        Row &row = m_rows[y];
        if (row.right < 0)
            return;
        int *cells = m_cells.data() + y * m_stride;
        uchar *mask = maskRow(y);
        int sum = 0;
        for (int x = row.left; x <= row.right; ++x) {
            sum += cells[x];
            cells[x] = 0;
            if (const int alpha = std::abs(sum) / (whole / 256)) // never beyond the last pixel, where the sum is zero
                lay(mask[x], alpha);
        }
        row = {};
    }

    const QPainterPathStroker m_stroker;
    const double m_width;
    const QTransform m_toDevice;
    const QRect m_area;
    QImage m_mask;
    uchar *m_pixels = nullptr; // of the mask
    // Of the line being stroked, and all zero between two of them.
    std::vector<int> m_cells;
    std::vector<Row> m_rows;
    std::ptrdiff_t m_stride = 0;
    QRect m_reach; // the part of the area it is in, counted from the area's corner
    std::vector<std::pair<int, int>> m_done; // rows of it already filled, from and up to
};

void paintCurve(QPainter &painter, const QSizeF &size, const PlotView &view, const PlotCurve &curve) {
    // Dimmed as a finished picture. The strokes below overlap where they join,
    // and see-through ones would show every join as a darker bead.
    if (curve.ghost) {
        const qreal scale = painter.deviceTransform().m11();
        QImage layer((size * scale).toSize().expandedTo({1, 1}), QImage::Format_ARGB32_Premultiplied);
        if (layer.isNull())
            return;
        layer.setDevicePixelRatio(scale);
        layer.fill(Qt::transparent);
        QPainter layerPainter(&layer);
        layerPainter.setRenderHint(QPainter::Antialiasing);
        PlotCurve solid = curve;
        solid.ghost = false;
        paintCurve(layerPainter, size, view, solid);
        layerPainter.end();
        painter.setOpacity(.4);
        painter.drawImage(QPointF(0, 0), layer);
        painter.setOpacity(1);
        return;
    }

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

    // The time a stroke takes grows with the square of its height, so pixels
    // are painted in short runs, whose round ends join them unseen. The exact
    // verticals that fill a band, one to a pixel column, are plain rectangles
    // side by side, which cost far less.
    constexpr int run = 8;
    struct Piece {
        const QPointF *points;
        int count;
        bool column; // one of those verticals
    };
    std::vector<Piece> pieces;
    double heights = 0; // of the strokes, as far as they are in view, each squared, with the view's as the unit
    for (const QPolygonF &line : lines) {
        int start = 0;
        auto stroke = [&](int end) {
            if (end > start) {
                const Piece piece{line.constData() + start, end - start + 1, false};
                const auto [high, low] = std::minmax_element(piece.points, piece.points + piece.count,
                                                            [](const QPointF &a, const QPointF &b) { return a.y() < b.y(); });
                const double top = std::max(high->y(), 0.), bottom = std::min(low->y(), size.height());
                // Near a pole much of a branch is above or below the view.
                if (top - width < bottom + width)
                    pieces.push_back(piece);
                heights += std::pow(std::max(bottom - top, 0.) / size.height(), 2);
            }
            start = end;
        };
        for (int i = 1; i < line.size(); ++i) {
            const QPointF &from = line.at(i - 1), &to = line.at(i);
            if (from.x() == to.x() && std::abs(from.y() - to.y()) > 2 * width) {
                stroke(i - 1);
                pieces.push_back({&from, 2, true});
                start = i;
            } else if (i - start == run) {
                stroke(i);
            }
        }
        stroke(int(line.size()) - 1);
    }

    // QPainter is quick enough for a curve that crosses the view a few times,
    // and what it draws of one is what everything else is held up against.
    const QTransform transform = painter.deviceTransform();
    std::optional<SteepStroker> steep;
    if (heights > 6 && painter.paintEngine()->type() == QPaintEngine::Raster && transform.type() <= QTransform::TxScale) {
        // Wide enough for the ends of the curve, a few pixels out of view.
        steep.emplace(painter.pen(), transform, transform.mapRect(QRectF(-6, 0, size.width() + 12, size.height())).toAlignedRect());
        if (!steep->isValid())
            steep.reset();
    }
    auto hidden = [&](const QPointF &a, const QPointF &b) {
        return std::max(a.y(), b.y()) < -width || std::min(a.y(), b.y()) > size.height() + width;
    };
    for (const Piece &piece : pieces) {
        const QPointF *first = piece.points, *last = first + piece.count - 1;
        if (piece.column) {
            painter.setRenderHint(QPainter::Antialiasing, false);
            painter.fillRect(QRectF(first->x() - .5, std::min(first->y(), last->y()), 1, std::abs(first->y() - last->y())), curve.color);
            painter.setRenderHint(QPainter::Antialiasing);
        } else if (steep) {
            while (last - first > 1 && hidden(first[0], first[1]))
                ++first;
            while (last - first > 1 && hidden(last[-1], last[0]))
                --last;
            steep->stroke(first, int(last - first) + 1);
        } else {
            painter.drawPolyline(first, piece.count);
        }
    }
    if (steep)
        steep->paint(painter, curve.color);
}

// ---- The read-out

// What is being read, and how it is put into words.
struct Reading {
    QColor color;
    QPointF point; // on the curve, perhaps above or below the view
    bool visible;  // whether that is in the view
    QString x, y;
    double numbers; // the room kept for either number, sign and all
};

// Digits differ in width in most fonts, and the numbers would tremble as they
// change. Each gets the width of the widest, and anything else its own.
class DigitCells {
public:
    DigitCells(const QFontMetricsF &metrics, const QLocale &locale) : m_metrics(metrics), m_minus(locale.negativeSign()) {
        for (int digit = 0; digit < 10; ++digit)
            m_cell = std::max(m_cell, metrics.horizontalAdvance(locale.toString(digit)));
        m_sign = metrics.horizontalAdvance(m_minus);
    }
    // The sign has a place of its own, which stays empty without one, so that a
    // number passing zero doesn't step aside.
    double width(const QString &number) const {
        double x = m_sign;
        walk(number, [&](const QString &, double width) { x += width; });
        return x;
    }
    void paint(QPainter &painter, const QPointF &baseline, const QString &number) const {
        if (number.startsWith(m_minus))
            painter.drawText(baseline, m_minus);
        double x = baseline.x() + m_sign;
        walk(number, [&](const QString &part, double width) {
            painter.drawText(QPointF(x + (width - m_metrics.horizontalAdvance(part)) / 2, baseline.y()), part);
            x += width;
        });
    }

private:
    template<typename Visit> void walk(const QString &number, Visit visit) const {
        QString rest;
        const auto finish = [&] {
            if (!rest.isEmpty())
                visit(rest, m_metrics.horizontalAdvance(rest));
            rest.clear();
        };
        for (const QChar c : number.startsWith(m_minus) ? number.mid(m_minus.size()) : number) {
            if (c.isDigit() && c.decompositionTag() == QChar::NoDecomposition) { // not a superscript
                finish();
                visit(c, m_cell);
            } else {
                rest += c;
            }
        }
        finish();
    }

    const QFontMetricsF &m_metrics;
    QString m_minus;
    double m_cell = 0, m_sign = 0;
};

// The smallest and the largest values that matter to how long a number can be.
struct Extent {
    double least, most;
};

// Of a function in the view. What two neighboring pixels both reach counts, and
// what one of them happens to hit does not: right beside a pole or a zero that can
// be anything, and something else with every step of a pan.
Extent extentOf(const std::function<double(double)> &function, const PlotView &view, const QSizeF &size) {
    Extent extent{(view.yMax - view.yMin) / size.height(), std::max(std::abs(view.yMin), std::abs(view.yMax))};
    double last = std::numeric_limits<double>::quiet_NaN();
    for (int pixel = 0; pixel <= size.width(); ++pixel) {
        const double y = std::abs(function(view.toValue({double(pixel), 0}, size).x()));
        if (std::isfinite(y) && std::isfinite(last)) {
            extent.most = std::max(extent.most, std::min(y, last));
            if (const double larger = std::max(y, last); larger > 0)
                extent.least = std::min(extent.least, larger);
        }
        last = y;
    }
    return extent;
}

// The widest number plotCoordinate() makes of anything in between. It is found by
// trying every length there is, so the box is as wide at one point of the curve
// as at any other.
double widestNumber(const Extent &extent, double unitsPerPixel, const DigitCells &cells, const QLocale &locale) {
    const auto width = [&](int power) {
        return cells.width(plotCoordinate(-8.888888888888888 * std::pow(10., power), unitsPerPixel, locale));
    };
    // The last power of ten is one that eights still fit in a double with.
    const int first = magnitude(extent.least), last = std::min(magnitude(extent.most), 307);
    // Far from one only the exponent changes, and either end has the longest.
    double widest = std::max(width(first), width(last));
    for (int power = std::max(first, -20); power <= std::min(last, 20); ++power)
        widest = std::max(widest, width(power));
    return widest;
}

std::optional<Reading> readTrace(const QSizeF &size, const PlotScene &scene, const DigitCells &cells) {
    const PlotTrace &trace = *scene.trace;
    if (trace.curve < 0 || trace.curve >= scene.curves.size() || !scene.curves.at(trace.curve).function)
        return {};
    const PlotCurve &curve = scene.curves.at(trace.curve);
    const PlotView &view = scene.view;
    const double y = curve.function(trace.x);
    if (!std::isfinite(y) || !(trace.x >= view.xMin && trace.x <= view.xMax))
        return {};

    // A pixel can miss a round x by the last bits of a double, and there a zero
    // comes out as something like 1.7e-15. A y that a step no hand could make
    // changes by as much as its own size is such a zero. One that is truly small,
    // as e^x is far to the left, hardly notices the step.
    const double xPixel = (view.xMax - view.xMin) / size.width();
    const double yPixel = (view.yMax - view.yMin) / size.height();
    if (!(xPixel > 0) || !(yPixel > 0) || std::isinf(xPixel) || std::isinf(yPixel))
        return {}; // no scale to round a number to
    const double dust = std::max(xPixel * 1e-9, std::abs(trace.x) * 1e-15);
    const auto isDust = [&] {
        if (std::abs(y) >= yPixel)
            return false;
        for (const double beside : {curve.function(trace.x - dust), curve.function(trace.x + dust)})
            if (std::isfinite(beside) && std::abs(beside - y) >= std::abs(y))
                return true;
        return false;
    };
    const QPointF point = view.toPixel({trace.x, y}, size);
    return Reading{curve.color, point, point.y() >= 0 && point.y() <= size.height(),
                   plotCoordinate(std::abs(trace.x) < dust ? 0 : trace.x, xPixel, scene.locale),
                   plotCoordinate(isDust() ? 0 : y, yPixel, scene.locale),
                   std::max(widestNumber({xPixel, std::max(std::abs(view.xMin), std::abs(view.xMax))}, xPixel, cells, scene.locale),
                            widestNumber(extentOf(curve.function, view, size), yPixel, cells, scene.locale))};
}

constexpr double readOutMargin = 6;  // between the box and the edges of the view
constexpr double readOutPadding = 8; // inside it
constexpr double readOutDot = 10;    // across
constexpr double readOutGap = 7;     // after the dot, and after the letters

double letterWidth(const QFontMetricsF &metrics) {
    return std::max(metrics.horizontalAdvance('x'), metrics.horizontalAdvance('y'));
}

// All of the box but the numbers.
double readOutFrame(const QFontMetricsF &metrics) {
    return 2 * readOutPadding + readOutDot + 2 * readOutGap + letterWidth(metrics);
}

// How large the numbers are beside the rest of the text. In half a screen the
// longest, those of e^(2x), would not leave the box a corner beside a y axis in
// the middle, so there they are all a little smaller, whichever is being read.
double numberScale(const QSizeF &size, const Reading &reading, const QFontMetricsF &metrics) {
    const double room = size.width() / 2 - readOutMargin - 1 - readOutFrame(metrics);
    return std::clamp(room / reading.numbers, .75, 1.);
}

// Which corner has the box, and exactly where.
//
// The numbers of an axis are kept clear of as a whole, along the full edge: by
// the ones there right now the box would hop each time one came past in a pan.
// Only in a graph so narrow that every corner is on one of the axes do the
// numbers themselves decide.
PlotReadOut placeReadOut(const QSizeF &size, const PlotScene &scene, const Reading &reading, const QFontMetricsF &metrics) {
    const QSizeF extent(std::ceil(readOutFrame(metrics) + reading.numbers * numberScale(size, reading, metrics)),
                        std::ceil(2 * metrics.height() + readOutPadding));
    const auto boxAt = [&](Qt::Corner corner) {
        const bool right = corner == Qt::TopRightCorner || corner == Qt::BottomRightCorner;
        const bool bottom = corner == Qt::BottomLeftCorner || corner == Qt::BottomRightCorner;
        // On half pixels, where a one pixel outline is crisp.
        return QRectF(QPointF(right ? std::floor(size.width() - readOutMargin - extent.width()) - .5 : readOutMargin + .5,
                              bottom ? std::floor(size.height() - readOutMargin - extent.height()) - .5 : readOutMargin + .5),
                      extent);
    };
    // The numbers of the y axis are to the left of it as long as they fit, so
    // with the axis in the middle there is more room on the right.
    static constexpr std::array corners{Qt::TopRightCorner, Qt::TopLeftCorner, Qt::BottomRightCorner, Qt::BottomLeftCorner};

    const Axes axes = axesFor(size, scene, metrics);
    QRectF column;
    for (const PlotLabel &label : layOutLabels(size, scene, {{}, axes.y}, metrics))
        column |= label.rect;
    // There can be a moment without a single number on the x axis, so its row is
    // kept clear by where the axis is, on both sides of it.
    const double axis = std::clamp(scene.view.toPixel({0, 0}, size).y(), 0., size.height());
    const double row = labelGap + metrics.height();
    const auto offAxes = [&](Qt::Corner corner, double room) {
        const QRectF box = boxAt(corner).adjusted(-room, -room, room, room);
        return (column.isEmpty() || box.left() > column.right() || box.right() < column.left())
               && (box.top() > axis + row || box.bottom() < axis - row);
    };
    constexpr double tight = 4, roomy = 12;

    QList<Qt::Corner> open;
    for (const Qt::Corner corner : corners)
        if (offAxes(corner, tight))
            open.append(corner);
    if (open.isEmpty()) {
        const QList<PlotLabel> labels = layOutLabels(size, scene, axes, metrics);
        const auto offLabels = [&](const QRectF &box) {
            const QRectF taken = box.adjusted(-tight, -tight, tight, tight);
            return std::none_of(labels.begin(), labels.end(), [&](const PlotLabel &label) { return label.rect.intersects(taken); });
        };
        for (const Qt::Corner corner : corners)
            if (offLabels(boxAt(corner)))
                open.append(corner);
        // Not even that: down the side, to the first gap between two numbers.
        if (open.isEmpty()) {
            for (const Qt::Corner corner : {Qt::TopRightCorner, Qt::TopLeftCorner}) {
                QRectF best;
                for (const PlotLabel &label : labels) {
                    QRectF box = boxAt(corner);
                    box.moveTop(std::ceil(label.rect.bottom() + tight) + .5);
                    if (box.bottom() + readOutMargin <= size.height() && offLabels(box) && (best.isNull() || box.top() < best.top()))
                        best = box;
                }
                if (!best.isNull())
                    return {best, corner};
            }
            // In a tall font, or with the numbers at their closest, there may be no
            // such gap. Then clearOf() leaves out the ones in the way.
            return {boxAt(corners.front()), corners.front()};
        }
    }

    // The pointer, and the mark on the curve straight above or below it, are what
    // is being looked at, so the box makes way for them. Each move is hard to
    // undo by a tremble: a corner has to be well clear to be moved to, and the box
    // goes back only when the whole side of the graph it left is free again.
    constexpr double reach = 12, clear = 24;
    const auto touches = [&](const QPointF &at, Qt::Corner corner, double by) {
        return boxAt(corner).adjusted(-by, -by, by, by).contains(at);
    };
    const std::optional<QPointF> &pointer = scene.trace->pointer;
    const auto taken = [&](Qt::Corner corner, double by) {
        return (pointer && touches(*pointer, corner, by)) || (reading.visible && touches(reading.point, corner, by));
    };
    const Qt::Corner home = open.front();
    const auto leftHome = [&](const QPointF &at) {
        const QRectF box = boxAt(home);
        return at.x() < box.left() - clear || at.x() > box.right() + clear;
    };
    Qt::Corner corner = home;
    if (const auto held = scene.trace->corner; held && open.contains(*held)) {
        // An axis has to be farther off to go home than to stay there, or the box
        // would flip with every pixel of a pan along the limit.
        const bool free = offAxes(home, roomy) && leftHome(reading.point) && (!pointer || leftHome(*pointer));
        corner = free ? home : *held;
    }
    // On a wave the mark can run up and down past both corners of one side, so it
    // sends the box away from home but no farther.
    if (corner == home ? taken(home, reach) : pointer && touches(*pointer, corner, reach)) {
        for (const Qt::Corner other : std::as_const(open)) {
            if (other != corner && !taken(other, clear)) {
                corner = other;
                break;
            }
        }
    }
    return {boxAt(corner), corner};
}

void paintTrace(QPainter &painter, const QSizeF &size, const PlotScene &scene, const Reading &reading, const QRectF &box,
                const DigitCells &cells, const QFontMetricsF &metrics) {
    const PlotStyle &style = scene.style;
    if (reading.visible) {
        painter.setPen(QPen(style.background, 2));
        painter.setBrush(reading.color);
        painter.drawEllipse(reading.point, 6, 6);
    }

    const double scale = numberScale(size, reading, metrics);
    painter.setPen(QPen(blend(style.background, style.foreground, .3), 1));
    painter.setBrush(blend(style.background, style.foreground, .08));
    const double radius = std::clamp(style.radius, 0, 4);
    if (radius > 0)
        painter.drawRoundedRect(box, radius, radius);
    else
        painter.drawRect(box);

    // The function's color, as in the list. It is y that is the function's.
    const double top = box.top() + readOutPadding / 2, left = box.left() + readOutPadding;
    painter.setPen(Qt::NoPen);
    painter.setBrush(reading.color);
    painter.drawEllipse(QRectF(left, box.center().y() - readOutDot / 2, readOutDot, readOutDot));

    const double letters = left + readOutDot + readOutGap, numbers = letters + letterWidth(metrics) + readOutGap;
    double baseline = top + metrics.ascent();
    for (const auto &[letter, number] : {std::pair(QStringLiteral("x"), reading.x), std::pair(QStringLiteral("y"), reading.y)}) {
        painter.setPen(style.label());
        painter.drawText(QPointF(letters, baseline), letter);
        painter.setPen(style.foreground);
        // Right beside a pole or a zero a single pixel can have a longer number
        // than was allowed for. It is made to fit rather than cut off.
        painter.save();
        painter.translate(numbers, baseline);
        painter.scale(scale * std::min(1., reading.numbers / cells.width(number)), scale);
        cells.paint(painter, {}, number);
        painter.restore();
        baseline += metrics.height();
    }
}

} // namespace

// ---- PlotStyle

// The grid is only there to read a value by, so it stays well behind the axes,
// and those behind the curves.
QColor PlotStyle::minorGrid() const { return blend(background, foreground, .04); }
QColor PlotStyle::majorGrid() const { return blend(background, foreground, .10); }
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

bool PlotView::isWithinResize() const { return drawable(xMin, xMax, resizeLeeway) && drawable(yMin, yMax, resizeLeeway); }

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
    const PlotView view{x - halfWidth, x + halfWidth, y - halfHeight, y + halfHeight};
    // From a size no window has, such as one in a damaged file, the scale means
    // nothing, and keeping it could leave a view with no way back.
    return view.isWithinResize() ? view : *this;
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

    // One line halfway between two numbers is enough to read a value by. More of
    // them turn into a mesh that the curves have to compete with.
    const double first = std::ceil(min / ticks.step * 2 - 1e-6), last = std::floor(max / ticks.step * 2 + 1e-6);
    for (double i = first; i <= last && last - first < 1e5; ++i) {
        if (std::fmod(i, 2) == 0)
            ticks.major.append(multiple(i / 2 * mantissa) + 0.); // adding zero turns -0 into 0
        else
            ticks.minor.append(multiple(i / 2 * mantissa));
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
    if (value == 0)
        return decimal(0, 0, locale);
    // Finer than a tenth of a pixel is only noise as the pointer moves, but a
    // value that is small beside a pixel still has to say what it is, so it
    // keeps three digits of its own.
    const int place = magnitude(unitsPerPixel) - 1, size = magnitude(std::abs(value));
    const int digits = std::max(size - place, 2);
    if (size >= 6 || size < -4)
        return scientific(value, std::min(digits, 6), locale);
    return decimal(value, std::max(0, digits - size), locale);
}

QList<PlotLabel> plotAxisLabels(const QSizeF &size, const PlotScene &scene) {
    const QFontMetricsF metrics(scene.style.font);
    const std::optional<PlotReadOut> readOut = plotReadOut(size, scene);
    return clearOf(readOut ? readOut->box : QRectF(), layOutLabels(size, scene, axesFor(size, scene, metrics), metrics));
}

std::optional<PlotReadOut> plotReadOut(const QSizeF &size, const PlotScene &scene) {
    if (!scene.trace || size.isEmpty())
        return {};
    const QFontMetricsF metrics(scene.style.font);
    const std::optional<Reading> reading = readTrace(size, scene, DigitCells(metrics, scene.locale));
    if (!reading)
        return {};
    return placeReadOut(size, scene, *reading, metrics);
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

    const DigitCells cells(metrics, scene.locale);
    const std::optional<Reading> reading = scene.trace ? readTrace(size, scene, cells) : std::nullopt;
    const QRectF box = reading ? placeReadOut(size, scene, *reading, metrics).box : QRectF();

    // The background goes behind each number so no grid line strikes it out,
    // but under the curves; the number itself goes over them.
    const QList<PlotLabel> labels = clearOf(box, layOutLabels(size, scene, axes, metrics));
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
    if (reading)
        paintTrace(painter, size, scene, *reading, box, cells, metrics);
    painter.restore();
}

QImage renderPlot(const QSize &size, const PlotScene &scene, qreal scale) {
    if (size.isEmpty() || !(scale > 0))
        return {};
    const QSizeF pixels = QSizeF(size) * scale;
    if (pixels.width() > 32767 || pixels.height() > 32767) // as far as QPainter reaches
        return {};
    if (pixels.width() * pixels.height() > maximumPixels)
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
