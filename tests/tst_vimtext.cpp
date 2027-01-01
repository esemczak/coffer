#include <QElapsedTimer>
#include <QFile>
#include <QRandomGenerator>
#include <QTextBoundaryFinder>
#include <QtTest>

#include "vimtext.h"

namespace {

QStringList characters(const QString &text) {
    QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, text);
    QStringList found;
    for (int from = 0, to = finder.toNextBoundary(); to >= 0; from = to, to = finder.toNextBoundary())
        found << text.mid(from, to - from);
    return found;
}

// Presses keys written as in nvim's own documentation, "ciwX<Esc>", and gives
// the last one's event.
VimText::Event press(VimText &vim, const QString &keys) {
    static const QHash<QString, int> named{
        {"Esc", Qt::Key_Escape}, {"CR", Qt::Key_Return}, {"BS", Qt::Key_Backspace}, {"Del", Qt::Key_Delete},
        {"Left", Qt::Key_Left}, {"Right", Qt::Key_Right}, {"Up", Qt::Key_Up}, {"Down", Qt::Key_Down},
        {"Home", Qt::Key_Home}, {"End", Qt::Key_End}, {"Tab", Qt::Key_Tab}, {"S-Tab", Qt::Key_Backtab},
    };
    VimText::Event event = VimText::None;
    for (int i = 0; i < keys.size();) {
        const int close = keys[i] == '<' ? keys.indexOf('>', i) : -1;
        if (close < 0) {
            const QString typed = characters(keys.mid(i)).first();
            event = vim.press(typed[0].toUpper().unicode(),
                              typed[0].isUpper() ? Qt::ShiftModifier : Qt::NoModifier, typed);
            i += typed.size();
            continue;
        }
        const QString name = keys.mid(i + 1, close - i - 1);
        if (name.startsWith("C-"))
            event = vim.press(name[2].toUpper().unicode(), Qt::ControlModifier,
                              QChar(name[2].toUpper().unicode() - '@'));
        else if (name == "Space")
            event = vim.press(Qt::Key_Space, {}, " ");
        else if (name == "Esc" || name == "CR")
            event = vim.press(named[name], {}, name == "CR" ? "\r" : "\x1b"); // as Qt sends them
        else
            event = vim.press(named.value(name), name == "S-Tab" ? Qt::ShiftModifier : Qt::NoModifier, {});
        i = close + 1;
    }
    return event;
}

void start(VimText &vim, QString text) {
    const int cursor = text.indexOf('|');
    vim.setText(text.remove(cursor, 1));
    vim.setCursor(cursor);
}

QString shown(const VimText &vim) {
    return vim.text().insert(vim.cursor(), '|');
}

// What keys make of a text, cursor included.
QString after(const QString &text, const QString &keys, bool multiline = true, bool readOnly = false) {
    VimText::clearRegister();
    VimText vim(multiline, readOnly);
    start(vim, text);
    press(vim, keys);
    return shown(vim);
}

bool isRegional(const QString &text, int at) {
    if (at + 1 >= text.size() || !text[at].isHighSurrogate() || !text[at + 1].isLowSurrogate())
        return false;
    const char32_t c = QChar::surrogateToUcs4(text[at], text[at + 1]);
    return c >= 0x1f1e6 && c <= 0x1f1ff;
}

bool onBoundary(const QString &text, int position) {
    if (position == 0 || position == text.size())
        return true;
    if (position < 0 || position > text.size())
        return false;
    // Between two flags Qt can be wrong, so there the table's rows have to do.
    if (position >= 2 && isRegional(text, position - 2) && isRegional(text, position))
        return true;
    QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, text);
    finder.setPosition(position);
    return finder.isAtBoundary();
}

} // namespace

class VimTextTests : public QObject {
    Q_OBJECT

private slots:
    void init() { VimText::clearRegister(); }

    void table_data() {
        QTest::addColumn<QString>("start");
        QTest::addColumn<QString>("keys");
        QTest::addColumn<QString>("expected");
        QFile file(VIM_TABLE);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QStringList rows = QString::fromUtf8(file.readAll()).split('\n');
        auto plain = [](QString cell) {
            return cell.replace(QChar(0x23ce), '\n').replace(QChar(0x2423), ' ').replace(QChar(0x21e5), '\t');
        };
        for (int i = 0; i < rows.size(); ++i) {
            if (rows[i].isEmpty() || rows[i].startsWith('#'))
                continue;
            const QStringList cells = rows[i].split('\t');
            QCOMPARE(cells.size(), 3);
            QTest::addRow("line %d: %s", i + 1, qPrintable(cells[1]))
                << plain(cells[0]) << cells[1] << plain(cells[2]);
        }
    }

