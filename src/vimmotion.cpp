#include "vimmotion.h"

#include <QChar>

VimLines::VimLines(const QString &text, bool multiline)
    : m_text(text), m_multiline(multiline), m_finder(QTextBoundaryFinder::Grapheme, m_text) {}

int VimLines::next(int position) const {
    m_finder.setPosition(position);
    const int found = position >= size() ? -1 : m_finder.toNextBoundary();
    return found < 0 ? size() : found;
}

int VimLines::previous(int position) const {
    m_finder.setPosition(position);
    const int found = position <= 0 ? -1 : m_finder.toPreviousBoundary();
    return found < 0 ? 0 : found;
}

bool VimLines::isBoundary(int position) const {
    if (position <= 0 || position >= size())
        return position == 0 || position == size();
    m_finder.setPosition(position);
    return m_finder.isAtBoundary();
}

int VimLines::breakAt(int position) const {
    if (!m_multiline || position >= size())
        return 0;
    if (m_text[position] == '\n')
        return 1;
    return m_text[position] == '\r' && position + 1 < size() && m_text[position + 1] == '\n' ? 2 : 0;
}

int VimLines::lineStart(int position) const {
    if (!m_multiline || position <= 0)
        return 0;
    return m_text.lastIndexOf('\n', position - 1) + 1;
}

int VimLines::lineEnd(int position) const {
    if (!m_multiline)
        return size();
    const int at = m_text.indexOf('\n', position);
    if (at < 0)
        return size();
    return at > 0 && m_text[at - 1] == '\r' ? at - 1 : at;
}

int VimLines::nextLine(int position) const {
    const int end = lineEnd(position);
    return end + breakAt(end);
}

bool VimLines::isBlank(int position) const {
    return position < size() && (m_text[position] == ' ' || m_text[position] == '\t');
}

int VimLines::firstNonBlank(int position) const {
    int at = lineStart(position);
    while (isBlank(at))
        ++at;
    return at;
}

int VimLines::column(int position) const {
    int column = 0;
    for (int at = lineStart(position); at < position; at = next(at))
        ++column;
    return column;
}

int VimLines::atColumn(int position, int column) const {
    const int end = lineEnd(position);
    int at = lineStart(position);
    while (at < end && column-- > 0)
        at = next(at);
    return at;
}

bool VimLines::matches(int position, const QString &character) const {
    return !character.isEmpty() && view(position, size()).startsWith(character);
}

namespace VimMotion {

namespace {

// Walks a text the way nvim's word motions do: over the characters and the
// place after each line's last one.
struct Walker {
    enum Step { Moved, LineEnd, NewLine, Stuck };

    const VimLines &lines;
    int at;
    bool big; // W, B and E: everything but white space is one class

    // 0 for white space and line ends; a word is a run of one other class.
    int kind() const {
        if (lines.atLineEnd(at))
            return 0;
        const QStringView view = lines.view(at, lines.next(at));
        const char32_t c = view.size() > 1 && view[0].isHighSurrogate()
            ? QChar::surrogateToUcs4(view[0], view[1]) : view[0].unicode();
        if (QChar::isSpace(c))
            return 0;
        if (big)
            return 1;
        switch (QChar::script(c)) {
        case QChar::Script_Han:
        case QChar::Script_Hiragana:
        case QChar::Script_Katakana:
        case QChar::Script_Hangul:
            return 10 + QChar::script(c);
        default:
            return QChar::isLetterOrNumber(c) || QChar::isMark(c) || c == '_' ? 2 : 1;
        }
    }

    Step forward() {
        if (at >= lines.size())
            return Stuck;
        const bool leaves = lines.atLineEnd(at);
        at = lines.next(at);
        return leaves ? NewLine : lines.atLineEnd(at) ? LineEnd : Moved;
    }

    Step back() {
        if (at <= 0)
            return Stuck;
        at = lines.previous(at);
        return lines.breakAt(at) ? NewLine : Moved;
    }

    // Both skip the place after a line's last character.
    bool forwardOverEnd() {
        const Step step = forward();
        return step == LineEnd ? forward() != Stuck : step != Stuck;
    }

    bool backOverEnd() {
        const Step step = back();
        return step == NewLine && !lines.atLineStart(at) ? back() != Stuck : step != Stuck;
    }

    // Past a run of one class; false at the text's end or start.
    bool skip(int wanted, bool ahead) {
        while (kind() == wanted)
            if ((ahead ? forward() : back()) == Stuck)
                return false;
        return true;
    }

