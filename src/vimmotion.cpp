#include "vimmotion.h"

#include <QChar>
#include <algorithm>
#include <iterator>

VimLines::VimLines(const QString &text, bool multiline)
    : m_text(text), m_multiline(multiline), m_finder(QTextBoundaryFinder::Grapheme, m_text) {
    for (int at = 0; (at = m_text.indexOf(QChar(0xd83c), at)) >= 0; ++at)
        if (isFlagLetter(at) && !isFlagLetter(at - 2))
            m_flagRuns << at;
}

int VimLines::next(int position) const {
    if (position >= size())
        return size();
    do
        ++position;
    while (!isBoundary(position));
    return position;
}

int VimLines::previous(int position) const {
    if (position <= 0)
        return 0;
    do
        --position;
    while (!isBoundary(position));
    return position;
}

// One of the letters that make a flag in pairs.
bool VimLines::isFlagLetter(int position) const {
    return position >= 0 && position + 1 < size() && m_text[position].unicode() == 0xd83c
        && m_text[position + 1].unicode() >= 0xdde6 && m_text[position + 1].unicode() <= 0xddff;
}

bool VimLines::isBoundary(int position) const {
    if (position <= 0 || position >= size())
        return position == 0 || position == size();
    // Qt miscounts the pairs when a joined emoji comes before them.
    if (isFlagLetter(position) && isFlagLetter(position - 2)) {
        const int start = *std::prev(std::upper_bound(m_flagRuns.begin(), m_flagRuns.end(), position));
        return (position - start) % 4 == 0; // two letters of two units each
    }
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
    return position < size() && (m_text[position] == ' ' || m_text[position] == '\t')
        && isBoundary(position + 1); // with an accent on it, it shows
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

// What nvim counts as emoji, first and last of each range. Qt can't tell.
constexpr char32_t emoji[][2] = {
    {0x203c, 0x203c}, {0x2049, 0x2049}, {0x2122, 0x2122}, {0x2139, 0x2139}, {0x2194, 0x2199}, {0x21a9, 0x21aa},
    {0x231a, 0x231b}, {0x2328, 0x2328}, {0x23cf, 0x23cf}, {0x23e9, 0x23f3}, {0x23f8, 0x23fa}, {0x24c2, 0x24c2},
    {0x25aa, 0x25ab}, {0x25b6, 0x25b6}, {0x25c0, 0x25c0}, {0x25fb, 0x25fe}, {0x2600, 0x2604}, {0x260e, 0x260e},
    {0x2611, 0x2611}, {0x2614, 0x2615}, {0x2618, 0x2618}, {0x261d, 0x261d}, {0x2620, 0x2620}, {0x2622, 0x2623},
    {0x2626, 0x2626}, {0x262a, 0x262a}, {0x262e, 0x262f}, {0x2638, 0x263a}, {0x2640, 0x2640}, {0x2642, 0x2642},
    {0x2648, 0x2653}, {0x265f, 0x2660}, {0x2663, 0x2663}, {0x2665, 0x2666}, {0x2668, 0x2668}, {0x267b, 0x267b},
    {0x267e, 0x267f}, {0x2692, 0x2697}, {0x2699, 0x2699}, {0x269b, 0x269c}, {0x26a0, 0x26a1}, {0x26a7, 0x26a7},
    {0x26aa, 0x26ab}, {0x26b0, 0x26b1}, {0x26bd, 0x26be}, {0x26c4, 0x26c5}, {0x26c8, 0x26c8}, {0x26ce, 0x26cf},
    {0x26d1, 0x26d1}, {0x26d3, 0x26d4}, {0x26e9, 0x26ea}, {0x26f0, 0x26f5}, {0x26f7, 0x26fa}, {0x26fd, 0x26fd},
    {0x2702, 0x2702}, {0x2705, 0x2705}, {0x2708, 0x270d}, {0x270f, 0x270f}, {0x2712, 0x2712}, {0x2714, 0x2714},
    {0x2716, 0x2716}, {0x271d, 0x271d}, {0x2721, 0x2721}, {0x2728, 0x2728}, {0x2733, 0x2734}, {0x2744, 0x2744},
    {0x2747, 0x2747}, {0x274c, 0x274c}, {0x274e, 0x274e}, {0x2753, 0x2755}, {0x2757, 0x2757}, {0x2763, 0x2764},
    {0x2795, 0x2797}, {0x27a1, 0x27a1}, {0x27b0, 0x27b0}, {0x27bf, 0x27bf}, {0x2934, 0x2935}, {0x2b05, 0x2b07},
    {0x2b1b, 0x2b1c}, {0x2b50, 0x2b50}, {0x2b55, 0x2b55}, {0x3030, 0x3030}, {0x303d, 0x303d}, {0x3297, 0x3297},
    {0x3299, 0x3299}, {0x1f004, 0x1f004}, {0x1f0cf, 0x1f0cf}, {0x1f170, 0x1f171}, {0x1f17e, 0x1f17f},
    {0x1f18e, 0x1f18e}, {0x1f191, 0x1f19a}, {0x1f1e6, 0x1f1ff}, {0x1f201, 0x1f202}, {0x1f21a, 0x1f21a},
    {0x1f22f, 0x1f22f}, {0x1f232, 0x1f23a}, {0x1f250, 0x1f251}, {0x1f300, 0x1f321}, {0x1f324, 0x1f393},
    {0x1f396, 0x1f397}, {0x1f399, 0x1f39b}, {0x1f39e, 0x1f3f0}, {0x1f3f3, 0x1f3f5}, {0x1f3f7, 0x1f3fa},
    {0x1f400, 0x1f4fd}, {0x1f4ff, 0x1f53d}, {0x1f549, 0x1f54e}, {0x1f550, 0x1f567}, {0x1f56f, 0x1f570},
    {0x1f573, 0x1f57a}, {0x1f587, 0x1f587}, {0x1f58a, 0x1f58d}, {0x1f590, 0x1f590}, {0x1f595, 0x1f596},
    {0x1f5a4, 0x1f5a5}, {0x1f5a8, 0x1f5a8}, {0x1f5b1, 0x1f5b2}, {0x1f5bc, 0x1f5bc}, {0x1f5c2, 0x1f5c4},
    {0x1f5d1, 0x1f5d3}, {0x1f5dc, 0x1f5de}, {0x1f5e1, 0x1f5e1}, {0x1f5e3, 0x1f5e3}, {0x1f5e8, 0x1f5e8},
    {0x1f5ef, 0x1f5ef}, {0x1f5f3, 0x1f5f3}, {0x1f5fa, 0x1f64f}, {0x1f680, 0x1f6c5}, {0x1f6cb, 0x1f6d2},
    {0x1f6d5, 0x1f6d9}, {0x1f6dc, 0x1f6e5}, {0x1f6e9, 0x1f6e9}, {0x1f6eb, 0x1f6ec}, {0x1f6f0, 0x1f6f0},
    {0x1f6f3, 0x1f6fc}, {0x1f7e0, 0x1f7eb}, {0x1f7f0, 0x1f7f0}, {0x1f90c, 0x1f93a}, {0x1f93c, 0x1f945},
    {0x1f947, 0x1f9ff}, {0x1fa70, 0x1fa7c}, {0x1fa80, 0x1fac6}, {0x1fac8, 0x1fac8}, {0x1facc, 0x1fadd},
    {0x1fadf, 0x1faeb}, {0x1faef, 0x1fafa},
};

bool isEmoji(char32_t c) {
    const auto range = std::lower_bound(std::begin(emoji), std::end(emoji), c,
                                        [](const char32_t(&each)[2], char32_t c) { return each[1] < c; });
    return range != std::end(emoji) && (*range)[0] <= c;
}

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
        if (isEmoji(c))
            return 3;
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