    void table() {
        QFETCH(QString, start);
        QFETCH(QString, keys);
        QFETCH(QString, expected);
        VimText vim(true);
        ::start(vim, start);
        press(vim, keys);
        QCOMPARE(shown(vim), expected);
        QCOMPARE(vim.mode(), VimText::Normal);
    }

    void leavesWithJAndK() {
        VimText vim(false);
        start(vim, "ab|c");
        QCOMPARE(press(vim, "j"), VimText::NextField);
        QCOMPARE(press(vim, "k"), VimText::PrevField);
        // With several lines, only from the last and the first.
        VimText several(true);
        several.setText("one\ntwo\nthree");
        QCOMPARE(press(several, "k"), VimText::PrevField);
        QCOMPARE(press(several, "j"), VimText::None);
        QCOMPARE(press(several, "5j"), VimText::None); // as far as it goes
        QCOMPARE(several.cursor(), 8);
        QCOMPARE(press(several, "j"), VimText::NextField);
        QCOMPARE(press(several, "<Down>"), VimText::NextField);
        QCOMPARE(press(several, "dj"), VimText::None); // not while a command waits
        QCOMPARE(press(several, "vj"), VimText::None); // or something is selected
        QCOMPARE(press(several, "<Esc>k"), VimText::None);
        QCOMPARE(press(several, "k"), VimText::None);
        QCOMPARE(press(several, "<Up>"), VimText::PrevField);
        QCOMPARE(several.text(), QString("one\ntwo\nthree"));
        QCOMPARE(press(vim, "3j"), VimText::NextField);
        QCOMPARE(press(vim, "<Down>"), VimText::NextField);
        QCOMPARE(press(vim, "x"), VimText::None); // the count went with j
        QCOMPARE(shown(vim), QString("a|b"));
        // Only a plain j leaves: with an operator or a selection it has nowhere to go.
        QCOMPARE(press(vim, "dj"), VimText::None);
        QCOMPARE(press(vim, "vj"), VimText::None);
        QCOMPARE(shown(vim), QString("a|b"));

        VimText lines(true);
        start(lines, "|a\nb");
        QCOMPARE(press(lines, "j"), VimText::None);
        QCOMPARE(shown(lines), QString("a\n|b"));
        QCOMPARE(press(lines, "j"), VimText::NextField);
        QCOMPARE(shown(lines), QString("a\n|b"));
    }

    void singleLineStaysOneLine() {
        VimText vim(false);
        press(vim, "i");
        vim.insertText("a\r\nb\nc\rd");
        vim.insertText(QString("e") + QChar::LineSeparator + QChar::ParagraphSeparator + "f");
        QCOMPARE(vim.text(), QString("abcdef"));
        QCOMPARE(press(vim, "<CR>"), VimText::Unhandled);
        QCOMPARE(vim.mode(), VimText::Insert);
        QCOMPARE(vim.text(), QString("abcdef"));

        QCOMPARE(after("a|b", "oX", false), QString("a|b"));
        QCOMPARE(after("a|b", "O", false), QString("a|b"));
        QCOMPARE(after("a|b", "J", false), QString("a|b"));
        QCOMPARE(after("a|b", "r<CR>", false), QString("a|b"));
        QCOMPARE(after("a|b", "dd", false), QString("|"));
        QCOMPARE(after("a|b", "ccX<Esc>", false), QString("|X"));
        QCOMPARE(after("a|b", "yyp", false), QString("aba|b"));
        QCOMPARE(after("a|b", "dG", false), QString("|"));

        // Whole lines from another field.
        VimText lines(true);
        lines.setText("one\ntwo");
        press(lines, "yj");
        start(vim, "a|b");
        press(vim, "p");
        QCOMPARE(shown(vim), QString("abonetw|o"));
    }

    void singleLineKeepsABreakItWasGiven() {
        // Saved that way by another client: opening it must not change it.
        VimText vim(false);
        vim.setText("a\nb");
        QCOMPARE(vim.text(), QString("a\nb"));
        press(vim, "$");
        QCOMPARE(vim.cursor(), 2);
        press(vim, "yy");
        QCOMPARE(vim.takeYank(), QString("a\nb"));
        vim.setText("a\n");
        press(vim, "yy");
        QCOMPARE(vim.takeYank(), QString("a\n"));
        press(vim, "0y$");
        QCOMPARE(vim.takeYank(), QString("a\n"));
    }

