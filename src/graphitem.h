#pragma once

#include <QQuickPaintedItem>

#include "backend.h"

// The graph in the window. It draws nothing itself: paintPlot() does, the same
// as for an exported image.
class GraphItem : public QQuickPaintedItem {
    Q_OBJECT
    // Not called backend, or `backend: backend` in QML would mean itself.
    Q_PROPERTY(Backend *source READ backend WRITE setBackend NOTIFY backendChanged)
    // Marks the selected function where it passes the pointer. The pointer's
    // place in pixels, so the mark stays under it while the view moves.
    Q_PROPERTY(bool tracing READ tracing WRITE setTracing NOTIFY traceChanged)
    Q_PROPERTY(qreal traceX READ traceX WRITE setTraceX NOTIFY traceChanged)

public:
    explicit GraphItem(QQuickItem *parent = nullptr);

    Backend *backend() const { return m_backend; }
    void setBackend(Backend *backend);
    bool tracing() const { return m_tracing; }
    void setTracing(bool tracing);
    qreal traceX() const { return m_traceX; }
    void setTraceX(qreal x);

    // backend's scene with the trace, as paint() draws it.
    PlotScene scene() const;
    void paint(QPainter *painter) override;

signals:
    void backendChanged();
    void traceChanged();

protected:
    void geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry) override;
    void itemChange(ItemChange change, const ItemChangeData &value) override;

private:
    void tellPixelRatio();

    Backend *m_backend = nullptr;
    bool m_tracing = false;
    qreal m_traceX = 0;
};
