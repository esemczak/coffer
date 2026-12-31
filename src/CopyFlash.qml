import QtQuick

// Lights up for a moment over what was just copied, as in nvim.
Rectangle {
    id: flash

    property int pane
    property string key
    readonly property bool running: fade.running

    objectName: "flash"
    color: theme.accent
    opacity: 0

    readonly property bool watched: Window.active
    onWatchedChanged: if (!watched) fade.complete()

    Connections {
        target: backend.browser
        function onCopied(pane, key) {
            if (backend.settings.effects && flash.watched && pane === flash.pane && key === flash.key)
                fade.restart()
        }
    }
    NumberAnimation {
        id: fade
        target: flash
        property: "opacity"
        from: 0.55
        to: 0
        duration: 260
        easing.type: Easing.InQuad
    }
}