    void multiLineTakesBreaks() {
        VimText vim(true);
        press(vim, "i");
        vim.insertText("a\r\nb\rc");
        press(vim, "<CR>d<Esc>");
        QCOMPARE(shown(vim), QString("a\nb\nc\n|d"));
    }

    void windowsLineBreaks() {
        VimText vim(true);
        start(vim, "|one\r\ntwo\r\n\r\nthree");
        press(vim, "$");
        QCOMPARE(vim.cursor(), 2);
        press(vim, "j");
        QCOMPARE(vim.cursor(), 7);
        press(vim, "yy");
        QCOMPARE(vim.takeYank(), QString("two"));
        press(vim, "jj");
        QCOMPARE(vim.text().mid(vim.cursor()), QString("ree"));
        press(vim, "ggJ");
        QCOMPARE(vim.text(), QString("one two\r\n\r\nthree"));
        press(vim, "jdd");
        QCOMPARE(vim.text(), QString("one two\r\nthree"));
        press(vim, "dd");
        QCOMPARE(vim.text(), QString("one two"));
    }

    void commands_data() {
        QTest::addColumn<QString>("keys");
        QTest::addColumn<VimText::Event>("event");
        QTest::newRow(":w") << ":w<CR>" << VimText::Save;
        QTest::newRow(":q") << ":q<CR>" << VimText::Close;
        QTest::newRow(":q!") << ":q!<CR>" << VimText::Discard;
        QTest::newRow(":wq") << ":wq<CR>" << VimText::SaveAndClose;
        QTest::newRow("Ctrl+S") << "<C-s>" << VimText::Save;
        QTest::newRow("Ctrl+S in insert mode") << "i<C-s>" << VimText::Save;
        QTest::newRow("Ctrl+S in visual mode") << "v<C-s>" << VimText::Save;
        QTest::newRow("Ctrl+S after an operator") << "d<C-s>" << VimText::Save;
        QTest::newRow("empty") << ":<CR>" << VimText::None;
        QTest::newRow("from visual mode") << "v:w<CR>" << VimText::Save;
    }

    void commands() {
        QFETCH(QString, keys);
        QFETCH(VimText::Event, event);
        for (const bool multiline : {false, true}) {
            VimText vim(multiline);
            vim.setText("abc");
            QCOMPARE(press(vim, keys), event);
            QCOMPARE(vim.text(), QString("abc"));
            QCOMPARE(vim.commandLine(), QString());
        }
    }

    void commandLine() {
        VimText vim(true);
        vim.setText("abc");
        press(vim, ":");
        QCOMPARE(vim.mode(), VimText::Command);
        QCOMPARE(vim.commandLine(), QString(":"));
        press(vim, "wx<BS>");
        QCOMPARE(vim.commandLine(), QString(":w"));
        press(vim, "<BS>");
        QCOMPARE(vim.mode(), VimText::Command);
        press(vim, "<BS>");
        QCOMPARE(vim.mode(), VimText::Normal);

        QCOMPARE(press(vim, ":x<Esc>"), VimText::None);
        QCOMPARE(vim.mode(), VimText::Normal);
        QCOMPARE(vim.commandLine(), QString());

        QCOMPARE(press(vim, ":x<CR>"), VimText::None);
        QCOMPARE(vim.mode(), VimText::Normal);
        QCOMPARE(vim.commandLine(), QString("Not a command: x"));
        vim.press(Qt::Key_Shift, Qt::ShiftModifier, {});
        QCOMPARE(vim.commandLine(), QString("Not a command: x"));
        press(vim, "l");
        QCOMPARE(vim.commandLine(), QString());
        QCOMPARE(vim.text(), QString("abc"));
    }

