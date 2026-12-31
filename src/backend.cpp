#include "backend.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>

#include <utility>

#include "locksignals.h"
#include "vaultapi.h"

Backend::Backend(Engine *engine, LockSignals *signalsToLock, Settings *settings, QObject *parent)
    : QObject(parent), m_engine(engine), m_settings(settings), m_session(engine) {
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
    connect(&m_session, &Session::aboutToLock, this, [this] { setItemCount(-1); });
    connect(&m_session, &Session::stateChanged, this, [this] {
        if (m_session.state() == Session::Unlocked)
            countItems();
    });
    connect(&m_session, &Session::synced, this, &Backend::countItems);
}

void Backend::countItems() {
    m_engine->api()->call("GET", "/list/object/items", std::nullopt,
                          [self = QPointer<Backend>(this)](const ApiReply &reply) {
                              if (self && self->m_session.state() == Session::Unlocked && reply.kind == ApiReply::Ok)
                                  self->setItemCount(int(reply.data["data"].toArray().size()));
                          });
}

void Backend::lock(bool calmly) {
    const bool open = m_session.state() == Session::Unlocked;
    m_session.lock();
    if (open)
        emit locked(calmly);
}

void Backend::setItemCount(int count) {
    if (m_itemCount == count)
        return;
    m_itemCount = count;
    emit itemCountChanged();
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
