import QtQuick

// A plain search field on one thin line: no modes, and only the vault's keys
// Enter and Esc.
Item {
    id: line

    property int pane
    property string name // of the input, for tests
    property string query // what is searched for now
    property string hint
    property alias input: input

    height: 34

    onQueryChanged: if (input.text !== query) input.text = query

    Mono {
        id: slash
        anchors { left: parent.left; leftMargin: 14; verticalCenter: parent.verticalCenter }
        text: "/"
        color: input.activeFocus ? theme.ink : theme.dim
    }
    TextInput {
        id: input
        objectName: line.name
        anchors {
            left: slash.right; leftMargin: 8
            right: parent.right; rightMargin: 14
            verticalCenter: parent.verticalCenter
        }
        // A key was pressed here: until then, repeats are of the one that led here.
        property bool pressed

        clip: true
        selectByMouse: true
        maximumLength: 1000
        color: theme.foreground
        selectionColor: theme.accent
        selectedTextColor: theme.accentForeground
        font { family: "monospace"; pixelSize: 13; features: { "calt": 0 } }
        inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText | Qt.ImhSensitiveData
        Accessible.role: Accessible.EditableText
        Accessible.name: line.hint

        onTextEdited: backend.browser.setSearch(line.pane, text)
        onActiveFocusChanged: {
            pressed = false
            if (!activeFocus)
                return
            // A click gives it the keyboard before anybody else knows.
            backend.browser.startSearch(line.pane, backend.browser.wholeVault)
            selectAll()
        }
        Keys.onPressed: event => {
            if (event.isAutoRepeat && !pressed) {
                event.accepted = true
                return
            }
            pressed = true
            if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter || event.key === Qt.Key_Escape) {
                event.accepted = true
                if (!event.isAutoRepeat)
                    backend.browser.endSearch()
            } else if (event.key === Qt.Key_Tab || event.key === Qt.Key_Backtab) {
                event.accepted = true
            }
        }
        cursorDelegate: Rectangle {
            width: 2
            color: theme.ink
            visible: input.activeFocus
        }
    }
    Mono {
        anchors { left: input.left; right: input.right; verticalCenter: parent.verticalCenter }
        visible: input.text === ""
        text: line.hint
        color: theme.dim
        elide: Text.ElideRight
    }
    Rectangle {
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
        height: 1
        color: input.activeFocus ? theme.ink : theme.line
    }
}
