import QtQuick

// Glyphs falling behind the lock screen.
Canvas {
    id: rain

    property color ink
    property bool running: false
    property real pace: 1

    property var drops: []
    readonly property int cell: 16
    readonly property string glyphs: "01アイウエオカキクケコサシスセソ<>#$%+*=ΔΣΨ"

    onInkChanged: requestPaint()

    Timer {
        interval: 60
        repeat: true
        running: rain.running && rain.visible
        onTriggered: {
            const rows = Math.ceil(rain.height / rain.cell)
            for (const drop of rain.drops) {
                drop.y += drop.speed * rain.pace
                if (drop.y - drop.length > rows)
                    drop.y = -Math.random() * 12
            }
            rain.requestPaint()
        }
    }

    onPaint: {
        const g = getContext("2d")
        const columns = Math.ceil(width / cell), rows = Math.ceil(height / cell)
        g.reset()
        g.font = "13px monospace"
        g.fillStyle = ink
        while (drops.length < columns)
            drops.push({ y: Math.random() * rows * 2 - rows, speed: 0.25 + Math.random() * 0.6, length: 5 + Math.random() * 14 })
        for (let x = 0; x < columns; ++x) {
            const drop = drops[x]
            for (let i = 0; i < drop.length; ++i) {
                const y = Math.floor(drop.y) - i
                if (y < 0 || y > rows)
                    continue
                g.globalAlpha = i === 0 ? 1 : 0.55 * (1 - i / drop.length)
                const flicker = i === 0 ? Math.floor(Math.random() * 9) : 0
                g.fillText(glyphs[(x * 7 + y * 13 + flicker) % glyphs.length], x * cell, y * cell)
            }
        }
    }
}
