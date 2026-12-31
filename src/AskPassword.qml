import QtQuick

// Asks for the master password again, for an item that wants it.
Overlay {
    id: ask

    readonly property var browser: backend.browser
    readonly property Item input: password

    heading: qsTr("Master password")
    visible: browser.asking
    // Not clear(), which could be undone.
    onVisibleChanged: password.text = ""
    onDismissed: browser.cancelAsking()

    Keys.onPressed: event => {
        event.accepted = true
        if (event.key === Qt.Key_Escape)
            browser.cancelAsking()
    }

    Mono {
        width: parent.width
        text: qsTr("This item asks for your master password before its secrets are shown or copied.")
        wrapMode: Text.Wrap
    }
    LineField {
        id: password
        objectName: "askPassword"
        width: parent.width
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
        text: qsTr("Enter to go on, Esc to leave it")
        color: theme.dim
        font.pixelSize: 11
        wrapMode: Text.Wrap
    }
}
