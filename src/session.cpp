#include "session.h"

#include <QJsonObject>

#include <utility>

#include "vaultapi.h"

Session::Session(Engine *engine, QObject *parent) : QObject(parent), m_engine(engine) {
    m_lockLimit.setSingleShot(true);
    connect(&m_lockLimit, &QTimer::timeout, this, &Session::endEngine);
    connect(m_engine, &Engine::died, this, &Session::died);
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
    emit changed();
    if (different)
        emit stateChanged();
}

void Session::setExposed(bool exposed) {
    if (m_exposed == exposed)
        return;
    m_exposed = exposed;
    emit exposedChanged();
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

void Session::check() {
    ++m_epoch;
    setState(Starting);
    m_engine->checkLogin(current([this](Engine::Account account, const QString &error) {
        if (account == Engine::Account::LoggedIn) {
            start();
        } else if (account == Engine::Account::LoggedOut) {
            setState(LoggedOut);
        } else {
            m_message = error;
            setState(Broken);
        }
    }));
}

void Session::start() {
    ++m_epoch;
    setState(Starting);
    m_engine->start(current([this](bool ok, const QString &error) {
        if (!ok)
            m_message = error;
        setState(ok ? Locked : Broken);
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
            m_message = error;
            m_needsMethod = error == BwProcess::needsMethod();
            emit changed();
        }));
}

void Session::forgetLogin() {
    m_loggingIn = false;
    m_codeAsked.clear();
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
    if (!m_loggingIn || m_quitting)
        return;
    ++m_epoch;
    forgetLogin();
    m_engine->cancelLogin();
    // It may have got through just before.
    check();
}

void Session::logOut() {
    if (m_state != Locked || m_quitting)
        return;
    ++m_epoch;
    m_sealing = 0;
    m_lockLimit.stop();
    m_loggingOut = true;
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
    setState(Unlocking);
    m_engine->api()->call("POST", "/unlock", QJsonObject{{"password", password}},
                          current([this](const ApiReply &reply) { unlocked(reply); }));
}

void Session::unlocked(const ApiReply &reply) {
    if (reply.kind == ApiReply::Ok) {
        m_engine->api()->call("POST", "/sync", std::nullopt, current([this](const ApiReply &sync) {
            m_offline = sync.kind != ApiReply::Ok;
            setState(Unlocked);
        }));
        return;
    }
    if (reply.kind == ApiReply::Unknown) {
        // It may be open after all.
        m_message = tr("bw did not answer. Try again.");
        endEngine();
        return;
    }
    // Only looked at here, never shown: it is `bw`'s own text.
    m_message = reply.message.contains("master password", Qt::CaseInsensitive)
                    ? tr("Wrong master password.")
                    : tr("The vault could not be unlocked.");
    if (!m_sealing)
        setExposed(false);
    setState(Locked);
}

void Session::lock() {
    if (m_quitting)
        return;
    if (m_loggingIn) {
        cancelLogin();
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

void Session::checkPassword(const QString &password, std::function<void(bool)> done) {
    if (m_state != Unlocked || m_quitting) {
        done(false);
        return;
    }
    m_engine->api()->call("POST", "/unlock", QJsonObject{{"password", password}},
                          [self = QPointer<Session>(this), epoch = m_epoch, done](const ApiReply &reply) {
                              done(self && self->m_epoch == epoch && reply.kind == ApiReply::Ok);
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
