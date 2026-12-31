#include "session.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <utility>

#include "vaultapi.h"

Session::Session(Engine *engine, QObject *parent) : QObject(parent), m_engine(engine) {
    m_lockLimit.setSingleShot(true);
    connect(&m_lockLimit, &QTimer::timeout, this, &Session::endEngine);
    connect(m_engine, &Engine::died, this, &Session::died);
    connect(m_engine->api(), &VaultApi::lost, this, &Session::lost);
}

QString Session::stage() const {
    switch (m_state) {
    case Starting:
        return "starting";
    case Broken:
        return "broken";
    case LoggedOut:
        return "loggedOut";
    case Locked:
        return "locked";
    case Unlocking:
        return "unlocking";
    case Unlocked:
        return "unlocked";
    }
    return {};
}

void Session::setState(State state) {
    const bool different = m_state != state;
    m_state = state;
    if (state != Unlocked) {
        m_account.clear();
        m_askingAccount = false;
    }
    emit changed();
    if (different)
        emit stateChanged();
}

void Session::setExposed(bool exposed) {
    if (m_exposed == exposed)
        return;
    m_exposed = exposed;
    updateGuarded();
}

void Session::dropPassword() {
    m_password.clear();
    updateGuarded();
}

void Session::updateGuarded() {
    const bool guarded = m_exposed || m_loggingIn || !m_password.isEmpty();
    if (m_guarded == guarded)
        return;
    m_guarded = guarded;
    emit guardedChanged();
}

void Session::begin() {
    if (!m_quitting)
        check();
}

void Session::retry() {
    if (m_state != Broken || m_quitting)
        return;
    m_message.clear();
    check();
}

void Session::check(const QString &ifLoggedOut) {
    ++m_epoch;
    setState(Starting);
    m_engine->checkLogin(current([this, ifLoggedOut](Engine::Account account, const QString &error) {
        if (account == Engine::Account::LoggedIn) {
            start();
        } else if (account == Engine::Account::LoggedOut) {
            if (!ifLoggedOut.isEmpty())
                m_message = ifLoggedOut;
            setState(LoggedOut);
        } else {
            m_message = error;
            setState(Broken);
        }
    }));
}

void Session::start() {
    ++m_epoch;
    m_logOutAsked = false; // somebody is logged in
    setState(Starting);
    m_engine->start(current([this](bool ok, const QString &error) {
        if (!ok) {
            dropPassword();
            whyNoStart(error);
            return;
        }
        setState(Locked);
        unlock(QString(m_password)); // if there is one
    }));
}

// `bw` doesn't serve without an account, and throws a login away by itself
// once the server refuses it.
void Session::whyNoStart(const QString &error) {
    m_engine->checkLogin(current([this, error](Engine::Account account, const QString &) {
        const bool out = account == Engine::Account::LoggedOut;
        m_message = out ? tr("Your login has ended: it was revoked or has expired. Log in again.") : error;
        setState(out ? LoggedOut : Broken);
    }));
}

void Session::logIn(const QString &server, const QString &email, const QString &password, const QString &method) {
    Engine::Login login;
    login.server = server.trimmed();
    login.email = email.trimmed();
    login.password = password;
    login.method = method;
    logIn(login);
}

void Session::logInWithKey(const QString &server, const QString &clientId, const QString &clientSecret) {
    Engine::Login login;
    login.server = server.trimmed();
    login.clientId = clientId.trimmed();
    login.clientSecret = clientSecret.trimmed();
    if (login.clientId.isEmpty()) {
        // BwProcess would take it for a login with email.
        m_message = tr("Enter the client ID and the client secret.");
        emit changed();
        return;
    }
    logIn(login);
}

void Session::logIn(const Engine::Login &login) {
    if (m_state != LoggedOut || m_loggingIn || m_quitting)
        return;
    ++m_epoch;
    m_loggingIn = true;
    m_needsMethod = false;
    m_message.clear();
    m_password = login.password;
    updateGuarded();
    emit changed();
    m_engine->login(
        login,
        current([this](Engine::Code code) {
            m_codeAsked = code == Engine::Code::TwoStep ? "twoStep" : "newDevice";
            emit changed();
        }),
        current([this, server = login.server, email = login.email](bool ok, const QString &error) {
            forgetLogin();
            if (ok) {
                emit loggedIn(server, email);
                start();
                return;
            }
            dropPassword();
            m_message = error;
            m_needsMethod = error == BwProcess::needsMethod();
            emit changed();
        }));
}

