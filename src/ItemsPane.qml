import QtQuick

// The items of the open folder and type, or what was found.
Item {
    id: pane

    readonly property var browser: backend.browser
    readonly property bool active: browser.pane === 1
    readonly property int rowHeight: 46
    property alias searchInput: search.input
    property int step: 1000 // of the rows coming in one by one
    property bool assembling
    property bool foldersAway // there is a button for them then

    Keys.onPressed: event => {
        event.accepted = activeFocus // or it is one the search field had no use for
        if (activeFocus)
            browser.press(event.key, event.modifiers, event.text, event.isAutoRepeat, Math.floor(list.height / rowHeight))
    }
    Connections {
        target: pane.browser
        function onMoved(where) {
            if (where === 1 && pane.browser.itemRow >= 0)
                list.positionViewAtIndex(pane.browser.itemRow, ListView.Contain)
        }
        function onForgotten() { list.forceLayout() }
    }

    PaneHead {
        id: head
        objectName: "openFolders"
        width: parent.width
        label: pane.browser.search !== "" && pane.browser.wholeVault ? qsTr("Whole vault") : pane.browser.heading
        on: pane.active
        note: list.count > 0 ? (pane.browser.itemRow + 1) + "/" + list.count : ""
        back: pane.foldersAway ? "≡" : ""
        backName: qsTr("Folders")
        onBackClicked: pane.browser.goTo(0)
        action: pane.browser.canMake ? qsTr("new") : ""
        actionName: "newItem"
        onActionClicked: pane.browser.newItem()
    }
    SearchLine {
        id: search
        name: "itemSearch"
        anchors.top: head.bottom
        width: parent.width
        pane: 1
        query: pane.browser.search
        hint: pane.browser.wholeVault ? qsTr("search the whole vault") : qsTr("search")
    }
    ListView {
        id: list
        objectName: "itemsList"
        anchors { top: search.bottom; bottom: parent.bottom; left: parent.left; right: parent.right }
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        currentIndex: -1
        model: pane.browser.items

        delegate: Item {
            id: row
            required property int index
            required property string key
            required property string name
            required property string subtitle
            required property bool favourite
            required property bool shared
            required property bool archived
            readonly property bool on: index === pane.browser.itemRow
            readonly property bool placed: pane.step > Math.min(index, 20) * 2

            function oneLine(text) {
                return text.slice(0, 300).replace(/\s+/g, " ").trim()
            }

            objectName: "item:" + key
            width: list.width
            height: pane.rowHeight
            opacity: placed ? 1 : 0
            Accessible.role: Accessible.ListItem
            Accessible.name: title.value + (under.text === "" ? "" : ", " + under.text)
            Accessible.selected: on

            CursorRow {
                anchors.fill: parent
                on: row.on
                active: pane.active
            }
            CopyFlash {
                anchors.fill: parent
                pane: 1
                key: row.key
            }
            Decrypt {
                id: title
                objectName: "name"
                anchors {
                    left: parent.left; leftMargin: 18
                    right: marks.left; rightMargin: 8
                    top: parent.top; topMargin: 6
                }
                effects: pane.assembling && row.placed
                value: row.oneLine(row.name) || qsTr("No name")
                color: row.on ? theme.ink : theme.foreground
                font.bold: row.on
                elide: Text.ElideRight
                maximumLineCount: 1
                horizontalAlignment: Text.AlignLeft
            }
            Mono {
                id: under
                anchors {
                    left: parent.left; leftMargin: 18
                    right: parent.right; rightMargin: 14
                    top: parent.top; topMargin: 25
                }
                text: row.oneLine(row.subtitle)
                color: theme.dim
                font.pixelSize: 11
                elide: Text.ElideRight
                maximumLineCount: 1
                horizontalAlignment: Text.AlignLeft
            }
            Mono {
                id: marks
                anchors { right: parent.right; rightMargin: 14; top: parent.top; topMargin: 7 }
                text: [row.archived ? qsTr("archived") : "", row.shared ? qsTr("organisation") : "",
                       row.favourite ? "★" : ""].filter(mark => mark !== "").join(" ")
                color: theme.dim
                font.pixelSize: 11
            }
            TapHandler {
                onTapped: pane.browser.clickItem(row.index)
                onDoubleTapped: pane.browser.goTo(2)
            }
        }
    }
    ScrollMark { of: list }
    Mono {
        objectName: "itemsNote"
        anchors { top: list.top; topMargin: 18; left: parent.left; right: parent.right; margins: 18 }
        visible: text !== ""
        text: pane.browser.itemsNote
        color: theme.dim
        wrapMode: Text.Wrap
    }
}
