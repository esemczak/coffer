#include "backend.h"

#include <QQmlEngine>

#include <utility>

#include "inputwatch.h"
#include "locksignals.h"
#include "vaultchanges.h"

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

    // Nothing is changed in the vault until the person has turned editing on.
    VaultChanges *const changes = m_browser.vault()->changes();
    changes->setEditingEnabled(settings->editingEnabled());
    connect(settings, &Settings::changed, changes,
            [changes, settings] { changes->setEditingEnabled(settings->editingEnabled()); });
    // Session makes the first sync itself. Later ones are the vault's own, so
    // only news counts here.
    connect(&m_session, &Session::changed, this, [this] {
        if (std::exchange(m_offline, m_session.offline()) != m_session.offline())
            m_browser.vault()->setOffline(m_session.offline());
    });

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
    m_browser.forget(); // or the lock would keep an unsaved draft
    m_session.quit([this] { finish(); });
}

// At once or, if `bw` won't go, when the time is up: it is killed with the app.
void Backend::finish() {
    m_quitLimit.stop();
    if (std::exchange(m_finished, true))
        return;
    emit finished();
}
