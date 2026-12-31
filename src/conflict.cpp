#include "conflict.h"

#include <utility>

#include "vimfield.h"

namespace {

const QString dots(12, u'•');

QString lines(const QList<Draft::ListRow> &rows, bool shown) {
    QStringList all;
    for (const Draft::ListRow &row : rows) {
        QString line = row.label;
        if (!row.value.isEmpty())
            line += ": " + (row.secret && !shown ? dots : row.value);
        if (!row.note.isEmpty())
            line += " (" + row.note + ')';
        all << VimField::shown(line, true);
    }
    return all.join('\n');
}

} // namespace

Conflict::Conflict(QObject *parent)
    : QObject(parent), m_rows({"label", "mine", "theirs", "side", "secret", "hidden", "wholeList", "lostKeepingMine",
                               "lostKeepingTheirs"}) {}

void Conflict::ask(const QList<Draft::Difference> &differences, std::function<void(const QStringList &)> chosen,
                   std::function<void()> dismissed) {
    forget();
    m_differences = differences;
    m_sides = QList<Side>(differences.size(), Neither);
    m_chosen = std::move(chosen);
    m_dismissed = std::move(dismissed);
    update();
}

void Conflict::forget() {
    m_differences.clear();
    m_sides.clear();
    m_chosen = {};
    m_dismissed = {};
    m_keys.reset();
    m_row = 0;
    m_shown = false;
    m_message.clear();
    update();
}

void Conflict::update() {
    QList<RowModel::Row> rows;
    for (qsizetype i = 0; i < m_differences.size(); ++i) {
        const Draft::Difference &one = m_differences[i];
        const bool hidden = one.secret && !m_shown;
        const auto side = [&](const QString &text) {
            return text.isEmpty() ? tr("(empty)") : hidden ? dots : VimField::shown(text, true);
        };
        rows.append({one.path, {one.label, side(one.mine), side(one.theirs), int(m_sides[i]), one.secret, hidden,
                                one.wholeList, lines(one.lostKeepingMine, m_shown), lines(one.lostKeepingTheirs, m_shown)}});
    }
    m_rows.update(rows);
    emit changed();
}

bool Conflict::secrets() const {
    for (const Draft::Difference &one : m_differences)
        if (one.secret)
            return true;
    return false;
}

void Conflict::press(int key, int modifiers, const QString &text, bool repeated) {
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
    case ListKeys::HalfDown:
    case ListKeys::HalfUp:
        emit scrolled(action == ListKeys::HalfDown ? count : -count);
        return;
    case ListKeys::Top:
        moveTo(0);
        return;
    case ListKeys::Bottom:
        moveTo(this->count() + TakeTheirs);
        return;
    default:
        break;
    }
    if (repeated) // it may be of the key that led here
        return;
    const bool difference = m_row < this->count();
    if (action == ListKeys::PaneLeft || action == ListKeys::PaneRight) {
        if (difference)
            choose(m_row, action == ListKeys::PaneLeft ? Mine : Theirs);
    } else if (action == ListKeys::Reveal) {
        toggleShown();
    } else if (action == ListKeys::EnterText || (key == Qt::Key_Space && !held)) {
        if (difference)
            choose(m_row, m_sides[m_row] == Mine ? Theirs : Mine);
        else
            answer(m_row - this->count());
    } else if (action == ListKeys::Cancel) {
        dismiss();
    }
}

void Conflict::moveTo(int row) {
    m_row = qBound(0, row, count() + TakeTheirs);
    emit changed();
}

void Conflict::choose(int row, int side) {
    if (row < 0 || row >= count() || (side != Mine && side != Theirs))
        return;
    m_row = row;
    m_sides[row] = Side(side);
    m_message.clear();
    update();
}

void Conflict::answer(int answer) {
    if (!isOpen())
        return;
    if (answer == SaveChoices && m_sides.contains(Neither)) {
        m_message = tr("Choose mine or theirs for each of them first.");
        moveTo(int(m_sides.indexOf(Neither)));
        return;
    }
    QStringList mine;
    for (int i = 0; i < count(); ++i)
        if (answer == KeepMine || (answer == SaveChoices && m_sides[i] == Mine))
            mine << m_differences[i].path;
    const auto chosen = m_chosen;
    forget();
    if (chosen) // last: it may ask again
        chosen(mine);
}

void Conflict::toggleShown() {
    m_shown = !m_shown;
    update();
}

void Conflict::dismiss() {
    const auto dismissed = m_dismissed;
    forget();
    if (dismissed)
        dismissed();
}
