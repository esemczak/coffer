import QtQuick

// One field of the open item. Hidden secrets come here as dots already.
Item {
    id: row

    required property int index
    required property string key
    required property string label
    required property string value
    required property string kind
    required property bool shown
    required property bool site

    readonly property var browser: backend.browser
    readonly property bool active: browser.pane === 2
    readonly property bool on: index === browser.fieldRow
    readonly property bool title: kind === "title"
    readonly property bool secret: kind === "secret" || kind === "code"
    readonly property bool inside: browser.textKey === key
    readonly property Item text: loader.item
    readonly property int above: title ? 14 : 24 // the value
    readonly property font valueFont: Qt.font({
        family: "monospace", features: { "calt": 0 }, bold: title, pixelSize: title ? 22 : kind === "code" ? 20 : 14
    })

    signal cursorMoved(rect at) // in this item's coordinates

    objectName: "field:" + key
    height: above + (inside && text ? text.implicitHeight : still.implicitHeight) + (title ? 14 : 10)
    Accessible.role: Accessible.ListItem
    Accessible.name: label + ": " + value
    Accessible.selected: on

    CursorRow {
        anchors.fill: parent
        on: row.on && row.active
        active: row.active && !row.inside // the text has a cursor of its own
    }
    CopyFlash {
        anchors.fill: parent
        pane: 2
        key: row.key
    }
    HoverHandler { id: pointer }
    TapHandler {
        enabled: !row.inside
        onTapped: row.browser.clickField(row.index)
        onDoubleTapped: row.browser.openText(row.index)
    }

    Mono {
        id: caption
        anchors {
            left: parent.left; leftMargin: 20
            right: buttons.left; rightMargin: 10
            top: parent.top; topMargin: 7
        }
        visible: !row.title
        text: row.label.slice(0, 300)
        color: row.on && row.active ? theme.ink : theme.dim
        font.pixelSize: 11
        elide: Text.ElideRight
        maximumLineCount: 1
        horizontalAlignment: Text.AlignLeft
    }

    // What the keys do, for the mouse.
    Row {
        id: buttons
        anchors { right: parent.right; rightMargin: 14; top: parent.top; topMargin: 4 }
        spacing: 12
        visible: pointer.hovered && !row.title && !row.inside

        component Button: Mono {
            id: button
            signal clicked()
            color: over.hovered ? theme.ink : theme.dim
            font { pixelSize: 11; underline: over.hovered }
            height: 18
            verticalAlignment: Text.AlignVCenter
            Accessible.role: Accessible.Button
            Accessible.name: text
            Accessible.onPressAction: clicked()
            HoverHandler { id: over }
            MouseArea { // unlike a TapHandler, keeps the click from the row
                anchors.fill: parent
                onClicked: button.clicked()
            }
        }
        Button {
            objectName: "toggle"
            visible: row.secret
            text: row.shown ? qsTr("hide") : qsTr("show")
            onClicked: row.browser.toggleSecrets()
        }
        Button {
            objectName: "open"
            visible: row.site
            text: qsTr("open")
            onClicked: row.browser.openSite(row.index)
        }
        Button {
            objectName: "copy"
            text: qsTr("copy")
            onClicked: row.browser.copyRow(row.index)
        }
    }

    Decrypt {
        id: still
        objectName: "value"
        anchors {
            left: parent.left; leftMargin: 20
            right: parent.right; rightMargin: 20
            top: parent.top; topMargin: row.above
        }
        visible: !row.inside
        value: row.title && row.value === "" ? qsTr("No name") : row.value
        // Hidden secrets never settle, and long texts would take their time.
        effects: backend.settings.effects && (row.title || (row.secret && row.shown)) && row.value.length <= 200
        duration: row.secret ? 450 : 200
        color: row.secret && row.shown ? theme.ink : theme.foreground
        font: row.valueFont
        wrapMode: Text.WrapAtWordBoundaryOrAnywhere
        maximumLineCount: row.title ? 4 : 2147483647
        elide: row.title ? Text.ElideRight : Text.ElideNone
    }

    Loader {
        id: loader
        anchors { left: still.left; right: still.right; top: still.top }
        active: row.inside
        sourceComponent: VimTextField {
            objectName: "openText"
            label: row.label
            font: row.valueFont
            color: still.color
            Component.onCompleted: row.browser.attach(this)
            onCursorAtChanged: row.cursorMoved(Qt.rect(loader.x + cursorAt.x, loader.y + cursorAt.y,
                                                       cursorAt.width, cursorAt.height))
        }
    }

    // How long the code is good.
    Row {
        id: gauge
        readonly property int seconds: row.browser.item.codeLeft
        readonly property int period: row.browser.item.codePeriod
        anchors { left: still.left; leftMargin: 100; verticalCenter: still.verticalCenter }
        visible: row.kind === "code" && row.shown && seconds > 0 && !row.inside
        spacing: 2
        Repeater {
            model: 15
            Rectangle {
                required property int index
                width: 5
                height: 8
                anchors.verticalCenter: parent.verticalCenter
                color: gauge.seconds <= 5 ? theme.alarm : theme.ink
                opacity: index * gauge.period < gauge.seconds * 15 ? 0.9 : 0.15
            }
        }
        Mono {
            leftPadding: 8
            text: qsTr("%1 s").arg(gauge.seconds)
            color: gauge.seconds <= 5 ? theme.alarm : theme.dim
            font.pixelSize: 11
            anchors.verticalCenter: parent.verticalCenter
        }
    }
}
