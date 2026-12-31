import QtQuick

// Faint lines over everything, like an old screen's.
Canvas {
    opacity: theme.light ? 0.04 : 0.1 // black shows more on a light ground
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
