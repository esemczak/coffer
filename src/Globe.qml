import QtQuick

// A wireframe sphere. It turns while `running`; poke() gives it a push that
// dies away, so at rest it costs nothing.
Canvas {
    id: globe

    property color ink
    property bool running: false
    property bool live: true // or it is held still, and forgets a push
    property real cruise: 0.02 // radians a frame, while running

    property int frame: 33 // milliseconds
    property real angle: 0.4
    property real push: 0
    readonly property bool turning: visible && live && (running || push > 0)

    function poke(strength) {
        push = Math.max(push, strength || 0.09)
    }

    onLiveChanged: if (!live) push = 0
    onInkChanged: requestPaint()
    onWidthChanged: requestPaint()
    onHeightChanged: requestPaint()

    Timer {
        interval: globe.frame
        repeat: true
        running: globe.turning
        onTriggered: {
            globe.angle += Math.max(globe.push, globe.running ? globe.cruise : 0)
            globe.push = globe.push * 0.965 < 0.003 ? 0 : globe.push * 0.965
            globe.requestPaint()
        }
    }

    onPaint: {
        const g = getContext("2d")
        const radius = Math.min(width, height) / 2 - 3, centerX = width / 2, centerY = height / 2, tilt = 0.38
        g.reset()
        g.strokeStyle = ink
        g.lineWidth = 1

        function point(latitude, longitude) {
            const x = Math.cos(latitude) * Math.sin(longitude)
            const y = Math.sin(latitude)
            const z = Math.cos(latitude) * Math.cos(longitude)
            return [x, y * Math.cos(tilt) - z * Math.sin(tilt), y * Math.sin(tilt) + z * Math.cos(tilt)]
        }
        function circle(at) {
            for (let i = 0; i < 40; ++i) {
                const a = at(i / 40 * 2 * Math.PI), b = at((i + 1) / 40 * 2 * Math.PI)
                g.globalAlpha = a[2] + b[2] > 0 ? 0.95 : 0.22 // the far side is fainter
                g.beginPath()
                g.moveTo(centerX + a[0] * radius, centerY + a[1] * radius)
                g.lineTo(centerX + b[0] * radius, centerY + b[1] * radius)
                g.stroke()
            }
        }
        for (let meridian = 0; meridian < 6; ++meridian)
            circle(t => point(t, angle + meridian * Math.PI / 6))
        for (let parallel = -2; parallel <= 2; ++parallel)
            circle(t => point(parallel * Math.PI / 6, t))
    }
}
