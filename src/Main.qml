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
    // With nothing to act on, the letters and signs that are shortcuts are free to
    // begin the first function instead.
    readonly property bool empty: backend.functions.count === 0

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
    // Adds a function that begins with what was typed, with the cursor after it.
    function addTyped(text) {
        add()
        // Put into the field as well as the list, for the field to undo.
        currentRow.editor.insert(0, text)
        backend.functions.setText(backend.selected, text)
    }
    function addExample(text) { backend.selected = backend.functions.add(text) }
    function step(by) {
        if (empty)
            invitation.step(by)
        else
            backend.step(by)
    }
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
    // How long after one key the next still belongs to the same typing, in
    // milliseconds. Longer than most need to find the next key, because when it is
    // too short a function silently loses its first character, and when it is too
    // long there is only a character too many in the field, in plain sight.
    property int typingPause: 750

    // Beside a function, some characters that can begin another are commands. They
    // act at once, and are kept here for as long as they may still turn out to have
    // been typed: until the pause has passed or another kind of key is pressed.
    Timer {
        id: run
        objectName: "run"
        interval: win.typingPause

        // The command character being pressed, until its command takes it.
        property string pressed: ""
        property string text: ""
        // Whether one of them came twice, or was held. That is somebody zooming, and
        // none of it is text, nor is more of the same.
        property bool repeated: false
        // The backend's count after the last command. If it has moved on, the mouse
        // or another launch did something that must not be taken back.
        property int changes: 0

        function isLive() { return running && changes === backend.changes() }
        function end() {
            stop()
            pressed = ""
        }
        // Sees every key pressed on the graph, before the shortcuts do.
        function see(event) {
            // On the way to a character such as "(" or "|".
            if ([Qt.Key_Shift, Qt.Key_Control, Qt.Key_Alt, Qt.Key_AltGr, Qt.Key_Meta, Qt.Key_Mode_switch,
                 Qt.Key_CapsLock, Qt.Key_NumLock].includes(event.key))
                return
            pressed = ""
            if (event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier)) {
                end()
            } else if (event.isAutoRepeat) {
                repeated = true
                if (running)
                    restart()
            } else if (content.commands.test(event.text)) {
                pressed = event.text
            } else if (!content.beginsAnother.test(event.text)) {
                end()
            }
        }
        // Runs the command of the character just pressed.
        function command(act) {
            const character = pressed
            const live = isLive()
            pressed = ""
            // Not from a held key or another alphabet's letter, nor in an empty list,
            // where "=" is a command and begins nothing.
            if (character === "" || win.empty) {
                act()
                if (live)
                    changes = backend.changes()
                return
            }
            if (live && text.toLowerCase().includes(character.toLowerCase())) {
                repeated = true
            } else if (live && !repeated) {
                text += character
            } else {
                text = character
                repeated = false
                backend.mark()
            }
            act()
            changes = backend.changes()
            restart()
        }
        // The characters that were typed after all, whose commands are taken back.
        function takeBack() {
            if (!isLive() || repeated)
                return ""
            backend.rewind()
            return text
        }
    }
    onOnGraphChanged: run.end()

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
    Shortcut { enabled: win.onGraph; sequences: ["Return", "Enter"]; autoRepeat: false; onActivated: win.empty ? invitation.pick() : win.edit(backend.selected) }
    Shortcut { enabled: win.onGraph; sequence: "Tab"; onActivated: win.step(1) }
    Shortcut { enabled: win.onGraph; sequence: "Shift+Tab"; onActivated: win.step(-1) }
    Shortcut { enabled: win.onGraph && !win.empty; sequences: ["H", "Shift+H"]; autoRepeat: false; onActivated: run.command(() => backend.toggleFunction(backend.selected)) }
    Shortcut { enabled: win.onGraph; sequences: ["Delete", "Backspace"]; autoRepeat: false; onActivated: win.remove(backend.selected) }
    // The arrows move what is seen, so the graph itself goes the other way.
    Shortcut { enabled: win.onGraph; sequence: "Left"; onActivated: backend.pan(50, 0) }
    Shortcut { enabled: win.onGraph; sequence: "Right"; onActivated: backend.pan(-50, 0) }
    Shortcut { enabled: win.onGraph; sequence: "Up"; onActivated: backend.pan(0, 50) }
    Shortcut { enabled: win.onGraph; sequence: "Down"; onActivated: backend.pan(0, -50) }
    Shortcut { enabled: win.onGraph && !win.empty; sequence: "+"; onActivated: run.command(() => backend.zoom(1.25)) }
    Shortcut { enabled: win.onGraph; sequence: "="; onActivated: run.command(() => backend.zoom(1.25)) }
    Shortcut { enabled: win.onGraph && !win.empty; sequence: "-"; onActivated: run.command(() => backend.zoom(1 / 1.25)) }
    Shortcut { enabled: win.onGraph && !win.empty; sequences: ["F", "Shift+F"]; autoRepeat: false; onActivated: run.command(() => backend.fitFunctions()) }
    Shortcut { enabled: win.onGraph && !win.empty; sequence: "0"; onActivated: run.command(() => backend.resetView()) }
    Shortcut { enabled: win.onGraph; sequence: "Home"; onActivated: backend.resetView() }
    Shortcut { enabled: win.onGraph; sequences: [StandardKey.Undo]; onActivated: backend.functions.undo() }
    Shortcut { enabled: win.onGraph; sequences: ["Ctrl+Shift+Z", "Ctrl+Y"]; onActivated: backend.functions.redo() }
    Shortcut { enabled: win.onGraph && backend.message !== ""; sequence: "Escape"; onActivated: backend.dismissMessage() }
    Shortcut { enabled: win.onGraph; sequences: win.empty ? ["Q"] : ["Q", "Shift+Q"]; onActivated: Qt.quit() }
    Shortcut { enabled: !win.typing; sequence: "?"; autoRepeat: false; onActivated: help.toggle() }

    Shortcut { sequence: "F1"; autoRepeat: false; onActivated: help.toggle() }
    Shortcut { sequence: "Ctrl+E"; autoRepeat: false; onActivated: backend.exportImage() }
    Shortcut { sequence: "Ctrl+Q"; onActivated: Qt.quit() }

    // A pointer left lying on the graph would read out over the curve being typed.
    onTypingChanged: if (typing) graph.hideReadOut()
    Connections {
        target: win.typing ? win.activeFocusItem as TextField : null
        function onTextEdited() { graph.hideReadOut() }
    }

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

        // Whatever a function can begin with begins one. In an empty list only Q is
        // left out, which quits. Once there are functions, so are the other letters
        // and signs that do something to them. AltGr, which some keyboards need for
        // the bar, is not one of the modifiers.
        readonly property var beginsFirst: /^[a-pr-z0-9.(|+\-\u2212\u2013\u221a\u221b\u03c0\u03c4]$/i
        readonly property var beginsAnother: /^[a-egi-pr-z1-9.(|\u221a\u221b\u03c0\u03c4]$/i
        // Those other letters and signs, whose shortcuts run through run.command().
        // A typographic minus has no shortcut and does nothing by itself, but it is
        // still the beginning of what follows it.
        readonly property var commands: /^[fh0+=\-\u2212\u2013]$/i
        readonly property var typographicMinus: /^[\u2212\u2013]$/
        Keys.onPressed: event => {
            if (!win.onGraph || event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier))
                return
            if ((win.empty ? beginsFirst : beginsAnother).test(event.text)) {
                win.addTyped(run.takeBack() + event.text)
                event.accepted = true
            } else if (typographicMinus.test(event.text)) {
                run.command(() => {})
                event.accepted = true
            }
        }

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
                                // Its error is no use below the end of the list, and
                                // moving the graph can make the rows above it taller.
                                // Either brings back only what was in view before:
                                // someone reading the other end of the list stays there.
                                property real lastY: 0
                                function keepInView() {
                                    if (selected && lastY + height > list.contentY && lastY < list.contentY + list.height)
                                        Qt.callLater(win.reveal)
                                }
                                onHeightChanged: keepInView()
                                onYChanged: { keepInView(); lastY = y }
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
                                // An empty list invites in its place. The button
                                // would only have to move for the first function.
                                visible: !win.empty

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
                        }
                        Invitation {
                            id: invitation
                            objectName: "invitation"
                            // Its first line is where the first function will be.
                            anchors.top: list.top
                            anchors.topMargin: 10
                            anchors.left: list.left
                            anchors.right: list.right
                            visible: win.empty
                            onPicked: text => win.addExample(text)
                            onBegun: win.add()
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
                            : backend.functions.count > 0 ? qsTr("Type to add, Return to edit, Tab for next")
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
                            key: "Ctrl+E"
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
                    // It has the focus whenever the keys are the graph's.
                    Keys.onShortcutOverride: event => run.see(event)
                }
                Notice {
                    objectName: "notice"
                    // A tiled window can be narrower than its minimum, and leave a
                    // graph too narrow for words. There it reaches over the list
                    // instead of growing out of the top of the window.
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.horizontalCenterOffset: -Math.max(0, width + 32 - parent.width) / 2
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: 16
                    maximumWidth: Math.min(560, Math.max(260, parent.width - 32))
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
