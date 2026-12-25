import QtQuick
import Omaplot // qmllint disable import

// The graph and the pointer on it. It always runs left to right, as math does.
Item {
    id: graph

    signal pressed

    // Clears the read-out off the curves until the pointer moves again.
    function hideReadOut() {
        // qmllint disable
        plot.hideTrace()
        // qmllint enable
    }

    // The type is registered from C++ at run time, where qmllint can't see it.
    // qmllint disable
    GraphItem {
        id: plot
        objectName: "graphItem"
        anchors.fill: parent
        source: backend
        tracing: mouse.containsMouse
        pointer: Qt.point(mouse.mouseX, mouse.mouseY)
    }
    // qmllint enable

    MouseArea {
        id: mouse
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: pressed ? Qt.ClosedHandCursor : Qt.ArrowCursor

        property point last
        // A hand moves the mouse a little as it clicks. Once it has moved more than
        // that the graph catches up, so it is still held where it was pressed.
        readonly property int slack: 4
        property bool dragged: false
        onPressed: event => {
            last = Qt.point(event.x, event.y)
            dragged = false
            graph.pressed()
        }
        onPositionChanged: event => {
            if (!pressed)
                return
            const dx = event.x - last.x, dy = event.y - last.y
            if (!dragged && Math.hypot(dx, dy) < slack)
                return
            dragged = true
            backend.drag(dx, dy)
            last = Qt.point(event.x, event.y)
        }
        onClicked: event => {
            // qmllint disable
            const row = dragged ? -1 : plot.functionAt(Qt.point(event.x, event.y))
            // qmllint enable
            if (row >= 0)
                backend.selected = row
        }
        onWheel: wheel => {
            const angle = wheel.angleDelta
            const held = wheel.modifiers & (Qt.ControlModifier | Qt.ShiftModifier)
            // Fingers never move quite straight, so the larger direction counts.
            if (!held && Math.abs(angle.x) > Math.abs(angle.y)) {
                // As far as the fingers went, or as an arrow key for each notch
                // of a wheel that doesn't say how far that is.
                backend.drag(wheel.pixelDelta.x || angle.x * 50 / 120, 0)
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
