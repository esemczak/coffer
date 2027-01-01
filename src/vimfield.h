#pragma once

#include <QQuickItem>
#include <optional>

#include "vimtext.h"

// A VimText with the keyboard on it. QML draws `shownText` and the cursor; the
// positions given to it count in that text, which has as many characters as a
// TextEdit makes of it. The text itself stays exactly as it was stored.
class VimField : public QQuickItem {
    Q_OBJECT
    Q_PROPERTY(QString shownText READ shownText NOTIFY changed)
    // The character under the cursor; start and end are alike at a line's end.
    Q_PROPERTY(int cursorStart READ cursorStart NOTIFY changed)
    Q_PROPERTY(int cursorEnd READ cursorEnd NOTIFY changed)
    // Alike when nothing is selected.
    Q_PROPERTY(int selectionStart READ selectionStart NOTIFY changed)
    Q_PROPERTY(int selectionEnd READ selectionEnd NOTIFY changed)
    Q_PROPERTY(QString mode READ mode NOTIFY changed) // "normal", "insert", "visual", "visualLine" or "command"
    Q_PROPERTY(QString message READ message NOTIFY changed) // or the `:` command being typed

public:
    explicit VimField(QQuickItem *parent = nullptr);

    // The text as it can be shown: one character for each line break, and a
    // stand-in for each that would end up as none or as something else.
    static QString shown(const QString &text, bool multiline);

    void open(const QString &text, bool multiline, bool readOnly);
    void close(); // forgets the text
    void press(const QString &keys); // as if typed
    static constexpr char16_t pasteKey = 0x16; // in those: Ctrl+V
    static bool pastes(int key, Qt::KeyboardModifiers modifiers);
    // What an input method is still working on, which shows but isn't in text().
    bool composing() const { return !m_preedit.isEmpty(); }
    void commitInput(); // makes it part of the text
    QString text() const { return m_vim ? m_vim->text() : QString(); }

    // The mouse: puts the cursor there, or selects up to there.
    Q_INVOKABLE void pointAt(int position, bool select);

    QString shownText() const { return m_shown; }
    int cursorStart() const;
    int cursorEnd() const;
    int selectionStart() const { return selection().first; }
    int selectionEnd() const { return selection().second; }
    QString mode() const;
    QString message() const { return m_vim ? m_vim->commandLine() : QString(); }

    QVariant inputMethodQuery(Qt::InputMethodQuery query) const override;

signals:
    void changed();
    // For C++, which puts it on the clipboard: QML should not hold it.
    void yanked(const QString &text);
    void flashed(int start, int end); // where that is
    void passwordWanted(); // yp, in a text that can't be changed
    void leaving(int towards); // 1 to the next field, -1 to the previous, 0 to neither
    // Only from a text that can be changed, which never leaves by itself:
    // VimText's Save, Close, Discard or SaveAndClose, or Unhandled for an Esc
    // that had nothing to end.
    void asked(int event);
    void copying(const QString &text); // Ctrl+Shift+C, for the system clipboard

protected:
    void keyPressEvent(QKeyEvent *event) override;
    void inputMethodEvent(QInputMethodEvent *event) override;

private:
    void press(int key, Qt::KeyboardModifiers modifiers, const QString &text);
    void copy();
    void paste();
    void takeYank();
    void takeText();
    std::pair<int, int> selection() const;
    int toShown(int position) const;
    int fromShown(int position) const;

    std::optional<VimText> m_vim;
    std::optional<VimLines> m_lines;
    bool m_multiline = false;
    bool m_readOnly = true;
    bool m_fresh = true; // no key went down since open()
    QString m_shown;
    QString m_preedit;
    QList<int> m_doubles; // where each \r\n is, that shows as one character
};
