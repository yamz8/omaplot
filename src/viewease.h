#pragma once

#include <QtGlobal>

#include "plot.h"

// Carries the picture from one view to another when a key makes it jump, so the
// eye can follow. It only knows about time as it is told, in milliseconds.
class ViewEase {
public:
    static constexpr int kDuration = 170;

    // From wherever the picture is, so a new target in the middle of a move
    // continues that move instead of waiting for it.
    void start(const PlotView &from, const PlotView &to, qint64 now);
    // The hand has moved the target, by dragging or with the wheel. The picture
    // moves by as many pixels at once, and what was left to ease is still eased.
    void carry(const PlotView &to);
    void stop() { m_running = false; }

    bool isRunning() const { return m_running; }
    bool isOver(qint64 now) const { return now - m_started >= kDuration; }
    // Exactly the target once it is over.
    PlotView at(qint64 now) const;

    // The view this share of the way, from 0 to 1. Spans change by equal factors
    // in equal steps, and the point that stays in place between the two views
    // stays in place all along, so a zoom looks like one.
    static PlotView between(const PlotView &from, const PlotView &to, double share);

private:
    PlotView m_from, m_to;
    qint64 m_started = 0;
    bool m_running = false;
};