    void readOnlyMovesAndCopies_data() {
        QTest::addColumn<QString>("start");
        QTest::addColumn<QString>("keys");
        QTest::addColumn<QString>("yanked");
        QTest::newRow("yw") << "|foo bar" << "yw" << "foo ";
        QTest::newRow("ye") << "|foo bar" << "ye" << "foo";
        QTest::newRow("yb") << "foo |bar" << "yb" << "foo ";
        QTest::newRow("y$") << "foo |bar" << "y$" << "bar";
        QTest::newRow("y0") << "foo |bar" << "y0" << "foo ";
        QTest::newRow("y^") << " foo |bar" << "y^" << "foo ";
        QTest::newRow("yh") << "ab|c" << "yh" << "b";
        QTest::newRow("2yl") << "|abc" << "2yl" << "ab";
        QTest::newRow("yW") << "|a.b c" << "yW" << "a.b ";
        QTest::newRow("yE") << "|a.b c" << "yE" << "a.b";
        QTest::newRow("yB") << "a.b|c" << "yB" << "a.b";
        QTest::newRow("yf") << "|a,b,c" << "yf," << "a,";
        QTest::newRow("yt") << "|a,b,c" << "2yt," << "a,b";
        QTest::newRow("yF") << "a,b|c" << "yF," << ",b";
        QTest::newRow("yT") << "a,b|c" << "yT," << "b";
        QTest::newRow("y;") << "|a,b,c" << "f,y;" << ",b,";
        QTest::newRow("y,") << "|a,b,c" << "2f,y," << ",b";
        QTest::newRow("yiw") << "foo b|ar baz" << "yiw" << "bar";
        QTest::newRow("yaw") << "foo b|ar baz" << "yaw" << "bar ";
        QTest::newRow("yi\"") << "a \"b|c\" d" << "yi\"" << "bc";
        QTest::newRow("ya\"") << "a \"b|c\" d" << "ya\"" << "\"bc\" ";
        QTest::newRow("yi(") << "a (b|c) d" << "yi(" << "bc";
        QTest::newRow("ya(") << "a (b|c) d" << "ya(" << "(bc)";
        QTest::newRow("yy") << "on|e\ntwo" << "yy" << "one";
        QTest::newRow("2yy") << "on|e\ntwo\nthree" << "2yy" << "one\ntwo";
        QTest::newRow("yj") << "on|e\ntwo\nthree" << "yj" << "one\ntwo";
        QTest::newRow("yk") << "one\ntw|o\nthree" << "yk" << "one\ntwo";
        QTest::newRow("ygg") << "one\ntw|o\nthree" << "ygg" << "one\ntwo";
        QTest::newRow("yG") << "one\ntw|o\nthree" << "yG" << "two\nthree";
        QTest::newRow("v") << "|foo bar" << "vey" << "foo";
        QTest::newRow("viw") << "foo b|ar baz" << "viwy" << "bar";
        QTest::newRow("V") << "on|e\ntwo" << "Vy" << "one";
        QTest::newRow("Vj") << "on|e\ntwo\nthree" << "Vjy" << "one\ntwo";
        QTest::newRow("v$, without its break") << "|one\ntwo" << "v$y" << "one";
        QTest::newRow("Y") << "foo |bar\nbaz" << "Y" << "bar";
        QTest::newRow("2Y") << "foo |bar\nbaz" << "2Y" << "bar\nbaz";
        QTest::newRow("Y in visual mode") << "foo |bar\nbaz" << "vY" << "foo bar";
        QTest::newRow("Y in visual-line mode") << "foo |bar\nbaz" << "VjY" << "foo bar\nbaz";
        QTest::newRow("yG to an empty last line") << "|one\n" << "yG" << "one\n";
        QTest::newRow("Vj to an empty last line") << "|one\n" << "Vjy" << "one\n";
        QTest::newRow("yj from an empty line") << "one\n|\n\ntwo" << "yj" << "\n";
        QTest::newRow("the empty last line") << "one\n|" << "yy" << "";
        QTest::newRow("an empty line") << "|\ntwo" << "yy" << "";
        QTest::newRow("moving first") << "|one two\nthree" << "wjgg$byiw" << "two";
    }

    void readOnlyMovesAndCopies() {
        QFETCH(QString, start);
        QFETCH(QString, keys);
        QFETCH(QString, yanked);
        VimText vim(true, true);
        ::start(vim, start);
        const QString text = vim.text();
        press(vim, keys);
        QCOMPARE(vim.takeYank(), yanked);
        QCOMPARE(vim.takeYank(), std::nullopt);
        QCOMPARE(vim.text(), text);
        QCOMPARE(vim.mode(), VimText::Normal);
    }

