import QtQuick

// Text that settles character by character whenever its value changes, unless
// nobody is looking.
Mono {
    id: label

    property string value
    property bool effects: true
    property int duration: 220

    property real began: 0
    readonly property bool watched: Window.active

    readonly property string glyphs: "01<>/\\[]{}#$%&*+=?!ABCDEF89ΔΞΣΨλπ"

    elide: Text.ElideRight
    onValueChanged: start()
    onEffectsChanged: start()
    onWatchedChanged: if (!watched) start()
    Component.onCompleted: start()

    function start() {
        began = Date.now()
        if (effects && watched && value !== "")
            tick.restart()
        else
            tick.stop()
        step()
    }

    function step() {
        const settled = tick.running ? Math.floor(value.length * (Date.now() - began) / duration) : value.length
        if (settled >= value.length) {
            text = value
            tick.stop()
            return
        }
        let shown = value.slice(0, settled)
        for (let i = settled; i < value.length; ++i)
            shown += value[i] === " " || value[i] === "\n" ? value[i] : glyphs[Math.floor(Math.random() * glyphs.length)]
        text = shown
    }

    Timer {
        id: tick
        interval: 28
        repeat: true
        onTriggered: label.step()
    }
}
