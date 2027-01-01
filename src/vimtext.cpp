#include "vimtext.h"

#include <QHash>
#include <utility>

namespace {

constexpr int maxCount = 99999;
// Repeats and pastes stop here, so a slip can't fill the memory.
constexpr qsizetype maxText = 1000000;
constexpr int maxUndo = 1000;
constexpr qsizetype maxHistory = 10 * maxText; // of all undo steps together

bool isModifier(int key) {
    return (key >= Qt::Key_Shift && key <= Qt::Key_ScrollLock) || (key >= Qt::Key_Super_L && key <= Qt::Key_Hyper_R)
        || key == Qt::Key_AltGr || key == Qt::Key_Multi_key || key == Qt::Key_Mode_switch
        || (key >= Qt::Key_Dead_Grave && key <= Qt::Key_Dead_Longsolidusoverlay);
}

bool isPrinting(const QString &text) {
    return !text.isEmpty() && text[0].category() != QChar::Other_Control;
}

} // namespace

VimText::VimText(bool multiline, bool readOnly)
    : m_multiline(multiline), m_readOnly(readOnly), m_lines(QString(), multiline) {}

std::optional<QString> VimText::takeYank() {
    return std::exchange(m_yank, std::nullopt);
}

void VimText::setText(const QString &text) {
    m_text = text;
    m_lines = VimLines(text, m_multiline);
    m_cursor = m_anchor = m_wanted = 0;
    m_mode = Normal;
    m_command.clear();
    m_message.clear();
    m_yank.reset();
    clearPending();
    m_find = {};
    m_last.reset();
    m_insert = {};
    m_open.reset();
    m_undo.clear();
    m_redo.clear();
}

void VimText::setCursor(int position) {
    clearPending();
    if (m_mode == Insert)
        splitInsert();
    m_cursor = toBoundary(qBound(0, position, int(m_text.size())));
    settle();
}

void VimText::insertText(const QString &text) {
    const QString clean = cleaned(text);
    if (m_mode == Command) {
        m_command += QString(clean).remove('\n');
        return;
    }
    clearPending();
    m_message.clear();
    if (m_readOnly || clean.isEmpty())
        return;
    if (m_mode == Insert) {
        if (fitting(1, clean.size()) == 0)
            return;
        type(clean);
        settle();
        return;
    }
    int from = m_cursor, to = m_cursor;
    if (visual()) {
        const Range range = selected({});
        from = range.start;
        to = range.end;
    }
    if (fitting(1, clean.size(), to - from) == 0)
        return;
    m_mode = Normal;
    m_open = Step{m_text, {}, from};
    edit(from, to, clean);
    m_cursor = from + clean.size();
    commit();
    settle();
}

// Keys

