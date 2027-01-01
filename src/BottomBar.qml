import QtQuick

// The last line of the window: what the last key did, what is wrong, or which
// keys there are; and how long a copied secret stays on the clipboard.
Rectangle {
    id: bar

    property Item text: null // the open text, or null
    property bool narrow
    property bool countsElsewhere // the terminal shows the countdown
    readonly property var browser: backend.browser
    readonly property int seconds: browser.clipboard.secondsLeft
    readonly property var editor: browser.editor
    readonly property var typed: text || (editor.open ? editor : null) // where `:` is typed
    readonly property string said: typed && typed.message !== "" ? typed.message : browser.message

    implicitHeight: Math.max(26, middle.height + 10)
    color: theme.deep

    function modeName(mode) {
        switch (mode) {
        case "insert": return qsTr("INSERT")
        case "visual": return qsTr("VISUAL")
        case "visualLine": return qsTr("VISUAL LINE")
        case "command": return qsTr("COMMAND")
        default: return qsTr("NORMAL")
        }
    }

    Rectangle {
        width: parent.width
        height: 1
        color: theme.line
    }
    Mono {
        id: mode
        objectName: "barMode"
        anchors { left: parent.left; leftMargin: 14; top: middle.top }
        visible: bar.typed !== null
        text: bar.typed ? bar.modeName(bar.typed.mode) : ""
        color: theme.ink
        font { pixelSize: 11; bold: true }
    }
    Item {
        id: middle
        anchors {
            left: parent.left; leftMargin: 14 + (mode.visible ? mode.implicitWidth + 14 : 0)
            right: parent.right
            rightMargin: 14 + (aside.visible ? aside.implicitWidth + 12 : doing.visible ? doing.implicitWidth + 12
                               : syncing.visible ? syncing.implicitWidth + 12 : 0)
            verticalCenter: parent.verticalCenter
        }
        height: childrenRect.height

        component Line: Mono {
            width: middle.width
            font.pixelSize: 11
            wrapMode: Text.Wrap
            maximumLineCount: 3
            elide: Text.ElideRight
        }
        Line {
            objectName: "barPending"
            visible: bar.browser.pending !== ""
            maximumLineCount: 6
            text: bar.browser.pending + "…" + (bar.countsElsewhere || bar.browser.pendingHelp === "" ? "" : "    " + bar.browser.pendingHelp)
            color: theme.ink
        }
        Line {
            id: message
            objectName: "barMessage"
            visible: bar.browser.pending === "" && bar.said !== ""
            text: bar.said
            color: bar.browser.refused || (bar.typed && bar.typed.message !== "" && bar.typed.mode !== "command")
                   ? theme.alarm : theme.foreground
            Accessible.role: Accessible.StatusBar
        }
        Line {
            id: problem
            objectName: "problem"
            visible: bar.browser.pending === "" && bar.said === "" && text !== "" && !bar.editor.open
            text: bar.browser.problem
            maximumLineCount: 6 // there may be two, in a narrow window
            color: theme.alarm
            Accessible.role: Accessible.AlertMessage
        }
        Line {
            objectName: "barHints"
            visible: bar.browser.pending === "" && bar.said === "" && (bar.editor.open || (bar.browser.problem === "" && bar.text === null))
            maximumLineCount: 1
            wrapMode: Text.NoWrap
            text: bar.editor.open && bar.text && bar.text.mode === "insert" ? qsTr("Esc end inserting   Tab next   Ctrl+S save")
                : bar.editor.open ? bar.editor.hint
                : bar.narrow ? qsTr("? keys   / search   gh folders")
                             : qsTr("? keys   / search   yy copy   yp password   gr show   gx open   gs sync   Ctrl+L lock")
            color: theme.dim
            TapHandler { onTapped: if (!bar.editor.open) bar.browser.help(true) }
        }
    }
    Mono {
        id: aside
        objectName: "countdown"
        anchors { right: parent.right; rightMargin: 14; top: middle.top }
        visible: bar.seconds > 0 && !bar.countsElsewhere && !doing.visible
        text: {
            const name = bar.browser.secretCopied
            const most = bar.narrow ? 12 : 30
            return qsTr("%1: %2 s left").arg(name.length > most ? name.slice(0, most) + "…" : name).arg(bar.seconds)
        }
        color: bar.seconds <= 5 ? theme.alarm : theme.ink
        font { pixelSize: 11; bold: true }
    }
    Mono {
        id: doing
        objectName: "doing"
        anchors { right: parent.right; rightMargin: 14; top: middle.top }
        visible: text !== "" && text !== bar.said
        text: bar.browser.doing
        color: theme.ink
        font.pixelSize: 11
    }
    Mono {
        id: syncing
        objectName: "syncing"
        anchors { right: parent.right; rightMargin: 14; top: middle.top }
        visible: bar.browser.syncing && bar.seconds === 0 && !bar.narrow && bar.said === "" && !doing.visible
        text: qsTr("Syncing…")
        color: theme.dim
        font.pixelSize: 11
    }
}
