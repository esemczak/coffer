#pragma once

#include <QObject>
#include <QTimer>

#include "browser.h"
#include "session.h"
#include "settings.h"

class LockSignals;

// Joins the parts and shows them to QML.
class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(Session *session READ session CONSTANT)
    Q_PROPERTY(Settings *settings READ settings CONSTANT)
    Q_PROPERTY(Browser *browser READ browser CONSTANT)

public:
    // All three must outlive this.
    Backend(Engine *engine, LockSignals *signalsToLock, Settings *settings, QObject *parent = nullptr);

    // For tests: how long quitting may take.
    void setQuitLimit(int ms) { m_quitLimit.setInterval(ms); }

    Session *session() { return &m_session; }
    Settings *settings() { return m_settings; }
    Browser *browser() { return &m_browser; }

    void begin() { m_session.begin(); }
    Q_INVOKABLE void lock() { lock(true); }
    // Locks, ends `bw` and then emits finished().
    Q_INVOKABLE void quit();
    bool isQuitting() const { return m_quitLimit.isActive() || m_finished; }

signals:
    // The open vault was just locked. `calmly` if somebody may be watching.
    void locked(bool calmly);
    void finished();

private:
    void lock(bool calmly);
    void finish();

    Settings *const m_settings;
    Session m_session;
    Browser m_browser;
    QTimer m_quitLimit;
    bool m_finished = false;
    bool m_offline = false; // as Session last said
};
