import QtQuick

// A box over the panes, which wait behind it. A click beside it lets it go.
Item {
    id: overlay

    property string heading
    property int boxWidth: 440
    default property alias content: inside.data
    readonly property real roomForContent: height - 32 - 32 - title.height - inside.spacing
    signal dismissed()

    // The clicks of the burst that opened this were not meant for what came to
    // be under them. So none counts before they have been over for a moment.
    readonly property bool settling: burst.running
    function meant() {
        if (settling)
            burst.restart()
        return !settling
    }
    onVisibleChanged: visible ? burst.restart() : burst.stop()
    Timer {
        id: burst
        interval: Application.styleHints.mouseDoubleClickInterval
    }

    Rectangle {
        anchors.fill: parent
        color: theme.background
        opacity: 0.7
    }
    MouseArea {
        anchors.fill: parent
        hoverEnabled: true
        onClicked: if (overlay.meant()) overlay.dismissed()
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
