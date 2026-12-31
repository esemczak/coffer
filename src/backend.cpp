#include "backend.h"

#include <QQmlEngine>

#include <utility>

#include "inputwatch.h"
#include "locksignals.h"

Backend::Backend(Engine *engine, LockSignals *signalsToLock, Settings *settings, QObject *parent)
    : QObject(parent), m_settings(settings), m_session(engine), m_browser(engine->api(), &m_session, settings) {
    qmlRegisterType<InputWatch>("Coffer", 1, 0, "InputWatch");
    m_quitLimit.setSingleShot(true);
    m_quitLimit.setInterval(3000);
    connect(&m_quitLimit, &QTimer::timeout, this, &Backend::finish);

    signalsToLock->setIdleMinutes(settings->idleMinutes());
    connect(settings, &Settings::changed, signalsToLock,
            [signalsToLock, settings] { signalsToLock->setIdleMinutes(settings->idleMinutes()); });
    connect(&m_session, &Session::guardedChanged, signalsToLock,
            [this, signalsToLock] { signalsToLock->setActive(m_session.guarded()); });
    connect(signalsToLock, &LockSignals::shouldLock, this, [this](const QString &reason) { lock(reason == "idle"); });

    connect(&m_session, &Session::loggedIn, settings, [settings](const QString &server, const QString &email) {
        settings->setServer(server);
        settings->setEmail(email);
    });
}

void Backend::lock(bool calmly) {
    const bool open = m_session.state() == Session::Unlocked;
    m_session.lock();
    if (open)
        emit locked(calmly);
}

void Backend::quit() {
    if (m_quitLimit.isActive() || m_finished)
        return;
    m_quitLimit.start();
    m_session.quit([this] { finish(); });
}

// At once or, if `bw` won't go, when the time is up: it is killed with the app.
void Backend::finish() {
    m_quitLimit.stop();
    if (std::exchange(m_finished, true))
        return;
    emit finished();
}
