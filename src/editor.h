#pragma once

#include <QJsonArray>
#include <QObject>
#include <QPointer>
#include <functional>
#include <memory>

#include "choicebox.h"
#include "draft.h"
#include "generator.h"
#include "listkeys.h"
#include "models.h"
#include "vimfield.h"

// The form in which one item is edited or made. It holds the only draft there
// is, and all that the form does; QML draws it and gives it the keys. Whether
// an item may be edited at all, and asking for the master password first, is up
// to the caller.
//
// The draft is its own: whatever a sync does to the vault, the form goes on
// with the item it was opened with.
class Editor : public QObject {
    Q_OBJECT
    // Roles: key (the draft's path, or what an action does), label, value (what
    // to draw), kind, hidden (a secret shown as dots), secret, removable (its
    // row has a button to remove the website or custom field), first (of a group).
    // Kinds: "line" and "text" are typed in, "choice" is one of several,
    // "switch" is on or off, "action" does something.
    Q_PROPERTY(RowModel *rows READ rows CONSTANT)
    Q_PROPERTY(ChoiceBox *choices READ choices CONSTANT) // also asks before leaving
    Q_PROPERTY(Generator *generator READ generator CONSTANT)

    Q_PROPERTY(bool open READ isOpen NOTIFY changed)
    Q_PROPERTY(QString heading READ heading NOTIFY changed)
    Q_PROPERTY(bool dirty READ dirty NOTIFY changed)
    Q_PROPERTY(bool saving READ saving NOTIFY changed) // the form only scrolls
    Q_PROPERTY(QString problem READ problem NOTIFY changed) // why it was not saved
    Q_PROPERTY(bool revealed READ revealed NOTIFY changed) // all secrets

    // Where the keyboard is.
    Q_PROPERTY(QString current READ current NOTIFY changed) // the row's key
    Q_PROPERTY(bool typing READ typing NOTIFY changed)      // in the row's text: QML makes one for attach()
    // On a row without a text, for the bottom bar, as VimField has them.
    Q_PROPERTY(QString mode READ mode NOTIFY changed)
    Q_PROPERTY(QString message READ message NOTIFY changed)
    Q_PROPERTY(QString hint READ hint NOTIFY changed) // the keys that do something here

public:
    using Then = std::function<void()>;
    // Saves the draft and says once whether that worked, with a sentence to
    // show, which may be empty. The draft can go at any time before that, as
    // when the vault is locked: hold it with a QPointer. It may be rebased, but
    // must not be touched once this was told that it is saved. If it is dirty
    // even so, not all of it was, and the form says so and stays.
    using Saver = std::function<void(Draft *, std::function<void(bool saved, QString message)>)>;
    // Lets somebody choose a folder: the row's label, the folder's id now, and
    // what gets the new one, which may be empty for none.
    using FolderPicker = std::function<void(const QString &, const QString &, std::function<void(const QString &)>)>;
    // Every folder's id and whole name, in order.
    using Folders = std::function<QList<std::pair<QString, QString>>()>;

    // `api` must outlive this. It is only asked for passwords.
    explicit Editor(VaultApi *api, QObject *parent = nullptr);

    void setSaver(Saver saver) { m_saver = std::move(saver); }
    void setFolders(Folders folders) { m_folders = std::move(folders); }

    void setFolderPicker(FolderPicker picker) { m_folderPicker = std::move(picker); }

    // Why this item can't be edited here, or empty.
    static QString whyNot(const Item &item);

    // Neither does anything while a form is open. `field` is the Item::Field to
    // start on, or empty.
    void edit(std::shared_ptr<Draft> draft, const QString &field);
    // Asks for the type if it is 0.
    void create(int type, const QString &folderId);
    // Runs `then` once the form is closed: now if nothing is unsaved, or after
    // the question or the save. Never, if the form stays. Several run in turn,
    // such as the two of a double click.
    void leave(Then then);
    // The draft was rebased, other than during a save: its rows are others now.
    void rebased();
    // The form as it has to come back after a lock, readable: the draft, the
    // row, the cursor's place in its text, and what is known of each row. A
    // save under way must be over, or it counts as failed.
    QJsonObject store();
    // Opens that form again, in normal mode and with the secrets hidden. Null
    // if a form is open, or this isn't one.
    Draft *restore(const QJsonObject &stored);
    // The vault was read, so there may be other folders.
    void updateFolders();
    // Shown until something is changed or saved.
    void setProblem(const QString &problem);
    // Without asking, for locking and quitting.
    void forget();

    // A key on a row without a text.
    Q_INVOKABLE void press(int key, int modifiers, const QString &text, bool repeated);
    Q_INVOKABLE void attach(VimField *text);

