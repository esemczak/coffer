import QtQuick
import QtQuick.Layouts

// Logs in to an account: with email and master password, then a code if one is
// asked for, or with an API key.
GatePanel {
    id: view

    readonly property var session: backend.session
    readonly property string step: session.codeAsked !== "" ? "code" : session.loggingIn ? "waiting" : "form"
    property bool withKey: false
    property bool pickMethod: false // once an account turned out to need it
    property string problem // found here, before anything is sent

    readonly property var servers: ["https://vault.bitwarden.com", "https://vault.bitwarden.eu"]
    readonly property bool ownServer: server.index === servers.length
    readonly property var methods: ["0", "1", "3"] // `bw`'s numbers, in the order shown

    function clear() {
        for (const secret of [password, clientSecret, code])
            secret.clear()
        problem = ""
    }

    function submit() {
        problem = ownServer && address.text.trim() === "" ? qsTr("Enter the server's address.")
                : withKey && (clientId.text.trim() === "" || clientSecret.text.trim() === "") ? qsTr("Enter the client ID and the client secret.")
                : !withKey && (email.text.trim() === "" || password.text === "") ? qsTr("Enter your email and master password.")
                : ""
        if (problem !== "")
            return
        const at = ownServer ? address.text : servers[server.index]
        const given = withKey ? clientSecret.text : password.text
        clear()
        if (withKey)
            session.logInWithKey(at, clientId.text, given)
        else
            session.logIn(at, email.text, given, pickMethod ? methods[method.index] : "")
    }

    // It was another account's.
    function forgetMethod() {
        pickMethod = false
        method.index = 0
    }

    // To the first field still empty.
    function focusForm() {
        const fields = [ownServer ? address : null, withKey ? clientId : email, withKey ? clientSecret : password]
        const empty = fields.filter(field => field && field.text === "")
        ;(empty[0] || fields[2]).forceActiveFocus()
    }

    function focusStep() {
        if (step === "code")
            code.forceActiveFocus()
        else if (step === "waiting")
            cancel.forceActiveFocus()
        else
            focusForm()
    }

    heading: step === "waiting" ? qsTr("Logging in…") : qsTr("Log in to Bitwarden")
    onVisibleChanged: if (!visible) clear()
    onStepChanged: if (visible) focusStep()
    onWithKeyChanged: {
        clear()
        focusForm()
    }
    Keys.onEscapePressed: session.cancelLogin()
    Component.onCompleted: {
        const known = backend.settings.server
        server.index = known === "" ? 0 : servers.includes(known) ? servers.indexOf(known) : servers.length
        address.text = ownServer ? known : ""
        email.text = backend.settings.email
    }

    Connections {
        target: view.session
        function onChanged() {
            if (view.session.needsMethod)
                view.pickMethod = true
        }
    }

    // Of a draft that was kept, when nobody was logged in any more.
    Mono {
        objectName: "loginNote"
        Layout.fillWidth: true
        visible: text !== "" && view.step === "form"
        text: backend.browser.keptNote
        color: theme.alarm
        wrapMode: Text.Wrap
    }

    // The form.
    LineChoice {
        id: server
        objectName: "server"
        Layout.fillWidth: true
        visible: view.step === "form"
        label: qsTr("Server")
        options: ["bitwarden.com", "bitwarden.eu", qsTr("Other")]
        onIndexChanged: view.forgetMethod()
    }
    LineField {
        id: address
        objectName: "address"
        Layout.fillWidth: true
        visible: view.step === "form" && view.ownServer
        label: qsTr("Address, starting with https://")
        onTextChanged: view.forgetMethod()
        onAccepted: (view.withKey ? clientId : email).forceActiveFocus()
    }
    LineField {
        id: email
        objectName: "email"
        Layout.fillWidth: true
        visible: view.step === "form" && !view.withKey
        focus: true
        label: qsTr("Email")
        onTextChanged: view.forgetMethod()
        onAccepted: password.forceActiveFocus()
    }
    LineField {
        id: password
        objectName: "loginPassword"
        Layout.fillWidth: true
        visible: view.step === "form" && !view.withKey
        secret: true
        label: qsTr("Master password")
        onAccepted: view.submit()
    }
    LineField {
        id: clientId
        objectName: "clientId"
        Layout.fillWidth: true
        visible: view.step === "form" && view.withKey
        label: qsTr("Client ID")
        onAccepted: clientSecret.forceActiveFocus()
    }
    LineField {
        id: clientSecret
        objectName: "clientSecret"
        Layout.fillWidth: true
        visible: view.step === "form" && view.withKey
        secret: true
        label: qsTr("Client secret")
        onAccepted: view.submit()
    }
    LineChoice {
        id: method
        objectName: "method"
        Layout.fillWidth: true
        visible: view.step === "form" && !view.withKey && view.pickMethod
        label: qsTr("Two-step login with")
        options: [qsTr("Authenticator app"), qsTr("Email"), "YubiKey"]
    }

    // The code.
    Mono {
        objectName: "codeQuestion"
        Layout.fillWidth: true
        visible: view.step === "code"
        text: view.session.codeAsked === "newDevice"
              ? qsTr("Bitwarden doesn't know this device yet and has sent a code to your email. Enter it here.")
              : qsTr("Enter the code from your authenticator app, your email or your YubiKey.")
        wrapMode: Text.Wrap
    }
    LineField {
        id: code
        objectName: "code"
        Layout.fillWidth: true
        visible: view.step === "code"
        label: qsTr("Code")
        onAccepted: {
            const given = text
            clear()
            view.session.sendCode(given)
        }
    }

    Mono {
        objectName: "loginMessage"
        Layout.fillWidth: true
        visible: text !== ""
        text: view.problem !== "" ? view.problem : view.session.message
        color: theme.alarm
        wrapMode: Text.Wrap
        maximumLineCount: 6
        elide: Text.ElideRight
    }

    Flow {
        Layout.fillWidth: true
        visible: view.step === "form"
        spacing: 10

        LineButton {
            objectName: "logIn"
            text: qsTr("Log in")
            onClicked: view.submit()
        }
        LineButton {
            objectName: "useKey"
            text: view.withKey ? qsTr("Use email and password") : qsTr("Use an API key")
            onClicked: view.withKey = !view.withKey
        }
    }
    LineButton {
        id: cancel
        objectName: "cancelLogin"
        visible: view.step !== "form"
        text: qsTr("Cancel")
        onClicked: view.session.cancelLogin()
    }
}
