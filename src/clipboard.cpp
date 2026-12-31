#include "clipboard.h"

#include <QClipboard>
#include <QGuiApplication>

#include <string.h>

namespace {

const QString plain = "text/plain", utf8 = "text/plain;charset=utf-8", hint = "x-kde-passwordManagerHint";

} // namespace

void SecretData::withdraw() {
    m_withdrawn = true;
    // The only copy, unless a paste is being answered right now.
    explicit_bzero(m_text.data(), size_t(m_text.size()));
    m_text.clear();
    clear(); // what somebody else put in
}

QStringList SecretData::formats() const {
    return m_withdrawn ? QStringList() : QStringList{plain, utf8, hint} + QMimeData::formats();
}

QVariant SecretData::retrieveData(const QString &format, QMetaType type) const {
    if (m_withdrawn)
        return {};
    if (format == hint)
        return QByteArray("secret");
    if (format != plain && format != utf8)
        return QMimeData::retrieveData(format, type);
    // A deep copy, so that withdraw() wipes the original and not a shared one.
    return type.id() == QMetaType::QString ? QVariant(QString::fromUtf8(m_text))
                                           : QVariant(QByteArray(m_text.constData(), m_text.size()));
}

Clipboard::Clipboard(int delay, QObject *parent) : QObject(parent), m_delay(delay), m_clear([] { QGuiApplication::clipboard()->clear(); }), m_timer(this) {
    m_timer.setSingleShot(true);
    m_timer.setTimerType(Qt::PreciseTimer);
    connect(&m_timer, &QTimer::timeout, this, &Clipboard::tick);
    // Something else was copied: there is nothing left to clear.
    connect(QGuiApplication::clipboard(), &QClipboard::dataChanged, this, [this] {
        if (holdsSecret())
            return;
        withdraw(); // Qt may still have it
        setSecondsLeft(0);
    });
}

void Clipboard::copySecret(const QString &text) {
    if (text.isEmpty())
        return;
    withdraw();
    auto *data = new SecretData(text);
    m_secret = data;
    QGuiApplication::clipboard()->setMimeData(data);
    m_deadline.setRemainingTime(m_delay, Qt::PreciseTimer);
    tick();
}

void Clipboard::copyPlain(const QString &text) {
    if (text.isEmpty())
        return;
    withdraw();
    QGuiApplication::clipboard()->setText(text);
    setSecondsLeft(0);
}

void Clipboard::clearNow() {
    const bool ours = holdsSecret();
    withdraw();
    if (ours)
        m_clear();
    setSecondsLeft(0);
}

void Clipboard::withdraw() {
    if (m_secret)
        m_secret->withdraw();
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
