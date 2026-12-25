#include "graphitem.h"

#include <QQuickWindow>

GraphItem::GraphItem(QQuickItem *parent)
    : QQuickPaintedItem(parent), m_ticker([this] { advance(); }), m_clock([this] { return m_elapsed.elapsed(); }) {
    setOpaquePainting(true);
    m_elapsed.start();
}

void GraphItem::setBackend(Backend *backend) {
    if (backend == m_backend)
        return;
    if (m_backend)
        disconnect(m_backend, nullptr, this, nullptr);
    m_backend = backend;
    m_reading.reset();
    m_pointerMoved = true;
    m_ease.stop();
    m_ticker.stop();
    if (m_backend) {
        m_shown = m_backend->view();
        connect(m_backend, &Backend::viewChanged, this, &GraphItem::followView);
        connect(m_backend, &Backend::graphChanged, this, [this] { update(); });
        // QML owns this item and not the backend, so either can go first.
        connect(m_backend, &QObject::destroyed, this, [this] { m_backend = nullptr; });
        m_backend->setGraphSize(size());
        tellPixelRatio();
    }
    emit backendChanged();
    update();
}

void GraphItem::setTracing(bool tracing) {
    if (tracing == m_tracing)
        return;
    m_tracing = tracing;
    emit traceChanged();
    update();
}

void GraphItem::setPointer(const QPointF &pointer) {
    if (pointer == m_pointer)
        return;
    m_pointer = pointer;
    m_pointerMoved = true;
    m_traceHidden = false;
    emit traceChanged();
    if (m_tracing)
        update();
}

void GraphItem::hideTrace() {
    m_traceHidden = true;
    update();
}

// ---- Moving to a new view

PlotView GraphItem::shownView() const { return m_ease.isRunning() || !m_backend ? m_shown : m_backend->view(); }

void GraphItem::followView(bool eased) {
    const qint64 now = m_clock();
    const PlotView &target = m_backend->view();
    if (eased) {
        m_ease.start(m_ease.isRunning() ? m_ease.at(now) : m_shown, target, now);
        m_shown = m_ease.at(now);
        m_ticker.start();
    } else if (m_ease.isRunning()) {
        m_ease.carry(target);
        m_shown = m_ease.at(now);
    } else {
        m_shown = target;
    }
    if (!eased)
        m_viewHandled = true;
}

// Goes by the time that has passed, so a graph that is slow to paint skips
// frames instead of arriving late.
void GraphItem::advance() {
    if (!m_ease.isRunning())
        return;
    const qint64 now = m_clock();
    m_shown = m_ease.at(now);
    if (m_ease.isOver(now)) {
        m_ease.stop();
        m_ticker.stop();
    }
    update();
}

// ---- The curve under the pointer

QList<CurveHit> GraphItem::hitsAt(const QPointF &point, double reach) const {
    QList<CurveHit> hits;
    if (!m_backend)
        return hits;
    const PlotView view = shownView();
    const auto &functions = m_backend->functions()->functions();
    for (int row = 0; row < functions.size(); ++row) {
        const auto &function = functions.at(row);
        if (!function.visible || !function.expression.isValid())
            continue;
        const auto evaluate = [&](double x) { return function.expression.evaluate(x); };
        if (const auto hit = hitCurve(row, evaluate, view, size(), point, reach))
            hits.append(*hit);
    }
    return hits;
}

int GraphItem::functionAt(const QPointF &point) const {
    const auto hit = nearestCurve(hitsAt(point, kCurveReach), m_backend ? m_backend->selected() : -1);
    return hit ? hit->row : -1;
}

// Waits until the graph is drawn, because a drag moves the pointer first and the
// view after it: in between, the curve that is held seems to have been left.
void GraphItem::updateReading() {
    if (!m_tracing || !m_backend)
        return;
    const int row = m_reading ? m_reading->function.row() : -1;
    const bool gone = m_reading && m_backend->curveOf(row) < 0;
    if (m_pointerMoved || gone) {
        // On a curve the mark goes to its nearest point. Straight above or below
        // the pointer it would be far away on a steep one, or not there at all.
        const auto hit = steadyCurve(hitsAt(m_pointer, kCurveHold), m_backend->selected(), row);
        m_reading.reset();
        if (hit)
            m_reading = Reading{m_backend->functions()->index(hit->row), hit->x};
    } else if (m_reading && m_viewHandled) {
        // A wheel turned over a curve moves the nearest point a little.
        m_reading->x = m_pointer.x();
        for (const CurveHit &hit : hitsAt(m_pointer, kCurveHold))
            if (hit.row == row)
                m_reading->x = hit.x;
    }
    m_pointerMoved = m_viewHandled = false;
}

PlotScene GraphItem::scene() {
    updateReading();
    PlotScene scene = m_backend->scene();
    scene.view = shownView();
    const int curve = m_reading ? m_backend->curveOf(m_reading->function.row()) : m_backend->selectedCurve();
    if (!m_tracing || m_traceHidden || curve < 0) {
        m_corner.reset();
        return scene;
    }
    const double x = scene.view.toValue({m_reading ? m_reading->x : m_pointer.x(), 0}, size()).x();
    scene.trace = PlotTrace{curve, x, m_pointer, m_corner};
    // Where the function has no value there is no box, but it comes back where it was.
    if (const auto readOut = plotReadOut(size(), scene))
        scene.trace->corner = m_corner = readOut->corner;
    return scene;
}

void GraphItem::paint(QPainter *painter) {
    if (m_backend && !size().isEmpty())
        paintPlot(*painter, size(), scene());
}

void GraphItem::geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry) {
    QQuickPaintedItem::geometryChange(newGeometry, oldGeometry);
    if (m_backend)
        m_backend->setGraphSize(newGeometry.size());
}

void GraphItem::itemChange(ItemChange change, const ItemChangeData &value) {
    QQuickPaintedItem::itemChange(change, value);
    if (change == ItemSceneChange || change == ItemDevicePixelRatioHasChanged) {
        tellPixelRatio();
        update();
    }
}

void GraphItem::tellPixelRatio() {
    if (m_backend && window())
        m_backend->setPixelRatio(window()->effectiveDevicePixelRatio());
}
