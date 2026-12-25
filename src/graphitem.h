#pragma once

#include <QQuickPaintedItem>

#include <QAbstractAnimation>
#include <QElapsedTimer>
#include <QPersistentModelIndex>
#include <functional>
#include <optional>

#include "backend.h"
#include "curvepick.h"
#include "viewease.h"

// Calls back before every frame for as long as it runs, by whatever clock the
// window draws to.
class FrameTicker : public QAbstractAnimation {
    Q_OBJECT

public:
    explicit FrameTicker(std::function<void()> tick) : m_tick(std::move(tick)) {}
    int duration() const override { return -1; }

protected:
    void updateCurrentTime(int) override { m_tick(); }

private:
    std::function<void()> m_tick;
};

// The graph in the window. It draws nothing itself: paintPlot() does, the same
// as for an exported image.
class GraphItem : public QQuickPaintedItem {
    Q_OBJECT
    // Not called backend, or `backend: backend` in QML would mean itself.
    Q_PROPERTY(Backend *source READ backend WRITE setBackend NOTIFY backendChanged)
    // Marks the curve the pointer is on, or else the selected function where it
    // passes the pointer. The pointer's place in pixels, so the mark stays with it
    // while the view moves, and in one piece: the new x with the old y is a place
    // the pointer never was, perhaps on another curve. Only a pointer that moves
    // chooses a curve: when the view moves instead, the same one is read on.
    Q_PROPERTY(bool tracing READ tracing WRITE setTracing NOTIFY traceChanged)
    Q_PROPERTY(QPointF pointer READ pointer WRITE setPointer NOTIFY traceChanged)

public:
    explicit GraphItem(QQuickItem *parent = nullptr);

    Backend *backend() const { return m_backend; }
    void setBackend(Backend *backend);
    bool tracing() const { return m_tracing; }
    void setTracing(bool tracing);
    QPointF pointer() const { return m_pointer; }
    void setPointer(const QPointF &pointer);

    // The view on screen, which is on its way to the backend's after a key.
    PlotView shownView() const;
    // The row of the function whose curve is drawn here, or -1.
    Q_INVOKABLE int functionAt(const QPointF &point) const;
    // Takes the mark away until the pointer next moves.
    Q_INVOKABLE void hideTrace();

    // Tests bring their own milliseconds, and call advance() to draw a frame.
    void setClock(std::function<qint64()> clock) { m_clock = std::move(clock); }
    void advance();

    // backend's scene as shown right now, with the trace, as paint() draws it.
    PlotScene scene();
    void paint(QPainter *painter) override;

signals:
    void backendChanged();
    void traceChanged();

protected:
    void geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry) override;
    void itemChange(ItemChange change, const ItemChangeData &value) override;

private:
    void tellPixelRatio();
    void followView(bool eased);
    void updateReading();
    QList<CurveHit> hitsAt(const QPointF &point, double reach) const;

    Backend *m_backend = nullptr;
    bool m_tracing = false;
    QPointF m_pointer;
    bool m_traceHidden = false;

    // The curve the pointer is on, and where along the graph it is read, in
    // pixels. Without one it is the selected function, at the pointer.
    struct Reading {
        QPersistentModelIndex function; // follows it when others come and go
        double x = 0;
    };
    std::optional<Reading> m_reading;
    bool m_pointerMoved = false;
    bool m_viewHandled = false;
    std::optional<Qt::Corner> m_corner; // that has the read-out, while there is one

    PlotView m_shown;
    ViewEase m_ease;
    FrameTicker m_ticker;
    QElapsedTimer m_elapsed;
    std::function<qint64()> m_clock;
};
