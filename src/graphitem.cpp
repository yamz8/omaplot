#include "graphitem.h"

#include <QQuickWindow>

GraphItem::GraphItem(QQuickItem *parent) : QQuickPaintedItem(parent) { setOpaquePainting(true); }

void GraphItem::setBackend(Backend *backend) {
    if (backend == m_backend)
        return;
    if (m_backend)
        disconnect(m_backend, nullptr, this, nullptr);
    m_backend = backend;
    if (m_backend) {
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

void GraphItem::setTraceX(qreal x) {
    if (x == m_traceX)
        return;
    m_traceX = x;
    emit traceChanged();
    if (m_tracing)
        update();
}

PlotScene GraphItem::scene() const {
    PlotScene scene = m_backend->scene();
    const int curve = m_backend->selectedCurve();
    if (m_tracing && curve >= 0)
        scene.trace = PlotTrace{curve, scene.view.toValue({m_traceX, 0}, size()).x()};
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
