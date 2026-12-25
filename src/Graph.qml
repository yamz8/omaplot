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
            // Some mice turn a wheel held with a modifier into a sideways one.
            const turned = wheel.angleDelta.y || wheel.angleDelta.x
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