    // `stay`: the last of the words ends at its line's end, for an operator.
    bool word(int count, bool stay) {
        while (count-- > 0) {
            const int from = kind();
            const bool last = lines.onLastLine(at);
            const Step step = forward();
            if (step == Stuck || (step != Moved && last))
                return false;
            if (step != Moved && stay && count == 0)
                return true;
            while (from != 0 && kind() == from) {
                const Step inside = forward();
                if (inside == Stuck || (inside != Moved && stay && count == 0))
                    return true;
            }
            while (kind() == 0 && !lines.emptyLine(at)) {
                const bool end = lines.onLastLine(at) || (stay && count == 0);
                const Step inside = forward();
                if (inside == Stuck || (inside != Moved && end))
                    return true;
            }
        }
        return true;
    }

    // `stay`: a word that ends here counts as the first.
    // `empty`: an empty line stops it.
    bool wordEnd(int count, bool stay, bool empty) {
        while (count-- > 0) {
            const int from = kind();
            if (forward() == Stuck)
                return false;
            if (kind() == from && from != 0) {
                if (!skip(from, true))
                    return false;
            } else if (!stay || from == 0) {
                while (kind() == 0) {
                    if (empty && lines.emptyLine(at))
                        return true;
                    if (forward() == Stuck)
                        return false;
                }
                if (!skip(kind(), true))
                    return false;
            }
            back();
            stay = false;
        }
        return true;
    }

    bool wordBack(int count, bool stay) {
        while (count-- > 0) {
            const int from = kind();
            if (back() == Stuck)
                return false;
            if (!stay || from == kind() || from == 0) {
                bool stopped = false;
                while (kind() == 0 && !(stopped = lines.emptyLine(at)))
                    if (back() == Stuck)
                        return true;
                if (stopped) {
                    stay = false;
                    continue;
                }
                if (!skip(kind(), false))
                    return true;
            }
            forward();
            stay = false;
        }
        return true;
    }

    // To the end of the word before, or of the line before.
    bool wordEndBack() {
        const int from = kind();
        Step step = back();
        if (step == Stuck)
            return false;
        while (step == Moved && from != 0 && kind() == from)
            step = back();
        while (step == Moved && kind() == 0)
            step = back();
        return true;
    }

