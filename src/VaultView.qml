import QtQuick

// The open vault: three panes that keep their state whatever the width, and
// only change where they sit. What they show and do is up to the Browser.
Item {
    id: vault

    readonly property var browser: backend.browser
    readonly property bool wide: width >= 980
    readonly property bool narrow: width < 580
    readonly property bool mirrored: LayoutMirroring.enabled
    readonly property int sideWidth: wide ? 210 : narrow ? width : 260
    readonly property int listWidth: wide ? Math.round((width - sideWidth) * 0.42)
                                          : narrow ? width : Math.round(width * 0.44)

    // Where the keyboard belongs. Whatever moves it, such as a click into a
    // search field, tells the Browser, so the two agree.
    readonly property Item keyboardAt: {
        if (browser.asking)
            return browser.askOver ? ask : ask.input
        if (browser.helping)
            return help
        if (browser.questions.open)
            return questions
        if (browser.conflict.open)
            return conflict
        if (browser.names.open)
            return names.input
        if (browser.picker.open)
            return picker.input
        if (browser.settingsBox.open)
            return settings
        if (browser.editor.generator.open)
            return generator
        if (browser.editor.choices.open)
            return choices
        if (browser.editor.open)
            return details.form.keyboard
        if (browser.textKey !== "" && details.text)
            return details.text
        if (browser.searching)
            return browser.pane === 0 ? places.searchInput : items.searchInput
        return browser.pane === 0 ? places : browser.pane === 1 ? items : details
    }
    function focusPane() {
        if (visible && keyboardAt)
            keyboardAt.forceActiveFocus()
    }
    onKeyboardAtChanged: focusPane()
    onVisibleChanged: {
        focusPane()
        finishAssembling()
        awaiting = visible
        assemble()
    }

    function place(x, width) { // from the left, or from the right if mirrored
        return mirrored ? vault.width - x - width : x
    }

    // After an unlock the rows come in one by one. That is only how they are
    // drawn: every key works meanwhile, and ends it, and so does a click.
    property int pace: 26 // milliseconds a step
    property int step: assembled
    property bool awaiting // the first rows since the unlock
    readonly property int assembled: 1000
    readonly property bool assembling: assembly.running
    readonly property bool filled: browser.itemRow >= 0
    readonly property bool watched: Window.active

    function assemble() {
        if (!awaiting || !filled)
            return
        awaiting = false
        if (backend.settings.effects && watched) {
            step = 0
            assembly.start()
        }
    }
    function finishAssembling() {
        awaiting = false
        assembly.stop()
        step = assembled
    }
    onFilledChanged: assemble()
    onWatchedChanged: {
        if (watched)
            return
        finishAssembling()
        sliding.complete()
    }
    Timer {
        id: assembly
        interval: vault.pace
        repeat: true
        onTriggered: if (++vault.step > 48) vault.finishAssembling()
    }
    Connections {
        target: vault.browser
        function onKeyPressed() { vault.finishAssembling() }
    }

    Binding {
        target: vault.browser
        property: "foldersBeside"
        value: vault.wide
    }

    Item {
        id: panes
        anchors { left: parent.left; right: parent.right; top: parent.top; bottom: strip.top }
        clip: true

        ItemsPane {
            id: items
            objectName: "itemsPane"
            x: vault.place(vault.wide ? vault.sideWidth : 0, width)
            width: vault.listWidth
            height: parent.height
            visible: !vault.narrow || vault.browser.pane === 1
            enabled: !vault.browser.editor.saving
            foldersAway: !vault.wide
            step: vault.step
            assembling: vault.assembling
        }
        Rectangle {
            anchors { right: items.right; top: items.top; bottom: items.bottom }
            width: 1
            color: theme.line
            visible: !vault.narrow
        }
        DetailsPane {
            id: details
            objectName: "detailsPane"
            readonly property int start: vault.narrow ? 0 : vault.listWidth + (vault.wide ? vault.sideWidth : 0)
            x: vault.place(start, width)
            width: parent.width - start
            height: parent.height
            visible: !vault.narrow || vault.browser.pane === 2
            alone: vault.narrow
            step: vault.step
        }

        Rectangle {
            objectName: "scrim"
            anchors.fill: parent
            visible: !vault.wide && !vault.narrow && vault.browser.pane === 0
            color: "black"
            opacity: 0.5
            MouseArea {
                anchors.fill: parent
                onClicked: vault.browser.goTo(1)
                onWheel: wheel => wheel.accepted = true
            }
        }
        // A drawer at medium widths.
        Rectangle {
            readonly property bool open: vault.wide || vault.browser.pane === 0
            property real slide: open ? 0 : 1
            x: vault.place(-slide * width, width)
            width: vault.sideWidth
            height: parent.height
            visible: slide < 1
            color: vault.wide ? theme.background : theme.deep
            Behavior on slide {
                enabled: backend.settings.effects && vault.watched && !vault.wide && !vault.narrow
                NumberAnimation { id: sliding; duration: 140; easing.type: Easing.OutCubic }
            }

            PlacesPane {
                id: places
                objectName: "placesPane"
                anchors.fill: parent
                enabled: !vault.browser.editor.saving
                closable: !vault.wide
                step: vault.step
                assembling: vault.assembling
            }
            Rectangle {
                anchors { right: parent.right; top: parent.top; bottom: parent.bottom }
                width: 1
                color: theme.line
                visible: !vault.narrow
            }
        }
    }

    TerminalStrip {
        id: strip
        objectName: "terminal"
        anchors { left: parent.left; right: parent.right; bottom: bar.top }
        fits: !vault.narrow && vault.height >= 420 // or it leaves no room for the lists
        large: vault.wide && vault.height >= 600
        onClicked: vault.focusPane()
    }
    BottomBar {
        id: bar
        objectName: "bar"
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
        text: details.editing ? details.form.text : details.text
        narrow: vault.narrow
        countsElsewhere: strip.visible
    }

    ChoicePanel {
        id: choices
        objectName: "choicePanel"
        anchors.fill: parent
    }
    GeneratorPanel {
        id: generator
        objectName: "generatorPanel"
        anchors.fill: parent
    }
    SettingsView {
        id: settings
        objectName: "settingsPanel"
        anchors.fill: parent
    }
    PickerPanel {
        id: picker
        objectName: "picker"
        anchors.fill: parent
    }
    NamePanel {
        id: names
        objectName: "namePanel"
        anchors.fill: parent
    }
    ConflictDialog {
        id: conflict
        objectName: "conflict"
        anchors.fill: parent
    }
    ChoicePanel {
        id: questions
        objectName: "questionPanel"
        choices: vault.browser.questions
        anchors.fill: parent
    }
    HelpOverlay {
        id: help
        objectName: "help"
        anchors.fill: parent
    }
    AskPassword {
        id: ask
        objectName: "askPanel"
        anchors.fill: parent
    }

    // Any click ends a command half typed. On top, as an empty list keeps a
    // click from what is behind it; this one lets them all through.
    Item {
        anchors.fill: parent
        PointHandler {
            acceptedButtons: Qt.AllButtons
            onActiveChanged: {
                if (!active)
                    return
                vault.browser.clicked()
                vault.finishAssembling()
            }
        }
    }
}
