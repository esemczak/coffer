#pragma once

#include <QDeadlineTimer>
#include <QMimeData>
#include <QObject>
#include <QPointer>
#include <QTimer>

#include <functional>

// A secret on its way to other programs. The clipboard asks this for the text at
// each paste and, as both forms of plain text are offered here, keeps no copy.
// Once withdrawn it gives nothing, whether or not the clipboard was cleared.
class SecretData : public QMimeData {
    Q_OBJECT

public:
    explicit SecretData(const QString &text) : m_text(text.toUtf8()) {}
    ~SecretData() override { withdraw(); }

    void withdraw();
    QStringList formats() const override;
    bool hasFormat(const QString &format) const override { return formats().contains(format); }

protected:
    QVariant retrieveData(const QString &format, QMetaType type) const override;

private:
    QByteArray m_text;
    bool m_withdrawn = false;
};

// Copies to the system clipboard. A secret is marked, so clipboard histories
// skip it, and cleared after a delay if it is still there.
//
// Whether it is still there is told by whose data the clipboard holds, never by
// its text: Wayland hides other programs' text from a window without the
// keyboard. The secret itself is only in that data, which the clipboard owns.
//
// Wayland may also refuse a clear from such a window, so the data is withdrawn
// first.
class Clipboard : public QObject {
    Q_OBJECT
    // Until the secret is cleared, rounded up; 0 when none is out.
    Q_PROPERTY(int secondsLeft READ secondsLeft NOTIFY secondsLeftChanged)

public:
    explicit Clipboard(int delay = 30000, QObject *parent = nullptr); // in ms
    ~Clipboard() override { withdraw(); }

    // For tests: how long a secret copied from now on stays, in ms.
    void setDelay(int delay) { m_delay = delay; }
    // For tests: what clears the system's clipboard.
    void setClear(std::function<void()> clear) { m_clear = std::move(clear); }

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
    void withdraw();
    void tick();
    void setSecondsLeft(int seconds);

    int m_delay;
    std::function<void()> m_clear;
    QPointer<SecretData> m_secret;
    QDeadlineTimer m_deadline;
    QTimer m_timer;
    int m_secondsLeft = 0;
};
