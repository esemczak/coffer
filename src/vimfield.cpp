#include "vimfield.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QInputMethod>
#include <QRandomGenerator>
#include <QTextBoundaryFinder>
#include <algorithm>
#include <utility>

namespace {

constexpr int halfPage = 10; // lines

bool isModifier(int key) {
    return (key >= Qt::Key_Shift && key <= Qt::Key_ScrollLock) || key == Qt::Key_AltGr
        || key == Qt::Key_Super_L || key == Qt::Key_Super_R;
}

// Held down, a key repeats only if all it does is move.
bool onlyMoves(int key, const QString &text) {
    if (text.size() == 1 && QStringView(u"hjklwbeWBE;,").contains(text[0]))
        return true;
    return key == Qt::Key_Left || key == Qt::Key_Right || key == Qt::Key_Up || key == Qt::Key_Down
        || key == Qt::Key_PageUp || key == Qt::Key_PageDown;
}

QString clipboardText() {
    return QGuiApplication::clipboard()->text();
}

// Tells one clipboard text from another without keeping it: it may be a secret.
size_t fingerprint(const QString &text) {
    static const size_t seed = size_t(QRandomGenerator::system()->generate64());
    return qHash(text, seed);
}

// Of the clipboard, when the register was last filled.
size_t seenWithRegister = 0;

// Before a p: what was copied elsewhere since the last y or d in a form goes
// first, as with nvim's clipboard=unnamedplus.
void takeNewerClipboard() {
    const QString text = clipboardText();
    if (text.isEmpty() || (!VimText::registerIsEmpty() && fingerprint(text) == seenWithRegister))
        return;
    VimText::setRegister(text);
    seenWithRegister = fingerprint(text);
}

} // namespace

// Ctrl+V, which Omarchy's Super+V sends too, and what terminals have for it.
bool VimField::pastes(int key, Qt::KeyboardModifiers modifiers) {
    modifiers &= ~Qt::KeyboardModifiers(Qt::KeypadModifier);
    return (key == Qt::Key_V && (modifiers == Qt::ControlModifier || modifiers == (Qt::ControlModifier | Qt::ShiftModifier)))
        || (key == Qt::Key_Insert && modifiers == Qt::ShiftModifier);
}

VimField::VimField(QQuickItem *parent) : QQuickItem(parent) {
    setFlag(ItemAcceptsInputMethod);
}

QString VimField::shown(const QString &text, bool multiline) {
    QString shown = text;
    if (multiline)
        shown.replace("\r\n", "\n");
    for (QChar &c : shown) {
        switch (c.unicode()) {
        case u'\n':
            if (multiline)
                break;
            [[fallthrough]];
        case u'\r':
        case QChar::ParagraphSeparator:
        case QChar::LineSeparator:
            c = u'↵';
            break;
        // The first is dropped by some fonts; the others mean something to a
        // text document.
        case 0:
        case 0xfdd0:
        case 0xfdd1:
        case QChar::ObjectReplacementCharacter:
            c = QChar::ReplacementCharacter;
            break;
        }
    }
    return shown;
}

void VimField::open(const QString &text, bool multiline, bool readOnly) {
    m_multiline = multiline;
    m_readOnly = readOnly;
    m_fresh = true;
    m_vim.emplace(multiline, readOnly);
    m_vim->setText(text);
    takeText();
    emit changed();
}

void VimField::close() {
    const bool unfinished = composing();
    m_vim.reset();
    m_lines.reset();
    m_shown.clear();
    m_preedit.clear();
    m_doubles.clear();
    emit changed();
    if (unfinished && hasActiveFocus())
        QGuiApplication::inputMethod()->reset(); // or it would end up in what has the keyboard next
}

// Brings what is made from the text up to date.
void VimField::takeText() {
    const QString text = m_vim->text();
    m_lines.emplace(text, m_multiline);
    m_shown = shown(text, m_multiline);
    m_doubles.clear();
    for (qsizetype at = 0; m_multiline && (at = text.indexOf("\r\n", at)) >= 0; at += 2)
        m_doubles << int(at);
    // It stands before the cursor, and has no place in the text yet.
    if (composing())
        m_shown.insert(toShown(m_vim->cursor()) - int(m_preedit.size()), shown(m_preedit, false));
}

