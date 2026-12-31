#include "itemactions.h"

#include <algorithm>

#include "weblink.h"

namespace {

bool isWebsite(const Item::Field &field) {
    return field.key.startsWith("login.uris.");
}

} // namespace

ItemActions::ItemActions(VaultApi *api, Session *session, const Vault *vault, TerminalLog *terminal, QObject *parent)
    : QObject(parent), m_session(session), m_vault(vault), m_terminal(terminal), m_item(api, vault) {
    connect(&m_item, &OpenItem::changed, this, &ItemActions::updateText);
}

QString ItemActions::oneLine(const QString &text) {
    constexpr int enough = 200;
    return VimField::shown(text.left(enough).simplified(), false);
}

void ItemActions::open(const QString &id) {
    // Before the item is read again: a text or a question must not come to
    // stand for another item or field, not even while this runs.
    if (id != m_item.id()) {
        if ((asking() && !(m_asked && m_asked->answered)) || !m_textKey.isEmpty()) {
            const QString why = tr("The item is no longer here.");
            dropText();
            endQuestion(why);
            refuse(why);
        }
    } else {
        if (!m_textKey.isEmpty() && (isAnother(m_textField) || (isSecret(m_textKey) && m_item.needsPassword()))) {
            closeText();
            refuse(tr("The item was changed, so its text was closed."));
        }
        if (m_asked && m_asked->field && isAnother(*m_asked->field, true)) {
            const QString why = tr("The item was changed. Try again.");
            endQuestion(why);
            refuse(why);
        }
    }
    m_item.open(id);
}

// Keys can be places in a list, such as a custom field's, where a sync may put
// something else. A new value alone is no other field; but all websites have the
// same label, so where it matters which one was meant the address counts too.
bool ItemActions::isAnother(const Item::Field &before, bool sameWebsite) const {
    const auto now = m_item.field(before.key);
    return !now || now->label != before.label || now->secret != before.secret
           || (sameWebsite && isWebsite(*now) && now->value != before.value);
}

bool ItemActions::isSecret(const QString &key) const {
    const auto field = m_item.field(key);
    return field && OpenItem::isSecret(*field);
}

// Whether something asked for with this item open may still be done. `asked`
// is whether the item had the question then: if so, it was answered.
bool ItemActions::stillAllowed(const QString &id, bool asked) {
    const Item *const now = m_vault->item(id);
    if (!now)
        refuse(tr("The item is no longer here."));
    else if (now->reprompt() && !asked)
        refuse(tr("The item was changed. Try again."));
    return now && (asked || !now->reprompt());
}

void ItemActions::forget() {
    closeText();
    cancelAsking();
    m_secretCopied.clear();
    m_item.clear();
    VimText::clearRegister();
    m_clipboard.clearNow();
}

// After the item was read again, or its code came or went. Only the value can
// be new: open() saw to the rest.
void ItemActions::updateText() {
    const auto field = m_item.field(m_textKey);
    if (field && m_text) {
        const bool code = OpenItem::isCode(*field);
        if (code && m_item.codeFailed()) {
            closeText(); // rather than leave the last one there
            refuse(tr("bw gave no one-time code for this item."));
            return;
        }
        const QString text = textOf(*field);
        if (text != m_text->text()) {
            // Until the next code is here there is none to read, and then the
            // cursor goes back to where it was.
            const bool gone = code && m_item.code().isEmpty();
            if (gone)
                m_codeCursor = m_text->cursorStart();
            m_text->open(text, OpenItem::hasLines(*field), true);
            if (code && !gone)
                m_text->pointAt(std::exchange(m_codeCursor, 0), false);
        }
    }
    emit changed();
}

void ItemActions::toggleSecrets() {
    const auto fields = m_item.fields();
    if (std::none_of(fields.begin(), fields.end(), OpenItem::isSecret)) {
        refuse(tr("Nothing is hidden here."));
        return;
    }
    const auto reveal = [this](bool shown) {
        m_item.reveal(shown);
        m_terminal->secretsTurned(shown);
    };
    if (m_item.revealed())
        reveal(false);
    else
        withPassword({}, [reveal] { reveal(true); });
}

// The text of a field

void ItemActions::enterText(const QString &key, const QString &keys, std::function<bool()> still) {
    if (!isSecret(key)) {
        showText(key, keys);
        return;
    }
    withPassword(key, [this, key, keys, still] {
        const auto field = m_item.field(key);
        if (!field || !OpenItem::isCode(*field) || !m_item.code().isEmpty()) {
            showText(key, keys);
            return;
        }
        // There is no text to enter before the code is here.
        say(tr("Asking bw for the code…"));
        m_item.requestCode([this, key, keys, still, id = m_item.id(), asked = m_item.item()->reprompt()](const QString &text) {
            if (!stillAllowed(id, asked) || m_item.id() != id || m_item.needsPassword() || !still())
                return;
            if (text.isEmpty()) {
                refuse(tr("bw gave no one-time code for this item."));
                return;
            }
            say({});
            m_item.takeCode(text);
            showText(key, keys);
        });
    });
}

