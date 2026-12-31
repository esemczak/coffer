import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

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

    // Out of sight at once; the rest takes a moment, and ends the app.
    onClosing: close => {
        close.accepted = false
        win.hide()
        backend.quit()
    }

    Shortcut { sequence: "Ctrl+Q"; onActivated: win.close() }
    Shortcut { sequence: "Q"; enabled: win.open; onActivated: win.close() }
    // Also in the middle of the unlock effect.
    Shortcut { sequence: "Ctrl+L"; enabled: win.unlocking || win.unlocked; onActivated: backend.lock() }
    Shortcut {
        sequence: "Shift+T"
        enabled: win.open
        onActivated: backend.settings.effects = !backend.settings.effects
    }

    Connections {
        target: backend
        function onLocked(calmly) {
            if (calmly && backend.settings.effects)
                lockEffect.start()
        }
    }

    // Right-to-left languages mirror the window; the Translator sets the
    // application's layout direction.
    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        // Holds the place of the vault's panes.
        ColumnLayout {
            objectName: "vault"
            anchors.centerIn: parent
            width: Math.min(440, parent.width - 32)
            visible: win.open
            spacing: 12

            Decrypt {
                Layout.fillWidth: true
                value: win.open ? qsTr("The vault is open") : ""
                effects: backend.settings.effects
                font.pixelSize: 20
                color: theme.ink
            }
            Mono {
                objectName: "itemCount"
                Layout.fillWidth: true
                visible: backend.itemCount >= 0
                text: qsTr("%Ln items", "", backend.itemCount)
            }
            Mono {
                objectName: "offline"
                Layout.fillWidth: true
                visible: backend.session.offline
                text: qsTr("Syncing failed, so this may be out of date.")
                color: theme.alarm
                wrapMode: Text.Wrap
            }
            Mono {
                Layout.fillWidth: true
                text: backend.settings.effects ? qsTr("Ctrl+L lock   T effects off   Q quit")
                                               : qsTr("Ctrl+L lock   T effects on   Q quit")
                color: theme.dim
                wrapMode: Text.Wrap
            }
        }

        Gate {
            id: gate
            objectName: "gate"
            anchors.fill: parent
            focus: true
        }

        LockEffect {
            id: lockEffect
            objectName: "lockEffect"
            anchors.fill: parent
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