    void readOnlyNeverChanges() {
        const QStringList changes{"x", "dw", "dd", "D", "cwX<Esc>", "ccX<Esc>", "C", "s", "rX", "~", "J", "p", "P",
                                  "iX<Esc>", "aX", "IX", "AX", "oX", "OX", ".", "u", "<C-r>", "<Del>", "vd", "vc",
                                  "vx", "vs", "S", "vS", "vrX", "v~", "VjJ", "vp", "vP", "VD", "VC", "vD", "vC"};
        for (const QString &keys : changes) {
            VimText other(true);
            other.setText("taken");
            press(other, "yy");
            VimText vim(true, true);
            start(vim, "fo|o bar\nbaz");
            for (const QString &one : characters(keys)) {
                press(vim, one);
                QVERIFY2(vim.mode() != VimText::Insert, qPrintable(keys));
            }
            QVERIFY2(vim.text() == "foo bar\nbaz", qPrintable(keys));
            QVERIFY2(!vim.takeYank(), qPrintable(keys));
            press(other, "p"); // the register is as it was, too
            QVERIFY2(other.text() == "taken\ntaken", qPrintable(keys));
        }

        VimText vim(true, true);
        vim.setText("abc");
        vim.insertText("X");
        press(vim, "v");
        vim.insertText("X");
        QCOMPARE(vim.text(), QString("abc"));
        QCOMPARE(press(vim, "<Esc>:q<CR>"), VimText::Close);
        QCOMPARE(press(vim, ":q!<CR>"), VimText::Discard);
        for (const char *save : {":w<CR>", ":wq<CR>", "<C-s>"}) {
            QCOMPARE(press(vim, save), VimText::None);
            QCOMPARE(vim.commandLine(), QString("This text can't be changed."));
        }
    }

    void yanksAreReportedAndDeletesAreNot() {
        VimText vim(true);
        vim.setText("one\ntwo");
        QCOMPARE(vim.takeYank(), std::nullopt);
        press(vim, "yy");
        QCOMPARE(vim.takeYank(), QString("one"));
        press(vim, "xddcwX<Esc>vd");
        QCOMPARE(vim.takeYank(), std::nullopt);
        press(vim, "yz");
        QCOMPARE(vim.takeYank(), std::nullopt);
        // Nor does . repeat a yank.
        vim.setText("abc");
        press(vim, "vly.");
        QCOMPARE(shown(vim), QString("|abc"));
    }

    void registerIsShared() {
        VimText one(true), two(true);
        one.setText("abc");
        two.setText("x\ny");
        press(one, "yy");
        press(two, "p");
        QCOMPARE(two.text(), QString("x\nabc\ny"));
        press(two, "x");
        press(one, "p");
        QCOMPARE(one.text(), QString("aabc"));
        VimText::clearRegister();
        press(one, "pP");
        QCOMPARE(one.text(), QString("aabc"));
    }

    void insertSessionIsOneUndoStep() {
        VimText vim(true);
        start(vim, "a|b");
        press(vim, "ione<CR>two<BS>");
        vim.insertText("three");
        press(vim, "<Esc>");
        QCOMPARE(vim.text(), QString("aone\ntwthreeb"));
        press(vim, "u");
        QCOMPARE(shown(vim), QString("a|b"));
        press(vim, "<C-r>");
        QCOMPARE(vim.text(), QString("aone\ntwthreeb"));
        press(vim, "uu");
        QCOMPARE(vim.text(), QString("ab"));

        press(vim, "x");
        vim.setText("new");
        press(vim, "u<C-r>.");
        QCOMPARE(vim.text(), QString("new"));
    }

    void pastingOutsideInsertMode() {
        VimText vim(true);
        start(vim, "a|b");
        vim.insertText("one\ntwo");
        QCOMPARE(shown(vim), QString("aone\ntwo|b"));
        QCOMPARE(vim.mode(), VimText::Normal);
        press(vim, "u");
        QCOMPARE(shown(vim), QString("a|b"));
        press(vim, "vh");
        vim.insertText("X");
        QCOMPARE(vim.text(), QString("X"));
        QCOMPARE(vim.mode(), VimText::Normal);
        press(vim, "u:");
        vim.insertText("wq\n");
        QCOMPARE(vim.commandLine(), QString(":wq"));
        QCOMPARE(vim.text(), QString("ab"));
    }

    void altGr_data() {
        QTest::addColumn<int>("modifiers");
        QTest::newRow("no modifier") << int(Qt::NoModifier);
        QTest::newRow("group switch") << int(Qt::GroupSwitchModifier);
        QTest::newRow("Alt") << int(Qt::AltModifier);
        QTest::newRow("Ctrl+Alt") << int(Qt::ControlModifier | Qt::AltModifier);
    }

