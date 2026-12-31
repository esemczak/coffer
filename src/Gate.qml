import QtQuick
import Coffer

// Everything in front of the vault: starting, logging in, asking for the
// master password, and the effects of opening it. The effects only follow what
// the session does, and hold nothing up but the view of an open vault.
FocusScope {
    id: gate

    readonly property var session: backend.session
    readonly property bool effects: backend.settings.effects
    property int tick: 46 // milliseconds, the pace of the unlock effect
    property real slowness: 1 // of how that ends; tests have no time for it

    // "prompt" shows the screen for the session's stage; "breach", "granted"
    // and "denied" are the effect's steps; "open" is out of the way.
    property string scene: session.stage === "unlocked" ? "open" : "prompt"
    readonly property bool busy: scene === "breach" || scene === "granted"
    readonly property bool opened: session.stage === "unlocked"
    readonly property color ink: scene === "denied" ? theme.alarm : theme.ink

    readonly property bool watched: Window.active

    // The background moves while somebody is here: for so many milliseconds
    // after the last key or move of the mouse, or as long as an effect runs.
    property int patience: 30000
    readonly property bool awake: watched && visible && effects && (busy || here.running)

    function wake() {
        if (watched && visible && effects)
            here.restart()
        else
            here.stop()
    }
    onVisibleChanged: wake()
    onEffectsChanged: wake()
    onSceneChanged: wake()
    Timer {
        id: here
        interval: gate.patience
    }
    InputWatch { onUsed: gate.wake() }

    signal typed() // into the master password's field

    visible: scene !== "open"

    function show(next) {
        slam.stop()
        shake.stop()
        flash.opacity = 0
        jolt = 0
        scene = next
        if (next === "granted")
            slam.start()
        else if (next === "denied")
            shake.start()
        focusScene()
    }

    // A question is over it, and has the keyboard.
    property bool covered: false
    onCoveredChanged: focusScene()

    function focusScene() {
        if (covered)
            return
        if (busy)
            keys.forceActiveFocus()
        else if (loginView.visible)
            loginView.focusStep()
        else if (scene !== "open")
            (statusView.visible ? statusView : unlockView).forceActiveFocus()
    }

    Component.onCompleted: focusScene()

    // Nobody is looking: no more show than there has to be.
    onWatchedChanged: {
        wake()
        if (!watched && opened)
            show("open")
        else if (!watched && scene === "denied")
            show("prompt")
    }

    Connections {
        target: gate.session
        function onStateChanged() {
            const stage = gate.session.stage
            if (stage === "unlocking") {
                if (gate.effects)
                    gate.show("breach")
            } else if (stage === "unlocked") {
                if (gate.scene !== "breach" || !gate.watched)
                    gate.show("open")
            } else if (stage === "locked" && gate.scene === "breach" && gate.session.message !== "") {
                gate.show(gate.watched ? "denied" : "prompt")
            } else {
                gate.show("prompt")
            }
        }
    }

    Rectangle {
        anchors.fill: parent
        color: theme.background
    }
    Rain {
        objectName: "rain"
        anchors.fill: parent
        visible: gate.effects
        running: gate.awake
        ink: gate.ink
        pace: gate.busy ? 3 : 0.6
        opacity: gate.busy ? 0.5 : 0.16
    }
    Globe {
        objectName: "globe"
        anchors.centerIn: parent
        width: Math.min(parent.width, parent.height) * 0.92
        height: width
        visible: gate.effects
        running: gate.awake
        ink: gate.ink
        cruise: gate.busy ? 0.14 : 0.02
        opacity: gate.busy ? 0.35 : 0.1
    }

    // Has the keyboard during the effect. A key held down since Enter is not
    // one pressed to skip it.
    Item {
        id: keys
        Keys.onPressed: event => {
            event.accepted = true
            if (gate.opened && !event.isAutoRepeat)
                gate.show("open")
        }
    }

    Breach {
        objectName: "breach"
        anchors.fill: parent
        visible: running
        running: gate.scene === "breach"
        open: gate.opened
        tick: gate.tick
        onCracked: gate.show("granted")
    }

    property real jolt: 0

    Item {
        width: parent.width
        height: parent.height
        x: gate.jolt
        visible: !gate.busy
        opacity: gate.scene === "denied" ? 0.12 : 1

        StatusView {
            id: statusView
            anchors.fill: parent
            visible: !gate.busy && !loginView.visible && !unlockView.visible
        }
        LoginView {
            id: loginView
            anchors.fill: parent
            visible: !gate.busy && gate.session.stage === "loggedOut"
        }
        UnlockView {
            id: unlockView
            anchors.fill: parent
            visible: !gate.busy && (gate.session.stage === "locked" || gate.session.stage === "unlocking")
            onSubmitted: password => gate.session.unlock(password)
            onTyped: {
                gate.typed()
                if (gate.scene === "denied") // enough of it
                    gate.show("prompt")
            }
        }
    }

    // Red copies, shaken apart.
    Item {
        anchors.fill: parent
        visible: gate.scene === "denied"

        Repeater {
            model: 2
            delegate: Mono {
                required property int index
                anchors.centerIn: parent
                anchors.horizontalCenterOffset: gate.jolt * (index ? -1.6 : 1.6)
                anchors.verticalCenterOffset: index ? 3 : -3
                text: qsTr("ACCESS DENIED")
                color: index ? theme.alarm : theme.foreground
                opacity: index ? 0.9 : 0.35
                font { bold: true; pixelSize: Math.min(76, gate.width / 9.5) }
            }
        }
        Mono {
            objectName: "deniedMessage"
            anchors { horizontalCenter: parent.horizontalCenter; top: parent.verticalCenter; topMargin: 64 }
            width: Math.min(implicitWidth, parent.width - 32)
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignHCenter
            text: gate.session.message
            font.pixelSize: 15
        }
    }

    Rectangle {
        id: granted
        objectName: "granted"
        anchors.centerIn: parent
        visible: gate.scene === "granted"
        width: grantedText.implicitWidth + 48
        height: grantedText.implicitHeight + 28
        color: theme.accent

        Mono {
            id: grantedText
            anchors.centerIn: parent
            text: qsTr("ACCESS GRANTED")
            color: theme.accentForeground
            font { bold: true; pixelSize: Math.min(68, (gate.width - 80) / 8.8) }
        }
    }

    Rectangle {
        id: flash
        anchors.fill: parent
        color: gate.ink
        opacity: 0
    }

    SequentialAnimation {
        id: slam
        ParallelAnimation {
            NumberAnimation { target: granted; property: "scale"; from: 3.2; to: 1; duration: 130 * gate.slowness; easing.type: Easing.InCubic }
            NumberAnimation { target: granted; property: "opacity"; from: 0; to: 1; duration: 90 * gate.slowness }
        }
        PropertyAction { target: flash; property: "opacity"; value: 0.7 }
        NumberAnimation { target: flash; property: "opacity"; to: 0; duration: 260 * gate.slowness }
        PauseAnimation { duration: 330 * gate.slowness }
        ScriptAction { script: gate.show("open") }
    }

    SequentialAnimation {
        id: shake
        PropertyAction { target: flash; property: "opacity"; value: 0.5 }
        ParallelAnimation {
            NumberAnimation { target: flash; property: "opacity"; to: 0; duration: 300 }
            SequentialAnimation {
                loops: 5
                NumberAnimation { target: gate; property: "jolt"; to: 14; duration: 30 }
                NumberAnimation { target: gate; property: "jolt"; to: -11; duration: 40 }
                NumberAnimation { target: gate; property: "jolt"; to: 3; duration: 30 }
            }
        }
        PropertyAction { target: gate; property: "jolt"; value: 0 }
        PauseAnimation { duration: 450 }
        ScriptAction { script: gate.show("prompt") }
    }
}
