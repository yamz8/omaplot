import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// What an empty list says: that a function can simply be typed, and a few to
// start from.
ColumnLayout {
    id: invitation

    signal picked(string text)
    // The first line was clicked, where the field is about to be.
    signal begun

    // Each fills the first view, and shows another part of what can be typed.
    readonly property list<string> examples: ["4 sin(x) / x", "x^2 / 4 - 6", "sqrt(49 - x^2)", "|x| / 2 + sin(x)"]
    // The one Return picks.
    property int current: 0

    function step(by) { current = (current + by + examples.length) % examples.length }
    function pick() { picked(examples[current]) }

    // The next time the list is empty starts over.
    onVisibleChanged: if (visible) current = 0

    spacing: 0

    // In line with the captions of the buttons below.
    Label {
        objectName: "invitationTitle"
        Layout.fillWidth: true
        Layout.leftMargin: 10
        Layout.rightMargin: 10
        horizontalAlignment: Text.AlignLeft
        wrapMode: Text.Wrap
        text: qsTr("Type a function to graph it")
        font.pixelSize: 16

        MouseArea {
            anchors.fill: parent
            cursorShape: Qt.IBeamCursor
            onClicked: invitation.begun()
        }
    }
    Label {
        Layout.fillWidth: true
        Layout.leftMargin: 10
        Layout.rightMargin: 10
        Layout.topMargin: 4
        Layout.bottomMargin: 8
        horizontalAlignment: Text.AlignLeft
        wrapMode: Text.Wrap
        text: qsTr("Or start from an example")
        font.pixelSize: 14
        color: Qt.alpha(theme.foreground, 0.7)
    }
    Repeater {
        model: invitation.examples

        QuietButton {
            required property int index
            required property string modelData

            objectName: "example"
            Layout.fillWidth: true
            text: modelData
            highlighted: index === invitation.current
            // On the rows they lead to, the two keys need no explaining.
            key: highlighted ? "Return" : index === (invitation.current + 1) % invitation.examples.length ? "Tab" : ""
            onClicked: invitation.picked(modelData)
        }
    }
}