VimText::Event VimText::press(int key, Qt::KeyboardModifiers modifiers, const QString &text) {
    if (isModifier(key))
        return Unhandled;
    m_message.clear();
    modifiers &= ~(Qt::KeypadModifier | Qt::GroupSwitchModifier);
    const auto held = modifiers & ~Qt::ShiftModifier;
    if ((key == Qt::Key_Tab || key == Qt::Key_Backtab) && !held) {
        clearPending();
        return key == Qt::Key_Backtab || modifiers & Qt::ShiftModifier ? PrevField : NextField;
    }
    if (key == Qt::Key_S && modifiers == Qt::ControlModifier) {
        clearPending();
        return save(Save);
    }
    if (key == Qt::Key_R && modifiers == Qt::ControlModifier && (m_mode == Normal || visual())) {
        for (int count = qMax(1, takeCount()); count > 0 && m_mode == Normal && !m_redo.isEmpty(); --count)
            undo(true);
        clearPending();
        return None;
    }
    // AltGr can arrive as Alt or as Ctrl+Alt, and then still types a character.
    const bool shortcut = held == Qt::ControlModifier || held & Qt::MetaModifier;
    const QString typed = !shortcut && isPrinting(text) ? text : QString();
    if (shortcut || (held && typed.isEmpty())) {
        clearPending();
        return Unhandled;
    }
    if (m_mode == Insert)
        return insertKey(key, typed);
    if (m_mode == Command)
        return commandKey(key, typed);
    if (!typed.isEmpty()) {
        if (held == Qt::AltModifier && m_prefix.isNull() && typed[0].unicode() < 0x80) {
            clearPending();
            return Unhandled;
        }
        return character(typed);
    }

    const bool waiting = !m_prefix.isNull();
    switch (key) {
    case Qt::Key_Escape: {
        const bool idle = m_mode == Normal && !waiting && m_operator.isNull() && m_count == 0;
        clearPending();
        if (visual())
            leaveVisual();
        return idle ? Unhandled : None;
    }
    case Qt::Key_Return:
    case Qt::Key_Enter:
        if (m_prefix == 'r' && m_multiline)
            return character("\n");
        clearPending();
        return waiting ? None : Unhandled;
    }
    static const QHash<int, QChar> same{
        {Qt::Key_Left, 'h'}, {Qt::Key_Down, 'j'}, {Qt::Key_Up, 'k'}, {Qt::Key_Right, 'l'},
        {Qt::Key_Home, '0'}, {Qt::Key_End, '$'}, {Qt::Key_Delete, 'x'},
    };
    if (waiting || !same.contains(key)) {
        clearPending();
        return waiting ? None : Unhandled;
    }
    if (key == Qt::Key_Home && m_count > 0) {
        moveCursor('0'); // not one more digit
        return None;
    }
    return character(QString(same[key]));
}

VimText::Event VimText::character(const QString &typed) {
    const QChar key = typed.size() == 1 ? typed[0] : QChar();
    if (!m_prefix.isNull()) {
        afterPrefix(std::exchange(m_prefix, QChar()), typed);
        return None;
    }
    if ((key >= '1' && key <= '9') || (key == '0' && m_count > 0)) {
        m_count = qMin(maxCount, m_count * 10 + key.digitValue());
        return None;
    }
    if (QStringView(u"fFtTg").contains(key)) {
        m_prefix = key;
        return None;
    }
    if (visual())
        return visualCharacter(key);
    if (!m_operator.isNull()) {
        if (key == 'i' || key == 'a')
            m_prefix = key;
        else
            enterCommand(m_operator, key);
        return None;
    }

    switch (key.unicode()) {
    case 'd':
    case 'c':
    case 'y':
        m_operator = key;
        m_operatorCount = std::exchange(m_count, 0);
        return None;
    case 'r':
        m_prefix = key;
        return None;
    case 'x':
        enterCommand('d', 'l');
        return None;
    case 's':
        enterCommand('c', 'l');
        return None;
    case 'D':
        enterCommand('d', '$');
        return None;
    case 'C':
        enterCommand('c', '$');
        return None;
    case 'Y': // as nvim maps it
        enterCommand('y', '$');
        return None;
    case 'S':
        enterCommand('c', 'c');
        return None;
    case '~':
    case 'J':
    case 'p':
    case 'P':
    case 'i':
    case 'a':
    case 'I':
    case 'A':
    case 'o':
    case 'O':
        enterCommand(key);
        return None;
    case '.':
        if (m_last) {
            Change change = *m_last;
            if (const int count = takeCount())
                change.count = count;
            perform(change, true);
        }
        clearPending();
        return None;
    case 'u':
        for (int count = qMax(1, takeCount()); count > 0 && !m_undo.isEmpty(); --count)
            undo(false);
        clearPending();
        return None;
    case 'v':
    case 'V':
        clearPending();
        m_anchor = m_cursor;
        m_mode = key == 'v' ? Visual : VisualLine;
        return None;
    case ':':
        clearPending();
        m_command.clear();
        m_mode = Command;
        return None;
    case 'j':
    case 'k':
        if (key == 'j' ? m_lines.onLastLine(m_cursor) : m_lines.lineStart(m_cursor) == 0) {
            clearPending();
            return key == 'j' ? NextField : PrevField;
        }
        break;
    }
    moveCursor(key);
    return None;
}

