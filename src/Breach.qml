import QtQuick

// The show while the vault opens: text pours down and 16 cells lock one by
// one. It says cracked() only after `open` is set. Until then the last cell
// goes on turning; from then on the rest lock twice as fast.
Item {
    id: breach

    property bool running: false
    property bool open: false
    property int tick: 46
    signal cracked()

    property int ticks: 0
    property int cells: 0
    readonly property int count: 16

    readonly property int lineHeight: 17
    readonly property int rows: Math.max(0, Math.floor(height / lineHeight) - 1)
    readonly property int scrolled: Math.max(0, ticks * 2 - rows)
    readonly property var jokes: [
        qsTr("bypassing mainframe ............ LOL"),
        qsTr("rerouting through 7 proxies .... OK"),
        qsTr("enhancing ...................... ENHANCED"),
        qsTr("reticulating splines ........... OK"),
        qsTr("ICE wall detected .............. MELTED"),
        qsTr("spoofing satellites ............ OK"),
        qsTr("hacking the planet ............. 3%"),
        qsTr("downloading more RAM ........... OK"),
        qsTr("defragmenting the cyber ........ OK"),
        qsTr("tracing the call ............... KEEP HIM TALKING")
    ]

    onRunningChanged: {
        ticks = 0
        cells = 0
    }

    Timer {
        interval: breach.tick
        repeat: true
        running: breach.running && breach.Window.active
        onTriggered: {
            ++breach.ticks
            if (breach.cells === breach.count)
                breach.cracked()
            else if (breach.open || (breach.ticks % 2 === 0 && breach.cells < breach.count - 1))
                ++breach.cells
        }
    }

    Column {
        x: 18
        y: 14
        width: parent.width - 36

        Repeater {
            model: breach.running ? Math.min(breach.ticks * 2, breach.rows) : 0
            delegate: Mono {
                required property int index
                readonly property int line: index + breach.scrolled
                readonly property bool joke: line % 5 === 0
                width: parent.width
                height: breach.lineHeight
                clip: true
                opacity: 0.6
                font.pixelSize: 11
                color: joke ? theme.ink : theme.dim
                text: joke ? "> " + breach.jokes[line / 5 % breach.jokes.length] : dump(line)

                function dump(line) {
                    let bytes = (0x7f3a00 + line * 16).toString(16) + " "
                    for (let i = 0; i < 24; ++i)
                        bytes += " " + Math.floor(Math.random() * 256).toString(16).padStart(2, "0")
                    return bytes
                }
            }
        }
    }

    Rectangle {
        anchors.centerIn: parent
        width: Math.min(560, parent.width - 24)
        height: 130
        color: theme.deep
        border { width: 1; color: theme.ink }

        Mono {
            x: 16
            y: 14
            width: parent.width - 32
            elide: Text.ElideRight
            text: qsTr("CRACKING 256-BIT CIPHER")
            color: theme.ink
            font { pixelSize: 11; bold: true; letterSpacing: 2 }
        }

        Row {
            id: row
            x: 16
            y: 44
            spacing: 4

            Repeater {
                model: breach.count
                delegate: Rectangle {
                    id: cell
                    required property int index
                    readonly property bool locked: index < breach.cells
                    width: (row.parent.width - 32 - row.spacing * (breach.count - 1)) / breach.count
                    height: 36
                    color: locked ? theme.accent : "transparent"
                    border { width: 1; color: Qt.alpha(theme.ink, 0.5) }

                    Mono {
                        anchors.centerIn: parent
                        text: "0123456789ABCDEF"[(cell.index * 7 + (cell.locked ? 0 : breach.ticks * (cell.index * 2 + 3))) % 16]
                        color: cell.locked ? theme.accentForeground : theme.ink
                        font { pixelSize: 16; bold: true }
                    }
                }
            }
        }

        Rectangle {
            x: 16
            y: 98
            width: parent.width - 32
            height: 10
            color: "transparent"
            border { width: 1; color: Qt.alpha(theme.ink, 0.5) }

            Rectangle {
                width: parent.width * breach.cells / breach.count
                height: parent.height
                color: theme.accent
            }
        }
    }
}
