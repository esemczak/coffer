import QtQuick

// Faint lines over everything, like an old screen's.
Canvas {
    opacity: 0.1
    onWidthChanged: requestPaint()
    onHeightChanged: requestPaint()
    onPaint: {
        const g = getContext("2d")
        g.reset()
        g.fillStyle = "black"
        for (let y = 0; y < height; y += 3)
            g.fillRect(0, y, width, 1)
    }
}
