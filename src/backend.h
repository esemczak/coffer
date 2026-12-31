#pragma once

#include <QObject>
#include <QTimer>

#include "session.h"
#include "settings.h"

class LockSignals;

// Joins the parts and shows them to QML.
class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(Session *session READ session CONSTANT)
    Q_PROPERTY(Settings *settings READ settings CONSTANT)
    Q_PROPERTY(int itemCount READ itemCount NOTIFY itemCountChanged) // -1 while not known

public:
    // All three must outlive this.
    Backend(Engine *engine, LockSignals *signalsToLock, Settings *settings, QObject *parent = nullptr);

    // For tests: how long quitting may take.
    void setQuitLimit(int ms) { m_quitLimit.setInterval(ms); }

    Session *session() { return &m_session; }
    Settings *settings() { return m_settings; }
    int itemCount() const { return m_itemCount; }

    void begin() { m_session.begin(); }
    Q_INVOKABLE void lock() { lock(true); }
    // Locks, ends `bw` and then emits finished().
    Q_INVOKABLE void quit();

signals:
    void itemCountChanged();
    // The open vault was just locked. `calmly` if somebody may be watching.
    void locked(bool calmly);
    void finished();

private:
    void lock(bool calmly);
    void countItems();
    void setItemCount(int count);
    void finish();

    Engine *const m_engine;
    Settings *const m_settings;
    Session m_session;
    int m_itemCount = -1;
    QTimer m_quitLimit;
    bool m_finished = false;
};
