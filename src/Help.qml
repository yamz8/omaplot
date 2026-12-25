import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Every shortcut, and what can be typed. Scrolls when the window is too small
// for all of it.
Popup {
    id: help

    property real availableWindowWidth: 960
    property real availableWindowHeight: 680
    property bool rightToLeft: false

    readonly property bool wide: availableWindowWidth >= 900

    anchors.centerIn: Overlay.overlay
    modal: true
    focus: true
    padding: 0
    width: Math.min(availableWindowWidth - 48, wide ? 860 : 520)
    height: Math.min(availableWindowHeight - 48, grid.implicitHeight + 48)
    onAboutToShow: flick.contentY = 0
    // Material's popups fade and grow. A key opens and closes this one, so it is
    // simply there, and simply gone.
    enter: null
    exit: null

    background: Rectangle {
        color: theme.background
        border.color: theme.colors.selection
        radius: theme.radius
    }

    // Material's own dims a dark window by lightening it.
    Overlay.modal: Rectangle { color: Qt.alpha(theme.background, 0.7) }

    component Heading: Label {
        Layout.fillWidth: true
        Layout.topMargin: 12
        font.pixelSize: 14
        font.bold: true
        horizontalAlignment: Text.AlignLeft
        wrapMode: Text.Wrap
    }
    component Entries: Repeater {
        delegate: RowLayout {
            required property var modelData
            Layout.fillWidth: true
            spacing: 16

            Label {
                Layout.preferredWidth: 150
                Layout.alignment: Qt.AlignTop
                horizontalAlignment: Text.AlignLeft
                text: parent.modelData.keys
                color: theme.accent
                font.pixelSize: 14
                wrapMode: Text.Wrap
            }
            Label {
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignTop
                horizontalAlignment: Text.AlignLeft
                text: parent.modelData.action
                font.pixelSize: 14
                wrapMode: Text.Wrap
            }
        }
    }

    contentItem: Flickable {
        id: flick
        objectName: "helpScroll"
        focus: true
        clip: true
        contentHeight: grid.implicitHeight + 48
        boundsBehavior: Flickable.StopAtBounds
        // Clear of the border, in the margin beside the text.
        ScrollBar.vertical: ThinScrollBar { padding: 4 }

        // A popup is not an Item and doesn't inherit the window's mirroring,
        // so its content opts in.
        LayoutMirroring.enabled: help.rightToLeft
        LayoutMirroring.childrenInherit: true

        function scroll(by) {
            contentY = Math.max(0, Math.min(contentHeight - height, contentY + by))
        }
        Keys.onUpPressed: scroll(-60)
        Keys.onDownPressed: scroll(60)
        // The window's shortcuts don't reach past a modal popup, so those that
        // work at any time are here once more.
        Keys.onPressed: event => {
            if (event.key === Qt.Key_F1 || event.key === Qt.Key_Question) {
                help.close()
                event.accepted = true
            } else if (event.key === Qt.Key_E && event.modifiers & Qt.ControlModifier) {
                help.close()
                backend.exportImage()
                event.accepted = true
            } else if (event.key === Qt.Key_Q && event.modifiers & Qt.ControlModifier) {
                Qt.quit()
                event.accepted = true
            }
            if (event.key === Qt.Key_PageUp || event.key === Qt.Key_PageDown) {
                scroll((event.key === Qt.Key_PageUp ? -1 : 1) * (height - 40))
                event.accepted = true
            }
        }

        GridLayout {
            id: grid
            x: 24
            y: 24
            width: flick.width - 48
            columns: help.wide ? 2 : 1
            columnSpacing: 40
            rowSpacing: 8

            ColumnLayout {
                Layout.fillWidth: true
                Layout.preferredWidth: 1
                Layout.alignment: Qt.AlignTop
                spacing: 6

                Heading { Layout.topMargin: 0; text: qsTr("On the graph") }
                Entries {
                    model: [
                        { keys: qsTr("Type"), action: qsTr("Start a function when the list is empty") },
                        { keys: "Space", action: qsTr("Add a function") },
                        { keys: "Return", action: qsTr("Edit the selected function") },
                        { keys: "Tab  Shift+Tab", action: qsTr("Select the next or previous function") },
                        { keys: "H", action: qsTr("Hide or show the selected function") },
                        { keys: "Delete  Backspace", action: qsTr("Remove the selected function") },
                        { keys: "\u2190  \u2192  \u2191  \u2193", action: qsTr("Move the graph") },
                        { keys: "+  \u2212", action: qsTr("Zoom in or out") },
                        { keys: "F", action: qsTr("Fit the y axis to the functions") },
                        { keys: "0  Home", action: qsTr("Reset the view") },
                        { keys: "E", action: qsTr("Export image") },
                        { keys: "Ctrl+Z", action: qsTr("Undo") },
                        { keys: "Ctrl+Shift+Z  Ctrl+Y", action: qsTr("Redo") },
                        { keys: "?", action: qsTr("Show or hide the shortcuts") },
                        { keys: "Esc", action: qsTr("Close help or a message") },
                        { keys: "Q", action: qsTr("Quit") }
                    ]
                }

                Heading { text: qsTr("With the mouse") }
                Entries {
                    model: [
                        { keys: qsTr("Point at a curve"), action: qsTr("Read x and y on it") },
                        { keys: qsTr("Click a curve"), action: qsTr("Select its function") },
                        { keys: qsTr("Click a dot"), action: qsTr("Hide or show its function") },
                        { keys: qsTr("Drag"), action: qsTr("Move the graph") },
                        { keys: qsTr("Scroll"), action: qsTr("Zoom in or out") },
                        { keys: qsTr("Shift+scroll"), action: qsTr("Zoom the x axis only") },
                        { keys: qsTr("Ctrl+scroll"), action: qsTr("Zoom the y axis only") }
                    ]
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                Layout.preferredWidth: 1
                Layout.alignment: Qt.AlignTop
                spacing: 6

                Heading { Layout.topMargin: help.wide ? 0 : 12; text: qsTr("While typing") }
                Entries {
                    model: [
                        { keys: "Return  Esc", action: qsTr("Finish, back to the graph") },
                        { keys: "\u2191  \u2193", action: qsTr("Edit the previous or next function") }
                    ]
                }

                Heading { text: qsTr("At any time") }
                Entries {
                    model: [
                        { keys: "F1", action: qsTr("Show or hide the shortcuts") },
                        { keys: "Ctrl+E", action: qsTr("Export image") },
                        { keys: "Ctrl+Q", action: qsTr("Quit") }
                    ]
                }

                Heading { text: qsTr("What you can type") }
                Entries {
                    model: [
                        { keys: qsTr("Examples"), action: "sin(x) / x\n2x^2 - 3x + 1\ne^(-x^2)" },
                        { keys: qsTr("Operators"), action: "+  -  *  /  ^  ( )  |x|" },
                        { keys: qsTr("Constants"), action: backend.constantNames.join("  ") },
                        { keys: qsTr("Functions"), action: backend.functionNames.join("  ") }
                    ]
                }
            }
        }
    }
}
