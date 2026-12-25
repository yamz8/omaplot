#include "fit.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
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

// What to show of one curve, or nothing when none of it can be drawn.
std::optional<Range> curveRange(const std::function<double(double)> &function, const PlotView &view, int samples) {
    const double step = (view.xMax - view.xMin) / samples;
    std::vector<double> values;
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
    auto quantile = [&](double share) { return values[size_t(std::lround(share * double(values.size() - 1)))]; };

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
    return range;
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
    std::optional<Range> all;
    for (const PlotCurve &curve : curves) {
        if (!curve.function)
            continue;
        const auto range = curveRange(curve.function, fitted, samples);
        if (!range)
            continue;
        const Range both = all ? Range{std::min(all->min, range->min), std::max(all->max, range->max)} : *range;
        // One too far from those before it to share a view is left out.
        if (isDrawable(fitted, both))
            all = both;
    }
    if (all) {
        const Range y = padded(*all);
        fitted.yMin = y.min;
        fitted.yMax = y.max;
    }
    return fitted;
}
