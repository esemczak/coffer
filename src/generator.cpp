#include "generator.h"

#include <QPointer>

#include <algorithm>
#include <utility>

#include "vimfield.h"

Generator::Generator(VaultApi *api, QObject *parent) : QObject(parent), m_api(api) {}

void Generator::start(std::function<void(const QString &)> use) {
    m_use = std::move(use);
    m_row = Length;
    m_shown = false;
    make();
}

void Generator::close() {
    ++m_asked;
    m_use = {};
    m_shown = false;
    m_keys.reset();
    m_password.clear();
    m_message.clear();
    emit changed();
}

void Generator::forget() {
    m_length = 20;
    std::fill(std::begin(m_sets), std::end(m_sets), true);
    close();
}

QString Generator::drawn() const {
    if (m_password.isEmpty())
        return m_message.isEmpty() ? QString("…") : QString();
    return m_shown ? VimField::shown(m_password, false) : QString(12, u'•');
}

// `bw` takes a kind of character as wanted if it is named at all.
void Generator::make() {
    m_password.clear();
    m_message.clear();
    QByteArray path = "/generate?length=" + QByteArray::number(m_length);
    const char *const names[] = {"uppercase", "lowercase", "number", "special"};
    for (int i = 0; i < 4; ++i)
        if (m_sets[i])
            path += QByteArray("&") + names[i] + "=true";
    m_api->call("GET", path, std::nullopt, [self = QPointer<Generator>(this), asked = ++m_asked](const ApiReply &reply) {
        if (!self || self->m_asked != asked)
            return;
        if (reply.kind == ApiReply::Ok)
            self->m_password = reply.data["data"].toString();
        if (self->m_password.isEmpty())
            self->m_message = tr("bw made no password. Try again.");
        emit self->changed();
    });
    emit changed();
}

void Generator::press(int key, int modifiers, const QString &text, bool repeated) {
    if (!isOpen())
        return;
    if (key == Qt::Key_Tab || key == Qt::Key_Backtab) {
        moveTo(m_row + (key == Qt::Key_Tab ? 1 : -1));
        return;
    }
    const auto held = Qt::KeyboardModifiers(modifiers);
    const auto [action, count] = m_keys.press(ListKeys::Details, false, key, held, text);
    switch (action) {
    case ListKeys::Down:
        moveTo(m_row + count);
        return;
    case ListKeys::Up:
        moveTo(m_row - count);
        return;
    case ListKeys::Top:
        moveTo(0);
        return;
    case ListKeys::Bottom:
        moveTo(Use);
        return;
    case ListKeys::PaneLeft:
    case ListKeys::PaneRight:
        if (m_row == Length)
            changeLength(action == ListKeys::PaneLeft ? -count : count);
        else if (m_row <= Symbols && !repeated)
            activate();
        return;
    default:
        break;
    }
    if (repeated) // it may be of the key that led here
        return;
    if (action == ListKeys::Reveal)
        toggleShown();
    else if (action == ListKeys::EnterText || (key == Qt::Key_Space && !held))
        activate();
    else if (action == ListKeys::Cancel)
        close();
}

void Generator::click(int row) {
    if (!isOpen())
        return;
    moveTo(row);
    activate();
}

void Generator::moveTo(int row) {
    m_row = qBound(0, row, int(Use));
    emit changed();
}

void Generator::changeLength(int by) {
    const int length = qBound(shortest, m_length + by, longest);
    if (length == m_length || !isOpen())
        return;
    m_length = length;
    make();
}

void Generator::toggleShown() {
    m_shown = !m_shown;
    emit changed();
}

void Generator::toggleSet(int set) {
    if (m_sets[set] && std::count(std::begin(m_sets), std::end(m_sets), true) == 1) {
        m_message = tr("At least one kind of character is needed.");
        emit changed();
        return;
    }
    m_sets[set] = !m_sets[set];
    make();
}

void Generator::activate() {
    if (m_row >= Uppercase && m_row <= Symbols) {
        toggleSet(m_row - Uppercase);
    } else if (m_row == Another) {
        make();
    } else if (m_row == Use && ready()) {
        const auto use = m_use;
        const QString password = m_password;
        close();
        use(password);
    }
}
