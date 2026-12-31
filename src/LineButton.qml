import QtQuick

// A square button of thin lines, filled while it has the keyboard.
Rectangle {
    id: button

    property string text
    signal clicked()

    implicitWidth: caption.implicitWidth + 28
    implicitHeight: 30
    activeFocusOnTab: true
    radius: theme.radius
    color: activeFocus ? theme.accent : pointer.hovered ? theme.line : "transparent"
    border { width: 1; color: activeFocus ? theme.accent : theme.dim }

    Accessible.role: Accessible.Button
    Accessible.name: text
    Accessible.focusable: true
    Accessible.onPressAction: button.clicked()

    Keys.onReturnPressed: button.clicked()
    Keys.onEnterPressed: button.clicked()
    Keys.onSpacePressed: button.clicked()

    Mono {
        id: caption
        anchors.centerIn: parent
        width: Math.min(implicitWidth, button.width - 16)
        elide: Text.ElideRight
        text: button.text
        color: button.activeFocus ? theme.accentForeground : theme.foreground
    }

    HoverHandler { id: pointer }
    TapHandler { onTapped: button.clicked() }
}
