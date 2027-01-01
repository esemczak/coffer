import QtQuick

// The terminal from the movies: a log of what just happened, how long a copied
// secret stays on the clipboard, and a globe, or a pizza during a sync. It only
// looks on. Whatever must be known is said in the bottom bar too, but for the
// countdown: that is there only while the strip is not.
Rectangle {
    id: strip

    property bool fits // the window has room for it
    property bool large
    property int settle: 8000 // milliseconds after which nothing moves, whatever it was

    readonly property var browser: backend.browser
    readonly property bool effects: backend.settings.effects
    readonly property bool watched: effects && visible && Window.active
    readonly property bool moving: watched && rest.running
    readonly property int fullHeight: large ? 156 : 118
    property real unfolded: backend.settings.terminal ? 1 : 0

    signal clicked()

    height: visible ? Math.round(fullHeight * unfolded) : 0
    visible: fits && unfolded > 0
    color: theme.deep
    clip: true

    // Something happened: things may move for a while.
    function wake(push) {
        if (!(effects && visible && Window.active))
            return
        rest.restart()
        globe.poke(push)
    }

    onVisibleChanged: wake(0.3)
    onWatchedChanged: {
        if (watched)
            return
        rest.stop()
        unfolding.complete()
    }

    Behavior on unfolded {
        enabled: strip.effects && strip.fits && strip.Window.active
        NumberAnimation { id: unfolding; duration: 160; easing.type: Easing.OutCubic }
    }
    Timer {
        id: rest
        interval: strip.settle
    }
    Connections {
        target: strip.browser.terminal
        function onHappened(kind) { strip.wake(kind === 0 ? 0.09 : 0.2) }
    }

    Rectangle {
        width: parent.width
        height: 1
        color: Qt.alpha(theme.ink, 0.5)
    }
    Mono {
        id: heading
        anchors { left: parent.left; leftMargin: 14; top: parent.top; topMargin: 8 }
        text: qsTr("COFFER//UPLINK")
        color: theme.ink
        font { pixelSize: 11; bold: true; letterSpacing: 2 }
        Accessible.ignored: true
    }
    Mono {
        anchors { right: gadgets.left; rightMargin: 24; baseline: heading.baseline }
        visible: strip.large
        text: qsTr("NODE 0x7F3A  ·  7 PROXIES  ·  TRACE 0%")
        color: theme.dim
        font.pixelSize: 10
        Accessible.ignored: true
    }
    ListView {
        id: list
        objectName: "terminalLines"
        readonly property int lineHeight: 17
        property int newest: 0 // the number of the last line that was drawn

        anchors { left: parent.left; leftMargin: 14; right: gadgets.left; rightMargin: 16; top: heading.bottom; topMargin: 6 }
        height: Math.floor((strip.fullHeight - y - 6) / lineHeight) * lineHeight
        clip: true
        interactive: false
        model: strip.browser.terminal
        onCountChanged: Qt.callLater(positionViewAtEnd)
        onHeightChanged: positionViewAtEnd()

        FontMetrics {
            id: letters
            font { family: "monospace"; pixelSize: 12 }
        }
        Binding {
            target: strip.browser.terminal
            property: "columns"
            value: Math.floor(list.width / letters.advanceWidth("0")) - 2 // the prompt
        }
        Binding {
            target: strip.browser.terminal
            property: "rows"
            value: list.height / list.lineHeight
        }

        delegate: Decrypt {
            required property string line
            required property int kind
            required property int number
            property bool fresh: false

            width: ListView.view.width
            height: list.lineHeight
            value: (kind === 3 ? "  " : "> ") + line
            effects: strip.effects && fresh
            duration: 320
            maximumLineCount: 1
            horizontalAlignment: Text.AlignLeft
            color: kind === 1 ? theme.ink : kind === 2 ? theme.alarm : kind === 3 ? theme.foreground : theme.dim
            font.pixelSize: 12
            Accessible.ignored: true
            // Not when the list makes it anew, or late.
            Component.onCompleted: {
                fresh = strip.moving && number > list.newest
                list.newest = Math.max(list.newest, number)
            }
        }
    }

    Item {
        id: gadgets
        anchors { right: parent.right; rightMargin: 14; top: parent.top }
        width: globe.width + (strip.large ? 174 : 118)
        height: strip.fullHeight

        TerminalCountdown {
            anchors { left: parent.left; verticalCenter: parent.verticalCenter }
            width: parent.width - globe.width - 14
            large: strip.large
        }
        Globe {
            id: globe
            objectName: "terminalGlobe"
            anchors { right: parent.right; verticalCenter: parent.verticalCenter }
            width: strip.large ? 126 : 96
            height: width
            visible: !pizza.visible
            live: strip.moving
            ink: theme.ink
        }
        Pizza {
            id: pizza
            objectName: "pizza"
            anchors.centerIn: globe
            syncing: strip.browser.syncing
            moving: strip.moving
            font.pixelSize: strip.large ? 10 : 8
        }
    }

    // It never takes the keyboard, but gives it back to the pane.
    MouseArea {
        anchors.fill: parent
        onClicked: {
            if (strip.browser.searching)
                strip.browser.goTo(strip.browser.pane) // like any click elsewhere, opens nothing
            strip.clicked()
        }
        onWheel: wheel => wheel.accepted = true
    }
}
