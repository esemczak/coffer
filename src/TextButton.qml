import QtQuick

// A word to click on, for what a key does too.
Mono {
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