QString ItemActions::textOf(const Item::Field &field) const {
    if (!OpenItem::isCode(field))
        return field.value;
    return m_item.code().isEmpty() ? QString("…") : m_item.code();
}

// QML makes a VimField where `textKey` says, which comes back to attach().
void ItemActions::showText(const QString &key, const QString &keys) {
    const auto field = m_item.field(key);
    if (!field)
        return;
    emit takingKeyboard();
    m_item.peek(key);
    m_textField = {field->key, field->label, {}, field->secret};
    m_textKeys = keys;
    m_textKey = key;
    emit changed();
}

void ItemActions::attach(VimField *text) {
    const auto field = m_item.field(m_textKey);
    if (!field || !text)
        return;
    m_text = text;
    text->open(textOf(*field), OpenItem::hasLines(*field), true);
    text->press(std::exchange(m_textKeys, {}));
    connect(text, &VimField::yanked, this, &ItemActions::copyPart);
    connect(text, &VimField::leaving, this, &ItemActions::closeText);
    connect(text, &VimField::passwordWanted, this, [this] { copyKind(ListKeys::CopyPassword); });
}

void ItemActions::closeText(int towards) {
    if (m_textKey.isEmpty())
        return;
    dropText();
    m_item.peek({});
    emit textLeft(towards);
    emit changed();
}

void ItemActions::dropText() {
    if (m_text)
        m_text->close();
    m_text = nullptr;
    m_textKey.clear();
    m_textKeys.clear();
    m_codeCursor = 0;
}

// Copying

QString ItemActions::passwordKey() const {
    const Item *const item = m_item.item();
    const QString key = !item ? QString() : item->type() == Item::Login ? "login.password"
                                          : item->type() == Item::Card  ? "card.number" : "";
    return m_item.field(key) ? key : QString();
}

void ItemActions::copyName(const QString &name, int pane, const QString &key) {
    if (deliver(tr("Name"), name, false, pane, key))
        m_terminal->rowCopied(key);
}

void ItemActions::copyKind(ListKeys::Action what) {
    if (!m_item.item()) {
        refuse(tr("There is nothing to copy."));
        return;
    }
    const auto copyIfThere = [this](const QString &key, const QString &otherwise) {
        if (m_item.field(key))
            copyField(key);
        else
            refuse(otherwise);
    };
    switch (what) {
    case ListKeys::CopyUser:
        copyIfThere(m_item.item()->type() == Item::Identity ? "identity.username" : "login.username",
                    tr("This item has no username."));
        break;
    case ListKeys::CopyCode:
        copyIfThere("login.totp", tr("This item has no one-time code."));
        break;
    case ListKeys::CopyNotes:
        copyIfThere("notes", tr("This item has no notes."));
        break;
    default:
        copyIfThere(passwordKey(), tr("This item has no password."));
    }
}

void ItemActions::copyFromForm(const QString &name, const QString &text, bool secret) {
    deliver(name, text, secret, ListKeys::Details, {});
}

void ItemActions::copyField(const QString &key) {
    if (isSecret(key))
        withPassword(key, [this, key] { copyNow(key); });
    else
        copyNow(key);
}

// Reads the field only now: a sync may have changed it during the question.
void ItemActions::copyNow(const QString &key) {
    const auto field = m_item.field(key);
    if (!field)
        return;
    if (!OpenItem::isCode(*field)) {
        if (deliver(field->label, field->value, OpenItem::isCopiedAsSecret(*field), ListKeys::Details, key))
            m_terminal->fieldCopied(m_item.id(), key, true, m_clipboard.secondsLeft());
        return;
    }
    say(tr("Asking bw for the code…"));
    m_item.requestCode([this, key, label = field->label, copies = ++m_copies, id = m_item.id(),
                        asked = m_item.item()->reprompt()](const QString &code) {
        if (m_copies != copies || !stillAllowed(id, asked))
            return;
        if (code.isEmpty())
            refuse(tr("bw gave no one-time code for this item."));
        else if (deliver(label, code, true, ListKeys::Details, key))
            m_terminal->fieldCopied(id, key, true, m_clipboard.secondsLeft());
    });
}

void ItemActions::copyPart(const QString &text) {
    const auto field = m_item.field(m_textKey);
    if (!field || (OpenItem::isSecret(*field) && m_item.needsPassword()))
        return;
    if (OpenItem::isCode(*field) && m_item.code().isEmpty()) { // only "…" is there
        VimText::clearRegister();
        refuse(tr("Asking bw for the code…"));
        return;
    }
    const bool whole = m_text && text == m_text->text();
    if (deliver(whole ? field->label : tr("Part of %1").arg(field->label), text,
                OpenItem::isCopiedAsSecret(*field), ListKeys::Details, {})) // the text flashes by itself
        m_terminal->fieldCopied(m_item.id(), m_textKey, whole, m_clipboard.secondsLeft());
}

