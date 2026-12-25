import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 960
    height: 680
    minimumWidth: 640
    minimumHeight: 460
    visible: true
    title: "Omaplot"
    color: theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft

    // The two states: the cursor is in a function's field, or the keys belong
    // to the graph.
    readonly property bool typing: activeFocusItem instanceof TextField
    readonly property bool onGraph: !typing && !help.opened

    readonly property FunctionRow currentRow: list.currentItem as FunctionRow

    // Puts the cursor at the end of a function.
    function edit(row) {
        if (row < 0 || row >= backend.functions.count)
            return
        backend.selected = row
        // A row just added has no item until the list has been laid out.
        list.forceLayout()
        list.currentIndex = row
        list.positionViewAtIndex(row, ListView.Contain)
        currentRow.edit()
    }
    function add() { edit(backend.addFunction()) }
    // Takes the cursor out of the field, if it is in one.
    function finish() {
        if (currentRow)
            currentRow.editor.focus = false
        graph.forceActiveFocus()
    }
    function remove(row) {
        // The cursor goes with the row it is in.
        if (row === backend.selected)
            finish()
        backend.removeFunction(row)
    }
    // Later than the cursor leaving a field, which can be in the middle of
    // going to another one.
    function sweep() {
        backend.removeBlankRows(currentRow && currentRow.editor.focus ? currentRow.index : -1)
    }
    function followSelection() {
        list.forceLayout()
        list.currentIndex = backend.selected
        reveal()
    }
    // Scrolls to the whole selected row, with the error below it.
    function reveal() {
        list.forceLayout()
        list.positionViewAtIndex(backend.selected, ListView.Contain)
    }

    Shortcut { enabled: win.onGraph; sequence: "Space"; autoRepeat: false; onActivated: win.add() }
    Shortcut { enabled: win.onGraph; sequences: ["Return", "Enter"]; autoRepeat: false; onActivated: win.edit(backend.selected) }
    Shortcut { enabled: win.onGraph; sequence: "Tab"; onActivated: backend.step(1) }
    Shortcut { enabled: win.onGraph; sequence: "Shift+Tab"; onActivated: backend.step(-1) }
    Shortcut { enabled: win.onGraph; sequence: "H"; autoRepeat: false; onActivated: backend.toggleFunction(backend.selected) }
    Shortcut { enabled: win.onGraph; sequences: ["Delete", "Backspace"]; autoRepeat: false; onActivated: win.remove(backend.selected) }
    // The arrows move what is seen, so the graph itself goes the other way.
    Shortcut { enabled: win.onGraph; sequence: "Left"; onActivated: backend.pan(50, 0) }
    Shortcut { enabled: win.onGraph; sequence: "Right"; onActivated: backend.pan(-50, 0) }
    Shortcut { enabled: win.onGraph; sequence: "Up"; onActivated: backend.pan(0, 50) }
    Shortcut { enabled: win.onGraph; sequence: "Down"; onActivated: backend.pan(0, -50) }
    Shortcut { enabled: win.onGraph; sequences: ["+", "="]; onActivated: backend.zoom(1.25) }
    Shortcut { enabled: win.onGraph; sequence: "-"; onActivated: backend.zoom(1 / 1.25) }
    Shortcut { enabled: win.onGraph; sequence: "F"; autoRepeat: false; onActivated: backend.fitFunctions() }
    Shortcut { enabled: win.onGraph; sequences: ["0", "Home"]; onActivated: backend.resetView() }
    Shortcut { enabled: win.onGraph; sequence: "E"; autoRepeat: false; onActivated: backend.exportImage() }
    Shortcut { enabled: win.onGraph; sequences: [StandardKey.Undo]; onActivated: backend.functions.undo() }
    Shortcut { enabled: win.onGraph; sequences: ["Ctrl+Shift+Z", "Ctrl+Y"]; onActivated: backend.functions.redo() }
    Shortcut { enabled: win.onGraph && backend.message !== ""; sequence: "Escape"; onActivated: backend.dismissMessage() }
    Shortcut { enabled: win.onGraph; sequence: "Q"; onActivated: Qt.quit() }
    Shortcut { enabled: !win.typing; sequence: "?"; autoRepeat: false; onActivated: help.toggle() }

    Shortcut { sequence: "F1"; autoRepeat: false; onActivated: help.toggle() }
    Shortcut { sequence: "Ctrl+E"; autoRepeat: false; onActivated: backend.exportImage() }
    Shortcut { sequence: "Ctrl+Q"; onActivated: Qt.quit() }

    // A function given on the command line is selected before the list is there.
    Component.onCompleted: followSelection()
    Connections {
        target: backend
        function onSelectedChanged() { win.followSelection() }
    }
    Connections {
        target: backend.functions
        // The list view moves its own current row about when rows come and go.
        function onCountChanged() { Qt.callLater(win.followSelection) }
    }

    // A tiling window opens at the size asked for and gets its real one a few
    // frames later. Showing nothing until then hides the jump between them.
    Timer {
        id: settling
        interval: 60
        running: true
        onTriggered: {
            backend.settleView()
            content.opacity = 1
        }
    }
    onWidthChanged: if (settling.running) settling.restart()
    onHeightChanged: if (settling.running) settling.restart()

    // Right-to-left languages mirror the window; the Translator sets the
    // application's layout direction.
    Item {
        id: content
        anchors.fill: parent
        opacity: 0
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        RowLayout {
            anchors.fill: parent
            spacing: 0

            Item {
                objectName: "sidebar"
                Layout.preferredWidth: 310
                Layout.fillHeight: true

                ColumnLayout {
                    anchors.fill: parent
                    spacing: 0

                    Item {
                        Layout.fillWidth: true
                        Layout.fillHeight: true

                        ListView {
                            id: list
                            objectName: "list"
                            anchors.fill: parent
                            anchors.margins: 8
                            clip: true
                            spacing: 2
                            boundsBehavior: Flickable.StopAtBounds
                            highlightMoveDuration: 0
                            keyNavigationEnabled: false
                            activeFocusOnTab: false
                            model: backend.functions
                            // A smaller window leaves less of the list in view.
                            onHeightChanged: Qt.callLater(win.reveal)
                            // In the margin, off the rows and their buttons.
                            ScrollBar.vertical: ThinScrollBar {
                                objectName: "listScrollBar"
                                parent: list.parent
                                anchors.top: list.top
                                anchors.bottom: list.bottom
                                anchors.left: list.right
                            }

                            delegate: FunctionRow {
                                width: ListView.view.width
                                selected: index === backend.selected
                                // Its error is no use below the end of the list.
                                onHeightChanged: if (selected) Qt.callLater(win.reveal)
                                onChosen: { win.finish(); backend.selected = index }
                                onEntered: backend.selected = index
                                onAbandoned: { backend.functions.endEdit(); Qt.callLater(win.sweep) }
                                onFinished: win.finish()
                                onMoved: by => win.edit(index + by)
                                // Around the ends, as Tab does on the graph.
                                onTabbed: by => win.edit((index + by + list.count) % list.count)
                                onRemoved: win.remove(index)
                            }
                            footer: Item {
                                width: ListView.view.width
                                height: addButton.height + 4

                                QuietButton {
                                    id: addButton
                                    objectName: "addButton"
                                    y: 4
                                    width: parent.width
                                    text: "+  " + qsTr("Add a function")
                                    // In a field, Space is a space.
                                    key: win.typing ? "" : "Space"
                                    onClicked: win.add()
                                }
                            }

                            ColumnLayout {
                                objectName: "invitation"
                                anchors.centerIn: parent
                                width: parent.width - 32
                                visible: list.count === 0
                                spacing: 8

                                Label {
                                    Layout.fillWidth: true
                                    horizontalAlignment: Text.AlignHCenter
                                    wrapMode: Text.Wrap
                                    text: qsTr("Press Space to add a function")
                                    font.pixelSize: 16
                                }
                                Label {
                                    Layout.fillWidth: true
                                    horizontalAlignment: Text.AlignHCenter
                                    wrapMode: Text.Wrap
                                    text: qsTr("Such as %1 or %2").arg("sin(x) / x").arg("x^2 - 3")
                                    font.pixelSize: 14
                                    color: Qt.alpha(theme.foreground, 0.7)
                                }
                            }
                        }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 1
                        color: theme.colors.selection
                    }
                    // Which of the two states the window is in, and the way out.
                    Label {
                        objectName: "hint"
                        Layout.fillWidth: true
                        Layout.leftMargin: 18
                        Layout.rightMargin: 18
                        Layout.topMargin: 10
                        horizontalAlignment: Text.AlignLeft
                        text: win.typing ? qsTr("Return when you are done typing")
                            : backend.functions.count > 0 ? qsTr("Return to edit, Tab for the next one")
                            : qsTr("Drag the graph to move it, scroll to zoom")
                        wrapMode: Text.Wrap
                        font.pixelSize: 13
                        color: Qt.alpha(theme.foreground, 0.7)
                    }
                    // One to a row, like the button that adds a function: side by
                    // side, the first one's key reads as part of the second.
                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.margins: 8
                        spacing: 0

                        QuietButton {
                            objectName: "exportButton"
                            Layout.fillWidth: true
                            text: qsTr("Export image")
                            key: win.typing ? "Ctrl+E" : "E"
                            onClicked: backend.exportImage()
                        }
                        QuietButton {
                            objectName: "helpButton"
                            Layout.fillWidth: true
                            text: qsTr("Help")
                            key: win.typing ? "F1" : "?"
                            onClicked: help.toggle()
                        }
                    }
                }
            }

            Rectangle {
                Layout.preferredWidth: 1
                Layout.fillHeight: true
                color: theme.colors.selection
            }

            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true

                Graph {
                    id: graph
                    objectName: "graph"
                    anchors.fill: parent
                    focus: true
                    onPressed: win.finish()
                }
                Notice {
                    objectName: "notice"
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: 16
                    maximumWidth: Math.min(560, parent.width - 32)
                }
            }
        }
    }

    Help {
        id: help
        objectName: "help"
        availableWindowWidth: win.width
        availableWindowHeight: win.height
        rightToLeft: win.rightToLeft
        function toggle() { opened ? close() : open() }
    }
}
