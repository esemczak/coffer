import QtQuick

// All the keys that do something now.
Overlay {
    id: help

    readonly property var browser: backend.browser
    readonly property var lines: [
        ["h l", qsTr("to the pane before or after")],
        ["j k", qsTr("down, up; 5j goes five down")],
        ["gg G", qsTr("first, last; 12G goes to the twelfth")],
        ["Ctrl+D Ctrl+U", qsTr("half a page down, up")],
        ["Enter", qsTr("go on to the items, then the item; on a field, a cursor inside its text")],
        ["gf", qsTr("folders and types; each opens as the cursor comes to it")],
        ["", ""],
        ["/", qsTr("search here; in the folders, search their names")],
        ["g/", qsTr("search the whole vault")],
        ["n N", qsTr("next, previous result")],
        ["Esc", qsTr("clear the search, or go back")],
        ["", ""],
        ["yy", qsTr("copy what the cursor is on")],
        ["yp", qsTr("copy the password, or a card's number")],
        ["yu yt yn", qsTr("copy the username, one-time code, notes")],
        ["gr", qsTr("show or hide secrets")],
        ["gx", qsTr("open the website")],
        ["gX", qsTr("copy the password and open the website")],
        ["", ""],
        ["v V", qsTr("select in a field's text, by characters or lines")],
        ["yiw y$", qsTr("in a text: copy a word, the rest of the line, and so on")],
        ["", ""],
        ["i", qsTr("edit the item")],
        ["o", qsTr("make a new item")],
        ["m", qsTr("move the item to a folder")],
        ["s", qsTr("make it a favourite, or no longer")],
        ["dd", qsTr("move it to the trash")],
        ["u", qsTr("bring back the last one from the trash")],
        ["r D", qsTr("in the trash: restore, delete for ever")],
        ["", ""],
        ["o O", qsTr("in the folders: new folder beside this one, inside it")],
        ["cw", qsTr("rename the folder, and its subfolders with it")],
        ["dd", qsTr("delete the folder; its items stay")],
        ["", ""],
        ["Tab", qsTr("in the form: to the next field; Shift+Tab goes back")],
        [":w :q :q!", qsTr("save the form, close it, drop its changes; :wq saves and closes")],
        ["dd", qsTr("on a website's or custom field's row in the form: remove it")],
        ["", ""],
        ["gs", qsTr("sync")],
        ["g,", qsTr("settings: editing, locking, effects, terminal")],
        ["t", qsTr("terminal on or off, in windows with room for it")],
        ["T", qsTr("effects on or off")],
        ["Ctrl+L", qsTr("lock")],
        ["Q", qsTr("lock and quit")]
    ]

    heading: qsTr("Keys")
    boxWidth: 560
    visible: browser.helping
    onVisibleChanged: list.contentY = 0
    onDismissed: browser.help(false)

    Keys.onPressed: event => {
        event.accepted = true
        const by = distance => list.contentY = Math.max(0, Math.min(list.contentHeight - list.height, list.contentY + distance))
        const control = event.modifiers & Qt.ControlModifier
        if (event.isAutoRepeat && (event.text === "?" || event.text === "q"))
            return // the ? that opened this may still be down
        if (event.key === Qt.Key_Escape || event.text === "?" || event.text === "q")
            browser.help(false)
        else if (event.key === Qt.Key_Down || event.text === "j")
            by(40)
        else if (event.key === Qt.Key_Up || event.text === "k")
            by(-40)
        else if (event.key === Qt.Key_PageDown || (control && event.key === Qt.Key_D))
            by(list.height / 2)
        else if (event.key === Qt.Key_PageUp || (control && event.key === Qt.Key_U))
            by(-list.height / 2)
    }

    Item {
        width: parent.width
        height: Math.min(column.height, help.roomForContent)

        Flickable {
            id: list
            objectName: "helpList"
            anchors.fill: parent
            contentHeight: column.height
            boundsBehavior: Flickable.StopAtBounds
            clip: true

            Column {
                id: column
                width: parent.width
                Repeater {
                    model: help.lines
                    delegate: Item {
                        required property var modelData
                        width: column.width
                        height: modelData[0] === "" ? 10 : Math.max(keys.height, what.height) + 6
                        Mono {
                            id: keys
                            anchors.left: parent.left
                            width: 112
                            text: modelData[0]
                            color: theme.ink
                        }
                        Mono {
                            id: what
                            anchors { left: keys.right; right: parent.right; rightMargin: 8 }
                            text: modelData[1]
                            wrapMode: Text.Wrap
                        }
                    }
                }
            }
        }
        ScrollMark { of: list }
    }
}
