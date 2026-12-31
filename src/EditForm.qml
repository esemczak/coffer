import QtQuick

// The form for one item, in the details pane. The Editor has all of it; this
// draws it and gives it the keys.
Item {
    id: form

    readonly property var browser: backend.browser
    readonly property var editor: browser.editor
    property bool alone // the list is out of sight, so there is a way back
    // The current row's text, or null.
    property Item text: null
    readonly property Item keyboard: text && editor.typing && !editor.saving ? text : form

    function scrollTo(y) {
        list.contentY = Math.max(0, Math.min(list.contentHeight - list.height, y))
    }
    function show(top, bottom) {
        if (top < list.contentY || bottom - top > list.height)
            scrollTo(top)
        else if (bottom > list.contentY + list.height)
            scrollTo(bottom - list.height)
    }
    function showRow() {
        for (let i = 0; i < rows.count; ++i) {
            const row = rows.itemAt(i)
            if (row && row.on && !(row.typing && row.height > list.height)) // or its cursor sees to that
                show(row.y, row.y + row.height)
        }
    }

    Keys.onPressed: event => {
        event.accepted = activeFocus
        if (activeFocus)
            editor.press(event.key, event.modifiers, event.text, event.isAutoRepeat)
    }
    Connections {
        target: form.editor
        function onMoved() { Qt.callLater(form.showRow) } // once the rows have their places
        function onOpenChanged() { list.contentY = 0 }
        function onScrolled(halfPages) { form.scrollTo(list.contentY + halfPages * Math.floor(list.height / 2)) }
    }
    onHeightChanged: Qt.callLater(showRow)
    onWidthChanged: Qt.callLater(showRow)

    PaneHead {
        id: head
        objectName: "leaveForm"
        width: parent.width
        label: form.editor.heading
        on: true
        note: form.editor.dirty ? qsTr("unsaved changes") : ""
        back: form.alone ? "‹" : ""
        backName: qsTr("Back to the items")
        onBackClicked: form.browser.goTo(1)
    }
    Flickable {
        id: list
        objectName: "formList"
        anchors { top: head.bottom; bottom: foot.top; left: parent.left; right: parent.right }
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        contentHeight: column.height

        Column {
            id: column
            width: list.width
            bottomPadding: 8
            Repeater {
                id: rows
                model: form.editor.rows
                delegate: FormRow {
                    width: column.width
                    onTextChanged: {
                        if (text)
                            form.text = text
                        else if (on || !form.editor.typing)
                            form.text = null
                    }
                    onCursorMoved: at => form.show(y + at.y - 24, y + at.y + at.height + 24)
                }
            }
        }
    }
    ScrollMark { of: list }

    Rectangle {
        id: foot
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
        height: (problem.visible ? problem.height + 8 : 0) + 46
        color: "transparent"

        Rectangle {
            width: parent.width
            height: 1
            color: theme.line
        }
        Mono {
            id: problem
            objectName: "formProblem"
            anchors { left: parent.left; right: parent.right; top: parent.top; leftMargin: 20; rightMargin: 20; topMargin: 8 }
            visible: text !== ""
            text: form.editor.problem
            color: theme.alarm
            wrapMode: Text.Wrap
            maximumLineCount: 5
            elide: Text.ElideRight
            Accessible.role: Accessible.AlertMessage
            Accessible.name: text
        }
        Row {
            anchors { left: parent.left; leftMargin: 20; bottom: parent.bottom; bottomMargin: 8 }
            spacing: 10
            LineButton {
                objectName: "formSave"
                visible: !form.editor.saving
                activeFocusOnTab: false // :w does it
                text: qsTr("Save")
                onClicked: form.editor.save()
            }
            LineButton {
                objectName: "formClose"
                visible: !form.editor.saving
                activeFocusOnTab: false
                text: qsTr("Close")
                onClicked: form.editor.leave()
            }
            Mono {
                objectName: "formState"
                visible: form.editor.saving
                height: 30
                verticalAlignment: Text.AlignVCenter
                text: form.editor.saving ? qsTr("Saving…") : ""
                color: theme.ink
            }
        }
    }
}
