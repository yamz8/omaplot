import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// What went wrong, or a word that it went well, over the bottom of the graph.
// It never takes the keyboard.
Rectangle {
    id: notice

    property real maximumWidth: 480

    visible: backend.message !== ""
    width: Math.min(maximumWidth, Math.ceil(label.implicitWidth) + close.implicitWidth + 28)
    height: content.implicitHeight + 12
    radius: theme.radius
    color: theme.background
    border.width: 1
    border.color: backend.messageIsError ? theme.colors.red : Qt.alpha(theme.foreground, 0.3)

    // A click on it isn't one on the graph beneath.
    MouseArea { anchors.fill: parent }

    RowLayout {
        id: content
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        anchors.leftMargin: 14
        anchors.rightMargin: 6
        spacing: 8

        Label {
            id: label
            objectName: "message"
            Layout.fillWidth: true
            text: backend.message
            horizontalAlignment: Text.AlignLeft
            wrapMode: Text.Wrap
            font.pixelSize: 14
        }
        QuietButton {
            id: close
            objectName: "dismiss"
            text: "\u00d7"
            font.pixelSize: 18
            topPadding: 4
            bottomPadding: 4
            Accessible.name: qsTr("Dismiss")
            onClicked: backend.dismissMessage()
        }
    }
}