int VimField::toShown(int position) const {
    const int shown = position - int(std::lower_bound(m_doubles.begin(), m_doubles.end(), position) - m_doubles.begin());
    return composing() && position >= m_vim->cursor() ? shown + int(m_preedit.size()) : shown;
}

int VimField::fromShown(int position) const {
    int before = 0;
    while (before < m_doubles.size() && m_doubles[before] - before < position)
        ++before;
    return position + before;
}

int VimField::cursorStart() const {
    return m_vim ? toShown(m_vim->cursor()) : 0;
}

int VimField::cursorEnd() const {
    if (!m_vim)
        return 0;
    const int at = m_vim->cursor();
    return toShown(m_lines->atLineEnd(at) ? at : m_lines->next(at));
}

std::pair<int, int> VimField::selection() const {
    const int mode = m_vim ? m_vim->mode() : VimText::Normal;
    if (mode != VimText::Visual && mode != VimText::VisualLine)
        return {cursorStart(), cursorStart()};
    int start = qMin(m_vim->cursor(), m_vim->anchor()), end = qMax(m_vim->cursor(), m_vim->anchor());
    if (mode == VimText::VisualLine) {
        start = m_lines->lineStart(start);
        end = m_lines->lineEnd(end);
    } else {
        end = m_lines->next(end);
    }
    return {toShown(start), toShown(end)};
}

QString VimField::mode() const {
    switch (m_vim ? m_vim->mode() : VimText::Normal) {
    case VimText::Insert:
        return "insert";
    case VimText::Visual:
        return "visual";
    case VimText::VisualLine:
        return "visualLine";
    case VimText::Command:
        return "command";
    default:
        return "normal";
    }
}

void VimField::pointAt(int position, bool select) {
    if (!m_vim)
        return;
    commitInput(); // it keeps its place, so the position stays right
    const auto mode = m_vim->mode();
    const bool selecting = mode == VimText::Visual || mode == VimText::VisualLine;
    if (select != selecting && mode != VimText::Insert)
        m_vim->press(select ? Qt::Key_V : Qt::Key_Escape, {}, select ? "v" : "");
    m_vim->setCursor(fromShown(qBound(0, position, int(m_shown.size()))));
    emit changed();
}

void VimField::press(const QString &keys) {
    QTextBoundaryFinder characters(QTextBoundaryFinder::Grapheme, keys);
    for (int from = 0, to = characters.toNextBoundary(); to >= 0 && m_vim; from = to, to = characters.toNextBoundary())
        keys[from] == pasteKey ? paste() : press(0, {}, keys.mid(from, to - from));
}

void VimField::keyPressEvent(QKeyEvent *event) {
    const auto held = event->modifiers() & ~(Qt::KeypadModifier | Qt::ShiftModifier);
    const bool scrolling = held == Qt::ControlModifier && (event->key() == Qt::Key_D || event->key() == Qt::Key_U);
    if (!m_vim) {
        event->ignore();
        return;
    }
    if (!isModifier(event->key()))
        commitInput();
    if (!event->isAutoRepeat())
        m_fresh = false;
    else if (m_fresh && m_vim->mode() == VimText::Insert)
        return; // it is of the key that led here
    if (!m_readOnly && event->key() == Qt::Key_C && event->modifiers() == (Qt::ControlModifier | Qt::ShiftModifier)) {
        copy();
        return;
    }
    if (!m_readOnly && pastes(event->key(), event->modifiers())) {
        if (!event->isAutoRepeat())
            paste();
        return;
    }
    if (event->isAutoRepeat() && m_vim->mode() != VimText::Insert && m_vim->mode() != VimText::Command
        && !scrolling && !onlyMoves(event->key(), event->text()))
        return;
    if (m_vim->mode() != VimText::Insert && m_vim->mode() != VimText::Command) {
        const bool down = event->key() == Qt::Key_PageDown || (scrolling && event->key() == Qt::Key_D);
        const bool up = event->key() == Qt::Key_PageUp || (scrolling && event->key() == Qt::Key_U);
        if (down || up) {
            press(event->key(), event->modifiers(), {}); // ends an unfinished command
            if (m_multiline)
                press(QString::number(halfPage) + (down ? 'j' : 'k'));
            return;
        }
    }
    press(event->key(), event->modifiers(), event->text());
}

