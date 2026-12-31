#pragma once

#include <QObject>
#include <QPointer>
#include <functional>
#include <optional>

#include "clipboard.h"
#include "listkeys.h"
#include "openitem.h"
#include "session.h"
#include "terminallog.h"
#include "vault.h"
#include "vimfield.h"

// What can be done with the open item: showing its secrets, the text of one
// field, copying, its website, and the master password asked for first where
// the item wants it. Which item and which field is the Browser's to say.
class ItemActions : public QObject {
    Q_OBJECT

public:
    using Opener = std::function<bool(const QUrl &)>;

    // All four must outlive this.
    ItemActions(VaultApi *api, Session *session, const Vault *vault, TerminalLog *terminal, QObject *parent = nullptr);

    void setOpener(Opener opener) { m_opener = std::move(opener); }

    OpenItem *item() { return &m_item; }
    Clipboard *clipboard() { return &m_clipboard; }

    // The one way another item is opened, or the same one read again after the
    // vault changed; empty for none. A text or a question that was about
    // something that is gone or different now ends here.
    void open(const QString &id);
    void forget();

    void toggleSecrets();

    // The text of a field. A one-time code comes later, and is only entered if
    // `still` is true then.
    void enterText(const QString &key, const QString &keys, std::function<bool()> still);
    void attach(VimField *text);
    void closeText(int towards = 0);
    QString textKey() const { return m_textKey; }

    void copyName(const QString &name, int pane, const QString &key); // of what is on a list
    void copyField(const QString &key);
    void copyKind(ListKeys::Action what);
    void copyFromForm(const QString &name, const QString &text, bool secret); // the log hears nothing of it
    QString secretCopied() const { return m_secretCopied; }

    // From `here`, a field's key, or empty if the keyboard is on none.
    void openWebsite(const QString &here, bool copyPassword);

    // Does it at once, or after the question if the open item still asks one.
    void afterPassword(std::function<void()> then) { withPassword({}, std::move(then)); }

    // Always asks, and not about the open item: for another version of `id`, or
    // for an item in a form. Tells once whether the right one was given.
    void askPassword(const QString &id, std::function<void(bool)> answered);

    // The panel for the master password is there: with a question or, once that
    // is over, with why, until somebody closes it.
    bool asking() const { return m_asked || m_askOver; }
    bool askOver() const { return m_askOver; }
    bool checking() const { return m_checking; }
    QString askMessage() const { return m_askMessage; }
    void answer(const QString &password);
    void cancelAsking();

    // Good for one line of text, whatever a name in the vault holds.
    static QString oneLine(const QString &text);

signals:
    void changed();
    void said(const QString &message, bool refused);
    void copied(int pane, const QString &key);
    void takingKeyboard(); // a text or the question is about to
    void textLeft(int towards);

private:
    struct Question {
        QString item;
        std::optional<Item::Field> field;
        std::function<void()> then; // what the master password is wanted for
        std::function<void(bool)> answered = {}; // in place of `then`, from askPassword()
    };

    bool isAnother(const Item::Field &before, bool sameWebsite = false) const;
    bool isSecret(const QString &key) const;
    bool stillAllowed(const QString &id, bool asked);
    void updateText();
    QString textOf(const Item::Field &field) const;
    void showText(const QString &key, const QString &keys);
    void dropText();
    void copyNow(const QString &key);
    void copyPart(const QString &text);
    bool deliver(const QString &name, const QString &text, bool secret, int pane, const QString &key);
    QString passwordKey() const;
    QUrl website(const QString &here);
    bool start(const QUrl &url) const { return m_opener && m_opener(url); }
    void endQuestion(const QString &why);
    void withPassword(const QString &key, std::function<void()> then);

    void say(const QString &message) { emit said(message, false); }
    void refuse(const QString &message) { emit said(message, true); }

    Session *const m_session;
    const Vault *const m_vault;
    TerminalLog *const m_terminal; // is told of names only
    OpenItem m_item;
    Clipboard m_clipboard;
    Opener m_opener;

    QString m_textKey, m_textKeys;
    Item::Field m_textField; // as it was when its text was opened, without the value
    QPointer<VimField> m_text;
    int m_codeCursor = 0; // in a one-time code, for the next one

    std::optional<Question> m_asked;
    int m_question = 0; // raised when one is asked or ends, so a late answer finds none
    bool m_askOver = false;
    bool m_checking = false;
    QString m_askMessage;

    int m_copies = 0; // so an answer that comes late never undoes a newer copy
    QString m_secretCopied;
};
