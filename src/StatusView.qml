import QtQuick
import QtQuick.Layouts

// While Coffer starts `bw`, and when that fails.
GatePanel {
    id: view

    readonly property var session: backend.session
    readonly property bool broken: session.stage === "broken"

    heading: broken ? qsTr("Coffer can't go on") : qsTr("Starting…")

    Mono {
        objectName: "brokenMessage"
        visible: view.broken
        Layout.fillWidth: true
        text: view.session.message
        wrapMode: Text.Wrap
    }
    Mono {
        objectName: "brokenNote"
        Layout.fillWidth: true
        visible: text !== ""
        text: backend.browser.keptNote
        color: backend.browser.keeping ? theme.ink : theme.alarm
        wrapMode: Text.Wrap
    }
    LineButton {
        objectName: "tryAgain"
        visible: view.broken
        focus: true
        text: qsTr("Try again")
        onClicked: view.session.retry()
    }
}
