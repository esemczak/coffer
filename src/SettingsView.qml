import QtQuick

// The settings, over the panes.
Overlay {
    id: panel

    readonly property var box: backend.browser.settingsBox

    heading: qsTr("Settings")
    boxWidth: 480
    visible: box.open
    onDismissed: box.close()

    Keys.onPressed: event => {
        event.accepted = true
        box.press(event.key, event.modifiers, event.text, event.isAutoRepeat)
    }

    component Line: Item {
        id: line
        property int number
        property string label
        property string value
        width: parent.width
        height: 32
        Accessible.role: Accessible.ListItem
        Accessible.name: label + ": " + value
        Accessible.selected: panel.box.row === number
        Accessible.onPressAction: panel.box.click(number)
        CursorRow {
            anchors.fill: parent
            on: panel.box.row === line.number
            active: true
        }
        Mono {
            anchors { left: parent.left; leftMargin: 14; right: value.left; rightMargin: 8; verticalCenter: parent.verticalCenter }
            text: line.label
            elide: Text.ElideRight
        }
        Mono {
            id: value
            anchors { right: parent.right; rightMargin: line.number === 1 ? 34 : 14; verticalCenter: parent.verticalCenter }
            text: line.value
            color: theme.ink
        }
        MouseArea { // unlike a TapHandler, keeps the click from the panes
            property bool begun // or the first of two clicks opened the panel
            anchors.fill: parent
            onVisibleChanged: begun = false
            onClicked: {
                begun = true
                panel.box.click(line.number)
            }
            onDoubleClicked: if (begun) panel.box.click(line.number)
        }
    }
    component Step: TextButton {
        width: 24
        height: 32
        horizontalAlignment: Text.AlignHCenter
        font.pixelSize: 14
    }

    Column {
        width: parent.width
        Line {
            objectName: "setting:editing"
            number: 0
            label: qsTr("Editing the vault")
            value: backend.settings.editingEnabled ? qsTr("On") : qsTr("Off")
        }
        Line {
            id: idle
            objectName: "setting:idle"
            number: 1
            label: qsTr("Lock when nobody is here for")
            value: qsTr("%1 min").arg(backend.settings.idleMinutes)
            Step {
                objectName: "idleLess"
                anchors { right: more.left; rightMargin: value.implicitWidth + 4 }
                text: "‹"
                Accessible.name: qsTr("Shorter")
                onClicked: panel.box.changeIdle(-1)
                Mono { id: value; visible: false; text: idle.value }
            }
            Step {
                id: more
                objectName: "idleMore"
                anchors { right: parent.right; rightMargin: 8 }
                text: "›"
                Accessible.name: qsTr("Longer")
                onClicked: panel.box.changeIdle(1)
            }
        }
        Line {
            objectName: "setting:effects"
            number: 2
            label: qsTr("Effects")
            value: backend.settings.effects ? qsTr("On") : qsTr("Off")
        }
        Line {
            objectName: "setting:terminal"
            number: 3
            label: qsTr("Terminal, where there is room")
            value: backend.settings.terminal ? qsTr("On") : qsTr("Off")
        }
    }
    Item {
        width: parent.width
        height: Math.max(hint.height, close.height)
        Mono {
            id: hint
            anchors { left: parent.left; right: close.left; rightMargin: 12 }
            text: qsTr("j k move   Enter or h l change   Esc close")
            color: theme.dim
            font.pixelSize: 11
            wrapMode: Text.Wrap
        }
        TextButton {
            id: close
            objectName: "settingsClose"
            anchors.right: parent.right
            text: qsTr("close")
            onClicked: panel.box.close()
        }
    }
}
