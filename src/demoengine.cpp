#include "demoengine.h"

#include <QTimer>
#include <QUuid>

#include <utility>

DemoEngine::DemoEngine(Scene scene, QObject *parent) : Engine(parent), m_scene(scene) {}

void DemoEngine::later(std::function<void()> what) {
    QTimer::singleShot(m_delayMs, this, std::move(what));
}

void DemoEngine::start(Done done) {
    later([done] { done(true, {}); });
}

void DemoEngine::stop(std::function<void()> ended) {
    m_vault.lock();
    ended();
}

void DemoEngine::checkLogin(std::function<void(Account, QString)> done) {
    switch (m_scene) {
    case AtUnlock:
        done(Account::LoggedIn, {});
        break;
    case AtLogin:
        done(Account::LoggedOut, {});
        break;
    case WithoutBw:
        done(Account::Unknown, tr("bw is missing or can't be run. Run bin/get-bw to install it."));
        break;
    }
}

void DemoEngine::login(const Login &login, std::function<void(Code)> askCode, Done done) {
    m_login = std::move(done);
    later([this, askCode, wrong = login.password == "wrong", withKey = !login.clientId.isEmpty(),
           user = QUuid::createUuidV5(QUuid(), login.email + login.clientId).toString(QUuid::WithoutBraces),
           server = login.server.isEmpty() ? QJsonValue() : QJsonValue(login.server)] {
        if (!m_login)
            return;
        if (!wrong && !withKey) {
            m_enter = [this, user, server] { m_vault.setAccount(user, server); };
            askCode(Code::TwoStep);
            return;
        }
        if (withKey) {
            m_vault.setAccount(user, server);
            m_scene = AtUnlock;
        }
        std::exchange(m_login, {})(withKey, withKey ? QString() : tr("bw could not log in."));
    });
}

bool DemoEngine::sendCode(const QString &) {
    if (!m_login)
        return false;
    later([this] {
        if (!m_login)
            return;
        m_enter();
        m_scene = AtUnlock;
        std::exchange(m_login, {})(true, {});
    });
    return true;
}

void DemoEngine::cancelLogin() {
    if (const Done done = std::exchange(m_login, {}))
        done(false, {});
}

void DemoEngine::logout(Done done) {
    m_vault.lock();
    later([this, done] {
        m_scene = AtLogin;
        done(true, {});
    });
}
