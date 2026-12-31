import QtQuick

// Asks for the master password again, for an item that wants it. If the
// question ends by itself it stays, without the field, and takes every key
// until it is closed: the rest of a password must not become commands.
Overlay {
    id: ask

    readonly property var browser: backend.browser
    readonly property Item input: password
    readonly property bool over: browser.askOver

    heading: qsTr("Master password")
    visible: browser.asking
    // Not clear(), which could be undone.
    onVisibleChanged: password.text = ""
    onOverChanged: password.text = ""
    onDismissed: browser.cancelAsking()

    Keys.onPressed: event => {
        event.accepted = true
        const enter = event.key === Qt.Key_Return || event.key === Qt.Key_Enter
        if (event.key === Qt.Key_Escape || (over && enter && !event.isAutoRepeat))
            browser.cancelAsking()
    }

    Mono {
        width: parent.width
        visible: !ask.over
        text: qsTr("This item asks for your master password before its secrets are shown or copied, and before it is changed or deleted.")
        wrapMode: Text.Wrap
    }
    LineField {
        id: password
        objectName: "askPassword"
        width: parent.width
        visible: !ask.over
        secret: true
        label: qsTr("Master password")
        onAccepted: {
            if (text === "" || ask.browser.checking)
                return
            const given = text
            text = ""
            ask.browser.answer(given)
        }
    }
    Mono {
        objectName: "askMessage"
        width: parent.width
        visible: text !== ""
        text: ask.browser.checking ? qsTr("Checking…") : ask.browser.askMessage
        color: ask.browser.checking ? theme.dim : theme.alarm
        wrapMode: Text.Wrap
    }
    Mono {
        width: parent.width
        text: ask.over ? qsTr("Enter or Esc to close") : qsTr("Enter to go on, Esc to leave it")
        color: theme.dim
        font.pixelSize: 11
        wrapMode: Text.Wrap
    }
}