void Session::forgetLogin() {
    m_loggingIn = false;
    m_codeAsked.clear();
    updateGuarded();
}

void Session::sendCode(const QString &code) {
    if (m_codeAsked.isEmpty() || code.trimmed().isEmpty())
        return;
    // Before sending: `bw` may ask again.
    const QString asked = std::exchange(m_codeAsked, {});
    m_message.clear();
    if (!m_engine->sendCode(code)) {
        m_codeAsked = asked;
        m_message = tr("That can't be a code. Check it and try again.");
    }
    emit changed();
}

void Session::cancelLogin() {
    giveUpLogin({});
}

void Session::giveUpLogin(const QString &reason) {
    if (!m_loggingIn || m_quitting)
        return;
    ++m_epoch;
    m_message.clear();
    forgetLogin();
    dropPassword();
    m_engine->cancelLogin();
    // It may have got through just before.
    check(reason);
}

void Session::logOut() {
    if (m_state != Locked || m_quitting)
        return;
    ++m_epoch;
    m_sealing = 0;
    m_lockLimit.stop();
    m_loggingOut = m_logOutAsked = true;
    m_message.clear();
    setState(Starting);
    m_engine->logout([self = QPointer<Session>(this)](bool ok, const QString &) {
        if (!self)
            return;
        self->m_loggingOut = false;
        self->setExposed(false); // a logout ends `bw serve` first
        if (self->m_quitting) {
            self->finishQuit();
        } else if (ok) {
            self->setState(LoggedOut);
        } else {
            self->m_message = tr("Logging out failed. Your account's data may still be on this computer.");
            self->check();
        }
    });
}

void Session::unlock(const QString &password) {
    if (m_state != Locked || password.isEmpty() || m_quitting)
        return;
    ++m_epoch;
    m_message.clear();
    setExposed(true);
    dropPassword(); // `password` is a copy
    // Not if a listener locks right away: that lock would go first, and this
    // would open the vault after it.
    const auto stillWanted = current([this, password] {
        if (m_passwordUse)
            m_passwordUse(password);
        m_engine->api()->call("POST", "/unlock", QJsonObject{{"password", password}},
                              current([this](const ApiReply &reply) { unlocked(reply); }));
    });
    setState(Unlocking);
    stillWanted();
}

// {"object": "template", "template": {"serverUrl", "lastSync", "userEmail",
// "userId", "status"}}. The server is null if it was never set or is
// bitwarden.com, so that is an answer, unlike none. A status other than this one is of a login that changed
// since: only the account that was just unlocked is open.
QByteArray Session::accountIn(const ApiReply &status) {
    const QJsonValue about = status.data["template"], user = about["userId"], server = about["serverUrl"];
    if (status.kind != ApiReply::Ok || about["status"] != "unlocked" || user.toString().isEmpty()
        || (!server.isNull() && server.toString().isEmpty()))
        return {};
    return QJsonDocument(QJsonArray{user, server}).toJson(QJsonDocument::Compact);
}

void Session::unlocked(const ApiReply &reply) {
    if (reply.kind == ApiReply::Ok) {
        m_offline = false;
        // Told before the sync is sent, so that whoever reads the vault now
        // goes ahead of it: requests are answered in order.
        const auto synchronised = current([this](const ApiReply &sync) {
            m_offline = sync.kind != ApiReply::Ok;
            emit changed();
            if (!m_offline)
                emit synced();
        });
        const auto told = current([this](const ApiReply &status) {
            m_account = accountIn(status);
            m_askingAccount = false;
            emit accountTold();
        });
        const auto askAccount = current([this, told] {
            // Not what it said at its start: the login can change while the
            // vault is locked, by another process with the same data folder.
            m_engine->api()->call("GET", "/status", std::nullopt, told);
        });
        const auto synchronise = current([this, synchronised] {
            m_engine->api()->call("POST", "/sync", std::nullopt, synchronised);
        });
        m_askingAccount = true;
        setState(Unlocked);
        askAccount();
        synchronise();
        return;
    }
    if (reply.kind == ApiReply::Refused && reply.message == "No active account found") {
        endEngine(); // starting it again tells the rest
        return;
    }
    if (reply.kind == ApiReply::Unknown) {
        // It may be open after all.
        m_message = tr("bw did not answer. Try again.");
        endEngine();
        return;
    }
    // Only looked at here, never shown: it is `bw`'s own text.
    const auto says = [&reply](const char *text) {
        return reply.message.contains(QLatin1String(text), Qt::CaseInsensitive);
    };
    m_message = says("decryption operation failed") || says("master password")
                    ? tr("Wrong master password.")
                    : tr("The vault could not be unlocked. Check the password and try again.");
    if (!m_sealing)
        setExposed(false);
    setState(Locked);
}

