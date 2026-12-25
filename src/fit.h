#pragma once

#include <QList>
#include <QSizeF>

#include "plot.h"

// The view with its y range fitted to what the curves do across its x range.
// A bounded curve is shown whole, peaks included. One that runs off to infinity
// (1/x, tan x) shows its body instead, so its tails don't flatten everything
// else. Curves that are all one constant get a band around it. The y range
// stays as given when nothing finite is in view, and the result can always be
// drawn: a view that isn't valid to begin with is replaced by a valid one.
PlotView fitView(const PlotView &view, const QList<PlotCurve> &curves, const QSizeF &size);
