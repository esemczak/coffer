#include "settingsbox.h"

#include <algorithm>
#include <iterator>

#include "choicebox.h"
#include "settings.h"

namespace {

constexpr int steps[] = {1, 2, 3, 5, 10, 15, 20, 30, 45, 60, 90, 120, 240, 480, 1440}; // minutes

} // namespace

SettingsBox::SettingsBox(Settings *settings, ChoiceBox *questions, QObject *parent)
    : QObject(parent), m_settings(settings), m_questions(questions) {}

void SettingsBox::show() {
    m_open = true;
    m_row = Editing;
    m_keys.reset();
    emit changed();
}

void SettingsBox::close() {
    m_open = false;
    emit changed();
}

void SettingsBox::press(int key, int modifiers, const QString &text, bool repeated) {
    if (!m_open)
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
        moveTo(Editing);
        return;
    case ListKeys::Bottom:
        moveTo(Terminal);
        return;
    default:
        break;
    }
    if (repeated) // it may be of the key that led here
        return;
    if (action == ListKeys::PaneLeft || action == ListKeys::PaneRight) {
        if (m_row == Idle)
            changeIdle(action == ListKeys::PaneLeft ? -count : count);
        else
            turn(m_row);
    } else if (action == ListKeys::EnterText || (key == Qt::Key_Space && !held)) {
        turn(m_row);
    } else if (action == ListKeys::Cancel) {
        close();
    }
}

void SettingsBox::click(int row) {
    if (!m_open)
        return;
    moveTo(row);
    turn(m_row);
}

void SettingsBox::moveTo(int row) {
    m_row = qBound(int(Editing), row, int(Terminal));
    emit changed();
}

// From one a file was given by hand, to the nearest step on that side.
void SettingsBox::changeIdle(int by) {
    if (!m_open)
        return;
    const int now = m_settings->idleMinutes(), last = int(std::size(steps)) - 1;
    const int at = int(std::lower_bound(std::begin(steps), std::end(steps), now) - std::begin(steps));
    const int from = by > 0 && at <= last && steps[at] != now ? at - 1 : at;
    m_row = Idle;
    m_settings->setIdleMinutes(steps[qBound(0, from + by, last)]);
    emit changed();
}

void SettingsBox::turn(int row) {
    switch (row) {
    case Editing:
        if (m_settings->editingEnabled()) {
            m_settings->setEditingEnabled(false);
            break;
        }
        m_questions->ask({tr("Turn editing on?"),
                          tr("Coffer can then change, move and delete what is in your Bitwarden vault, on all your devices. "
                             "It saves only when you say so, and never over a newer change made elsewhere.")
                              + "\n\n"
                              + tr("Bitwarden's own tool forgets a login's 'Auto-fill on page load' choice whenever that login "
                                   "is edited, moved or made a favourite. Coffer can't see or keep it."),
                          {tr("Leave it off"), tr("Turn editing on")}, 0,
                          [this](int answer) {
                              if (answer == 1)
                                  m_settings->setEditingEnabled(true);
                          }});
        break;
    case Effects:
        m_settings->setEffects(!m_settings->effects());
        emit effectsTurned(m_settings->effects());
        break;
    case Terminal:
        m_settings->setTerminal(!m_settings->terminal());
        break;
    default:
        break;
    }
}
