import QtQuick

// The ground of a row with the cursor on it.
Rectangle {
    property bool on     // the cursor is here
    property bool active // and the keyboard is in this pane

    visible: on
    color: Qt.alpha(theme.accent, active ? 0.18 : 0.07)

    Rectangle {
        anchors.left: parent.left
        width: 3
        height: parent.height
        color: theme.ink
        opacity: parent.active ? 1 : 0.4
    }
}
