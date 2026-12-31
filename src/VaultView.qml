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
    onVisibleChanged: focusPane()

    function place(x, width) { // from the left, or from the right if mirrored
        return mirrored ? vault.width - x - width : x
    }

    // Any click ends a command half typed.
    PointHandler {
        acceptedButtons: Qt.AllButtons
        onActiveChanged: if (active) vault.browser.interrupt()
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
            foldersAway: !vault.wide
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
                enabled: backend.settings.effects && !vault.wide && !vault.narrow
                NumberAnimation { duration: 140; easing.type: Easing.OutCubic }
            }

            PlacesPane {
                id: places
                objectName: "placesPane"
                anchors.fill: parent
                closable: !vault.wide
            }
            Rectangle {
                anchors { right: parent.right; top: parent.top; bottom: parent.bottom }
                width: 1
                color: theme.line
                visible: !vault.narrow
            }
        }
    }

    // The place of the terminal strip, for 580 and wider.
    Item {
        id: strip
        objectName: "strip"
        anchors { left: parent.left; right: parent.right; bottom: bar.top }
        height: 0
        visible: !vault.narrow
    }
    BottomBar {
        id: bar
        objectName: "bar"
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
        text: details.text
        narrow: vault.narrow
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
}
