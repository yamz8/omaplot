#include "curvepick.h"

#include <algorithm>
#include <cmath>

std::optional<CurveHit> hitCurve(int row, const std::function<double(double)> &function, const PlotView &view,
                                 const QSizeF &size, const QPointF &pointer, double reach) {
    if (size.isEmpty())
        return {};
    // Only the strip of the graph around the pointer matters, which keeps this
    // cheap enough for every move of the mouse. Its edges are on whole pixels,
    // where the drawn curve is sampled too.
    const double left = std::max(0., std::floor(pointer.x() - reach));
    const double right = std::min(size.width(), std::ceil(pointer.x() + reach));
    if (!(right > left))
        return {};
    PlotView strip = view;
    strip.xMin = view.toValue({left, 0}, size).x();
    strip.xMax = view.toValue({right, 0}, size).x();

    const QPointF at = pointer - QPointF(left, 0);
    double nearest = reach;
    std::optional<CurveHit> hit;
    for (const QPolygonF &line : sampleCurve(function, strip, {right - left, size.height()})) {
        for (int i = 1; i < line.size(); ++i) {
            const QPointF from = line.at(i - 1), along = line.at(i) - from;
            const double length = QPointF::dotProduct(along, along);
            const double part = length > 0 ? std::clamp(QPointF::dotProduct(at - from, along) / length, 0., 1.) : 0;
            const QPointF point = from + along * part;
            const double distance = std::hypot(point.x() - at.x(), point.y() - at.y());
            if (distance <= nearest) {
                nearest = distance;
                hit = CurveHit{row, distance, std::clamp(left + point.x(), 0., size.width())};
            }
        }
    }
    return hit;
}

std::optional<CurveHit> nearestCurve(const QList<CurveHit> &hits, int preferred) {
    std::optional<CurveHit> nearest;
    for (const CurveHit &hit : hits) {
        if (hit.distance > kCurveReach)
            continue;
        if (!nearest || hit.distance < nearest->distance || (hit.distance == nearest->distance && hit.row == preferred))
            nearest = hit;
    }
    return nearest;
}

std::optional<CurveHit> steadyCurve(const QList<CurveHit> &hits, int preferred, int current) {
    const std::optional<CurveHit> nearest = nearestCurve(hits, preferred);
    for (const CurveHit &hit : hits)
        if (hit.row == current && hit.distance <= kCurveHold && !(nearest && nearest->distance < hit.distance - kCurveLead))
            return hit;
    return nearest;
}
