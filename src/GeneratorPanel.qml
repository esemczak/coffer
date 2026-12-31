import QtQuick

// Makes a password, and uses it only when told to.
Overlay {
    id: panel

    readonly property var generator: backend.browser.editor.generator

    heading: qsTr("Generate a password")
    visible: generator.open
    onDismissed: generator.close()

    Keys.onPressed: event => {
        event.accepted = true
        generator.press(event.key, event.modifiers, event.text, event.isAutoRepeat)
    }

    component Line: Item {
        id: line
        property int number
        property string label
        property string value
        property bool able: true
        objectName: "generatorLine" + number
        width: parent.width
        height: 28
        Accessible.role: Accessible.ListItem
        Accessible.name: value === "" ? label : label + ": " + value
        Accessible.selected: panel.generator.row === number
        Accessible.onPressAction: panel.generator.click(number)
        CursorRow {
            anchors.fill: parent
            on: panel.generator.row === line.number
            active: true
        }
        Mono {
            anchors { left: parent.left; leftMargin: 14; verticalCenter: parent.verticalCenter }
            text: line.label
            color: line.able ? theme.foreground : theme.dim
        }
        Mono {
            anchors { right: parent.right; rightMargin: 14; verticalCenter: parent.verticalCenter }
            visible: line.number !== 0
            text: line.value
            color: theme.ink
        }
        MouseArea { // unlike a TapHandler, keeps the click from the panes
            property bool begun // or the first of two clicks opened the panel
            anchors.fill: parent
            onVisibleChanged: begun = false
            onClicked: {
                begun = true
                panel.generator.click(line.number)
            }
            onDoubleClicked: if (begun) panel.generator.click(line.number)
        }
    }

    Item {
        width: parent.width
        height: made.height + 22
        Mono {
            id: made
            objectName: "generated"
            anchors { left: parent.left; right: parent.right; top: parent.top; topMargin: 20 }
            text: panel.generator.password
            color: panel.generator.shown ? theme.ink : theme.foreground
            font.pixelSize: 14
            wrapMode: Text.WrapAnywhere
            maximumLineCount: 6
            Accessible.ignored: true // it is a secret
        }
        TextButton {
            objectName: "generatorShow"
            anchors.right: parent.right
            text: panel.generator.shown ? qsTr("hide") : qsTr("show")
            onClicked: panel.generator.toggleShown()
        }
    }
    Column {
        width: parent.width
        Line {
            id: length
            number: 0
            label: qsTr("Length")
            value: panel.generator.length
            Row {
                anchors { right: parent.right; rightMargin: 8; verticalCenter: parent.verticalCenter }
                TextButton {
                    objectName: "shorter"
                    width: 24; height: 28
                    horizontalAlignment: Text.AlignHCenter
                    font.pixelSize: 14
                    text: "‹"
                    Accessible.name: qsTr("Shorter")
                    onClicked: panel.generator.changeLength(-1)
                }
                Mono {
                    height: 28
                    verticalAlignment: Text.AlignVCenter
                    text: panel.generator.length
                    color: theme.ink
                }
                TextButton {
                    objectName: "longer"
                    width: 24; height: 28
                    horizontalAlignment: Text.AlignHCenter
                    font.pixelSize: 14
                    text: "›"
                    Accessible.name: qsTr("Longer")
                    onClicked: panel.generator.changeLength(1)
                }
            }
        }
        Line { number: 1; label: qsTr("Capital letters"); value: panel.generator.uppercase ? qsTr("Yes") : qsTr("No") }
        Line { number: 2; label: qsTr("Small letters"); value: panel.generator.lowercase ? qsTr("Yes") : qsTr("No") }
        Line { number: 3; label: qsTr("Digits"); value: panel.generator.digits ? qsTr("Yes") : qsTr("No") }
        Line { number: 4; label: qsTr("Symbols"); value: panel.generator.symbols ? qsTr("Yes") : qsTr("No") }
        Line { number: 5; label: qsTr("Make another") }
        Line { number: 6; label: qsTr("Use this password"); able: panel.generator.ready }
    }
    Mono {
        objectName: "generatorMessage"
        width: parent.width
        visible: text !== ""
        text: panel.generator.message
        color: theme.alarm
        wrapMode: Text.Wrap
    }
    Mono {
        width: parent.width
        text: qsTr("h l change   Enter do it   gr show   Esc go back")
        color: theme.dim
        font.pixelSize: 11
        wrapMode: Text.Wrap
    }
}
