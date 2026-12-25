#pragma once

#include <QList>
#include <QPointF>
#include <QSizeF>

#include <functional>
#include <optional>

#include "plot.h"

// Which curve the pointer is on.

struct CurveHit {
    int row = -1;        // the function's place in the list
    double distance = 0; // from the pointer to the drawn curve, in pixels
    double x = 0;        // where on the graph that nearest point is, in pixels
};

// How near the pointer has to be to be on a curve.
constexpr double kCurveReach = 8;
// Once on a curve, the pointer stays on it a little farther out, and until
// another one is nearer by more than a trembling hand makes up for. Otherwise
// the read-out would flicker at the edge of the reach and where curves cross.
constexpr double kCurveHold = 12;
constexpr double kCurveLead = 3;

// The nearest point of the curve as it is drawn, or nothing within reach.
std::optional<CurveHit> hitCurve(int row, const std::function<double(double)> &function, const PlotView &view,
                                 const QSizeF &size, const QPointF &pointer, double reach);

// The one a click means: the nearest within kCurveReach. Of two that lie on top
// of each other it is the preferred one, which is drawn over the other.
std::optional<CurveHit> nearestCurve(const QList<CurveHit> &hits, int preferred);

// The one to read off, given the row read until now, or -1. Wants the hits
// within kCurveHold.
std::optional<CurveHit> steadyCurve(const QList<CurveHit> &hits, int preferred, int current);
