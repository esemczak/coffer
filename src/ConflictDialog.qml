import QtQuick

// The question after a conflict: what differs, mine beside theirs or, in a
// narrow window, above it.
Overlay {
    id: panel

    readonly property var conflict: backend.browser.conflict
    readonly property bool beside: width >= 600

    heading: qsTr("Changed elsewhere")
    boxWidth: 820
    visible: conflict.open
    onDismissed: conflict.dismiss()

    Keys.onPressed: event => {
        event.accepted = true
        conflict.press(event.key, event.modifiers, event.text, event.isAutoRepeat)
    }

    function scrollTo(y) {
        list.contentY = Math.max(0, Math.min(list.contentHeight - list.height, y))
    }
    function showRow() {
        const row = rows.itemAt(conflict.row)
        if (!row)
            return
        if (row.y < list.contentY || row.height > list.height)
            scrollTo(conflict.row === 0 ? 0 : row.y)
        else if (row.y + row.height > list.contentY + list.height)
            scrollTo(row.y + row.height - list.height)
    }
    onVisibleChanged: list.contentY = 0
    Connections {
        target: panel.conflict
        function onRowChanged() { Qt.callLater(panel.showRow) }
        function onScrolled(halfPages) { panel.scrollTo(list.contentY + halfPages * Math.floor(list.height / 2)) }
    }

    // One of the two versions of a value.
    component Version: Rectangle {
        id: version
        property var row
        property int side
        property string name
        property string heading
        property string value
        property string lost
        readonly property bool chosen: row.side === side

        height: Math.max(48, words.height + 16)
        color: "transparent"
        border { width: 1; color: chosen ? theme.ink : theme.line }
        radius: theme.radius
        Accessible.role: Accessible.RadioButton
        Accessible.name: heading + (row.secret ? "" : ": " + value)
        Accessible.checkable: true
        Accessible.checked: chosen
        Accessible.onPressAction: panel.conflict.choose(row.index, side)

        Column {
            id: words
            anchors { left: parent.left; right: parent.right; top: parent.top; margins: 8 }
            spacing: 4
            Mono {
                width: parent.width
                text: (version.chosen ? "● " : "○ ") + version.heading
                color: version.chosen ? theme.ink : theme.dim
                font { pixelSize: 11; bold: version.chosen }
            }
            Mono {
                objectName: version.name
                width: parent.width
                text: version.value
                wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                Accessible.ignored: true // the box says it, unless it is a secret
            }
            Mono {
                width: parent.width
                visible: version.lost !== ""
                text: version.side === 1 ? qsTr("This loses, of theirs:") : qsTr("This loses, of mine:")
                color: theme.alarm
                font.pixelSize: 11
                wrapMode: Text.Wrap
            }
            Mono {
                objectName: version.side === 1 ? "lostKeepingMine" : "lostKeepingTheirs"
                width: parent.width
                visible: text !== ""
                text: version.lost
                color: theme.alarm
                wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                Accessible.ignored: version.row.secret
            }
        }
        MouseArea {
            anchors.fill: parent
            onClicked: panel.conflict.choose(version.row.index, version.side)
            onDoubleClicked: {}
        }
    }
    component Answer: Item {
        id: line
        property int number
        property string label
        readonly property bool on: panel.conflict.row === panel.conflict.count + number
        width: parent.width
        height: 28
        Accessible.role: Accessible.Button
        Accessible.name: label
        Accessible.onPressAction: panel.conflict.answer(number)
        CursorRow {
            anchors.fill: parent
            on: line.on
            active: true
        }
        Mono {
            anchors { left: parent.left; leftMargin: 14; right: parent.right; rightMargin: 8; verticalCenter: parent.verticalCenter }
            text: line.label
            elide: Text.ElideRight
        }
        MouseArea {
            anchors.fill: parent
            onClicked: panel.conflict.answer(line.number)
            onDoubleClicked: {} // the first click may have opened this
        }
    }

    Item {
        width: parent.width
        height: Math.min(column.height, Math.max(60, panel.roomForContent - answers.height - foot.height - 42))

        Flickable {
            id: list
            objectName: "conflictList"
            anchors.fill: parent
            contentHeight: column.height
            boundsBehavior: Flickable.StopAtBounds
            clip: true

            Column {
                id: column
                width: list.width - 6
                spacing: 6
                Mono {
                    width: parent.width
                    text: qsTr("This item was changed elsewhere since you opened it. Choose what to keep. Nothing is saved until then.")
                    wrapMode: Text.Wrap
                    bottomPadding: 6
                }
                Repeater {
                    id: rows
                    model: panel.conflict.rows
                    delegate: Item {
                        id: row
                        required property int index
                        required property string label
                        required property string mine
                        required property string theirs
                        required property int side
                        required property bool secret
                        required property bool wholeList
                        required property string lostKeepingMine
                        required property string lostKeepingTheirs

                        objectName: "difference" + index
                        width: column.width
                        height: sides.y + sides.height + 8
                        CursorRow {
                            anchors.fill: parent
                            on: row.index === panel.conflict.row
                            active: true
                        }
                        Mono {
                            id: caption
                            anchors { left: parent.left; leftMargin: 12; right: show.left; rightMargin: 8; top: parent.top; topMargin: 6 }
                            text: row.wholeList ? qsTr("%1: the whole list, mine or theirs").arg(row.label) : row.label
                            color: row.index === panel.conflict.row ? theme.ink : theme.dim
                            font.pixelSize: 11
                            wrapMode: Text.Wrap
                        }
                        TextButton {
                            id: show
                            anchors { right: parent.right; rightMargin: 8; top: parent.top; topMargin: 3 }
                            visible: row.secret
                            text: panel.conflict.shown ? qsTr("hide") : qsTr("show")
                            onClicked: panel.conflict.toggleShown()
                        }
                        Grid {
                            id: sides
                            anchors { left: parent.left; leftMargin: 12; right: parent.right; rightMargin: 8; top: caption.bottom; topMargin: 6 }
                            columns: panel.beside ? 2 : 1
                            spacing: 6
                            readonly property real each: panel.beside ? (width - spacing) / 2 : width
                            Version {
                                width: sides.each
                                row: row
                                side: 1
                                name: "mine"
                                heading: qsTr("Mine")
                                value: row.mine
                                lost: row.lostKeepingMine
                            }
                            Version {
                                width: sides.each
                                row: row
                                side: 2
                                name: "theirs"
                                heading: qsTr("Theirs")
                                value: row.theirs
                                lost: row.lostKeepingTheirs
                            }
                        }
                    }
                }
            }
        }
        ScrollMark { of: list }
    }
    Column {
        id: answers
        width: parent.width
        Mono {
            objectName: "conflictMessage"
            width: parent.width
            visible: text !== ""
            text: panel.conflict.message
            color: theme.alarm
            wrapMode: Text.Wrap
            bottomPadding: 6
            Accessible.role: Accessible.AlertMessage
            Accessible.name: text
        }
        Answer { objectName: "saveChoices"; number: 0; label: qsTr("Save choices") }
        Answer { objectName: "keepMine"; number: 1; label: qsTr("Keep mine") }
        Answer { objectName: "takeTheirs"; number: 2; label: qsTr("Take theirs") }
    }
    Mono {
        id: foot
        width: parent.width
        text: qsTr("h mine   l theirs   Enter do it   gr show   Esc back, saving nothing")
        color: theme.dim
        font.pixelSize: 11
        wrapMode: Text.Wrap
    }
}
