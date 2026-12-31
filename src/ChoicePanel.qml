import QtQuick

// One question with a few answers, over the panes.
Overlay {
    id: panel

    property var choices: backend.browser.editor.choices

    heading: choices.heading
    visible: choices.open
    onDismissed: choices.dismiss()

    Keys.onPressed: event => {
        event.accepted = true
        choices.press(event.key, event.modifiers, event.text, event.isAutoRepeat)
    }

    Connections {
        target: panel.choices
        function onScrolled(halfPages) {
            about.contentY = Math.max(0, Math.min(about.contentHeight - about.height,
                                                  about.contentY + halfPages * Math.floor(about.height / 2)))
        }
    }
    Connections {
        target: backend.browser
        function onForgotten() { list.forceLayout() }
    }

    Item {
        width: parent.width
        visible: message.text !== ""
        height: Math.min(message.height, Math.max(40, panel.roomForContent - 60 - Math.min(list.contentHeight, 120)))
        Flickable {
            id: about
            anchors.fill: parent
            contentHeight: message.height
            boundsBehavior: Flickable.StopAtBounds
            clip: true
            onVisibleChanged: contentY = 0
            Mono {
                id: message
                width: about.width - 6
                text: panel.choices.text
                wrapMode: Text.Wrap
            }
        }
        ScrollMark { of: about }
    }
    ListView {
        id: list
        objectName: "choiceList"
        width: parent.width
        height: Math.min(contentHeight, Math.max(60, panel.roomForContent - 60 - (message.text === "" ? 0 : about.height + 14)))
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        model: panel.choices.options.length // the texts themselves would outlive a lock, as currentSection
        currentIndex: panel.choices.row
        highlightFollowsCurrentItem: false
        onCurrentIndexChanged: positionViewAtIndex(currentIndex, ListView.Contain)
        onCountChanged: positionViewAtIndex(currentIndex, ListView.Contain)
        delegate: Item {
            required property int index
            readonly property string words: panel.choices.options[index] ?? ""
            objectName: "choice" + index
            width: list.width
            height: Math.max(28, label.height + 11)
            Accessible.role: Accessible.ListItem
            Accessible.name: words
            Accessible.selected: index === panel.choices.row
            Accessible.onPressAction: panel.choices.choose(index)
            CursorRow {
                anchors.fill: parent
                on: index === panel.choices.row
                active: true
            }
            Mono {
                id: label
                anchors { left: parent.left; leftMargin: 14; right: parent.right; rightMargin: 10; verticalCenter: parent.verticalCenter }
                text: words
                elide: Text.ElideRight
                wrapMode: Text.Wrap
                maximumLineCount: 4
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
