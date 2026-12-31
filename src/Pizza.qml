import QtQuick

// Eaten slice by slice during a sync. The last slice waits for the end of it,
// and then what is left goes quickly.
Mono {
    id: pizza

    property bool syncing: false
    property bool moving: false // or it stays as it is
    property int bite: 260 // milliseconds a slice
    property int slices: 8

    visible: syncing || (moving && slices > 0)
    onSyncingChanged: if (syncing) slices = 8
    onVisibleChanged: if (!visible) slices = 0

    color: theme.ink
    lineHeight: 0.8
    Accessible.ignored: true

    text: {
        let drawn = ""
        for (let y = -5; y <= 5; ++y) {
            for (let x = -10; x <= 10; ++x) {
                const radius = Math.hypot(x / 2, y)
                const slice = (Math.atan2(y, x / 2) / Math.PI + 1) * 4 // from 0 to 8
                drawn += radius > 5.2 || slice >= slices ? " "
                    : radius > 4.3 ? "#"
                    : Math.abs(slice - Math.round(slice)) < 0.13 ? "·"
                    : (x * 3 + y * 5) % 7 === 0 ? "O" : "~"
            }
            drawn += "\n"
        }
        return drawn.slice(0, -1)
    }

    Timer {
        interval: pizza.syncing ? pizza.bite : pizza.bite / 3
        repeat: true
        running: pizza.visible && pizza.moving && pizza.slices > (pizza.syncing ? 1 : 0)
        onTriggered: --pizza.slices
    }
}
