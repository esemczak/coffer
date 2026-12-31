import QtQuick

// One row of the form. Hidden secrets come here as dots already.
Item {
    id: row

    required property string key
    required property string label
    required property string value
    required property string kind
    required property bool hidden
    required property bool secret
    required property bool removable
    required property bool first

    readonly property var editor: backend.browser.editor
    readonly property bool on: key === editor.current
    readonly property bool typing: on && editor.typing
    readonly property bool typed: kind === "line" || kind === "text"
    readonly property bool action: kind === "action"
    readonly property Item text: loader.item
    readonly property int gap: first ? 12 : 0 // before a group
    readonly property int above: gap + (action ? 8 : 24) // the value

    signal cursorMoved(rect at) // in this item's coordinates

    objectName: "form:" + key
    height: above + (typing && text ? text.implicitHeight : still.implicitHeight) + (action ? 8 : 10)
    Accessible.role: action ? Accessible.Button : Accessible.ListItem
    Accessible.name: action ? label : secret ? label : label + ": " + value
    Accessible.selected: on
    Accessible.onPressAction: editor.click(key)

    CursorRow {
        anchors { fill: parent; topMargin: row.gap }
        on: row.on
        active: !row.typing // the text has a cursor of its own
    }
    TapHandler {
        enabled: !row.typing
        onTapped: row.editor.click(row.key)
    }

    Mono {
        id: caption
        anchors {
            left: parent.left; leftMargin: 20
            right: buttons.left; rightMargin: 10
            top: parent.top; topMargin: row.gap + 7
        }
        visible: !row.action
        text: row.label
        color: row.on ? theme.ink : theme.dim
        font.pixelSize: 11
        elide: Text.ElideRight
        maximumLineCount: 1
        horizontalAlignment: Text.AlignLeft
    }
    Row {
        id: buttons
        anchors { right: parent.right; rightMargin: 14; top: parent.top; topMargin: row.gap + 4 }
        spacing: 12
        TextButton {
            objectName: "formShow:" + row.key
            visible: row.secret && row.value !== ""
            text: row.editor.revealed ? qsTr("hide") : qsTr("show")
            onClicked: row.editor.toggleSecrets()
        }
        TextButton {
            objectName: "formRemove:" + row.key
            visible: row.removable
            text: qsTr("remove")
            onClicked: row.editor.remove(row.key)
        }
    }

    Mono {
        id: still
        objectName: "formValue"
        anchors {
            left: parent.left; leftMargin: 20
            right: parent.right; rightMargin: 20
            top: parent.top; topMargin: row.above
        }
        visible: !row.typing
        Accessible.ignored: true // the row says it, unless it is a secret
        text: row.action ? "+ " + row.label
                         : row.hidden || row.typed ? row.value
                         : row.kind === "switch" ? row.value
                         : "‹ " + row.value + " ›"
        color: row.action || (row.secret && !row.hidden) ? theme.ink : theme.foreground
        font.pixelSize: row.action ? 13 : 14
        wrapMode: Text.WrapAtWordBoundaryOrAnywhere
    }
    Loader {
        id: loader
        anchors { left: still.left; right: still.right; top: still.top }
        active: row.typing
        sourceComponent: VimTextField {
            objectName: "formText"
            label: row.label
            font { family: "monospace"; features: { "calt": 0 }; pixelSize: 14 }
            enabled: !row.editor.saving
            Component.onCompleted: row.editor.attach(this)
            onCursorAtChanged: row.cursorMoved(Qt.rect(loader.x + cursorAt.x, loader.y + cursorAt.y,
                                                       cursorAt.width, cursorAt.height))
        }
    }
    Rectangle { // where something can be typed
        anchors { left: still.left; right: still.right; bottom: parent.bottom; bottomMargin: 4 }
        height: 1
        color: row.typing ? theme.ink : theme.line
        visible: row.typed
    }
}
