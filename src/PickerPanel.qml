import QtQuick

// The list of folders to choose from, which filters as you type.
Overlay {
    id: panel

    readonly property var picker: backend.browser.picker
    readonly property Item input: search

    heading: picker.heading
    visible: picker.open
    onDismissed: picker.close()

    Keys.onPressed: event => event.accepted = true
    Connections {
        target: panel.picker
        function onChanged() {
            if (search.text !== panel.picker.text && !panel.picker.open)
                search.text = ""
            list.positionViewAtIndex(panel.picker.row, ListView.Contain)
        }
    }
    Connections {
        target: backend.browser
        function onForgotten() { list.forceLayout() }
    }

    LineField {
        id: search
        objectName: "pickerText"
        width: parent.width
        label: qsTr("Folder")
        readOnly: panel.picker.busy
        intercept: event => panel.picker.press(event.key, event.modifiers, event.isAutoRepeat)
        onTextChanged: panel.picker.text = text
    }
    ListView {
        id: list
        objectName: "pickerList"
        width: parent.width
        height: Math.min(contentHeight, Math.max(56, Math.min(336, panel.roomForContent - 130)))
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        currentIndex: -1
        model: panel.picker.rows
        delegate: Item {
            id: row
            required property int index
            required property string key
            required property string name
            objectName: "pick:" + key
            width: list.width
            height: 28
            Accessible.role: Accessible.ListItem
            Accessible.name: label.text
            Accessible.selected: index === panel.picker.row
            Accessible.onPressAction: panel.picker.click(index)
            CursorRow {
                anchors.fill: parent
                on: row.index === panel.picker.row
                active: true
            }
            Mono {
                id: label
                anchors { left: parent.left; leftMargin: 14; right: parent.right; rightMargin: 10; verticalCenter: parent.verticalCenter }
                text: row.name.slice(0, 300).replace(/\s+/g, " ")
                color: row.key === "create" ? theme.ink : theme.foreground
                elide: Text.ElideMiddle // the end of a long name tells most
                maximumLineCount: 1
                horizontalAlignment: Text.AlignLeft
            }
            MouseArea { // unlike a TapHandler, keeps the click from the panes
                anchors.fill: parent
                onClicked: panel.picker.click(row.index)
                onDoubleClicked: {} // the first click may have opened this
            }
        }
    }
    Mono {
        objectName: "pickerProblem"
        width: parent.width
        visible: text !== ""
        text: panel.picker.busy ? qsTr("Making the folder…") : panel.picker.problem
        color: panel.picker.busy ? theme.ink : theme.alarm
        wrapMode: Text.Wrap
    }
    Mono {
        width: parent.width
        text: qsTr("type to filter   ↑ ↓ move   Enter choose   Esc go back")
        color: theme.dim
        font.pixelSize: 11
        wrapMode: Text.Wrap
    }
}
