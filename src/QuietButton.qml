import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// A button that is only its caption until the pointer is on it. It never takes
// the keyboard, so a click leaves the cursor where it was.
AbstractButton {
    id: button

    // The key that does the same, shown after the caption.
    property string key: ""
    // The one the keyboard is on, among several.
    property bool highlighted: false

    focusPolicy: Qt.NoFocus
    hoverEnabled: true
    padding: 8
    leftPadding: 10
    rightPadding: 10
    font.pixelSize: 14

    background: Rectangle {
        radius: theme.radius
        color: button.highlighted ? theme.colors.selection : "transparent"

        Rectangle {
            anchors.fill: parent
            radius: theme.radius
            color: Qt.alpha(theme.foreground, button.down ? 0.18 : button.hovered ? 0.1 : 0)
        }
    }
    contentItem: RowLayout {
        spacing: 8

        Label {
            Layout.fillWidth: true
            text: button.text
            horizontalAlignment: Text.AlignLeft
            font: button.font
            elide: Text.ElideRight
        }
        Label {
            visible: button.key !== ""
            text: button.key
            font: button.font
            color: Qt.alpha(theme.foreground, 0.7)
        }
    }
}
