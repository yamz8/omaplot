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
    m_near.reset();
    m_ease.stop();
    m_ticker.stop();
    if (m_backend) {
        m_shown = m_backend->view();
        connect(m_backend, &Backend::viewChanged, this, &GraphItem::followView);
        connect(m_backend, &Backend::graphChanged, this, &GraphItem::refresh);
        // QML owns this item and not the backend, so either can go first.
        connect(m_backend, &QObject::destroyed, this, [this] { m_backend = nullptr; });
        m_backend->setGraphSize(size());
        tellPixelRatio();
    }
    emit backendChanged();
    refresh();
}

void GraphItem::setTracing(bool tracing) {
    if (tracing == m_tracing)
        return;
    m_tracing = tracing;
    emit traceChanged();
    refresh();
}

void GraphItem::setPointer(const QPointF &pointer) {
    if (pointer == m_pointer)
        return;
    m_pointer = pointer;
    emit traceChanged();
    if (m_tracing)
        refresh();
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
    refresh();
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

// Something on screen has changed, and with it perhaps what is under the pointer.
void GraphItem::refresh() {
    if (m_tracing && m_backend)
        m_near = steadyCurve(hitsAt(m_pointer, kCurveHold), m_backend->selected(), m_near ? m_near->row : -1);
    else
        m_near.reset();
    update();
}

PlotScene GraphItem::scene() const {
    PlotScene scene = m_backend->scene();
    scene.view = shownView();
    // On a curve the mark goes to its nearest point. Straight above or below the
    // pointer it would be far away on a steep one, or not there at all.
    const int curve = m_near ? m_backend->curveOf(m_near->row) : m_backend->selectedCurve();
    if (m_tracing && curve >= 0)
        scene.trace = PlotTrace{curve, scene.view.toValue({m_near ? m_near->x : m_pointer.x(), 0}, size()).x()};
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
