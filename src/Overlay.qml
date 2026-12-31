import QtQuick

// A box over the panes, which wait behind it. A click beside it lets it go.
Item {
    id: overlay

    property string heading
    property int boxWidth: 440
    default property alias content: inside.data
    readonly property real roomForContent: height - 32 - 32 - title.height - inside.spacing
    signal dismissed()

    Rectangle {
        anchors.fill: parent
        color: theme.background
        opacity: 0.7
    }
    MouseArea {
        anchors.fill: parent
        hoverEnabled: true
        onClicked: overlay.dismissed()
        onDoubleClicked: {} // the first click opened this, and was not meant for it
        onWheel: wheel => wheel.accepted = true
    }
    Rectangle {
        objectName: overlay.objectName + "Box"
        anchors.centerIn: parent
        width: Math.min(overlay.boxWidth, overlay.width - 24)
        height: inside.height + 32
        color: theme.deep
        border { width: 1; color: theme.ink }
        radius: theme.radius

        MouseArea { anchors.fill: parent }
        Column {
            id: inside
            anchors { left: parent.left; right: parent.right; top: parent.top; margins: 16 }
            spacing: 14
            Mono {
                id: title
                width: parent.width
                text: overlay.heading
                color: theme.ink
                elide: Text.ElideRight
                font { pixelSize: 11; bold: true; letterSpacing: 2; capitalization: Font.AllUppercase }
            }
        }
    }
}
