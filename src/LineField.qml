import QtQuick

// A labelled text field on one thin line.
FocusScope {
    id: field

    property string label
    property bool secret: false
    property alias text: input.text
    property alias readOnly: input.readOnly
    property var intercept: null // gets each key first, and says whether it took it
    signal accepted()
    signal typed() // any key, before it does anything

    function selectFrom(position) {
        input.select(position, input.length)
    }
    function clear() {
        input.clear()
    }

    implicitHeight: 46
    activeFocusOnTab: false // the input is

    // Qt tells screen readers nothing about a secret input except that it is
    // one, not even its name. So the name is on a group around it.
    Accessible.role: Accessible.Grouping
    Accessible.name: label
    Accessible.ignored: !secret

    Mono {
        id: caption
        width: parent.width
        text: field.label
        font.pixelSize: 11
        color: theme.dim
        elide: Text.ElideRight
    }

    TextInput {
        id: input
        objectName: field.objectName + "Input"
        anchors { left: parent.left; right: parent.right; top: caption.bottom; topMargin: 5 }
        focus: true
        activeFocusOnTab: true
        Accessible.role: Accessible.EditableText
        Accessible.name: field.label
        clip: true
        selectByMouse: true
        color: theme.foreground
        selectionColor: theme.accent
        selectedTextColor: theme.accentForeground
        font { family: "monospace"; pixelSize: 14; features: { "calt": 0 } }
        echoMode: field.secret ? TextInput.Password : TextInput.Normal
        passwordCharacter: "█"
        inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                          | (field.secret ? Qt.ImhHiddenText | Qt.ImhSensitiveData : 0)
        // A key was pressed here: until then, repeats are of the one that led here.
        property bool pressed
        onActiveFocusChanged: pressed = false
        Keys.onPressed: event => {
            if (event.isAutoRepeat && !pressed) {
                event.accepted = true
                return
            }
            pressed = true
            field.typed()
            if (field.intercept && field.intercept(event)) {
                event.accepted = true
                return
            }
            event.accepted = false
        }
        onAccepted: field.accepted()

        cursorDelegate: Rectangle {
            id: cursor
            width: 8
            color: theme.ink
            visible: input.activeFocus
            SequentialAnimation on opacity {
                running: cursor.visible && field.Window.active
                loops: Animation.Infinite
                PropertyAction { value: 1 }
                PauseAnimation { duration: 500 }
                PropertyAction { value: 0 }
                PauseAnimation { duration: 400 }
            }
        }
    }

    Rectangle {
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
        height: 1
        color: input.activeFocus ? theme.ink : theme.line
    }

    TapHandler {
        onTapped: input.forceActiveFocus()
    }
}
