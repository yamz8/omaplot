#include "fit.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

namespace {

struct Range {
    double min, max;
    double span() const { return max - min; }
};

// Room above and below the curves, as a share of what they span.
constexpr double kPadding = .08;
// The share of a curve's values that counts as tail, at each end.
constexpr double kTail = .05;
// A curve can be read while it spans at least this share of what is shown. A
// sine still looks like a wave at about eight pixels in a window; below that
// it is a line.
constexpr double kReadable = 1. / 80;
// How far past an edge, in heights of the view, a curve has to reach before it
// may run off there. Anything nearer is brought in, so that a curve is never
// left with only its peaks sliced off.
constexpr double kClearlyOff = 1;
// The share of the width over which a curve that runs off has to stay in view
// for the eye to follow where it goes. e^x does beside a sine. A wave far
// taller than the view does not: it leaves a row of upright strokes.
constexpr double kFollowed = .015;
// A curve whose middle half of values lies within this share of what is shown
// is mostly a line along an edge, as e^x is when it is shown whole.
constexpr double kHugging = .1;
// The curves that are weighed against each other, from the top of the list. The
// work grows with the cube of their number, and no eye tells this many apart.
constexpr size_t kMostWeighed = 200;
constexpr double kInfinity = std::numeric_limits<double>::infinity();

// Whether this is one value but for rounding, or finer than a view can show.
bool isFlat(const Range &range) {
    const double reach = std::max(std::abs(range.min), std::abs(range.max));
    return range.span() <= std::max(PlotView::minimumSpan, reach * 1e-10);
}

Range padded(const Range &range) {
    if (!isFlat(range))
        return {range.min - kPadding * range.span(), range.max + kPadding * range.span()};
    // Half the constant to each side, or one unit around zero.
    const double value = (range.min + range.max) / 2;
    const double half = std::abs(value) < 1e-8 ? 1 : std::min(std::abs(value) / 2, PlotView::maximumSpan / 4);
    return {value - half, value + half};
}

bool isDrawable(const PlotView &view, const Range &range) {
    const Range y = padded(range);
    return PlotView{view.xMin, view.xMax, y.min, y.max}.isValid();
}

// Follows the curve to its highest point near x, which a sample only comes
// close to. Infinity when it finds no top: a pole, or a jump to a lone value.
double peak(const std::function<double(double)> &function, double x, double step, const PlotView &view, double middle) {
    double top = function(x);
    double width = step;
    for (int round = 0; round < 16; ++round, width /= 4) {
        const double center = x;
        for (int i = -4; i <= 4; ++i) {
            const double at = std::clamp(center + width * i / 4, view.xMin, view.xMax);
            const double y = function(at);
            if (y > top) {
                top = y;
                x = at;
            }
        }
    }
    if (std::isinf(top))
        return kInfinity;
    // Beside a real top the curve is nearly as high; beside a pole it is not.
    double beside = -kInfinity;
    for (const double offset : {-step / 64, step / 64}) {
        const double y = function(std::clamp(x + offset, view.xMin, view.xMax));
        if (!std::isnan(y))
            beside = std::max(beside, y);
    }
    return top - middle > 1.5 * (beside - middle) && top > middle ? kInfinity : top;
}

// A curve that has something to show: its finite values in order of size, the
// share of the width each stands for, and the range that shows it by itself.
struct Shape {
    std::vector<double> values;
    double width;
    Range range;

    double quantile(double share) const { return values[size_t(std::lround(share * double(values.size() - 1)))]; }
    // The share of the width over which the curve is within a range.
    double within(const Range &shown) const {
        return width * double(std::upper_bound(values.begin(), values.end(), shown.max)
                              - std::lower_bound(values.begin(), values.end(), shown.min));
    }
};

// What to show of one curve, or nothing when none of it can be drawn.
std::optional<Shape> curveShape(const std::function<double(double)> &function, const PlotView &view, int samples) {
    const double step = (view.xMax - view.xMin) / samples;
    Shape shape{{}, 1. / samples, {}};
    std::vector<double> &values = shape.values;
    values.reserve(samples);
    double lowestX = 0, highestX = 0;
    Range sampled{kInfinity, -kInfinity};
    for (int i = 0; i < samples; ++i) {
        const double x = view.xMin + (i + .5) * step;
        const double y = function(x);
        if (!std::isfinite(y))
            continue;
        values.push_back(y);
        if (y < sampled.min) {
            sampled.min = y;
            lowestX = x;
        }
        if (y > sampled.max) {
            sampled.max = y;
            highestX = x;
        }
    }
    if (values.empty())
        return {};
    std::sort(values.begin(), values.end());
    auto quantile = [&](double share) { return shape.quantile(share); };

    const double middle = quantile(.5);
    const double low = quantile(kTail), high = quantile(1 - kTail);
    const double beyond = (high - low) / 2;
    Range range{-peak([&](double x) { return -function(x); }, lowestX, step, view, -middle),
                peak(function, highestX, step, view, middle)};
    if (std::isinf(range.min))
        range.min = std::max(sampled.min, low - beyond);
    if (std::isinf(range.max))
        range.max = std::min(sampled.max, high + beyond);

    // Too tall for any view (e^x far to the right): the middle part that isn't.
    for (double tail = kTail; !isDrawable(view, range); tail += kTail) {
        if (tail > .5)
            return {};
        range = {quantile(tail), quantile(1 - tail)};
    }
    shape.range = range;
    return shape;
}

// The range with every edge moved out to the curves that end just beyond it.
Range settled(Range range, const std::vector<Shape> &shapes, const PlotView &view) {
    for (bool moved = true; moved;) {
        moved = false;
        for (const Shape &shape : shapes) {
            const Range shown = padded(range);
            const double enough = kClearlyOff * shown.span();
            Range wider = range;
            if (shape.range.min < range.min && shape.range.min > shown.min - enough)
                wider.min = shape.range.min;
            if (shape.range.max > range.max && shape.range.max < shown.max + enough)
                wider.max = shape.range.max;
            if ((wider.min < range.min || wider.max > range.max) && isDrawable(view, wider)) {
                range = wider;
                moved = true;
            }
        }
    }
    return range;
}

// How well a range serves the curves: by each member in turn, first the balance.
struct Merit {
    int balance = 0; // the curves that can be read, less those that are flattened or lost
    int shapely = 0; // the curves that can be read and are more than a line along an edge
    int whole = 0;   // the curves shown whole, readable or not
    double reach = 0, span = 0;

