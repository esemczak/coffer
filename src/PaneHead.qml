import QtQuick

// The line above a pane: what it holds, and whether it has the keyboard.
Item {
    id: head

    property string label
    property string note
    property bool on
    // What a click on the left leads to, where a pane doesn't show; or empty.
    property string back
    property string backName
    signal backClicked()
    // Something to do here with the mouse, or empty.
    property string action
    property string actionName // of the button, for tests
    signal actionClicked()
    readonly property real start: 14 + (back === "" ? 0 : button.implicitWidth + 10)

    height: 34

    Mono {
        id: button
        objectName: head.objectName + "Back"
        anchors { left: parent.left; leftMargin: 14 }
        height: parent.height
        visible: head.back !== ""
        verticalAlignment: Text.AlignVCenter
        text: head.back
        color: pointer.hovered ? theme.ink : theme.dim
        Accessible.role: Accessible.Button
        Accessible.name: head.backName
        Accessible.onPressAction: head.backClicked()
        HoverHandler { id: pointer }
        TapHandler { onTapped: head.backClicked() }
    }
    Rectangle {
        id: mark
        anchors { left: parent.left; leftMargin: head.start; verticalCenter: parent.verticalCenter }
        width: 6
        height: 12
        color: theme.ink
        visible: head.on
    }
    Mono {
        anchors {
            left: parent.left; leftMargin: head.start + 12
            right: aside.left; rightMargin: 10
            verticalCenter: parent.verticalCenter
        }
        text: head.label
        color: head.on ? theme.ink : theme.dim
        elide: Text.ElideRight
        maximumLineCount: 1
        horizontalAlignment: Text.AlignLeft
        font { pixelSize: 11; bold: true; letterSpacing: 2; capitalization: Font.AllUppercase }
    }
    Mono {
        id: aside
        anchors { right: parent.right; rightMargin: 14 + (deed.visible ? deed.width + 12 : 0); verticalCenter: parent.verticalCenter }
        width: Math.min(implicitWidth, head.width * 0.55)
        text: head.note
        color: theme.dim
        elide: Text.ElideRight
        font.pixelSize: 11
    }
    TextButton {
        id: deed
        objectName: head.actionName
        anchors { right: parent.right; rightMargin: 14; verticalCenter: parent.verticalCenter }
        visible: head.action !== ""
        text: head.action
        onClicked: head.actionClicked()
    }
    Rectangle {
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
        height: 1
        color: head.on ? theme.ink : theme.line
        opacity: head.on ? 0.6 : 1
    }
}
