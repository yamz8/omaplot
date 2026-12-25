#include "viewease.h"

#include <QEasingCurve>

#include <cmath>

namespace {

void interpolate(double &min, double &max, double toMin, double toMax, double share) {
    // With both edges moving by the same portion of their way, the point that
    // the two views have in the same place never moves. The portion is the one
    // that makes the span grow or shrink steadily, by factors.
    const double growth = std::log((toMax - toMin) / (max - min));
    const double portion = std::abs(growth) < 1e-9 ? share : std::expm1(share * growth) / std::expm1(growth);
    min += (toMin - min) * portion;
    max += (toMax - max) * portion;
}

// Moves a range the way another one went, as seen in pixels.
void follow(double &min, double &max, double oldMin, double oldMax, double newMin, double newMax) {
    const double span = max - min, oldSpan = oldMax - oldMin;
    max = min + (newMax - oldMin) / oldSpan * span;
    min += (newMin - oldMin) / oldSpan * span;
}

} // namespace

void ViewEase::start(const PlotView &from, const PlotView &to, qint64 now) {
    m_from = from;
    m_to = to;
    m_started = now;
    m_running = true;
}

void ViewEase::carry(const PlotView &to) {
    follow(m_from.xMin, m_from.xMax, m_to.xMin, m_to.xMax, to.xMin, to.xMax);
    follow(m_from.yMin, m_from.yMax, m_to.yMin, m_to.yMax, to.yMin, to.yMax);
    m_to = to;
}

PlotView ViewEase::at(qint64 now) const {
    if (isOver(now))
        return m_to;
    static const QEasingCurve easeOut(QEasingCurve::OutCubic);
    const PlotView view = between(m_from, m_to, easeOut.valueForProgress(double(now - m_started) / kDuration));
    // At the limits of what can be drawn, carrying may go a little too far.
    return view.isValid() ? view : m_to;
}

PlotView ViewEase::between(const PlotView &from, const PlotView &to, double share) {
    PlotView view = from;
    interpolate(view.xMin, view.xMax, to.xMin, to.xMax, share);
    interpolate(view.yMin, view.yMax, to.yMin, to.yMax, share);
    return view;
}