void Session::lock() {
    if (m_quitting)
        return;
    dropPassword(); // a start after a login goes on, but unlocks nothing
    if (m_loggingIn) {
        giveUpLogin(tr("The login was cancelled because the screen locked or you were away."));
        return;
    }
    if (m_state != Unlocking && m_state != Unlocked)
        return;
    ++m_epoch;
    emit aboutToLock();
    m_message.clear();
    setState(Locked);
    seal();
}

// Has `bw` forget the keys, or ends it if it won't. Requests are answered in
// order, so this also undoes an unlock still under way.
void Session::seal() {
    m_sealing = ++m_seals;
    m_lockLimit.start(m_lockLimitMs);
    m_engine->api()->call("POST", "/lock", std::nullopt,
                          [self = QPointer<Session>(this), seal = m_sealing](const ApiReply &reply) {
                              if (!self || self->m_sealing != seal)
                                  return;
                              if (reply.kind == ApiReply::Ok)
                                  self->sealed();
                              else
                                  self->endEngine();
                          });
}

void Session::sealed() {
    m_sealing = 0;
    m_lockLimit.stop();
    if (m_quitting) {
        endEngine();
        return;
    }
    // Unless the next unlock is already waiting behind this lock.
    if (m_state != Unlocking && m_state != Unlocked)
        setExposed(false);
}

// The keys go when the process does. Starts a new one, unless quitting.
void Session::endEngine() {
    ++m_epoch;
    m_sealing = 0;
    m_lockLimit.stop();
    if (m_state == Unlocked)
        emit aboutToLock();
    setState(Starting);
    m_engine->stop(current([this] {
        setExposed(false);
        if (m_quitting)
            finishQuit();
        else
            start();
    }));
}

void Session::checkPassword(const QString &password, std::function<void(Check)> done) {
    if (m_state != Unlocked || m_quitting) {
        done(NoAnswer);
        return;
    }
    m_engine->api()->call("POST", "/unlock", QJsonObject{{"password", password}},
                          [self = QPointer<Session>(this), epoch = m_epoch, done](const ApiReply &reply) {
                              const bool open = self && self->m_epoch == epoch;
                              done(open && reply.kind == ApiReply::Ok        ? Right
                                   : open && reply.kind == ApiReply::Refused ? Wrong
                                                                             : NoAnswer);
                          });
}

void Session::quit(std::function<void()> done) {
    if (m_quitting)
        return;
    m_quitting = true;
    m_quitDone = std::move(done);
    ++m_epoch;
    if (m_loggingIn) {
        forgetLogin();
        m_engine->cancelLogin();
    }
    dropPassword();
    if (m_state == Unlocking || m_state == Unlocked)
        emit aboutToLock();
    setState(Starting);
    // A logout goes on: the person asked for the data to be gone.
    if (m_loggingOut)
        return;
    if (m_exposed)
        seal();
    else
        endEngine();
}

void Session::finishQuit() {
    if (const auto done = std::exchange(m_quitDone, {}))
        done();
}

// `bw` may still run, and hold the keys, but nobody can reach it any more.
void Session::lost() {
    // Otherwise being dealt with already, as in died().
    if (m_quitting || (m_state != Locked && m_state != Unlocking && m_state != Unlocked))
        return;
    if (!m_exposed) {
        // Nothing to lock, but no unlock would be answered either. Trying again
        // is left to the person: by itself it could go on for ever.
        ++m_epoch;
        m_message = tr("bw stopped answering.");
        setState(Broken);
        return;
    }
    if (m_state == Unlocked)
        m_message = tr("bw stopped answering, so the vault was locked.");
    else if (m_state == Unlocking)
        m_message = tr("bw did not answer. Try again.");
    endEngine();
}

void Session::died() {
    // Starting has its own answer coming, and so has a quit.
    if (m_state != Locked && m_state != Unlocking && m_state != Unlocked)
        return;
    ++m_epoch;
    m_sealing = 0;
    m_lockLimit.stop();
    if (m_state != Locked)
        emit aboutToLock();
    m_message = tr("bw stopped unexpectedly. Your vault is locked.");
    setExposed(false);
    setState(Broken);
}