VimText::Event VimText::visualCharacter(QChar key) {
    switch (key.unicode()) {
    case 'v':
    case 'V': {
        const Mode mode = key == 'v' ? Visual : VisualLine;
        clearPending();
        if (m_mode == mode)
            leaveVisual();
        else
            m_mode = mode;
        return None;
    }
    case 'i':
    case 'a':
    case 'r':
        m_prefix = key;
        return None;
    case 'D':
    case 'C':
    case 'S':
    case 'Y':
        if (!m_readOnly || key == 'Y')
            m_mode = VisualLine;
        enterCommand(key == 'S' ? QChar('c') : key.toLower());
        return None;
    case 'x':
        enterCommand('d');
        return None;
    case 's':
        enterCommand('c');
        return None;
    case 'd':
    case 'c':
    case 'y':
    case '~':
    case 'J':
    case 'p':
    case 'P':
        enterCommand(key);
        return None;
    case ':':
        clearPending();
        leaveVisual();
        m_command.clear();
        m_mode = Command;
        return None;
    }
    moveCursor(key);
    return None;
}

// The key after f F t T r g, or the object after i or a.
void VimText::afterPrefix(QChar prefix, const QString &typed) {
    switch (prefix.unicode()) {
    case 'r':
        enterCommand('r', {}, typed);
        return;
    case 'i':
    case 'a':
        if (visual())
            selectObject(prefix, typed);
        else
            enterCommand(m_operator, prefix, typed);
        return;
    case 'g':
        if (typed != "g") {
            clearPending();
            return;
        }
        break;
    default:
        m_find = {prefix, typed};
    }
    if (m_operator.isNull())
        moveCursor(prefix);
    else
        enterCommand(m_operator, prefix, typed);
}

void VimText::enterCommand(QChar op, QChar motion, const QString &argument) {
    Change change;
    change.op = op;
    change.count = takeCount();
    change.motion = motion;
    change.argument = argument;
    clearPending();
    if (visual()) {
        const Range range = selected(change);
        const int last = qMax(m_cursor, m_anchor);
        change.selection = m_mode;
        change.lines = 1;
        for (int at = m_lines.lineStart(range.start); m_lines.lineStart(last) > at; at = m_lines.nextLine(at))
            ++change.lines;
        change.characters = m_lines.column(last) + 1;
        if (change.lines == 1)
            change.characters -= m_lines.column(range.start);
        if (m_wanted == VimMotion::endOfLine)
            change.characters = VimMotion::endOfLine;
    }
    perform(change);
}

VimText::Event VimText::insertKey(int key, const QString &typed) {
    if (!typed.isEmpty()) {
        type(cleaned(typed));
        settle();
        return None;
    }
    switch (key) {
    case Qt::Key_Escape:
        endInsert();
        return None;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        if (!m_multiline)
            return Unhandled;
        type("\n");
        break;
    case Qt::Key_Backspace:
    case Qt::Key_Delete:
        erase(key == Qt::Key_Delete);
        break;
    case Qt::Key_Left:
    case Qt::Key_Right:
    case Qt::Key_Home:
    case Qt::Key_End:
        splitInsert();
        moveCursor(key == Qt::Key_Left ? 'h' : key == Qt::Key_Right ? 'l' : key == Qt::Key_Home ? '0' : '$');
        return None;
    case Qt::Key_Up:
    case Qt::Key_Down:
        if (!m_multiline)
            return Unhandled;
        splitInsert();
        moveCursor(key == Qt::Key_Up ? 'k' : 'j');
        return None;
    default:
        return Unhandled;
    }
    settle();
    return None;
}

