import QtQuick
import Omaplot // qmllint disable import

// The graph and the pointer on it. It always runs left to right, as math does.
Item {
    id: graph

    signal pressed

    // The type is registered from C++ at run time, where qmllint can't see it.
    // qmllint disable
    GraphItem {
        objectName: "graphItem"
        anchors.fill: parent
        source: backend
        tracing: pointer.containsMouse
        traceX: pointer.mouseX
    }
    // qmllint enable

    MouseArea {
        id: pointer
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: pressed ? Qt.ClosedHandCursor : Qt.ArrowCursor

        property point last
        onPressed: mouse => {
            last = Qt.point(mouse.x, mouse.y)
            graph.pressed()
        }
        onPositionChanged: mouse => {
            if (!pointer.pressed)
                return
            backend.pan(mouse.x - last.x, mouse.y - last.y)
            last = Qt.point(mouse.x, mouse.y)
        }
        onWheel: wheel => {
            const angle = wheel.angleDelta
            const held = wheel.modifiers & (Qt.ControlModifier | Qt.ShiftModifier)
            // Fingers never move quite straight, so the larger direction counts.
            if (!held && Math.abs(angle.x) > Math.abs(angle.y)) {
                // As far as the fingers went, or as an arrow key for each notch
                // of a wheel that doesn't say how far that is.
                backend.pan(wheel.pixelDelta.x || angle.x * 50 / 120, 0)
                return
            }
            // Qt leaves the direction alone when Shift or Ctrl is held, but some
            // mice turn it sideways themselves, so then either one zooms.
            const turned = angle.y || (held ? angle.x : 0)
            // A touchpad also reports that the fingers came down or let go.
            if (!turned)
                return
            const across = !(wheel.modifiers & Qt.ControlModifier)
            const upright = !(wheel.modifiers & Qt.ShiftModifier)
            // Both keys together ask for nothing in particular.
            backend.zoomAt(Math.pow(2, turned / 480), wheel.x, wheel.y,
                           across || !upright, upright || !across)
        }
    }

    PinchHandler {
        target: null
        onScaleChanged: delta => backend.zoomAt(delta, centroid.position.x, centroid.position.y)
    }
}
