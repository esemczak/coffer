import QtQuick

// The open item's fields, one under the other.
Item {
    id: pane

    readonly property var browser: backend.browser
    readonly property bool active: browser.pane === 2
    property int step: 1000 // of the rows coming in one by one
    property bool alone // the list is out of sight, so there is a way back
    // The open text, or null.
    property Item text: null
    readonly property bool editing: browser.editor.open // the form has the pane
    property alias form: form

    function rowAt(index) {
        return index >= 0 ? rows.itemAt(index) : null
    }

    function scrollTo(y) {
        list.contentY = Math.max(0, Math.min(list.contentHeight - list.height, y))
    }

    // What is higher than the pane shows its start, or as much as it can.
    function show(top, bottom) {
        const high = bottom - top > list.height
        if (high ? top > list.contentY : top < list.contentY)
            scrollTo(top)
        else if (high ? bottom < list.contentY + list.height : bottom > list.contentY + list.height)
            scrollTo(bottom - list.height)
    }

    function showField() {
        const row = rowAt(browser.fieldRow)
        if (row)
            show(row.y, row.y + row.height)
    }

    function scrollHalf(count) {
        scrollTo(list.contentY + count * Math.floor(list.height / 2))
        const down = count > 0
        const atEnd = down ? list.contentY >= list.contentHeight - list.height : list.contentY <= 0
        if (atEnd) {
            browser.reachField(down ? rows.count - 1 : 0)
            return
        }
        // The cursor stays in sight.
        let row = rowAt(browser.fieldRow)
        for (let i = 0; i < rows.count && !(row && row.y < list.contentY + list.height && row.y + row.height > list.contentY); ++i) {
            row = rowAt(i)
            browser.reachField(i)
        }
    }

    Keys.onPressed: event => {
        event.accepted = activeFocus
        if (activeFocus)
            browser.press(event.key, event.modifiers, event.text, event.isAutoRepeat, 0)
    }
    Connections {
        target: pane.browser
        function onMoved(where) {
            if (where > 0)
                Qt.callLater(pane.showField) // once the rows have their places
        }
        function onScrolled(halfPages) { pane.scrollHalf(halfPages) }
    }

    PaneHead {
        id: head
        visible: !pane.editing
        objectName: "backToItems"
        width: parent.width
        label: pane.browser.item.type
        on: pane.active
        note: pane.browser.item.note
        back: pane.alone ? "‹" : ""
        backName: qsTr("Back to the items")
        onBackClicked: pane.browser.goTo(1)
        action: pane.browser.canEdit ? qsTr("edit") : ""
        actionName: "editItem"
        onActionClicked: pane.browser.editItem()
    }
    Flickable {
        id: list
        visible: !pane.editing
        objectName: "fieldsList"
        anchors { top: head.bottom; bottom: parent.bottom; left: parent.left; right: parent.right }
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        contentHeight: column.height

        Column {
            id: column
            width: list.width
            Repeater {
                id: rows
                model: pane.browser.item.fields
                delegate: FieldRow {
                    id: field
                    width: column.width
                    opacity: pane.step > 8 + Math.min(index, 10) * 3 ? 1 : 0
                    onTextChanged: {
                        if (text)
                            pane.text = text
                        else if (inside === false)
                            pane.text = null
                    }
                    onCursorMoved: at => pane.show(y + at.y - 24, y + at.y + at.height + 24)
                }
            }
        }
    }
    ScrollMark { of: list; visible: !pane.editing && list.contentHeight > list.height + 1 }
    Mono {
        objectName: "detailsNote"
        anchors { top: list.top; topMargin: 18; left: parent.left; right: parent.right; margins: 20 }
        visible: rows.count === 0 && !pane.editing
        text: qsTr("Nothing is selected.")
        color: theme.dim
        wrapMode: Text.Wrap
    }
    EditForm {
        id: form
        objectName: "editForm"
        anchors.fill: parent
        visible: pane.editing
        alone: pane.alone
    }
}
