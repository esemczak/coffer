import QtQuick

// A few options side by side, one of them chosen: with a click, or with the
// left and right keys.
FocusScope {
    id: choice

    property string label
    property var options: []
    property int index: 0

    implicitHeight: row.y + row.implicitHeight + 4
    activeFocusOnTab: true
    Accessible.role: Accessible.Grouping
    Accessible.name: label
    Accessible.description: options[index] ?? ""
    Accessible.focusable: true
    Keys.onLeftPressed: index = Math.max(0, index - 1)
    Keys.onRightPressed: index = Math.min(options.length - 1, index + 1)

    Mono {
        id: caption
        width: parent.width
        text: choice.label
        font.pixelSize: 11
        color: theme.dim
        elide: Text.ElideRight
    }

    Flow {
        id: row
        anchors { left: parent.left; right: parent.right; top: caption.bottom; topMargin: 5 }
        spacing: 4

        Repeater {
            model: choice.options
            delegate: Rectangle {
                id: option
                objectName: "option" + index
                required property int index
                required property string modelData
                readonly property bool chosen: index === choice.index
                Accessible.role: Accessible.RadioButton
                Accessible.name: modelData
                Accessible.checkable: true
                Accessible.checked: chosen
                Accessible.onPressAction: choice.index = index
                width: name.implicitWidth + 14
                height: 26
                radius: theme.radius
                color: chosen && choice.activeFocus ? theme.accent : "transparent"
                border { width: 1; color: chosen ? theme.ink : theme.line }

                Mono {
                    id: name
                    anchors.centerIn: parent
                    text: option.modelData
                    color: !option.chosen ? theme.dim : choice.activeFocus ? theme.accentForeground : theme.ink
                }
                TapHandler {
                    onTapped: {
                        choice.index = option.index
                        choice.forceActiveFocus()
                    }
                }
            }
        }
    }
}
