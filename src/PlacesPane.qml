import QtQuick

// The folders and types.
Item {
    id: pane

    readonly property var browser: backend.browser
    readonly property bool active: browser.pane === 0
    readonly property int rowHeight: 28
    property alias searchInput: search.input
    property bool closable
    property int step: 1000 // of the rows coming in one by one
    property bool assembling

    Keys.onPressed: event => {
        event.accepted = activeFocus // or it is one the search field had no use for
        if (activeFocus)
            browser.press(event.key, event.modifiers, event.text, event.isAutoRepeat, Math.floor(list.height / rowHeight))
    }
    Connections {
        target: pane.browser
        function onMoved(where) {
            if (where === 0 && pane.browser.placeRow >= 0)
                list.positionViewAtIndex(pane.browser.placeRow, ListView.Contain)
        }
        function onForgotten() { list.forceLayout() }
    }

    PaneHead {
        id: head
        objectName: "closeFolders"
        width: parent.width
        label: qsTr("Folders")
        on: pane.active
        back: pane.closable ? "×" : ""
        backName: qsTr("Close the folders")
        onBackClicked: pane.browser.goTo(1)
    }
    SearchLine {
        id: search
        name: "folderSearch"
        anchors.top: head.bottom
        width: parent.width
        pane: 0
        query: pane.browser.folderSearch
        hint: qsTr("search folders")
    }
    ListView {
        id: list
        objectName: "placesList"
        anchors { top: search.bottom; topMargin: 6; bottom: foot.top; left: parent.left; right: parent.right }
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        currentIndex: -1
        model: pane.browser.places

        delegate: Item {
            id: row
            required property int index
            required property string key
            required property string name
            required property int depth
            required property int count
            readonly property bool open: pane.browser.openType === key
                                         || (pane.browser.openPlace === key
                                             && (key !== "all" || pane.browser.openType === ""))

            readonly property bool placed: pane.step > Math.min(index, 40)

            objectName: "place:" + key
            width: list.width
            height: pane.rowHeight
            opacity: placed ? 1 : 0
            Accessible.role: Accessible.ListItem
            Accessible.name: label.value + ", " + count
            Accessible.selected: open

            CursorRow {
                anchors.fill: parent
                on: row.index === pane.browser.placeRow
                active: pane.active
            }
            CopyFlash {
                anchors.fill: parent
                pane: 0
                key: row.key
            }
            Decrypt {
                id: label
                objectName: "name"
                anchors {
                    // Any deeper would leave no room for a name.
                    left: parent.left; leftMargin: 18 + Math.min(row.depth, 5) * 14
                    right: number.left; rightMargin: 8
                    verticalCenter: parent.verticalCenter
                }
                effects: pane.assembling && row.placed
                value: row.name.slice(0, 300).replace(/\s+/g, " ")
                color: row.open ? theme.ink : theme.foreground
                font.bold: row.open
                elide: Text.ElideRight
                maximumLineCount: 1
                horizontalAlignment: Text.AlignLeft
            }
            Mono {
                id: number
                anchors { right: parent.right; rightMargin: 14; verticalCenter: parent.verticalCenter }
                text: row.count
                color: theme.dim
                font.pixelSize: 11
            }
            TapHandler { onTapped: pane.browser.clickPlace(row.index) }
        }
    }
    ScrollMark { of: list }
    Item {
        id: foot
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
        height: 26
        Rectangle {
            width: parent.width
            height: 1
            color: theme.line
        }
        TextButton {
            objectName: "openSettings"
            anchors { left: parent.left; leftMargin: 18; verticalCenter: parent.verticalCenter }
            text: qsTr("settings")
            onClicked: pane.browser.openSettings()
        }
    }
    Mono {
        objectName: "placesNote"
        anchors { top: list.top; topMargin: 12; left: parent.left; right: parent.right; margins: 18 }
        visible: text !== ""
        text: pane.browser.placesNote
        color: theme.dim
        wrapMode: Text.Wrap
    }
}
