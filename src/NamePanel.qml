import QtQuick

// Asks for the name of a folder, on one plain line.
Overlay {
    id: panel

    readonly property var names: backend.browser.names
    readonly property Item input: name

    heading: names.heading
    visible: names.open
    onVisibleChanged: if (!visible) name.text = ""
    onDismissed: names.close()

    Keys.onPressed: event => {
        event.accepted = true
        if (event.key === Qt.Key_Escape)
            names.close()
    }
    Connections {
        target: panel.names
        function onAsked() {
            name.text = panel.names.start
            name.selectFrom(panel.names.selected)
        }
    }

    LineField {
        id: name
        objectName: "folderName"
        width: parent.width
        label: qsTr("Name")
        readOnly: panel.names.busy
        onAccepted: panel.names.accept(text)
    }
    Mono {
        objectName: "nameProblem"
        width: parent.width
        visible: text !== ""
        text: panel.names.busy ? qsTr("Saving…") : panel.names.problem
        color: panel.names.busy ? theme.ink : theme.alarm
        wrapMode: Text.Wrap
        maximumLineCount: 8
        elide: Text.ElideRight
    }
    Mono {
        width: parent.width
        visible: text !== ""
        text: panel.names.note
        color: theme.dim
        wrapMode: Text.Wrap
    }
    Mono {
        width: parent.width
        text: qsTr("Enter save   Esc go back")
        color: theme.dim
        font.pixelSize: 11
        wrapMode: Text.Wrap
    }
}
