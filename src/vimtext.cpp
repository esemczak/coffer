#include "vimtext.h"

#include <QHash>
#include <utility>

namespace {

struct Register {
    QString text; // without the last line's break
    bool lines = false;
};

Register &sharedRegister() {
    static Register shared;
    return shared;
}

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

void VimText::clearRegister() {
    sharedRegister() = {};
}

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
        if (!m_multiline) {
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

// Changing

bool VimText::perform(Change change, bool again) {
    const bool yank = change.op == 'y';
    if (m_readOnly && !yank) {
        m_message = tr("This text can't be changed.");
        return false;
    }
    if (again && !change.inserted.isEmpty() && fitting(1, change.inserted.size()) == 0)
        return false;
    m_open = Step{m_text, {}, m_cursor};
    const bool wasVisual = visual();
    if (!apply(change)) {
        m_open.reset();
        if (!wasVisual && change.op.toLower() == 'p')
            m_last = change; // even with nothing to put, as in nvim
        if (wasVisual)
            leaveVisual();
        return false;
    }
    if (m_mode == Insert) {
        settle();
        if (again) {
            typeAgain(change);
            endInsert();
        }
        return true;
    }
    if (wasVisual)
        m_mode = Normal;
    if (!yank)
        m_last = change;
    // nvim repeats only the deleting half of putting over a selection.
    if (change.selection != Normal && change.op.toLower() == 'p')
        m_last->op = 'd';
    commit();
    settle();
    return true;
}

bool VimText::apply(const Change &change) {
    const bool selection = change.selection != Normal;
    switch (change.op.unicode()) {
    case 'd':
    case 'c':
    case 'y': {
        const auto range = target(change);
        if (range)
            operate(change, *range);
        return range.has_value();
    }
    case 'p':
    case 'P':
        if (!selection)
            return put(change);
        return putOver(change, selected(change));
    case 'J': {
        if (!selection)
            return join(change.count);
        m_cursor = selected(change).start;
        return join(qMax(2, change.lines));
    }
    case 'r':
        return replace(change);
    case '~': {
        if (selection) {
            const Range range = selected(change);
            m_cursor = range.lines && visual() ? qMin(m_cursor, m_lines.lineStart(m_anchor)) : range.start;
            swapCase(range);
            return true;
        }
        int end = m_cursor;
        for (int i = 0; i < qMax(1, change.count) && !m_lines.atLineEnd(end); ++i)
            end = m_lines.next(end);
        const bool any = end > m_cursor;
        swapCase({m_cursor, end});
        m_cursor = end;
        return any;
    }
    case 'i':
        break;
    case 'a':
        if (!m_lines.atLineEnd(m_cursor))
            m_cursor = m_lines.next(m_cursor);
        break;
    case 'I':
        m_cursor = m_lines.firstNonBlank(m_cursor);
        break;
    case 'A':
        m_cursor = m_lines.lineEnd(m_cursor);
        break;
    case 'o':
    case 'O': {
        if (!m_multiline)
            return false;
        const bool below = change.op == 'o';
        const int at = below ? m_lines.lineEnd(m_cursor) : m_lines.lineStart(m_cursor);
        edit(at, at, "\n");
        m_cursor = below ? at + 1 : at;
        break;
    }
    default:
        return false;
    }
    startInsert(change);
    return true;
}

std::optional<VimText::Range> VimText::target(const Change &change) {
    if (change.selection != Normal)
        return selected(change);
    if (change.motion == change.op) {
        int end = m_cursor;
        for (int i = 1; i < change.count; ++i) {
            if (m_lines.onLastLine(end)) {
                if (i == 1)
                    return std::nullopt;
                break;
            }
            end = m_lines.nextLine(end);
        }
        return Range{m_lines.lineStart(m_cursor), m_lines.lineEnd(end), true};
    }
    Range range;
    bool exclusive = false;
    if (change.motion == 'i' || change.motion == 'a') {
        const QChar object = change.argument.size() == 1 ? change.argument[0] : QChar();
        const auto span = VimMotion::object(m_lines, m_cursor, change.motion, object, change.count, std::nullopt);
        if (!span)
            return std::nullopt;
        range = {span->start, span->end};
        exclusive = span->exclusive;
    } else {
        VimMotion::Request request;
        request.key = change.motion;
        request.count = change.count;
        request.wanted = m_wanted;
        request.op = change.op;
        // `.` looks for the character its own find had, and leaves the one that
        // ; and , look for alone.
        const bool own = QStringView(u"fFtT").contains(change.motion);
        const VimMotion::Find find = own ? VimMotion::Find{change.motion, change.argument} : m_find;
        const auto target = VimMotion::move(m_lines, m_cursor, request, find);
        if (!target || target->failed)
            return std::nullopt;
        range = {qMin(m_cursor, target->position), qMax(m_cursor, target->position)};
        if (target->kind == VimMotion::Linewise) {
            m_cursor = range.start;
            return Range{m_lines.lineStart(range.start), m_lines.lineEnd(range.end), true};
        }
        if (target->kind == VimMotion::Inclusive && !m_lines.atLineEnd(range.end))
            range.end = m_lines.next(range.end);
        exclusive = target->kind == VimMotion::Exclusive;
    }
    m_cursor = range.start;
    // nvim's two rules for text that spans lines (:help exclusive-linewise and
    // :help d): stop before a last line it only just reaches, and take whole
    // lines when nothing but blanks would be left.
    if (exclusive && m_lines.atLineStart(range.end) && m_lines.lineStart(range.start) != range.end) {
        range.end = m_lines.lineEnd(m_lines.previous(range.end));
        if (m_lines.inIndent(range.start))
            return Range{m_lines.lineStart(range.start), range.end, true, true};
    }
    if (change.op == 'd' && m_lines.lineStart(range.start) != m_lines.lineStart(range.end)
        && m_lines.inIndent(range.start)) {
        int rest = range.end;
        while (m_lines.isBlank(rest))
            ++rest;
        if (m_lines.atLineEnd(rest))
            return Range{m_lines.lineStart(range.start), rest, true};
    }
    return range;
}

// The selection, or for `.` as much text from the cursor on.
VimText::Range VimText::selected(const Change &change) const {
    int first = qMin(m_cursor, m_anchor), last = qMax(m_cursor, m_anchor);
    bool lines = m_mode == VisualLine;
    if (!visual()) {
        lines = change.selection == VisualLine;
        first = last = m_cursor;
        for (int i = 1; i < change.lines && !m_lines.onLastLine(last); ++i)
            last = m_lines.nextLine(last);
        const int column = change.lines == 1 ? m_lines.column(first) : 0;
        last = m_lines.atColumn(last, qMin(VimMotion::endOfLine, column + change.characters - 1));
    }
    if (lines)
        return {m_lines.lineStart(first), m_lines.lineEnd(last), true};
    return {first, m_lines.atLineEnd(last) ? last + m_lines.breakAt(last) : m_lines.next(last), false};
}

QString VimText::copy(const Range &range) const {
    return m_text.mid(range.start, range.end - range.start);
}

void VimText::operate(const Change &change, Range range) {
    const QChar op = change.op;
    const bool nothing = !range.lines && range.start == range.end;
    if (range.lines && visual())
        m_cursor = qMin(m_cursor, m_lines.lineStart(m_anchor));
    if (op == 'y' || !nothing)
        sharedRegister() = {copy(range), range.lines};
    if (op == 'y') {
        QString text = copy(range);
        // Whole lines come without their last break, so one here is text. A
        // selection that takes in a line's end (v$y) loses it on purpose.
        if (m_multiline && !range.lines && text.endsWith('\n'))
            text.chop(text.endsWith("\r\n") ? 2 : 1);
        m_yank = text;
        if (!range.lines)
            m_cursor = range.start;
        return;
    }
    if (!range.lines) {
        m_cursor = range.start;
        edit(range.start, range.end, {});
    } else if (op == 'c') {
        // Where u puts the cursor back: on the second line if there is one.
        const int second = m_lines.nextLine(range.start);
        if (second < range.end)
            m_cursor = m_lines.atColumn(second, m_lines.column(m_cursor));
        else if (change.motion == op)
            m_cursor = qMin(m_cursor, m_lines.firstNonBlank(range.start));
        edit(range.start, range.end, {});
        m_cursor = range.start;
    } else {
        // The last line takes the break before it along.
        const int below = range.end + m_lines.breakAt(range.end);
        int from = range.start;
        if (below == range.end && from > 0)
            from = m_lines.previous(from);
        edit(from, below, {});
        const int line = from == range.start ? from : m_lines.lineStart(from);
        m_cursor = range.shortened ? m_lines.firstNonBlank(line) : m_lines.atColumn(line, m_wanted);
    }
    if (op == 'c')
        startInsert(change);
}

bool VimText::put(const Change &change) {
    const Register &from = sharedRegister();
    if (from.text.isEmpty() && !from.lines)
        return false;
    const bool after = change.op == 'p';
    const int count = fitting(change.count, from.text.size() + from.lines);
    if (count == 0)
        return false;
    if (from.lines && m_multiline) {
        const int start = m_lines.lineStart(m_cursor), end = m_lines.lineEnd(m_cursor);
        if (after)
            edit(end, end, ('\n' + from.text).repeated(count));
        else
            edit(start, start, (from.text + '\n').repeated(count));
        m_cursor = m_lines.firstNonBlank(after ? m_lines.nextLine(end) : start);
        return true;
    }
    const QString text = cleaned(from.text).repeated(count);
    const int at = after && !m_lines.atLineEnd(m_cursor) ? m_lines.next(m_cursor) : m_cursor;
    edit(at, at, text);
    const bool oneLine = !m_multiline || !text.contains('\n');
    m_cursor = oneLine && !text.isEmpty() ? m_lines.previous(toBoundary(at + text.size())) : at;
    return true;
}

// Puts the register in the selection's place. With p the selected text goes
// into the register in turn, with P the register stays.
bool VimText::putOver(const Change &change, const Range &range) {
    const Register from = sharedRegister();
    const Register taken{copy(range), range.lines};
    QString text = cleaned(from.text);
    int cursor = range.start;
    const bool lines = m_multiline && (range.lines || from.lines);
    const int count = fitting(change.count, text.size() + lines, range.end - range.start - (lines && !range.lines));
    if (count == 0)
        return false;
    if (lines) {
        text = (text + '\n').repeated(count).chopped(1);
        if (!range.lines) {
            text = '\n' + text + (m_text.isEmpty() ? "" : "\n");
            ++cursor;
        }
    } else {
        text = text.repeated(count);
    }
    m_cursor = range.start;
    edit(range.start, range.end, text);
    if (lines)
        m_cursor = m_lines.firstNonBlank(cursor);
    else if (!text.isEmpty() && !(m_multiline && text.contains('\n')))
        m_cursor = m_lines.previous(toBoundary(range.start + text.size()));
    if (change.op == 'p' && (range.lines || range.end > range.start))
        sharedRegister() = taken;
    return true;
}

bool VimText::join(int count) {
    if (m_lines.onLastLine(m_cursor))
        return false;
    // Gathered first and put in with one edit: a count can take in many lines.
    const int start = m_lines.lineEnd(m_cursor);
    const bool empty = m_lines.atLineStart(start);
    int piece = m_lines.lineStart(m_cursor); // where the line joined last begins
    int cursor = start;
    QString joined;
    for (int i = 1; i < qMax(2, count) && !m_lines.onLastLine(piece); ++i) {
        const int end = m_lines.lineEnd(piece);
        const int next = m_lines.firstNonBlank(m_lines.nextLine(end));
        const bool spaced = end > piece && m_lines.isBlank(end - 1);
        cursor = start + joined.size();
        if (!spaced && !(empty && joined.isEmpty()) && !m_lines.atLineEnd(next) && !m_lines.matches(next, ")"))
            joined += ' ';
        joined += m_lines.view(next, m_lines.lineEnd(next));
        piece = next;
    }
    edit(start, m_lines.lineEnd(piece), joined);
    m_cursor = cursor;
    return true;
}

bool VimText::replace(const Change &change) {
    const QString with = cleaned(change.argument);
    if (with.isEmpty())
        return false;
    if (change.selection != Normal) {
        const Range range = selected(change);
        QString text;
        for (int at = range.start; at < range.end; at = m_lines.next(at)) {
            const int length = m_lines.breakAt(at);
            text += length ? m_text.mid(at, length) : with;
        }
        if (fitting(1, text.size(), range.end - range.start) == 0)
            return false;
        m_cursor = range.start;
        edit(range.start, range.end, text);
        return true;
    }
    const int count = qMax(1, change.count);
    int end = m_cursor;
    for (int i = 0; i < count; ++i) {
        if (m_lines.atLineEnd(end))
            return false;
        end = m_lines.next(end);
    }
    const int start = m_cursor;
    if (with == "\n") {
        edit(start, end, with);
        m_cursor = start + 1;
    } else {
        if (fitting(1, with.size() * count, end - start) == 0)
            return false;
        edit(start, end, with.repeated(count));
        m_cursor = start + with.size() * (count - 1);
    }
    return true;
}

void VimText::swapCase(Range range) {
    QString text;
    for (int at = range.start; at < range.end;) {
        const bool pair = m_text[at].isHighSurrogate() && at + 1 < m_text.size();
        const char32_t c = pair ? QChar::surrogateToUcs4(m_text[at], m_text[at + 1]) : m_text[at].unicode();
        const char32_t capital = c == 0xdf ? 0x1e9e : QChar::toUpper(c); // Qt leaves a sharp s small
        text += QChar::fromUcs4(QChar::isLower(c) ? capital : QChar::toLower(c));
        at += pair ? 2 : 1;
    }
    edit(range.start, range.end, text);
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