    void altGr() {
        QFETCH(int, modifiers);
        const QString typed(QChar(0x142));
        const auto held = Qt::KeyboardModifiers(modifiers);
        VimText vim(true);
        start(vim, "a|b");
        vim.press(Qt::Key_L, held, typed);
        QCOMPARE(shown(vim), QString("a|b"));
        QCOMPARE(vim.mode(), VimText::Normal);
        vim.press(Qt::Key_AltGr, held, {});
        press(vim, "i");
        vim.press(Qt::Key_L, held, typed);
        QCOMPARE(vim.text(), "a" + typed + "b");
        press(vim, "<Esc>0f");
        vim.press(Qt::Key_AltGr, held, {});
        vim.press(Qt::Key_L, held, typed);
        QCOMPARE(vim.cursor(), 1);
        press(vim, "0r");
        vim.press(Qt::Key_L, held, typed);
        QCOMPARE(vim.text(), typed + typed + "b");
    }

    void keysItHasNoUseFor() {
        VimText vim(true);
        start(vim, "|foo (bar)");
        QCOMPARE(vim.press(Qt::Key_Shift, Qt::ShiftModifier, {}), VimText::Unhandled);
        QCOMPARE(vim.press(Qt::Key_F5, {}, {}), VimText::Unhandled);
        QCOMPARE(vim.press(Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier, "\x03"), VimText::Unhandled);
        QCOMPARE(vim.press(Qt::Key_X, Qt::AltModifier, "x"), VimText::Unhandled);
        QCOMPARE(vim.press(Qt::Key_X, Qt::MetaModifier, "x"), VimText::Unhandled);
        QCOMPARE(press(vim, "<CR>"), VimText::Unhandled);
        QCOMPARE(press(vim, "<BS>"), VimText::Unhandled);
        // Esc is the caller's once there is nothing left to cancel.
        QCOMPARE(press(vim, "2d<Esc>"), VimText::None);
        QCOMPARE(press(vim, "v<Esc>"), VimText::None);
        QCOMPARE(press(vim, "<Esc>"), VimText::Unhandled);
        QCOMPARE(shown(vim), QString("|foo (bar)"));
        // A modifier on its own never breaks up a command.
        press(vim, "di");
        vim.press(Qt::Key_Shift, Qt::ShiftModifier, {});
        press(vim, "(");
        QCOMPARE(vim.text(), QString("foo ()"));
        press(vim, "i");
        QCOMPARE(vim.press(Qt::Key_V, Qt::ControlModifier | Qt::ShiftModifier, "\x16"), VimText::Unhandled);
        QCOMPARE(vim.text(), QString("foo ()"));
    }

    void tabChangesFieldInEveryMode() {
        for (const char *mode : {"", "i", "v", "V", ":", "d", "f"}) {
            VimText vim(true);
            vim.setText("abc");
            press(vim, mode);
            QCOMPARE(press(vim, "<Tab>"), VimText::NextField);
            QCOMPARE(press(vim, "<S-Tab>"), VimText::PrevField);
            QCOMPARE(vim.press(Qt::Key_Tab, {}, "\t"), VimText::NextField);
            QCOMPARE(vim.text(), QString("abc"));
        }
    }

    void selectionHasTwoEnds() {
        VimText vim(true);
        start(vim, "foo b|ar baz");
        QCOMPARE(vim.anchor(), 5);
        press(vim, "vl");
        QCOMPARE(vim.mode(), VimText::Visual);
        QCOMPARE(vim.anchor(), 5);
        QCOMPARE(vim.cursor(), 6);
        press(vim, "V");
        QCOMPARE(vim.mode(), VimText::VisualLine);
        press(vim, "V");
        QCOMPARE(vim.mode(), VimText::Normal);
        QCOMPARE(vim.anchor(), vim.cursor());
        press(vim, "viw");
        QCOMPARE(vim.anchor(), 4);
        QCOMPARE(vim.cursor(), 6);
    }

    void setCursorSnapsToACharacter() {
        const QString family = QString::fromUtf8("👩‍👩‍👧");
        VimText vim(true);
        vim.setText("a" + family + "b\n");
        for (int i = 1; i <= family.size(); ++i) {
            vim.setCursor(i);
            QCOMPARE(vim.cursor(), 1);
        }
        vim.setCursor(-5);
        QCOMPARE(vim.cursor(), 0);
        vim.setCursor(1 << 20);
        QCOMPARE(vim.cursor(), int(vim.text().size()));
        vim.setCursor(int(family.size()) + 2); // the line break: back onto the b
        QCOMPARE(vim.cursor(), int(family.size()) + 1);

        // Moving in the middle of typing starts a new undo step.
        vim.setText("abc");
        press(vim, "ix");
        vim.setCursor(4);
        press(vim, "y<Esc>u");
        QCOMPARE(vim.text(), QString("xabc"));
    }

