#pragma once

#include <QDBusConnection>
#include <QDBusMessage>
#include <QLocalSocket>
#include <QObject>
#include <QTimer>

#include "idlewatch.h"

// Says when an open vault must be locked: nobody uses the computer, it goes to
// sleep, or the screen locks. Holds sleep back meanwhile.
class LockSignals : public QObject {
    Q_OBJECT

public:
    struct Sources {
        QDBusConnection bus{QString()}; // where logind is; not connected means without it
        QString hyprland;               // its request socket; empty means without it
        IdleWatch *idle = nullptr;      // taken over
        int minuteMs = 60000;
        int screenMs = 5000;
    };
    // This computer's.
    static Sources system();

    explicit LockSignals(const Sources &sources, QObject *parent = nullptr);
    ~LockSignals() override;

    void setIdleMinutes(int minutes);
    // Active for as long as the vault's keys may be in memory. Going inactive
    // lets the computer sleep, so only once they are gone.
    void setActive(bool active);

signals:
    // `reason` is "idle", "sleep" or "screen".
    void shouldLock(QString reason);

private slots:
    void sleeping(bool before);
    void sessionLocking(const QDBusMessage &message);

private:
    void screenLocking();
    void watchIdle();
    void holdSleep();
    void letSleep();
    void askHyprland();

    Sources m_sources;
    int m_idleMinutes = 15;
    bool m_active = false;
    bool m_toldOfSleep = false;

    int m_sleepLock = -1; // logind's file descriptor: open, it delays sleep
    bool m_askingToHold = false;
    quint64 m_holds = 0; // counts the requests, so a late answer is told apart

    QTimer m_screenTimer;
    QLocalSocket m_hyprland;
    QByteArray m_answer;
    bool m_screenLocked = false;
};
