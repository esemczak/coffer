import QtQuick

// The picture turns to noise and collapses to a line, like an old television.
// It is made up from nothing: the vault is locked and out of sight already.
Item {
    id: effect

    property string noise

    function start() {
        opacity = 1
        tube.xScale = 1
        tube.yScale = 1
        flash.opacity = 0
        scramble()
        visible = true
        collapse.restart()
    }

    function stop() {
        collapse.stop()
        visible = false
    }

    function scramble() {
        const glyphs = "01<>/\\[]{}#$%&*+=?!ABCDEF89ΔΞΣΨλπ"
        const columns = Math.floor(width / 9), rows = Math.floor(height / 24)
        let text = ""
        for (let row = 0; row < rows; ++row) {
            // Words of random length, laid out like nothing in particular.
            for (let column = 0; column < columns;) {
                const word = 3 + Math.floor(Math.random() * 14)
                for (let i = 0; i < word; ++i)
                    text += glyphs[Math.floor(Math.random() * glyphs.length)]
                const gap = 2 + Math.floor(Math.random() * 10)
                text += " ".repeat(gap)
                column += word + gap
            }
            text += "\n"
        }
        noise = text
    }

    visible: false

    Timer {
        interval: 28
        repeat: true
        running: effect.visible
        onTriggered: effect.scramble()
    }

    Rectangle {
        anchors.fill: parent
        color: "black"
    }
    Rectangle {
        width: parent.width
        height: parent.height
        color: theme.background
        clip: true
        transform: Scale {
            id: tube
            origin.x: effect.width / 2
            origin.y: effect.height / 2
        }

        Mono {
            x: 14
            y: 14
            text: effect.noise
            color: theme.dim
            lineHeightMode: Text.FixedHeight
            lineHeight: 24
        }
        Rectangle {
            id: flash
            anchors.fill: parent
            color: theme.ink
            opacity: 0
        }
    }

    SequentialAnimation {
        id: collapse
        PauseAnimation { duration: 380 }
        ParallelAnimation {
            NumberAnimation { target: tube; property: "yScale"; to: 0.004; duration: 170; easing.type: Easing.InQuad }
            NumberAnimation { target: flash; property: "opacity"; to: 1; duration: 170 }
        }
        NumberAnimation { target: tube; property: "xScale"; to: 0; duration: 150; easing.type: Easing.InQuad }
        PauseAnimation { duration: 120 }
        NumberAnimation { target: effect; property: "opacity"; to: 0; duration: 300 }
        ScriptAction { script: effect.stop() }
    }
}
