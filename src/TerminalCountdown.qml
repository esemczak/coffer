import QtQuick

// How long the copied secret stays on the clipboard.
Column {
    id: countdown

    property bool large
    readonly property var browser: backend.browser
    readonly property int seconds: browser.clipboard.secondsLeft

    objectName: "terminalCountdown"
    spacing: large ? 6 : 3

    component Line: Mono {
        width: countdown.width
        elide: Text.ElideRight
        maximumLineCount: 1
        horizontalAlignment: Text.AlignLeft
    }
    Line {
        text: countdown.seconds > 0 ? qsTr("SELF-DESTRUCT") : qsTr("PAYLOAD: NONE")
        color: countdown.seconds > 0 ? theme.alarm : theme.dim
        font { pixelSize: 10; letterSpacing: 1 }
    }
    Line {
        objectName: "terminalSeconds"
        text: Math.floor(countdown.seconds / 60).toString().padStart(2, "0") + ":"
              + (countdown.seconds % 60).toString().padStart(2, "0")
        color: countdown.seconds === 0 ? Qt.alpha(theme.dim, 0.4) : countdown.seconds <= 5 ? theme.alarm : theme.ink
        font { pixelSize: countdown.large ? 36 : 24; bold: true }
    }
    Line {
        text: countdown.seconds > 0 ? countdown.browser.secretCopied : qsTr("clipboard clean")
        color: theme.dim
        font.pixelSize: 10
    }
}
