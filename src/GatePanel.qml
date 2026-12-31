import QtQuick
import QtQuick.Layouts

// The app's name and, under it, a box with a heading and whatever a screen
// puts in it. Scrolls if the window is too low for it.
FocusScope {
    id: panel

    property string heading
    default property alias content: inside.data

    Flickable {
        id: scroller
        anchors.fill: parent
        contentHeight: Math.max(height, box.height + 32)
        interactive: contentHeight > height
        boundsBehavior: Flickable.StopAtBounds

        Banner {
            id: banner
            available: panel.width - 32
            anchors { horizontalCenter: parent.horizontalCenter; bottom: box.top; bottomMargin: 22 }
            visible: box.y > implicitHeight + 34
        }

        Rectangle {
            id: box
            anchors.horizontalCenter: parent.horizontalCenter
            width: Math.min(440, panel.width - 32)
            height: inside.implicitHeight + 32
            // In the middle together with the name while there is room.
            readonly property real together: (scroller.height + banner.implicitHeight + 22 - height) / 2
            y: together + height + 16 <= scroller.height ? together
                                                         : Math.max(16, (scroller.contentHeight - height) / 2)
            color: theme.deep
            border { width: 1; color: theme.ink }
            radius: theme.radius

            ColumnLayout {
                id: inside
                x: 16
                y: 16
                width: parent.width - 32
                spacing: 14

                Mono {
                    Layout.fillWidth: true
                    text: panel.heading
                    font.pixelSize: 11
                    font.letterSpacing: 1
                    color: theme.dim
                    elide: Text.ElideRight
                }
            }
        }
    }

    // Keeps whatever has the keyboard in sight.
    readonly property Item focused: Window.activeFocusItem
    onFocusedChanged: {
        if (!visible || !focused || !scroller.interactive)
            return
        for (let item = focused; item; item = item.parent) {
            if (item !== inside)
                continue
            const top = focused.mapToItem(scroller.contentItem, 0, 0).y
            const lowest = top + focused.height + 24 - scroller.height
            scroller.contentY = Math.max(0, Math.min(scroller.contentHeight - scroller.height,
                                                     Math.max(lowest, Math.min(scroller.contentY, top - 40))))
            return
        }
    }
}