    bool isBetterThan(const Merit &other) const {
        return std::make_tuple(-balance, -shapely, -whole, reach, -span)
               < std::make_tuple(-other.balance, -other.shapely, -other.whole, other.reach, -other.span);
    }
};

Merit merit(const Range &range, const std::vector<Shape> &shapes) {
    Merit merit;
    merit.reach = std::max(std::abs(range.min), std::abs(range.max));
    merit.span = range.span();
    for (const Shape &shape : shapes) {
        const double least = kReadable * range.span();
        if (shape.range.min < range.min || shape.range.max > range.max) {
            if (shape.within(padded(range)) < kFollowed)
                --merit.balance;
            continue;
        }
        ++merit.whole;
        if (isFlat(shape.range)) {
            // A constant has no shape to lose, so it is never flattened, but
            // on top of the x axis it doesn't count as read either.
            const bool readable = shape.range.max == 0 || std::abs(shape.range.max) >= least;
            merit.balance += readable;
            merit.shapely += readable;
            continue;
        }
        if (shape.range.span() < least) {
            --merit.balance;
            continue;
        }
        ++merit.balance;
        merit.shapely += shape.quantile(.75) - shape.quantile(.25) >= kHugging * range.span();
    }
    return merit;
}

// Whether both ends of a range are there for a reason: a curve that is shown
// whole ends there, or one that lies beyond begins there and so comes into
// view. The far end of a curve that runs off at the other side is not a
// reason: it would stretch the view for a curve that isn't shown.
bool isEarned(const Range &range, const std::vector<Shape> &shapes) {
    bool low = false, high = false;
    for (const Shape &shape : shapes) {
        const bool whole = shape.range.min >= range.min && shape.range.max <= range.max;
        low = low || shape.range.max == range.min || (whole && shape.range.min == range.min);
        high = high || shape.range.min == range.max || (whole && shape.range.max == range.max);
    }
    return low && high;
}

// The range that lets the most curves be read. Only ranges that begin and end
// where some curve does are worth trying.
Range bestRange(const std::vector<Shape> &shapes, const PlotView &view) {
    std::vector<double> ends;
    for (const Shape &shape : shapes) {
        ends.push_back(shape.range.min);
        ends.push_back(shape.range.max);
    }
    std::sort(ends.begin(), ends.end());
    ends.erase(std::unique(ends.begin(), ends.end()), ends.end());

    std::set<std::pair<double, double>> tried;
    std::optional<Range> best;
    Merit bestMerit;
    for (size_t low = 0; low < ends.size(); ++low)
        for (size_t high = low; high < ends.size(); ++high) {
            const Range earned{ends[low], ends[high]};
            if (!isDrawable(view, earned) || !isEarned(earned, shapes))
                continue;
            const Range range = settled(earned, shapes, view);
            if (!tried.insert({range.min, range.max}).second)
                continue;
            const Merit found = merit(range, shapes);
            if (!best || found.isBetterThan(bestMerit)) {
                best = range;
                bestMerit = found;
            }
        }
    return *best; // every curve's own range is drawable, so one was found
}

} // namespace

PlotView fitView(const PlotView &view, const QList<PlotCurve> &curves, const QSizeF &size) {
    PlotView fitted = view;
    if (!fitted.isValid()) {
        const PlotView initial = PlotView::initial(size);
        const PlotView fallback = initial.isValid() ? initial : PlotView();
        fitted.yMin = fallback.yMin;
        fitted.yMax = fallback.yMax;
        if (!fitted.isValid())
            fitted = fallback;
    }

    const int samples = 2 * int(std::clamp(size.width(), 200., 4000.));
    std::vector<Shape> shapes;
    for (const PlotCurve &curve : curves) {
        if (shapes.size() == kMostWeighed)
            break;
        if (!curve.function)
            continue;
        if (auto shape = curveShape(curve.function, fitted, samples))
            shapes.push_back(std::move(*shape));
    }
    if (!shapes.empty()) {
        const Range y = padded(bestRange(shapes, fitted));
        fitted.yMin = y.min;
        fitted.yMax = y.max;
    }
    return fitted;
}
