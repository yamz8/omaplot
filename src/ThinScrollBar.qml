import QtQuick
import QtQuick.Templates as T

// Shows how far down something is, and that there is more of it, for as long
// as there is. Built on the bare template because Material's is a wide grey
// slab that fades away while nothing moves, and so tells nobody to scroll.
T.ScrollBar {
    id: bar

    // The bar can be grabbed a little beside what is drawn of it.
    padding: 2
    implicitWidth: contentItem.implicitWidth + leftPadding + rightPadding
    minimumSize: 0.1
    hoverEnabled: true
    visible: size < 1

    contentItem: Rectangle {
        implicitWidth: 4
        radius: Math.min(2, theme.radius)
        color: Qt.alpha(theme.foreground, bar.pressed ? 0.6 : bar.hovered ? 0.45 : 0.3)
    }
}
