#pragma once

#include <QCoreApplication>
#include <QList>
#include <QString>
#include <optional>

#include "vimmotion.h"

// nvim's normal, insert, visual and visual-line modes over one text, with no
// user interface. The text may be a secret: never log it.
//
// Locking has to empty every place that keeps text: setText({}) on each VimText
// (or destroying it) for its text, history and last command, clearRegister()
// for the register. And take each yank with takeYank() after the key that made
// it, or it waits here until the next one.
//
// Positions are QString indexes, always between characters as people see them.
// In normal mode j leaves the field from its last line, and k from its first.
// In a single-line text, a line break that came in with setText() is a
// character like any other.
class VimText {
    Q_DECLARE_TR_FUNCTIONS(VimText)

public:
    enum Mode { Normal, Insert, Visual, VisualLine, Command };
    // Unhandled: a key with no meaning here, such as Esc in normal mode with
    // nothing to cancel. A printing key is never Unhandled outside a shortcut,
    // so a mistyped command can't set off something elsewhere.
    enum Event { None, Save, Close, Discard, SaveAndClose, NextField, PrevField, Unhandled };

    explicit VimText(bool multiline, bool readOnly = false);

    // The text of the last y, once, for the caller to put on the system
    // clipboard. The break nvim adds after whole lines is left out, and so is one
    // that ends a selection within lines (v$y), so pasting submits no form.
    std::optional<QString> takeYank();

    // Starts over: normal mode, cursor at the start, nothing to undo or repeat.
    void setText(const QString &text);
    QString text() const { return m_text; }

    int cursor() const { return m_cursor; }
    // The other end of the selection; the cursor's place when there is none.
    int anchor() const { return m_mode == Visual || m_mode == VisualLine ? m_anchor : m_cursor; }
    Mode mode() const { return m_mode; }
    // Whether a y waits for its motion, with nothing typed after it.
    bool yanking() const { return m_operator == 'y' && m_prefix.isNull() && m_count == 0; }
    // `:` and what follows it in command mode; otherwise the message the last
    // key gave, if any.
    QString commandLine() const { return m_mode == Command ? ':' + m_command : m_message; }

    Event press(int key, Qt::KeyboardModifiers modifiers, const QString &text);
    // Pasted text: goes in at the cursor, or over the selection, in any mode.
    // Give what an input method types outside insert mode to press() instead.
    void insertText(const QString &text);
    void setCursor(int position);

    // The register is shared by every VimText, and never the system clipboard.
    static void clearRegister();
    // Puts a text from elsewhere into it, whole lines if it ends with a break.
    static void setRegister(const QString &text);
    static bool registerIsEmpty();
    static int registerChanges(); // how many there were, to tell a new one

private:
    struct Range {
        int start = 0;
        int end = 0; // past the last character, without a last line's break
        bool lines = false;
        bool shortened = false; // it reached the start of one more line
    };

    // A command that changes the text, with all that `.` needs to do it again.
    struct Change {
        QChar op;
        int count = 0; // 0 if none was typed
        QChar motion;  // for d, c and y; the operator itself for whole lines
        QString argument; // the object after i or a, or the character after r
        // For a selection: its size, to repeat it from the cursor.
        Mode selection = Normal;
        int lines = 0;
        int characters = 0; // in its last line
        // What insert mode did: deleted before and after, then typed.
        int erased = 0;
        int erasedAhead = 0;
        QString inserted;
    };

    struct Step {
        QString before;
        QString after;
        int cursor = 0;
    };

    Event character(const QString &typed);
    Event visualCharacter(QChar key);
    void afterPrefix(QChar prefix, const QString &typed);
    void enterCommand(QChar op, QChar motion = {}, const QString &argument = {});
    Event insertKey(int key, const QString &typed);
    Event commandKey(int key, const QString &typed);
    Event runCommand();
    Event save(Event event);

    int takeCount();
    void clearPending();
    void moveCursor(QChar key);
    void selectObject(QChar kind, const QString &object);
    void leaveVisual();
    bool visual() const { return m_mode == Visual || m_mode == VisualLine; }

    bool perform(Change change, bool again = false);
    bool apply(const Change &change);
    std::optional<Range> target(const Change &change);
    Range selected(const Change &change) const;
    void operate(const Change &change, Range range);
    bool put(const Change &change);
    bool putOver(const Change &change, const Range &range);
    bool join(int count);
    bool replace(const Change &change);
    void swapCase(Range range);

    void startInsert(const Change &change);
    void typeAgain(const Change &change);
    void type(const QString &text);
    void erase(bool ahead);
    void endInsert();
    void splitInsert();

    int fitting(int count, qsizetype length, qsizetype freed = 0);
    bool outgrew(const QString &before);
    void edit(int from, int to, const QString &text);
    void commit();
    void undo(bool redo);
    void settle(bool keepWanted = false);
    int onCharacter(int position) const;
    int toBoundary(int position) const;
    QString cleaned(QString text) const;
    QString copy(const Range &range) const;

    const bool m_multiline;
    const bool m_readOnly;
    QString m_text;
    VimLines m_lines;
    int m_cursor = 0;
    int m_anchor = 0;
    int m_wanted = 0; // the column j and k aim for
    Mode m_mode = Normal;
    QString m_command;
    QString m_message;
    std::optional<QString> m_yank;

    // What was typed of a command so far.
    int m_count = 0;
    int m_operatorCount = 0;
    QChar m_operator;
    QChar m_prefix; // f F t T r g, or i a before an object

    VimMotion::Find m_find;
    std::optional<Change> m_last;
    Change m_insert; // the one insert mode is part of

    std::optional<Step> m_open; // the change being made
    QList<Step> m_undo;
    QList<Step> m_redo;
};