    void blankWithAnAccentIsNotIndent() {
        VimText vim(false);
        const QString text = QString("  ") + QChar(0x301) + "a";
        for (const char *keys : {"^", "I", "Ix"}) {
            vim.setText(text);
            press(vim, "$");
            press(vim, keys);
            QVERIFY2(onBoundary(vim.text(), vim.cursor()), keys);
            QVERIFY2(vim.text().endsWith(text.mid(1)), keys);
        }
    }

    void hugeCountsStayHarmless() {
        VimText vim(true);
        vim.setText("abc");
        press(vim, "yy99999999999p");
        QVERIFY(vim.text().size() < 2000000);
        vim.setText("abc");
        press(vim, "99999999999ix<Esc>");
        QVERIFY(vim.text().size() < 2000000);
        press(vim, "99999999999d99999999999l");
        QVERIFY(vim.text().size() < 2000000);

        QElapsedTimer timer;
        timer.start();
        vim.setText("");
        press(vim, "99999ox<Esc>gg99999J");
        QCOMPARE(vim.text().count('\n'), 1); // of 100,000 lines
        QCOMPARE(vim.text().size(), 199997);
        QVERIFY(timer.elapsed() < 5000);
    }

    void manyFlagsAreQuick() {
        VimText vim(true);
        vim.setText(QString::fromUtf8("🇵🇱").repeated(50000) + " a");
        QElapsedTimer timer;
        timer.start();
        press(vim, "$0w");
        QCOMPARE(vim.cursor(), 200001);
        QVERIFY(timer.elapsed() < 2000);
    }

    void textNeverGrowsPastTheLimit() {
        constexpr int limit = 1000000;
        VimText vim(true);
        vim.setText("abcdefghi");
        press(vim, "yy99999p");
        for (int i = 0; i < 20; ++i)
            press(vim, ".");
        QVERIFY(vim.text().size() <= limit);
        QVERIFY(vim.text().size() > limit - 10); // as many as fit
        const QString full = vim.text();
        press(vim, "P");
        QCOMPARE(vim.text(), full);
        QCOMPARE(vim.commandLine(), QString("This text would get too long."));
        vim.insertText("0123456789");
        QCOMPARE(vim.text(), full);
        QCOMPARE(vim.commandLine(), QString("This text would get too long."));
        press(vim, "i");
        vim.insertText("0123456789");
        press(vim, "<Esc>");
        QCOMPARE(vim.text(), full);

        // Typing it again counts too.
        vim.setText("");
        press(vim, "i");
        vim.insertText(QString(limit * 2 / 5, 'x'));
        press(vim, "<Esc>....");
        QCOMPARE(vim.text().size(), limit * 4 / 5);
        press(vim, "Vr");
        press(vim, QString::fromUtf8("👍"));
        QCOMPARE(vim.text().size(), limit * 4 / 5);

        // So does the line break of o and O, even with nothing typed.
        for (const char *open : {"o<Esc>", "O<Esc>", "ox<Esc>"}) {
            vim.setText(QString(limit - 5, 'x'));
            press(vim, open);
            for (int i = 0; i < 10; ++i)
                press(vim, ".");
            QVERIFY2(vim.text().size() <= limit, open);
            QVERIFY2(vim.text().size() >= limit - 1, open);
            QCOMPARE(vim.commandLine(), QString("This text would get too long."));
            QCOMPARE(vim.mode(), VimText::Normal);
        }

        // What makes way counts: a change of the same size fits a full text.
        vim.setText("ab ab ab " + QString(limit - 9, 'x'));
        press(vim, "cwcd<Esc>w.");
        QVERIFY(vim.text().startsWith("cd cd ab "));
        QCOMPARE(vim.text().size(), limit);
        // One that doesn't fit leaves everything as it was, the register too.
        vim.setText("abc a " + QString(limit - 7, 'x'));
        press(vim, "cwdef<Esc>w.");
        QVERIFY(vim.text().startsWith("def a "));
        QCOMPARE(vim.cursor(), 4);
        QCOMPARE(vim.commandLine(), QString("This text would get too long."));
        press(vim, "u");
        QVERIFY(vim.text().startsWith("abc a "));
        vim.setText("");
        press(vim, "p");
        QCOMPARE(vim.text(), QString("abc"));

        // The history is limited by its size: the latest steps stay.
        vim.setText(QString(limit - 100, 'x'));
        for (int i = 0; i < 40; ++i)
            press(vim, "x");
        QCOMPARE(vim.text().size(), limit - 140);
        press(vim, "u");
        QCOMPARE(vim.text().size(), limit - 139);
        press(vim, "99u");
        QVERIFY(vim.text().size() > limit - 139);
        QVERIFY(vim.text().size() < limit - 100);
    }

