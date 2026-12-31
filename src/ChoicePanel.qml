import QtQuick

// One question with a few answers, over the panes.
Overlay {
    id: panel

    readonly property var choices: backend.browser.editor.choices

    heading: choices.heading
    visible: choices.open
    onDismissed: choices.dismiss()

    Keys.onPressed: event => {
        event.accepted = true
        choices.press(event.key, event.modifiers, event.text, event.isAutoRepeat)
    }

    Mono {
        width: parent.width
        visible: text !== ""
        text: panel.choices.text
        wrapMode: Text.Wrap
    }
    ListView {
        id: list
        objectName: "choiceList"
        width: parent.width
        height: Math.min(contentHeight, Math.max(60, panel.roomForContent - 90))
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        model: panel.choices.options
        currentIndex: panel.choices.row
        highlightFollowsCurrentItem: false
        onCurrentIndexChanged: positionViewAtIndex(currentIndex, ListView.Contain)
        onCountChanged: positionViewAtIndex(currentIndex, ListView.Contain)
        delegate: Item {
            required property int index
            required property string modelData
            objectName: "choice" + index
            width: list.width
            height: 28
            Accessible.role: Accessible.ListItem
            Accessible.name: modelData
            Accessible.selected: index === panel.choices.row
            Accessible.onPressAction: panel.choices.choose(index)
            CursorRow {
                anchors.fill: parent
                on: index === panel.choices.row
                active: true
            }
            Mono {
                anchors { left: parent.left; leftMargin: 14; right: parent.right; rightMargin: 10; verticalCenter: parent.verticalCenter }
                text: modelData
                elide: Text.ElideRight
                maximumLineCount: 1
                horizontalAlignment: Text.AlignLeft
            }
            MouseArea { // unlike a TapHandler, keeps the click from the panes
                anchors.fill: parent
                onClicked: panel.choices.choose(index)
                onDoubleClicked: {} // the first click opened the question
            }
        }
    }
    Mono {
        width: parent.width
        text: qsTr("j k move   Enter choose   Esc go back")
        color: theme.dim
        font.pixelSize: 11
        wrapMode: Text.Wrap
    }
}
