import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

ApplicationWindow {
    id: win
    width: 960
    height: 680
    minimumWidth: 360
    minimumHeight: 460
    visible: true
    title: "Coffer"
    color: theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    readonly property bool unlocking: backend.session.stage === "unlocking"
    readonly property bool unlocked: backend.session.stage === "unlocked"
    readonly property bool open: unlocked && gate.scene === "open"

    // Another window may get the rest of a command.
    onActiveChanged: {
        if (active) {
            backend.browser.cameBack()
            return
        }
        backend.browser.interrupt()
        lockEffect.stop() // and nobody watches an effect
    }

    // Also without the keyboard: a one-time code may be read here and typed
    // into the window beside this one.
    Binding {
        target: backend.browser
        property: "inSight"
        value: win.visible && win.visibility !== Window.Minimized
    }

    // An unsaved form asks first. Then out of sight at once; the rest takes a moment, and ends the app. The
    // clipboard goes first: a window without the keyboard may not clear it.
    onClosing: close => {
        close.accepted = false
        if (!backend.browser.mayClose())
            return
        backend.browser.forget()
        win.hide()
        backend.quit()
    }

    Connections {
        target: backend.browser
        function onClosable() { win.close() }
    }

    Shortcut { sequence: "Ctrl+Q"; onActivated: win.close() }
    Shortcut { sequence: "Q"; enabled: win.open && backend.browser.idle; onActivated: win.close() }
    // Also in the middle of the unlock effect.
    Shortcut { sequence: "Ctrl+L"; enabled: win.unlocking || win.unlocked; onActivated: backend.lock() }
    Connections {
        target: backend
        function onLocked(calmly) {
            if (calmly && backend.settings.effects && win.active)
                lockEffect.start()
        }
    }

    // Right-to-left languages mirror the window; the Translator sets the
    // application's layout direction.
    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        VaultView {
            objectName: "vault"
            anchors.fill: parent
            visible: win.open
        }

        Gate {
            id: gate
            objectName: "gate"
            anchors.fill: parent
            focus: true
            covered: gateQuestion.visible
        }

        LockEffect {
            id: lockEffect
            objectName: "lockEffect"
            anchors.fill: parent
        }

        // Before closing with an unsaved draft kept. In the open vault the same
        // question has its panel there.
        ChoicePanel {
            id: gateQuestion
            objectName: "gateQuestion"
            choices: backend.browser.questions
            anchors.fill: parent
            visible: choices.open && !win.open
            onVisibleChanged: if (visible) {
                lockEffect.stop()
                forceActiveFocus()
            }
        }

        // Typing the password already ends the lock effect.
        Connections {
            target: gate
            function onTyped() { lockEffect.stop() }
            function onSceneChanged() { if (gate.scene !== "prompt") lockEffect.stop() }
        }

        Scanlines {
            anchors.fill: parent
            visible: backend.settings.effects
        }
    }
}