    void randomKeysKeepTheCursorOnACharacter_data() {
        QTest::addColumn<bool>("multiline");
        QTest::addColumn<bool>("readOnly");
        QTest::newRow("lines") << true << false;
        QTest::newRow("one line") << false << false;
        QTest::newRow("read only") << true << true;
    }

    void randomKeysKeepTheCursorOnACharacter() {
        QFETCH(bool, multiline);
        QFETCH(bool, readOnly);
        QStringList keys = characters(QString::fromUtf8("hjklwbeWBE0^$gGfFtT;,dcyiaIAoOxXrs~JpPuvVDC.\"()w:123 é👍🏽ł"));
        keys << "<Esc>" << "<Esc>" << "<Esc>" << "<C-r>" << "<BS>" << "<Del>" << "<CR>" << "<Left>" << "<Right>"
             << "<Up>" << "<Down>" << "<Home>" << "<End>" << "gg" << "iw" << "aw" << "i\"" << "a(";
        const QString text = QString::fromUtf8("one (two \"three\") 👩‍👩‍👧é\r\n\n  👍🏽 four_five é.six\n漢字 🇵🇱🇩🇰 e\n");
        const QStringList pieces{QString(QChar(0x301)), QString(QChar(0x200d)), QString::fromUtf8("👩"), "\r", "\n"};
        QRandomGenerator random(20261231);
        VimText vim(multiline, readOnly);
        vim.setText(text);
        for (int i = 0; i < 10000; ++i) {
            const int roll = random.bounded(100);
            QString key;
            if (roll < 2)
                vim.insertText(pieces[random.bounded(pieces.size())]);
            else if (roll < 4)
                vim.setCursor(random.bounded(-2, int(vim.text().size()) + 3));
            else
                press(vim, key = keys[random.bounded(keys.size())]);
            const QString now = vim.text();
            const QByteArray where = QByteArray::number(i) + " " + key.toUtf8();
            QVERIFY2(onBoundary(now, vim.cursor()), where);
            QVERIFY2(onBoundary(now, vim.anchor()), where);
            if (vim.mode() == VimText::Normal && vim.cursor() > 0) {
                const bool lineStart = multiline && now[vim.cursor() - 1] == '\n';
                const bool lineEnd = vim.cursor() == now.size() || (multiline && now[vim.cursor()] == '\n');
                QVERIFY2(!lineEnd || lineStart, where);
            }
            if (readOnly) {
                QCOMPARE(now, text);
                QVERIFY2(vim.mode() != VimText::Insert, where);
            }
            // Insert and command mode would swallow most of what follows.
            if (i % 8 == 7)
                press(vim, "<Esc><Esc>");
            if (now.size() > 5000 || (!readOnly && now.isEmpty() && random.bounded(5) == 0))
                vim.setText(text);
        }
    }

    void undoingAllAndRedoingAll() {
        const QStringList commands{"x", "dw", "dd", "cwX<Esc>", "ione<CR>two<Esc>", "A.<Esc>", "ox<Esc>",
                                   "Oy<Esc>", "yyp", "P", "J", "~", "rX", "vjd", "Vp", "viwcz<Esc>",
                                   "3ia<BS><BS>b<Esc>", ".", "u", "<C-r>", "j", "w", "$", "gg", "G", "di(",
                                   "ia<Left>b<Esc>", "S5<Esc>", "3J", "D"};
        const QString text = QString::fromUtf8("one (two) 👩‍👩‍👧é\r\n\n  four_five 🇵🇱🇩🇰\nend");
        QRandomGenerator random(20270101);
        for (int round = 0; round < 300; ++round) {
            VimText vim(true);
            vim.setText(text);
            QString keys;
            for (int i = random.bounded(1, 12); i > 0; --i)
                keys += commands[random.bounded(commands.size())];
            press(vim, keys);
            press(vim, "99<C-r>"); // where the keys ended in an undo
            const QString end = vim.text();
            press(vim, "99u");
            QVERIFY2(vim.text() == text, qPrintable(keys));
            press(vim, "99<C-r>");
            QVERIFY2(vim.text() == end, qPrintable(keys));
        }
    }
};

QTEST_GUILESS_MAIN(VimTextTests)
#include "tst_vimtext.moc"
