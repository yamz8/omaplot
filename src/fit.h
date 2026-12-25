#pragma once

#include <QList>
#include <QSizeF>

#include "plot.h"

// The view with its y range fitted so that as many of the curves as possible
// can be read across its x range.
//
// Curves of comparable size are all shown whole, peaks included. One that
// dwarfs the others (e^x beside sin x) would flatten them onto the axis, so it
// runs off the edge instead; and one that is tiny beside most of the others is
// flattened rather than the others lost. When neither choice lets more curves
// be read, the one that shows more of them whole wins. A curve either fits or
// leaves by at least the height of the view: it never has just its peaks cut
// off, except at the limit of what a view can span at all.
//
// A curve alone is shown whole, however steep. One that runs off to infinity
// (1/x, tan x) shows its body, so its tails don't flatten everything else.
// Curves that are all one constant get a band around it.
//
// The answer depends only on the x range, the curves, and the size, not on
// the y range or the order of the curves, so fitting again changes nothing.
// The y range stays as given when nothing finite is in view, and the result
// can always be drawn: a view that isn't valid to begin with is replaced by a
// valid one.
PlotView fitView(const PlotView &view, const QList<PlotCurve> &curves, const QSizeF &size);
