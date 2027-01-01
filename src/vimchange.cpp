#include "vimtext.h"

// The part of VimText that changes the text: operators, putting, joining,
// replacing, and the register they share.

namespace {

struct Register {
    QString text; // without the last line's break
    bool lines = false;
};

int changes = 0;

Register &sharedRegister() {
    static Register shared;
    return shared;
}

void fill(const Register &with) {
    sharedRegister() = with;
    ++changes;
}

} // namespace

void VimText::clearRegister() {
    fill({});
}

void VimText::setRegister(const QString &text) {
    QString clean = text;
    clean.replace("\r\n", "\n").replace('\r', '\n');
    const bool lines = clean.endsWith('\n');
    fill({clean.chopped(lines), lines});
}

bool VimText::registerIsEmpty() {
    return sharedRegister().text.isEmpty() && !sharedRegister().lines;
}

int VimText::registerChanges() {
    return changes;
}

bool VimText::perform(Change change, bool again) {
    const bool yank = change.op == 'y';
    if (m_readOnly && !yank) {
        m_message = tr("This text can't be changed.");
        return false;
    }
    const int cursor = m_cursor;
    const Register kept = sharedRegister();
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
            if (outgrew(m_open->before)) {
                sharedRegister() = kept;
                m_cursor = cursor;
                settle();
                return false;
            }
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
        fill({copy(range), range.lines});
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
        fill(taken);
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