    void toRunStart() {
        const int from = kind();
        while (!lines.atLineStart(at)) {
            const int before = at;
            at = lines.previous(at);
            if (kind() != from) {
                at = before;
                return;
            }
        }
    }
};

Target find(const VimLines &lines, int from, QChar kind, const QString &character, int count, bool repeated) {
    const bool ahead = kind == 'f' || kind == 't';
    const bool till = kind == 't' || kind == 'T';
    const int start = lines.lineStart(from), end = lines.lineEnd(from);
    // `;` after `t` moves on, although it already stands before a match.
    bool skip = repeated && till && count == 1;
    int at = from;
    while (true) {
        if (ahead ? at >= end || lines.next(at) >= end : at <= start)
            return {from, Exclusive, true, true};
        const int before = at;
        at = ahead ? lines.next(at) : lines.previous(at);
        if (!skip && lines.matches(at, character) && --count == 0)
            return {till ? before : at, ahead ? Inclusive : Exclusive};
        skip = false;
    }
}

std::optional<Span> wordObject(const VimLines &lines, int from, bool around, int count, std::optional<int> anchor) {
    Walker walker{lines, from, false};
    int start = anchor.value_or(from);
    bool whiteAfter = true; // whether an `aw` got its white space at the end
    bool inclusive = true;
    if (!anchor || *anchor == from) {
        walker.toRunStart();
        start = walker.at;
        if ((walker.kind() == 0) == around) {
            if (!walker.wordEnd(1, true, true))
                return std::nullopt;
        } else {
            walker.word(1, true);
            if (lines.emptyLine(start))
                walker.at = start; // nvim's `diw` here can eat into the line above
            else if (lines.atLineStart(walker.at))
                walker.backOverEnd();
            else
                walker.at = lines.previous(walker.at);
            whiteAfter = !around;
        }
        --count;
    }
    for (; count > 0; --count) {
        inclusive = true;
        if (anchor && walker.at < start) {
            if (!walker.backOverEnd())
                return std::nullopt;
            if (around != (walker.kind() != 0)) {
                if (!walker.wordBack(1, true))
                    return std::nullopt;
            } else {
                if (!walker.wordEndBack())
                    return std::nullopt;
                walker.forwardOverEnd();
            }
        } else {
            if (!walker.forwardOverEnd())
                return std::nullopt;
            if (around != (walker.kind() == 0)) {
                if (!walker.word(1, true) && count > 1)
                    return std::nullopt;
                if (lines.atLineStart(walker.at))
                    inclusive = false;
                else
                    walker.at = lines.previous(walker.at);
            } else if (!walker.wordEnd(1, true, true)) {
                return std::nullopt;
            }
        }
    }
    if (!whiteAfter && (walker.kind() != 0 || (lines.atLineStart(walker.at) && !inclusive))
        && !lines.atLineStart(start)) {
        // No white space after the words, so take what is before them, but
        // never the line's indent.
        Walker before{lines, lines.previous(start), false};
        before.toRunStart();
        if (before.kind() == 0 && !lines.atLineStart(before.at))
            start = before.at;
    }
    const int end = inclusive && !lines.atLineEnd(walker.at) ? lines.next(walker.at) : walker.at;
    return Span{start, end, walker.at, !inclusive};
}

std::optional<Span> quoteObject(const VimLines &lines, int from, bool around, QChar quote, int count) {
    const int start = lines.lineStart(from), end = lines.lineEnd(from);
    // The next quote with no backslash before it, or -1.
    auto next = [&](int at, bool escapes) {
        for (; at < end; at = lines.next(at)) {
            if (escapes && lines.matches(at, "\\")) {
                at = lines.next(at);
                if (at >= end)
                    break;
            } else if (lines.matches(at, quote)) {
                return at;
            }
        }
        return -1;
    };
    int open = -1, close = -1;
    if (lines.matches(from, quote)) {
        // Opening or closing? Only pairing them up from the line's start tells.
        for (int at = start; close < from; at = close + 1) {
            open = next(at, false);
            if (open < 0 || open > from)
                return std::nullopt;
            close = next(open + 1, true);
            if (close < 0)
                return std::nullopt;
        }
    } else {
        for (int at = from; at > start && open < 0;) {
            at = lines.previous(at);
            int slashes = 0;
            while (at - slashes > start && lines.matches(at - slashes - 1, "\\"))
                ++slashes;
            if (slashes % 2)
                at -= slashes;
            else if (lines.matches(at, quote))
                open = at;
        }
        if (open < 0)
            open = next(from, false);
        close = open < 0 ? -1 : next(open + 1, true);
        if (close < 0)
            return std::nullopt;
    }
    if (around) {
        ++close;
        if (lines.isBlank(close)) {
            while (lines.isBlank(close))
                ++close;
        } else {
            while (open > start && lines.isBlank(open - 1))
                --open;
        }
    } else if (count < 2) {
        ++open;
    } else {
        ++close; // 2i" takes the quotes but no white space
    }
    return Span{open, close, lines.previous(close), false};
}

// The nearest `wanted` bracket before or after a position that isn't paired
// up on the way, or -1. One with a backslash before it doesn't count.
int bracket(const VimLines &lines, int at, bool ahead, QChar wanted) {
    const QChar other = wanted == '(' ? ')' : '(';
    int depth = 0;
    while (ahead ? at < lines.size() : at > 0) {
        at = ahead ? lines.next(at) : lines.previous(at);
        const bool match = lines.matches(at, wanted);
        if (!match && !lines.matches(at, other))
            continue;
        int slashes = 0;
        while (at - slashes > 0 && lines.matches(at - slashes - 1, "\\"))
            ++slashes;
        if (slashes % 2)
            continue;
        if (!match)
            ++depth;
        else if (depth-- == 0)
            return at;
    }
    return -1;
}

std::optional<Span> bracketObject(const VimLines &lines, int from, bool around, int count,
                                  std::optional<int> anchor) {
    int at = from, oldStart = from, oldEnd = from;
    if (!anchor || *anchor == from) {
        if (lines.matches(from, "("))
            at = lines.next(from); // on the bracket itself: use its block
    } else if (*anchor < from) {
        at = oldStart = *anchor;
    } else {
        oldEnd = *anchor;
    }
    // Outside brackets, the next ones after the cursor.
    const bool ahead = bracket(lines, at, false, '(') < 0;
    int open = at;
    while (count-- > 0)
        if ((open = bracket(lines, open, ahead, '(')) < 0)
            return std::nullopt;
    while (true) {
        const int close = bracket(lines, open, true, ')');
        if (close < 0)
            return std::nullopt;
        if (around)
            return Span{open, close + 1, close, false};
        // The text inside, without the breaks right after ( and right before ).
        Walker first{lines, open, false}, last{lines, close, false};
        first.forwardOverEnd();
        bool lineStart = lines.atLineStart(close);
        last.backOverEnd();
        while (lines.isBlank(last.at) && lines.firstNonBlank(last.at) > last.at) {
            lineStart = true;
            if (!last.backOverEnd())
                break;
        }
        const bool grew = first.at < oldStart || last.at > oldEnd || first.at == last.at;
        if (anchor && !grew) {
            open = bracket(lines, open, false, '(');
            if (open < 0)
                return std::nullopt;
            continue;
        }
        if (first.at > last.at)
            return anchor ? std::nullopt : std::optional(Span{first.at, first.at, last.at, false});
        const int end = lineStart ? lines.nextLine(last.at) : lines.next(last.at);
        return Span{first.at, end, lineStart ? lines.lineEnd(last.at) : last.at, lineStart};
    }
}

} // namespace

std::optional<Target> move(const VimLines &lines, int from, const Request &request, const Find &lastFind) {
    const int count = qMax(1, request.count);
    const QChar key = request.key;
    // Outside visual mode a line's end is no place for the cursor.
    auto onCharacter = [&](int at) {
        return !request.visual && lines.atLineEnd(at) && !lines.atLineStart(at) ? lines.previous(at) : at;
    };
    auto atWanted = [&](int at) { return onCharacter(lines.atColumn(at, request.wanted)); };

    switch (key.unicode()) {
    case 'h': {
        int at = from;
        for (int i = 0; i < count && !lines.atLineStart(at); ++i)
            at = lines.previous(at);
        return Target{at, Exclusive, false, at == from};
    }
    case 'l': {
        int at = from;
        for (int i = 0; i < count && !lines.atLineEnd(at); ++i)
            at = lines.next(at);
        if (request.op.isNull())
            at = onCharacter(at);
        return Target{at, Exclusive, false, at == from};
    }
    case 'j':
    case 'k': {
        const bool down = key == 'j';
        if (down ? lines.onLastLine(from) : lines.lineStart(from) == 0)
            return Target{from, Linewise, true, true};
        int at = lines.lineStart(from);
        for (int i = 0; i < count && (down ? !lines.onLastLine(at) : at > 0); ++i)
            at = down ? lines.nextLine(at) : lines.lineStart(lines.previous(at));
        return Target{atWanted(at), Linewise, false, true};
    }
    case '0':
        return Target{lines.lineStart(from)};
    case '^': {
        // The last blank of a line that has nothing else, in visual mode too.
        const int at = lines.firstNonBlank(from);
        return Target{lines.atLineEnd(at) && !lines.atLineStart(at) ? lines.previous(at) : at};
    }
    case '$': {
        if (count > 1 && lines.onLastLine(from))
            return Target{from, Inclusive, true, true};
        int at = from;
        for (int i = 1; i < count && !lines.onLastLine(at); ++i)
            at = lines.nextLine(at);
        return Target{onCharacter(lines.lineEnd(at)), Inclusive};
    }
    case 'g':
    case 'G': {
        int at = 0;
        if (key == 'G' && request.count == 0)
            at = lines.lineStart(lines.size());
        for (int i = 1; i < request.count && !lines.onLastLine(at); ++i)
            at = lines.nextLine(at);
        return Target{atWanted(at), Linewise, false, true};
    }
    case 'w':
    case 'W':
    case 'e':
    case 'E': {
        Walker walker{lines, from, key.isUpper()};
        bool ends = key.toLower() == 'e';
        // `cw` on a word leaves the white space after it alone.
        const bool change = !ends && request.op == 'c' && !lines.atLineEnd(from) && !lines.isBlank(from);
        ends = ends || change;
        if (ends)
            walker.wordEnd(count, change, false);
        else
            walker.word(count, !request.op.isNull());
        const int at = walker.at > from ? onCharacter(walker.at) : walker.at;
        return Target{at, ends || at != walker.at ? Inclusive : Exclusive};
    }
    case 'b':
    case 'B': {
        Walker walker{lines, from, key.isUpper()};
        const bool found = walker.wordBack(count, false);
        return Target{walker.at, Exclusive, !found};
    }
    case 'f':
    case 'F':
    case 't':
    case 'T':
    case ';':
    case ',': {
        if (lastFind.kind.isNull())
            return Target{from, Exclusive, true, true};
        QChar kind = lastFind.kind;
        if (key == ',')
            kind = kind.isUpper() ? kind.toLower() : kind.toUpper();
        return find(lines, from, kind, lastFind.character, count, key == ';' || key == ',');
    }
    default:
        return std::nullopt;
    }
}

std::optional<Span> object(const VimLines &lines, int from, QChar kind, QChar object, int count,
                           std::optional<int> anchor) {
    const bool around = kind == 'a';
    count = qMax(1, count);
    switch (object.unicode()) {
    case 'w':
        return wordObject(lines, from, around, count, anchor);
    case '"':
        return quoteObject(lines, from, around, object, count);
    case '(':
    case ')':
        return bracketObject(lines, from, around, count, anchor);
    default:
        return std::nullopt;
    }
}

} // namespace VimMotion