VimText::Event VimText::commandKey(int key, const QString &typed) {
    if (!typed.isEmpty()) {
        m_command += typed;
        return None;
    }
    switch (key) {
    case Qt::Key_Escape:
        m_mode = Normal;
        return None;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        m_mode = Normal;
        return runCommand();
    case Qt::Key_Backspace:
        if (m_command.isEmpty())
            m_mode = Normal;
        else
            m_command.truncate(VimLines(m_command, false).previous(m_command.size()));
        return None;
    default:
        return Unhandled;
    }
}

VimText::Event VimText::runCommand() {
    const QString command = std::exchange(m_command, QString()).trimmed();
    if (command == "w")
        return save(Save);
    if (command == "wq")
        return save(SaveAndClose);
    if (command == "q")
        return Close;
    if (command == "q!")
        return Discard;
    if (!command.isEmpty())
        m_message = tr("Not a command: %1").arg(command);
    return None;
}

VimText::Event VimText::save(Event event) {
    if (!m_readOnly)
        return event;
    m_message = tr("This text can't be changed.");
    return None;
}

// Moving

// The counts before and after an operator multiply; 0 if none was typed.
int VimText::takeCount() {
    const int before = std::exchange(m_operatorCount, 0), after = std::exchange(m_count, 0);
    return before == 0 && after == 0 ? 0 : int(qMin(qint64(maxCount), qint64(qMax(1, before)) * qMax(1, after)));
}

void VimText::clearPending() {
    m_count = m_operatorCount = 0;
    m_operator = m_prefix = QChar();
}

void VimText::moveCursor(QChar key) {
    VimMotion::Request request;
    request.key = key;
    request.count = takeCount();
    request.wanted = m_wanted;
    request.visual = m_mode != Normal; // past the last character is fine
    clearPending();
    const auto target = VimMotion::move(m_lines, m_cursor, request, m_find);
    if (!target)
        return;
    m_cursor = target->position;
    settle(target->keepsColumn);
    if (key == '$')
        m_wanted = VimMotion::endOfLine;
}

void VimText::selectObject(QChar kind, const QString &object) {
    const int count = takeCount();
    clearPending();
    const auto span = VimMotion::object(m_lines, m_cursor, kind, object.size() == 1 ? object[0] : QChar(), count,
                                        m_anchor);
    if (span) {
        m_anchor = span->start;
        m_cursor = span->last;
        m_mode = Visual;
    }
    settle();
}

void VimText::leaveVisual() {
    m_mode = Normal;
    settle();
}

// Insert mode

void VimText::startInsert(const Change &change) {
    m_insert = change;
    m_insert.erased = m_insert.erasedAhead = 0;
    m_insert.inserted.clear();
    m_mode = Insert;
}

void VimText::type(const QString &text) {
    edit(m_cursor, m_cursor, text);
    m_cursor += text.size();
    m_insert.inserted += text;
}

void VimText::erase(bool ahead) {
    const int from = ahead ? m_cursor : m_lines.previous(m_cursor);
    const int to = ahead ? m_lines.next(m_cursor) : m_cursor;
    if (from == to)
        return;
    if (ahead) {
        ++m_insert.erasedAhead;
    } else if (m_insert.inserted.size() >= to - from) {
        m_insert.inserted.chop(to - from);
    } else {
        m_insert.inserted.clear();
        ++m_insert.erased;
    }
    edit(from, to, {});
    m_cursor = from;
}

void VimText::typeAgain(const Change &change) {
    for (int i = 0; i < change.erased; ++i)
        erase(false);
    for (int i = 0; i < change.erasedAhead; ++i)
        erase(true);
    type(change.inserted);
}

void VimText::endInsert() {
    const Change change = m_insert;
    if (QStringView(u"iaIAoO").contains(change.op) && change.count > 1) {
        const QString opened(QStringView(u"oO").contains(change.op) ? "\n" : "");
        const QString text = opened + change.inserted;
        const int more = fitting(change.count - 1, text.size());
        if (change.erased == 0 && change.erasedAhead == 0) {
            type(text.repeated(more));
        } else {
            for (int i = 0; i < qMin(more, 1000); ++i) {
                type(opened);
                typeAgain(change);
            }
        }
    }
    m_last = change;
    m_mode = Normal;
    if (!m_lines.atLineStart(m_cursor))
        m_cursor = m_lines.previous(toBoundary(m_cursor));
    commit();
    settle();
}

