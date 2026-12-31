#pragma once

#include <QList>
#include <QString>
#include <QTextBoundaryFinder>
#include <optional>

// Where nvim's motions and text objects lead, as functions of a text and a
// position. Nothing here changes a text or remembers anything.

// A text cut into characters as people see them, and into lines. Positions are
// QString indexes. The place after a line's last character is a position too:
// that of its line break, or of the end of the text. A single-line text is one
// line, and a line break in it is a character like any other.
class VimLines {
public:
    VimLines(const QString &text, bool multiline);

    int size() const { return m_text.size(); }
    // The next and previous character boundary, stopping at the text's ends.
    int next(int position) const;
    int previous(int position) const;
    bool isBoundary(int position) const;

    // The length of the line break at a position, 0 if there is none.
    int breakAt(int position) const;
    bool atLineEnd(int position) const { return position >= size() || breakAt(position) > 0; }
    bool atLineStart(int position) const { return lineStart(position) == position; }
    int lineStart(int position) const;
    int lineEnd(int position) const;
    // Past the line break, or the end of the text.
    int nextLine(int position) const;
    bool onLastLine(int position) const { return lineEnd(position) >= size(); }
    bool emptyLine(int position) const { return atLineStart(position) && atLineEnd(position); }
    int firstNonBlank(int position) const;
    bool isBlank(int position) const;
    // Whether only blanks come before a position in its line.
    bool inIndent(int position) const { return firstNonBlank(position) >= position; }

    // Counted in characters from the start of the line.
    int column(int position) const;
    int atColumn(int position, int column) const;

    QStringView view(int from, int to) const { return QStringView(m_text).mid(from, to - from); }
    // Whether the character here is, or starts with, this one: `fe` finds an
    // e with an accent on it, as in nvim.
    bool matches(int position, const QString &character) const;

private:
    bool isFlagLetter(int position) const;

    QString m_text;
    bool m_multiline;
    QList<int> m_flagRuns; // where each run of flag letters starts
    mutable QTextBoundaryFinder m_finder;
};

namespace VimMotion {

inline constexpr int endOfLine = 1 << 30; // the wanted column after `$`

enum Kind { Exclusive, Inclusive, Linewise };

struct Target {
    int position = 0;
    Kind kind = Exclusive;
    bool failed = false;  // an operator is cancelled; the cursor may still move
    bool keepsColumn = false; // the wanted column stays as it was
};

struct Find {
    QChar kind; // one of f F t T, null before the first
    QString character;
};

struct Request {
    QChar key;
    int count = 0; // 0 if none was typed
    int wanted = 0; // the column j and k aim for
    QChar op;       // the waiting operator, or null
    bool visual = false;
};

// h j k l w b e W B E 0 ^ $ g (for gg) G and, with `find`, f F t T ; ,
std::optional<Target> move(const VimLines &lines, int from, const Request &request, const Find &find);

struct Span {
    int start = 0; // the first character, or the end of the selection that stays
    int end = 0;   // past the last character
    int last = 0;  // where the cursor goes in visual mode
    bool exclusive = false; // the end is where a motion like w would stop
};

// `kind` is i or a and `object` is one of w " ( ). With `anchor` there is a
// visual selection from there to `from`, which the result may extend.
std::optional<Span> object(const VimLines &lines, int from, QChar kind, QChar object, int count,
                           std::optional<int> anchor);

} // namespace VimMotion