    // The mouse.
    Q_INVOKABLE void click(const QString &key);
    Q_INVOKABLE void remove(const QString &key); // the website or custom field of this row
    Q_INVOKABLE void toggleSecrets();
    Q_INVOKABLE void save() { save(false); }
    Q_INVOKABLE void leave() { leave({}); }

    RowModel *rows() { return &m_model; }
    ChoiceBox *choices() { return &m_choices; }
    Generator *generator() { return &m_generator; }
    const Draft *draft() const { return m_draft.get(); }
    bool isOpen() const { return bool(m_draft); }
    // It or a question of its own has the keyboard.
    bool busy() const { return isOpen() || m_choices.isOpen(); }
    QString heading() const;
    bool dirty() const { return m_draft && (m_draft->dirty() || (m_text && m_text->composing())); }
    bool saving() const { return m_saving; }
    QString problem() const { return m_problem; }
    bool revealed() const { return m_revealed; }
    QString current() const { return m_current; }
    bool typing() const;
    QString mode() const { return m_commands.mode() == VimText::Command ? "command" : "normal"; }
    QString message() const { return m_commands.commandLine(); }
    QString pending() const { return m_pending; }
    QList<ListKeys::Option> options() const { return m_keys.options(ListKeys::Details, false); } // for its next key
    QString hint() const;

signals:
    void changed();
    void openChanged();
    void moved(); // to another row: bring it into view
    void scrolled(int halfPages);
    void said(const QString &message, bool refused);
    void copying(const QString &name, const QString &text, bool secret); // to the system clipboard

private:
    struct Row {
        QString key, label, kind;
        QString list = {}; // and the row in it, for a website or custom field
        int index = -1;
        bool secret = false;
        bool first = false;
    };
    struct Option {
        QVariant value;
        QString name;
    };
    // What the form remembers of a custom field.
    struct Custom {
        bool secret = false; // it is or was a hidden one
        QVariant link;       // what it was linked to, before it became another kind
    };

    void open(std::shared_ptr<Draft> draft, const QString &path, const QJsonObject &stored = {});
    void close();
    void closeAndGoOn(); // with what waited for that
    void update();
    QList<Row> layout() const;
    bool exists(const QString &path) const;
    const Row *find(const QString &key) const;
    bool isHidden(const Row &row) const;
    QString drawn(const Row &row) const;
    QList<Option> options(const QString &path) const;
    int optionOf(const QString &path, const QList<Option> &options) const;

    void goTo(QString key, bool fromBelow = false); // to the last line of its text, then // by value: the rows it may come from change
    void startOn(QString key, bool keepPlace = false);
    void endCommand();
    void commitInput();
    void moveBy(int rows);
    void activate();
    void reveal(const QString &keys);
    void change(int by);
    void set(const QString &path, const QVariant &value);
    void choose(const QString &path, const Option &option);
    void add(const QString &list);
    void ask(int event);
    void save(bool close);
    void saved(bool worked, const QString &message, bool merged);
    void showSaved();
    QJsonArray sitesNow() const;
    QString revision() const; // of the draft
    void startRows();
    bool addSite();
    void leaveOutEmptySites();
    void putBackEmptySites();
    void takeText();
    void dropText();
    void startLists();

    void say(const QString &message) { emit said(message, false); }
    void refuse(const QString &message) { emit said(message, true); }

    Saver m_saver;
    Folders m_folders;
    FolderPicker m_folderPicker;
    ChoiceBox m_choices;
    Generator m_generator;
    RowModel m_model;

    std::shared_ptr<Draft> m_draft; // the only one who keeps it
    int m_type = 0;
    bool m_reprompt = false;
    QList<std::pair<QString, QString>> m_folderNames;
    QList<Row> m_rows;
    QList<Custom> m_custom; // one for each row of "fields"
    QList<bool> m_added;    // for each website, whether it was added here
    QJsonArray m_ownSites;  // the item's websites when it was opened or merged
    QList<int> m_leftOut;   // rows of websites that are not in the draft while it is saved
    QString m_savedFrom;    // the revision the draft had when that save began
    int m_form = 0; // raised when one opens or closes, so a late answer finds none

    QString m_current;
    bool m_revealed = false;
    bool m_entered = false; // the current row's secret is shown, to be typed in
    QPointer<VimField> m_text;
    QString m_textKeys;    // for the next text, once it is there
    int m_textPlace = -1; // and where its cursor goes, if anywhere

    ListKeys m_keys;
    VimText m_commands{false}; // `:` on a row without a text
    QString m_pending;

    bool m_saving = false;
    bool m_closing = false; // once that save is done
    bool m_leaving = false; // the question before leaving is there
    QList<Then> m_after;    // for when the form is closed
    QString m_problem;
};
