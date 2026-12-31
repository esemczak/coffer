#include "itemactions.h"

#include <algorithm>

#include "weblink.h"

ItemActions::ItemActions(VaultApi *api, Session *session, const Vault *vault, QObject *parent)
    : QObject(parent), m_session(session), m_item(api, vault) {
    connect(&m_item, &OpenItem::changed, this, &ItemActions::updateText);
}

QString ItemActions::oneLine(const QString &text) {
    constexpr int enough = 200;
    return VimField::shown(text.left(enough).simplified(), false);
}

void ItemActions::open(const QString &id) {
    m_item.open(id);
}

void ItemActions::forget() {
    closeText();
    cancelAsking();
    m_secretCopied.clear();
    m_item.clear();
    VimText::clearRegister();
    m_clipboard.clearNow();
}

// After the item was read again.
void ItemActions::updateText() {
    if (!m_textKey.isEmpty()) {
        const auto field = m_item.field(m_textKey);
        if (!field) {
            closeText();
        } else if (m_text) {
            const QString text = OpenItem::isCode(*field) ? m_item.code() : field->value;
            // A code is gone for a moment when the next is due.
            if (text != m_text->text() && !(OpenItem::isCode(*field) && text.isEmpty()))
                m_text->open(text, OpenItem::hasLines(*field), true);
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
    if (m_item.revealed())
        m_item.reveal(false);
    else
        withPassword([this] { m_item.reveal(true); });
}

// The text of a field

void ItemActions::enterText(const QString &key, const QString &keys, std::function<bool()> still) {
    const auto field = m_item.field(key);
    if (!field)
        return;
    if (!OpenItem::isSecret(*field)) {
        showText(field->key, keys);
        return;
    }
    withPassword([this, key, keys, still, code = OpenItem::isCode(*field)] {
        if (!code || !m_item.code().isEmpty()) {
            showText(key, keys);
            return;
        }
        // There is no text to enter before the code is here.
        say(tr("Asking bw for the code…"));
        m_item.requestCode([this, key, keys, still, id = m_item.id()](const QString &text) {
            if (m_item.id() != id || m_item.needsPassword() || !still())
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

// QML makes a VimField where `textKey` says, which comes back to attach().
void ItemActions::showText(const QString &key, const QString &keys) {
    emit takingKeyboard();
    m_item.peek(key);
    m_textKeys = keys;
    m_textKey = key;
    emit changed();
}

void ItemActions::attach(VimField *text) {
    const auto field = m_item.field(m_textKey);
    if (!field || !text)
        return;
    m_text = text;
    text->open(OpenItem::isCode(*field) ? m_item.code() : field->value, OpenItem::hasLines(*field), true);
    text->press(std::exchange(m_textKeys, {}));
    connect(text, &VimField::yanked, this, &ItemActions::copyPart);
    connect(text, &VimField::leaving, this, &ItemActions::closeText);
    connect(text, &VimField::passwordWanted, this, [this] { copyKind(ListKeys::CopyPassword); });
}

void ItemActions::closeText(int towards) {
    if (m_textKey.isEmpty())
        return;
    if (m_text)
        m_text->close();
    m_text = nullptr;
    m_textKey.clear();
    m_textKeys.clear();
    m_item.peek({});
    emit textLeft(towards);
    emit changed();
}

// Copying

QString ItemActions::passwordKey() const {
    const Item *const item = m_item.item();
    const QString key = !item ? QString() : item->type() == Item::Login ? "login.password"
                                          : item->type() == Item::Card  ? "card.number" : "";
    return m_item.field(key) ? key : QString();
}

void ItemActions::copyName(const QString &name, int pane, const QString &key) {
    deliver(tr("Name"), name, false, pane, key);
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

void ItemActions::copyField(const QString &key) {
    const auto field = m_item.field(key);
    if (!field)
        return;
    if (!OpenItem::isSecret(*field)) {
        deliver(field->label, field->value, false, ListKeys::Details, key);
        return;
    }
    withPassword([this, field = *field] {
        if (!OpenItem::isCode(field)) {
            deliver(field.label, field.value, true, ListKeys::Details, field.key);
            return;
        }
        say(tr("Asking bw for the code…"));
        m_item.requestCode([this, field, copies = ++m_copies](const QString &code) {
            if (m_copies != copies)
                return;
            if (code.isEmpty())
                refuse(tr("bw gave no one-time code for this item."));
            else
                deliver(field.label, code, true, ListKeys::Details, field.key);
        });
    });
}

void ItemActions::copyPart(const QString &text) {
    const auto field = m_item.field(m_textKey);
    if (!field)
        return;
    const bool whole = m_text && text == m_text->text();
    deliver(whole ? field->label : tr("Part of %1").arg(field->label), text, OpenItem::isSecret(*field),
            ListKeys::Details, {}); // the text flashes by itself
}

void ItemActions::deliver(const QString &name, const QString &text, bool secret, int pane, const QString &key) {
    ++m_copies;
    if (text.isEmpty()) {
        refuse(tr("There is nothing to copy."));
        return;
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
}

// Websites

// Where gx leads now. If nowhere it says why, and the address is empty.
QUrl ItemActions::website(const QString &key) {
    const QString notHttp = tr("Only http and https addresses can be opened.");
    const auto here = m_item.field(key);
    if (here && here->key.startsWith("login.uris.")) {
        const QUrl url = here->url ? webAddress(here->value) : QUrl();
        if (url.isEmpty())
            refuse(here->url ? notHttp : tr("This is a rule that matches addresses, not an address to open."));
        return url;
    }
    bool any = false;
    for (const Item::Field &field : m_item.fields()) {
        if (!field.key.startsWith("login.uris."))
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
    const QUrl url = website(here);
    if (url.isEmpty())
        return;
    const auto start = [this, url] { return m_opener && m_opener(url); };
    const QString failed = tr("The browser could not be started.");
    if (!copyPassword) {
        if (start())
            say(tr("Opening the website."));
        else
            refuse(failed);
        return;
    }
    withPassword([this, start, failed] {
        // First, as the clipboard is only ours while the window has the keyboard.
        const QString key = passwordKey();
        if (!key.isEmpty())
            copyField(key);
        if (!start())
            refuse(failed);
        else
            say(key.isEmpty() ? tr("This item has no password. Opening the website.")
                              : tr("Password copied, opening the website"));
    });
}

// The master password, for an item that wants it again

// Does it at once, or after the question if the item asks one.
void ItemActions::withPassword(std::function<void()> then) {
    if (!m_item.needsPassword()) {
        then();
        return;
    }
    emit takingKeyboard();
    ++m_question;
    m_checking = false;
    m_askMessage.clear();
    m_asked = std::move(then);
    emit changed();
}

void ItemActions::answer(const QString &password) {
    if (!asking() || m_checking || password.isEmpty())
        return;
    m_checking = true;
    m_askMessage.clear();
    emit changed();
    m_session->checkPassword(password, [self = QPointer<ItemActions>(this), question = m_question,
                                        id = m_item.id()](bool right) {
        if (!self || self->m_question != question || !self->asking())
            return;
        self->m_checking = false;
        if (self->m_item.id() != id) { // a sync took it away
            self->cancelAsking();
        } else if (right) {
            self->m_item.permit();
            const auto then = std::exchange(self->m_asked, {});
            then();
        } else {
            self->m_askMessage = tr("Wrong master password.");
        }
        emit self->changed();
    });
}

void ItemActions::cancelAsking() {
    ++m_question;
    m_asked = {};
    m_checking = false;
    m_askMessage.clear();
    emit changed();
}
