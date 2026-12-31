import QtQuick
import QtQuick.Layouts

// Asks for the master password.
GatePanel {
    id: view

    readonly property var session: backend.session
    readonly property string email: backend.settings.email
    readonly property bool waiting: session.stage === "unlocking"
    property bool asking: false // whether to log out
    signal submitted(string password)
    signal typed()

    function clear() {
        password.clear()
        asking = false
        password.focus = true // or a button that is gone would get the keys next time
    }

    function ask(asked) {
        asking = asked
        if (asked)
            stay.forceActiveFocus()
        else
            password.forceActiveFocus()
    }

    heading: email === "" ? qsTr("Vault locked") : qsTr("Vault locked · %1").arg(email)
    onVisibleChanged: if (!visible) clear()
    Keys.onEscapePressed: ask(false)

    LineField {
        id: password
        objectName: "masterPassword"
        Layout.fillWidth: true
        visible: !view.asking
        focus: true
        secret: true
        label: qsTr("Master password")
        onTyped: view.typed()
        onAccepted: {
            if (text === "" || view.session.stage !== "locked")
                return
            const given = text
            clear()
            view.submitted(given)
        }
    }

    Mono {
        objectName: "unlockMessage"
        Layout.fillWidth: true
        visible: text !== "" && !view.asking
        text: view.waiting ? qsTr("Unlocking…") : view.session.message
        color: view.waiting ? theme.dim : theme.alarm
        wrapMode: Text.Wrap
    }

    Mono {
        objectName: "keptNote"
        Layout.fillWidth: true
        visible: text !== "" && !view.asking
        text: backend.browser.keptNote
        color: backend.browser.keeping ? theme.ink : theme.alarm
        wrapMode: Text.Wrap
    }

    LineButton {
        objectName: "logOut"
        visible: !view.asking
        opacity: view.waiting ? 0.4 : 1
        text: qsTr("Log out")
        onClicked: if (!view.waiting) view.ask(true)
    }

    Mono {
        Layout.fillWidth: true
        visible: view.asking
        text: qsTr("Log out? The vault's copy on this computer is deleted. To open it here again you need to log in with your email and master password, and a code if you use two-step login.")
        wrapMode: Text.Wrap
    }
    Mono {
        objectName: "logOutLoses"
        Layout.fillWidth: true
        visible: view.asking && backend.browser.keeping
        text: qsTr("Unsaved changes are kept until you unlock. If you log out, they are lost.")
        color: theme.alarm
        wrapMode: Text.Wrap
    }
    RowLayout {
        visible: view.asking
        spacing: 10

        LineButton {
            id: stay
            objectName: "stayLoggedIn"
            text: qsTr("Stay logged in")
            onClicked: view.ask(false)
        }
        LineButton {
            objectName: "reallyLogOut"
            text: qsTr("Log out")
            onClicked: view.session.logOut()
        }
    }
}
