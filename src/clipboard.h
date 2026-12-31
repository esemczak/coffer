#pragma once

#include <QDeadlineTimer>
#include <QMimeData>
#include <QObject>
#include <QPointer>
#include <QTimer>

// Copies to the system clipboard. A secret is marked, so clipboard histories
// skip it, and cleared after a delay if it is still there.
//
// Whether it is still there is told by whose data the clipboard holds, never by
// its text: Wayland hides other programs' text from a window without the
// keyboard. The secret itself is only in that data, which the clipboard owns.
class Clipboard : public QObject {
    Q_OBJECT
    // Until the secret is cleared, rounded up; 0 when none is out.
    Q_PROPERTY(int secondsLeft READ secondsLeft NOTIFY secondsLeftChanged)

public:
    explicit Clipboard(int delay = 30000, QObject *parent = nullptr); // in ms

    // For tests: how long a secret copied from now on stays, in ms.
    void setDelay(int delay) { m_delay = delay; }

    // Both copy the text exactly as it is, and do nothing if it is empty.
    void copySecret(const QString &text);
    void copyPlain(const QString &text);
    // For quitting and locking: clears a secret that is still ours, now.
    void clearNow();

    int secondsLeft() const { return m_secondsLeft; }

signals:
    void secondsLeftChanged();

private:
    bool holdsSecret() const;
    void tick();
    void setSecondsLeft(int seconds);

    int m_delay;
    QPointer<QMimeData> m_secret;
    QDeadlineTimer m_deadline;
    QTimer m_timer;
    int m_secondsLeft = 0;
};
