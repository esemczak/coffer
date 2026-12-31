#pragma once

#include <QObject>
#include <QTimer>

struct ext_idle_notification_v1;
struct ext_idle_notifier_v1;
struct wl_display;
struct wl_seat;

// Tells when nobody has used the computer for a while.
class IdleWatch : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;
    // The best one that works here.
    static IdleWatch *create(QObject *parent = nullptr);

    // Counts from now, and anew after each use of the computer. 0 stops it.
    virtual void watch(int ms) = 0;

signals:
    void idle();
};

// Asks the compositor, through ext-idle-notify-v1.
class WaylandIdle : public IdleWatch {
    Q_OBJECT

public:
    // Null if the compositor doesn't offer it. The seat's version must be 1 or
    // higher; both stay the caller's.
    static WaylandIdle *create(wl_display *display, wl_seat *seat, QObject *parent = nullptr);
    ~WaylandIdle() override;
    void watch(int ms) override;

private:
    WaylandIdle(wl_display *display, wl_seat *seat, ext_idle_notifier_v1 *notifier, QObject *parent);

    wl_display *const m_display;
    wl_seat *const m_seat;
    ext_idle_notifier_v1 *const m_notifier;
    ext_idle_notification_v1 *m_notification = nullptr;
};

// Without Wayland or that protocol: the time since this app was last used,
// which is all it can see. It may call the computer idle while the person
// works in another window, so it locks too early rather than too late.
class WindowIdle : public IdleWatch {
    Q_OBJECT

public:
    explicit WindowIdle(QObject *parent = nullptr);
    void watch(int ms) override;
    bool eventFilter(QObject *object, QEvent *event) override;

private:
    QTimer m_timer;
};