// The selection, or the line the cursor is on.
void VimField::copy() {
    const auto [start, end] = selection();
    const int at = m_vim->cursor();
    const int from = end > start ? fromShown(start) : m_lines->lineStart(at);
    const int to = end > start ? fromShown(end) : m_lines->lineEnd(at);
    emit copying(m_vim->text().mid(from, to - from));
}

void VimField::paste() {
    m_vim->insertText(clipboardText());
    takeText();
    emit changed();
}

void VimField::inputMethodEvent(QInputMethodEvent *event) {
    const QString typed = event->commitString();
    if (m_vim && m_vim->mode() == VimText::Insert) {
        if (!typed.isEmpty())
            m_vim->insertText(typed);
        m_preedit = event->preeditString();
        takeText();
        emit changed();
    } else {
        press(typed);
    }
    event->accept();
}

void VimField::commitInput() {
    if (!composing())
        return;
    if (hasActiveFocus())
        QGuiApplication::inputMethod()->commit(); // comes back as an event
    if (!composing() || !m_vim)
        return;
    // Not every input method does that.
    m_vim->insertText(std::exchange(m_preedit, {}));
    takeText();
    emit changed();
    if (hasActiveFocus())
        QGuiApplication::inputMethod()->reset();
}

QVariant VimField::inputMethodQuery(Qt::InputMethodQuery query) const {
    // Nothing of the text: an input method might learn it.
    if (query == Qt::ImHints)
        return int(Qt::ImhSensitiveData | Qt::ImhNoPredictiveText | Qt::ImhNoAutoUppercase);
    return QQuickItem::inputMethodQuery(query);
}

void VimField::press(int key, Qt::KeyboardModifiers modifiers, const QString &text) {
    if (m_readOnly && text == "p" && m_vim->yanking()) {
        m_vim->press(Qt::Key_Escape, {}, {});
        emit changed();
        emit passwordWanted();
        return;
    }
    const bool typing = m_vim->mode() == VimText::Insert || m_vim->mode() == VimText::Command;
    if (!m_readOnly && !typing && (text == "p" || text == "P"))
        takeNewerClipboard();
    const int before = VimText::registerChanges();
    const VimText::Event event = m_vim->press(key, modifiers, text);
    if (VimText::registerChanges() != before)
        seenWithRegister = fingerprint(clipboardText());
    if (!m_readOnly)
        takeText();
    takeYank();
    emit changed();
    // Last: whoever hears it may close this.
    if (!m_readOnly && event != VimText::None && event != VimText::NextField && event != VimText::PrevField) {
        if (event != VimText::Unhandled || key == Qt::Key_Escape)
            emit asked(event);
        return;
    }
    switch (event) {
    case VimText::NextField:
        emit leaving(1);
        break;
    case VimText::PrevField:
        emit leaving(-1);
        break;
    case VimText::Close:
    case VimText::Discard:
        emit leaving(0);
        break;
    case VimText::Unhandled:
        if (key == Qt::Key_Escape)
            emit leaving(0);
        break;
    default:
        break;
    }
}

void VimField::takeYank() {
    const auto yank = m_vim->takeYank();
    if (!yank)
        return;
    // nvim leaves the cursor where the copied text starts, or somewhere in its
    // first line after copying whole lines.
    const QString text = m_vim->text();
    for (const int start : {m_vim->cursor(), m_lines->lineStart(m_vim->cursor())}) {
        if (QStringView(text).mid(start, yank->size()) == *yank) {
            emit flashed(toShown(start), toShown(start + int(yank->size())));
            break;
        }
    }
    emit yanked(*yank);
}
