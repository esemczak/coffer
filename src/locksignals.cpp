#include "locksignals.h"

#include <QDBusArgument>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusUnixFileDescriptor>
#include <QDBusVariant>
#include <QJsonDocument>
#include <QJsonObject>

#include <fcntl.h>
#include <unistd.h>

namespace {

const QString logind = "org.freedesktop.login1";
const QString manager = "org.freedesktop.login1.Manager";
const QString managerPath = "/org/freedesktop/login1";

// Whether logind's answer names another user than this one.
bool isSomebodyElse(const QDBusPendingCall &call) {
    const QDBusPendingReply<QDBusVariant> reply = call;
    if (reply.isError())
        return false;
    const QVariant value = reply.value().variant();
    if (value.metaType() != QMetaType::fromType<QDBusArgument>())
        return false;
    const auto user = value.value<QDBusArgument>();
    if (user.currentSignature() != "(uo)")
        return false;
    uint id = 0;
    QDBusObjectPath path;
    user.beginStructure();
    user >> id >> path;
    user.endStructure();
    return id != getuid();
}

} // namespace

LockSignals::Sources LockSignals::system() {
    Sources sources;
    sources.bus = QDBusConnection::systemBus();
    const QString instance = qEnvironmentVariable("HYPRLAND_INSTANCE_SIGNATURE");
    if (!instance.isEmpty())
        sources.hyprland = qEnvironmentVariable("XDG_RUNTIME_DIR") + "/hypr/" + instance + "/.socket.sock";
    sources.idle = IdleWatch::create();
    return sources;
}

LockSignals::LockSignals(const Sources &sources, QObject *parent) : QObject(parent), m_sources(sources) {
    if (m_sources.idle) {
        m_sources.idle->setParent(this);
        connect(m_sources.idle, &IdleWatch::idle, this, [this] {
            if (m_active)
                emit shouldLock("idle");
        });
    }
    if (m_sources.bus.isConnected()) {
        m_sources.bus.connect(logind, managerPath, manager, "PrepareForSleep", this, SLOT(sleeping(bool)));
        // From any session of this user's. Which one we are in can't be told
        // for certain when the app is started as a user service.
        m_sources.bus.connect(logind, QString(), "org.freedesktop.login1.Session", "Lock", this,
                              SLOT(sessionLocking(QDBusMessage)));
    }

    // Omarchy's lock screen says nothing to logind, and Hyprland has no event
    // for it either, only an answer when asked. So this is the one place that
    // polls, and only while the vault is open.
    m_screenTimer.setInterval(m_sources.screenMs);
    connect(&m_screenTimer, &QTimer::timeout, this, &LockSignals::askHyprland);
    connect(&m_hyprland, &QLocalSocket::connected, this, [this] { m_hyprland.write("j/locked"); });
    connect(&m_hyprland, &QLocalSocket::readyRead, this, [this] {
        m_answer += m_hyprland.readAll();
        const QJsonObject answer = QJsonDocument::fromJson(m_answer).object();
        if (answer.isEmpty())
            return; // not all of it yet
        m_hyprland.abort();
        const bool before = m_screenLocked;
        m_screenLocked = answer.value("locked").toBool();
        if (m_screenLocked && !before)
            screenLocking();
    });
}

LockSignals::~LockSignals() {
    m_hyprland.disconnect(this);
    letSleep();
}

void LockSignals::setIdleMinutes(int minutes) {
    if (m_idleMinutes == minutes)
        return;
    m_idleMinutes = minutes;
    if (m_active)
        watchIdle();
}

void LockSignals::setActive(bool active) {
    if (m_active == active)
        return;
    m_active = active;
    m_toldOfSleep = false;
    m_screenLocked = false;
    watchIdle();
    if (active) {
        holdSleep();
        if (!m_sources.hyprland.isEmpty()) {
            m_screenTimer.start();
            askHyprland();
        }
    } else {
        letSleep();
        m_screenTimer.stop();
        m_hyprland.abort();
    }
}

void LockSignals::watchIdle() {
    if (m_sources.idle)
        m_sources.idle->watch(m_active ? m_idleMinutes * m_sources.minuteMs : 0);
}

// logind waits a few seconds for whoever holds one of these before it sleeps.
void LockSignals::holdSleep() {
    if (!m_sources.bus.isConnected() || m_sleepLock >= 0 || m_askingToHold)
        return;
    m_askingToHold = true;
    auto call = QDBusMessage::createMethodCall(logind, managerPath, manager, "Inhibit");
    call << "sleep" << "Coffer" << "The vault is being locked" << "delay";
    auto *watcher = new QDBusPendingCallWatcher(m_sources.bus.asyncCall(call), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher, hold = ++m_holds] {
        watcher->deleteLater();
        if (hold != m_holds)
            return;
        m_askingToHold = false;
        const QDBusPendingReply<QDBusUnixFileDescriptor> reply = *watcher;
        if (!reply.isError()) // which closes its own copy
            m_sleepLock = fcntl(reply.value().fileDescriptor(), F_DUPFD_CLOEXEC, 0);
    });
}

void LockSignals::letSleep() {
    ++m_holds;
    m_askingToHold = false;
    if (m_sleepLock >= 0)
        close(m_sleepLock);
    m_sleepLock = -1;
}

void LockSignals::sleeping(bool before) {
    if (!m_active)
        return;
    if (before) {
        m_toldOfSleep = true;
        emit shouldLock("sleep");
        return;
    }
    // Awake again. If the vault was opened too late to hear of the sleep, it
    // was open all through it.
    const bool missed = !m_toldOfSleep;
    m_toldOfSleep = false;
    holdSleep();
    if (missed)
        emit shouldLock("sleep");
}

void LockSignals::sessionLocking(const QDBusMessage &message) {
    if (!m_active)
        return;
    auto call = QDBusMessage::createMethodCall(logind, message.path(), "org.freedesktop.DBus.Properties", "Get");
    call << "org.freedesktop.login1.Session" << "User";
    // Without a clear answer, soon: lock. Once too often does no harm.
    auto *watcher = new QDBusPendingCallWatcher(m_sources.bus.asyncCall(call, 1000), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher] {
        watcher->deleteLater();
        if (!isSomebodyElse(*watcher))
            screenLocking();
    });
}

void LockSignals::screenLocking() {
    if (m_active)
        emit shouldLock("screen");
}

void LockSignals::askHyprland() {
    m_hyprland.abort();
    m_answer.clear();
    m_hyprland.connectToServer(m_sources.hyprland);
}
