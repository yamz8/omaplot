import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// One function in the list: its color, what was typed, and what's wrong with it
// or why there is nothing to see of it.
Item {
    id: row

    required property int index
    // Read as model.text and model.visible: the bare names are the item's own.
    required property var model
    property bool selected: false
    property alias editor: field

    signal chosen
    signal entered
    signal abandoned
    signal finished
    signal moved(int by)
    signal tabbed(int by)
    signal removed

    readonly property color curveColor: backend.curveColors[model.colorIndex % backend.curveColors.length]
    readonly property string error: model.error

    function edit() {
        field.forceActiveFocus()
        field.cursorPosition = field.length
    }

    // The list view hands the focus to the row itself when it becomes the current
    // one, which takes it from the field while the user is typing.
    onActiveFocusChanged: if (activeFocus) field.forceActiveFocus()

    implicitHeight: content.implicitHeight + 8

    // Half of what is typed is an error until its other half follows, so an
    // error waits for a pause. One already showing stays as long as it's wrong.
    property bool errorShown: false
    onErrorChanged: {
        if (error === "") {
            errorShown = false
            pause.stop()
        } else if (!field.activeFocus) {
            errorShown = true
        } else if (!errorShown) {
            pause.restart()
        }
    }
    Component.onCompleted: errorShown = error !== ""
    Timer {
        id: pause
        interval: 600
        onTriggered: row.errorShown = row.error !== ""
    }

    Rectangle {
        anchors.fill: parent
        radius: theme.radius
        color: row.selected ? theme.colors.selection : "transparent"
    }
    MouseArea {
        anchors.fill: parent
        onClicked: row.chosen()
    }
    HoverHandler { id: hover }

    ColumnLayout {
        id: content
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        anchors.leftMargin: 4
        anchors.rightMargin: 4
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            spacing: 2

            AbstractButton {
                id: dot
                objectName: "dot"
                Layout.preferredWidth: 32
                Layout.preferredHeight: 32
                focusPolicy: Qt.NoFocus
                hoverEnabled: true
                Accessible.name: row.model.visible ? qsTr("Hide") : qsTr("Show")
                onClicked: backend.toggleFunction(row.index)
                background: Rectangle {
                    radius: theme.radius
                    color: Qt.alpha(theme.foreground, dot.hovered ? 0.1 : 0)
                }
                contentItem: Item {
                    Rectangle {
                        anchors.centerIn: parent
                        width: 14
                        height: 14
                        radius: 7
                        color: row.model.visible ? row.curveColor : "transparent"
                        border.width: 2
                        border.color: row.curveColor
                    }
                }
            }

            TextField {
                id: field
                objectName: "expression"
                Layout.fillWidth: true
                // Said outright, so that it follows the mirroring: beside its
                // color, whichever side that is on.
                horizontalAlignment: Text.AlignLeft
                activeFocusOnTab: false
                font.pixelSize: 15
                topPadding: 7
                bottomPadding: 7
                leftPadding: 8
                rightPadding: 8
                readonly property color textColor: Qt.alpha(theme.foreground, row.model.visible || activeFocus ? 1 : 0.6)
                // At rest, the label below shows the text instead.
                color: focus ? textColor : "transparent"
                selectionColor: theme.accent
                selectedTextColor: theme.accentForeground
                Accessible.name: qsTr("Function")
                background: Rectangle {
                    radius: theme.radius
                    color: field.activeFocus ? theme.background : "transparent"
                    border.width: field.activeFocus ? 2 : 1
                    border.color: field.activeFocus ? theme.accent
                                : field.hovered ? Qt.alpha(theme.foreground, 0.3) : "transparent"
                }

                // Undo and redo change the list from outside the field. Typing
                // arrives back here as what the field already says.
                readonly property string source: row.model.text
                onSourceChanged: if (text !== source) text = source
                onTextEdited: {
                    backend.functions.setText(row.index, text)
                    if (pause.running)
                        pause.restart()
                }

                // focus, unlike activeFocus, outlives the help opening over the
                // window, after which the cursor comes back.
                onFocusChanged: {
                    // Later, because the list takes the focus away and gives it
                    // back when a row above goes, and the cursor stays put.
                    Qt.callLater(rest)
                    if (!focus)
                        row.abandoned()
                }
                onTextChanged: Qt.callLater(rest)
                // Scrolls a long text back to its start, so that a click lands on
                // the character the label shows there.
                function rest() {
                    if (!focus)
                        cursorPosition = 0
                }
                onActiveFocusChanged: if (activeFocus) row.entered()

                Keys.onReturnPressed: row.finished()
                Keys.onEnterPressed: row.finished()
                Keys.onEscapePressed: row.finished()
                Keys.onUpPressed: row.moved(-1)
                Keys.onDownPressed: row.moved(1)
                Keys.onBacktabPressed: row.tabbed(-1)
                Keys.onTabPressed: row.tabbed(1)
                // The field knows only Ctrl+Shift+Z.
                Keys.onPressed: event => {
                    if (event.key === Qt.Key_Y && event.modifiers === Qt.ControlModifier) {
                        field.redo()
                        event.accepted = true
                    }
                }

                // An example while there is nothing to show, and at rest the text
                // itself: a field can't say that a long one goes on.
                Label {
                    objectName: "resting"
                    anchors.fill: parent
                    leftPadding: field.leftPadding
                    rightPadding: field.rightPadding
                    horizontalAlignment: Text.AlignLeft
                    verticalAlignment: Text.AlignVCenter
                    visible: !field.focus || (field.length === 0 && field.preeditText === "")
                    text: field.length > 0 ? field.text : qsTr("Such as %1").arg("x^2 - 3")
                    textFormat: Text.PlainText
                    font: field.font
                    elide: Text.ElideRight
                    color: field.length > 0 ? field.textColor : Qt.alpha(theme.foreground, 0.5)
                }
            }

            AbstractButton {
                id: removeButton
                objectName: "remove"
                Layout.preferredWidth: 28
                Layout.preferredHeight: 32
                focusPolicy: Qt.NoFocus
                hoverEnabled: true
                // Its room is kept, so the field doesn't change width.
                opacity: hover.hovered || row.selected ? 1 : 0
                Accessible.name: qsTr("Remove")
                onClicked: row.removed()
                background: Rectangle {
                    radius: theme.radius
                    color: Qt.alpha(theme.foreground, removeButton.hovered ? 0.1 : 0)
                }
                contentItem: Label {
                    text: "\u00d7"
                    font.pixelSize: 18
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    color: Qt.alpha(theme.foreground, removeButton.hovered ? 1 : 0.6)
                }
            }
        }

        Label {
            objectName: "error"
            Layout.fillWidth: true
            Layout.leftMargin: 42
            Layout.rightMargin: 8
            Layout.topMargin: 2
            Layout.bottomMargin: 4
            visible: row.errorShown && row.error !== ""
            text: row.error
            horizontalAlignment: Text.AlignLeft
            wrapMode: Text.Wrap
            font.pixelSize: 13
            color: theme.colors.red
        }
        // Never with an error, since what can't be read is not looked for. In the
        // color of a hint: there is nothing wrong with the function.
        Label {
            objectName: "outOfView"
            Layout.fillWidth: true
            Layout.leftMargin: 42
            Layout.rightMargin: 8
            Layout.topMargin: 2
            Layout.bottomMargin: 4
            visible: row.model.outOfView
            text: qsTr("Nothing in view")
            horizontalAlignment: Text.AlignLeft
            wrapMode: Text.Wrap
            font.pixelSize: 13
            color: Qt.alpha(theme.foreground, 0.7)
        }
    }
}