// A move in insert mode ends one undo step and starts the next.
void VimText::splitInsert() {
    commit();
    m_open = Step{m_text, {}, m_cursor};
    Change rest;
    rest.op = 'i';
    startInsert(rest);
}

// The text

// How many times, up to `count`, a text of this length can go in where `freed`
// characters make way. Without room for one it says so and gives 0.
int VimText::fitting(int count, qsizetype length, qsizetype freed) {
    count = qMax(1, count);
    if (length <= 0)
        return count;
    const qsizetype room = qMax(freed, maxText - m_text.size() + freed);
    if (room < length)
        m_message = tr("This text would get too long.");
    return int(qMin(qsizetype(count), room / length));
}

// Whether a repeated insert command made the text too long, everything it took
// away and put in counted. If so it says so and puts the text back.
bool VimText::outgrew(const QString &before) {
    if (m_text.size() <= qMax(maxText, before.size()))
        return false;
    m_text = before;
    m_lines = VimLines(m_text, m_multiline);
    m_open.reset();
    m_mode = Normal;
    m_message = tr("This text would get too long.");
    return true;
}

void VimText::edit(int from, int to, const QString &text) {
    if (from == to && text.isEmpty())
        return;
    if (m_open && m_open->before == m_text)
        m_open->cursor = m_cursor;
    m_text.replace(from, to - from, text);
    m_lines = VimLines(m_text, m_multiline);
}

void VimText::commit() {
    if (!m_open)
        return;
    if (m_open->before != m_text) {
        m_open->after = m_text;
        m_undo.append(*m_open);
        // The latest step always stays, however long its text.
        qsizetype kept = 0, size = 0;
        while (kept < qMin(m_undo.size(), qsizetype(maxUndo))) {
            const Step &step = m_undo[m_undo.size() - kept - 1];
            size += qMax(step.before.size(), step.after.size());
            if (kept > 0 && size > maxHistory)
                break;
            ++kept;
        }
        m_undo.remove(0, m_undo.size() - kept);
        m_redo.clear();
    }
    m_open.reset();
}

void VimText::undo(bool redo) {
    const Step step = (redo ? m_redo : m_undo).takeLast();
    (redo ? m_undo : m_redo).append(step);
    m_text = redo ? step.after : step.before;
    m_lines = VimLines(m_text, m_multiline);
    m_cursor = step.cursor;
    settle();
}

// Puts the cursor where its mode allows it: between characters, and outside
// insert and visual mode on one.
void VimText::settle(bool keepWanted) {
    m_cursor = qBound(0, m_cursor, int(m_text.size()));
    m_anchor = toBoundary(qBound(0, m_anchor, int(m_text.size())));
    if (m_mode == Insert) {
        while (!m_lines.isBoundary(m_cursor)) // never back over what was just typed
            ++m_cursor;
    } else {
        m_cursor = toBoundary(m_cursor);
        if (!visual())
            m_cursor = onCharacter(m_cursor);
    }
    if (!keepWanted)
        m_wanted = m_lines.column(m_cursor);
}

int VimText::onCharacter(int position) const {
    return m_lines.atLineEnd(position) && !m_lines.atLineStart(position) ? m_lines.previous(position) : position;
}

int VimText::toBoundary(int position) const {
    while (!m_lines.isBoundary(position))
        --position;
    return position;
}

// Text on its way in: one kind of line break, and none in a single line.
QString VimText::cleaned(QString text) const {
    text.replace("\r\n", "\n").replace('\r', '\n');
    if (!m_multiline)
        text.remove('\n').remove(QChar::LineSeparator).remove(QChar::ParagraphSeparator);
    return text;
}
