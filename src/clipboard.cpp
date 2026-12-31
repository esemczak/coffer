#include "clipboard.h"

#include <QClipboard>
#include <QGuiApplication>

Clipboard::Clipboard(int delay, QObject *parent) : QObject(parent), m_delay(delay), m_timer(this) {
    m_timer.setSingleShot(true);
    m_timer.setTimerType(Qt::PreciseTimer);
    connect(&m_timer, &QTimer::timeout, this, &Clipboard::tick);
    // Something else was copied: there is nothing left to clear.
    connect(QGuiApplication::clipboard(), &QClipboard::dataChanged, this, [this] {
        if (!holdsSecret())
            setSecondsLeft(0);
    });
}

void Clipboard::copySecret(const QString &text) {
    if (text.isEmpty())
        return;
    auto *data = new QMimeData;
    data->setText(text);
    data->setData("x-kde-passwordManagerHint", "secret");
    m_secret = data;
    QGuiApplication::clipboard()->setMimeData(data);
    m_deadline.setRemainingTime(m_delay, Qt::PreciseTimer);
    tick();
}

void Clipboard::copyPlain(const QString &text) {
    if (text.isEmpty())
        return;
    QGuiApplication::clipboard()->setText(text);
    setSecondsLeft(0);
}

void Clipboard::clearNow() {
    if (holdsSecret())
        QGuiApplication::clipboard()->clear();
    setSecondsLeft(0);
}

// The clipboard gives back our own object only while we own it; after another
// program copies it gives that program's. ownsClipboard() would add nothing, and
// is always false on platforms that don't tell, such as offscreen.
bool Clipboard::holdsSecret() const {
    return m_secret && QGuiApplication::clipboard()->mimeData() == m_secret;
}

// Runs each time the number of seconds changes, and at the end.
void Clipboard::tick() {
    const int left = int(m_deadline.remainingTime());
    if (left <= 0 || !holdsSecret()) {
        clearNow();
        return;
    }
    const int seconds = (left - 1) / 1000 + 1;
    m_timer.start(left - (seconds - 1) * 1000);
    setSecondsLeft(seconds);
}

void Clipboard::setSecondsLeft(int seconds) {
    if (seconds == 0)
        m_timer.stop();
    if (m_secondsLeft == seconds)
        return;
    m_secondsLeft = seconds;
    emit secondsLeftChanged();
}