bool ItemActions::deliver(const QString &name, const QString &text, bool secret, int pane, const QString &key) {
    ++m_copies;
    if (text.isEmpty()) {
        refuse(tr("There is nothing to copy."));
        return false;
    }
    if (secret) {
        m_secretCopied = oneLine(name);
        m_clipboard.copySecret(text);
    } else {
        m_clipboard.copyPlain(text);
    }
    say(tr("%1 copied").arg(oneLine(name)));
    if (!key.isEmpty())
        emit copied(pane, key);
    return true;
}

// Websites

// Where gx leads now. If nowhere it says why, and the address is empty.
QUrl ItemActions::website(const QString &key) {
    const QString notHttp = tr("Only http and https addresses can be opened.");
    const auto here = m_item.field(key);
    if (here && isWebsite(*here)) {
        const QUrl url = here->url ? webAddress(here->value) : QUrl();
        if (url.isEmpty())
            refuse(here->url ? notHttp : tr("This is a rule that matches addresses, not an address to open."));
        return url;
    }
    bool any = false;
    for (const Item::Field &field : m_item.fields()) {
        if (!isWebsite(field))
            continue;
        any = true;
        const QUrl url = field.url ? webAddress(field.value) : QUrl();
        if (!url.isEmpty())
            return url;
    }
    refuse(any ? notHttp : tr("This item has no website."));
    return {};
}

void ItemActions::openWebsite(const QString &here, bool copyPassword) {
    if (website(here).isEmpty())
        return;
    if (!copyPassword) {
        if (start(website(here))) {
            say(tr("Opening the website."));
            m_terminal->siteOpened(m_item.id());
        } else {
            refuse(tr("The browser could not be started."));
        }
        return;
    }
    withPassword(here, [this, here] {
        const QUrl url = website(here); // a sync may have changed it
        if (url.isEmpty())
            return;
        // First, as the clipboard is only ours while the window has the keyboard.
        const QString key = passwordKey();
        if (!key.isEmpty())
            copyNow(key);
        if (!start(url)) {
            refuse(key.isEmpty() ? tr("The browser could not be started.")
                                 : tr("Password copied, but the browser could not be started."));
            return;
        }
        m_terminal->siteOpened(m_item.id());
        say(key.isEmpty() ? tr("This item has no password. Opening the website.")
                          : tr("Password copied, opening the website"));
    });
}

// The master password, for an item that wants it again

// Does it at once, or after the question if the item asks one. `key` is the
// field it is about, or empty for none in particular.
void ItemActions::withPassword(const QString &key, std::function<void()> then) {
    if (!m_item.needsPassword()) {
        then();
        return;
    }
    emit takingKeyboard();
    cancelAsking();
    m_asked = Question{m_item.id(), m_item.field(key), std::move(then)};
    emit changed();
}

void ItemActions::askPassword(const QString &id, std::function<void(bool)> answered) {
    emit takingKeyboard();
    cancelAsking();
    m_asked = Question{id, std::nullopt, {}, std::move(answered)};
    emit changed();
}

void ItemActions::answer(const QString &password) {
    if (!m_asked || m_checking || password.isEmpty())
        return;
    m_checking = true;
    m_askMessage.clear();
    emit changed();
    m_session->checkPassword(password, [self = QPointer<ItemActions>(this), question = m_question](Session::Check check) {
        if (!self || self->m_question != question)
            return;
        self->m_checking = false;
        const auto answered = self->m_asked->answered;
        const bool here = self->m_item.id() == self->m_asked->item;
        if (!here && !answered) {
            self->cancelAsking();
        } else if (check == Session::Right) {
            if (here)
                self->m_item.permit();
            const auto then = self->m_asked->then;
            self->m_asked->answered = {}; // it is told below, not that it was cancelled
            self->cancelAsking();
            answered ? answered(true) : then();
        } else {
            if (check == Session::Wrong)
                self->m_terminal->denied();
            self->m_askMessage = check == Session::Wrong ? tr("Wrong master password.")
                                                         : tr("bw did not answer. Try again.");
        }
        emit self->changed();
    });
}

void ItemActions::cancelAsking() {
    ++m_question;
    const auto answered = m_asked ? m_asked->answered : nullptr;
    m_asked.reset();
    m_askOver = m_checking = false;
    m_askMessage.clear();
    emit changed();
    if (answered)
        answered(false);
}

// Leaves the panel there with only the reason: somebody may be typing the
// password, and the rest of it must not go to the panes as commands.
void ItemActions::endQuestion(const QString &why) {
    if (!m_asked)
        return;
    ++m_question;
    m_asked.reset();
    m_checking = false;
    m_askOver = true;
    m_askMessage = why;
    emit changed();
}
