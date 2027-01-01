#pragma once

#include <QObject>
#include <QTimer>

#include "choicebox.h"
#include "conflict.h"
#include "editflow.h"
#include "editor.h"
#include "folderpicker.h"
#include "itemactions.h"
#include "listkeys.h"
#include "namebox.h"
#include "organiser.h"
#include "sealeddraft.h"
#include "session.h"
#include "settings.h"
#include "settingsbox.h"
#include "terminallog.h"
#include "vault.h"

// The main window's three panes: what they show, what has the keyboard, and
// what the keys and the mouse do; what is done with the open item is up to
// ItemActions. QML draws this and moves the keyboard where
// it says. Everything from the vault that a pane shows is held here, so
// clear() takes it out of the window too. At a lock only an unsaved draft
// stays, encrypted, until the next unlock.
class Browser : public QObject {
    Q_OBJECT
    Q_PROPERTY(RowModel *places READ places CONSTANT)
    Q_PROPERTY(RowModel *items READ items CONSTANT)
    Q_PROPERTY(OpenItem *item READ item CONSTANT)
    Q_PROPERTY(Clipboard *clipboard READ clipboard CONSTANT)
    Q_PROPERTY(TerminalLog *terminal READ terminal CONSTANT)
    Q_PROPERTY(Editor *editor READ editor CONSTANT) // the form, in place of the details while it is open
    // The panels over the panes, each with the keyboard while it is open. In
    // this order, if there are several.
    Q_PROPERTY(ChoiceBox *questions READ questions CONSTANT)
    Q_PROPERTY(Conflict *conflict READ conflict CONSTANT)
    Q_PROPERTY(NameBox *names READ names CONSTANT)
    Q_PROPERTY(FolderPicker *picker READ picker CONSTANT)
    Q_PROPERTY(SettingsBox *settingsBox READ settingsBox CONSTANT)
    // The window is neither hidden nor minimised. Set by QML.
    Q_PROPERTY(bool inSight READ inSight WRITE setInSight NOTIFY changed)
    // The folders have a place of their own and never cover the items. Set by QML.
    Q_PROPERTY(bool foldersBeside READ foldersBeside WRITE setFoldersBeside NOTIFY changed)

    // Where the keyboard is. An overlay goes before a search or a text, and
    // these before the pane.
    Q_PROPERTY(int pane READ pane NOTIFY changed) // 0 the folders, 1 the items, 2 the details
    Q_PROPERTY(bool searching READ searching NOTIFY changed) // in the pane's search line
    Q_PROPERTY(QString textKey READ textKey NOTIFY changed)  // in this field's text; empty for none
    Q_PROPERTY(bool asking READ asking NOTIFY changed)       // the panel for the master password
    Q_PROPERTY(bool helping READ helping NOTIFY changed)
    // In a pane, with no command begun: Q may close the window.
    Q_PROPERTY(bool idle READ idle NOTIFY changed)

    // The rows the cursors are on, -1 for none.
    Q_PROPERTY(int placeRow READ placeRow NOTIFY changed)
    Q_PROPERTY(int itemRow READ itemRow NOTIFY changed)
    Q_PROPERTY(int fieldRow READ fieldRow NOTIFY changed)

    // The rows of `places` that say what the list shows. The type is empty for any.
    Q_PROPERTY(QString openPlace READ openPlace NOTIFY changed)
    Q_PROPERTY(QString openType READ openType NOTIFY changed)
    Q_PROPERTY(QString heading READ heading NOTIFY changed)
    Q_PROPERTY(QString search READ search NOTIFY changed)
    Q_PROPERTY(bool wholeVault READ wholeVault NOTIFY changed) // where it searches
    Q_PROPERTY(QString folderSearch READ folderSearch NOTIFY changed)
    // Why a list is empty, or empty.
    Q_PROPERTY(QString placesNote READ placesNote NOTIFY changed)
    Q_PROPERTY(QString itemsNote READ itemsNote NOTIFY changed)

    Q_PROPERTY(QString pending READ pending NOTIFY changed) // the keys of a command begun
    // What they can become, for where the terminal is not; empty until it took long.
    Q_PROPERTY(QString pendingHelp READ pendingHelp NOTIFY changed)
    // What the last key did. Stays until the next.
    Q_PROPERTY(QString message READ message NOTIFY changed)
    Q_PROPERTY(bool refused READ refused NOTIFY changed) // it did nothing
    Q_PROPERTY(QString problem READ problem NOTIFY changed) // that lasts
    Q_PROPERTY(bool syncing READ syncing NOTIFY changed)
    Q_PROPERTY(QString doing READ doing NOTIFY changed) // what is being done to the vault, or empty
    Q_PROPERTY(bool canEdit READ canEdit NOTIFY changed) // the open item, now
    Q_PROPERTY(bool canMake READ canMake NOTIFY changed) // a new one, here
    Q_PROPERTY(QString secretCopied READ secretCopied NOTIFY changed) // the name of the last one
    Q_PROPERTY(bool askOver READ askOver NOTIFY changed) // the panel only says why it asks no more
    Q_PROPERTY(bool checking READ checking NOTIFY changed) // the master password
    Q_PROPERTY(QString askMessage READ askMessage NOTIFY changed)
    // For the screens before the vault: an unsaved draft waits for the unlock,
    // or was lost. Never what it is.
    Q_PROPERTY(bool keeping READ keeping NOTIFY changed)
    Q_PROPERTY(QString keptNote READ keptNote NOTIFY changed)

public:
    // All three must outlive this.
    Browser(VaultApi *api, Session *session, Settings *settings, QObject *parent = nullptr);

    // What opens a website. Without one nothing does, so no test can start a
    // browser by mistake.
    void setOpener(ItemActions::Opener opener) { m_actions.setOpener(std::move(opener)); }

    // Forgets all that came from the vault, a draft kept over a lock too, and
    // clears a secret from the clipboard: for quitting.
    Q_INVOKABLE void forget();

    // A key in the pane with the keyboard, which has `rows` rows in sight.
    Q_INVOKABLE void press(int key, int modifiers, const QString &text, bool repeated, int rows);
    // Drops a command begun: something else came in between.
    Q_INVOKABLE void interrupt();

    // The mouse. clicked() is told of every click, wherever it was.
    Q_INVOKABLE void clicked();
    Q_INVOKABLE void goTo(int pane);
    Q_INVOKABLE void clickPlace(int row);
    Q_INVOKABLE void clickItem(int row);
    Q_INVOKABLE void clickField(int row);
    Q_INVOKABLE void openText(int row);
    Q_INVOKABLE void reachField(int row); // the pane scrolled there by itself
    Q_INVOKABLE void copyRow(int row);
    Q_INVOKABLE void openSite(int row);
    Q_INVOKABLE void toggleSecrets();
    Q_INVOKABLE void help(bool shown);
    Q_INVOKABLE void editItem(); // as i does
    Q_INVOKABLE void newItem();  // as o does
    Q_INVOKABLE void openSettings();
    // Whether the window may close now. If not, closable() may follow.
    Q_INVOKABLE bool mayClose();

    // The search lines. startSearch() is also told when one took the keyboard
    // by itself.
    Q_INVOKABLE void startSearch(int pane, bool wholeVault);
    Q_INVOKABLE void setSearch(int pane, const QString &text);
    Q_INVOKABLE void endSearch();

    // From the text field QML makes for `textKey`.
    Q_INVOKABLE void attach(VimField *text) { m_actions.attach(text); }

    Q_INVOKABLE void answer(const QString &password) { m_actions.answer(password); }
    Q_INVOKABLE void cancelAsking() { m_actions.cancelAsking(); }

    Vault *vault() { return &m_vault; }
    RowModel *places() { return m_vault.sidebar(); }
    RowModel *items() { return m_vault.items(); }
    OpenItem *item() { return m_actions.item(); }
    Clipboard *clipboard() { return m_actions.clipboard(); }
    TerminalLog *terminal() { return &m_terminal; }
    Editor *editor() { return &m_editor; }
    ChoiceBox *questions() { return &m_questions; }
    Conflict *conflict() { return &m_conflict; }
    NameBox *names() { return &m_names; }
    FolderPicker *picker() { return &m_picker; }
    SettingsBox *settingsBox() { return &m_settingsBox; }
    SealedDraft *sealed() { return &m_sealed; }
    bool inSight() { return item()->inSight(); }
    void setInSight(bool inSight) { item()->setInSight(inSight); }
    bool foldersBeside() const { return m_foldersBeside; }
    void setFoldersBeside(bool beside);
    // The window has the keyboard again.
    Q_INVOKABLE void cameBack() { item()->lookAgain(); }
    int pane() const { return m_pane; }
    bool searching() const { return m_searching; }
    QString textKey() const { return m_actions.textKey(); }
    bool asking() const { return m_actions.asking(); }
    bool helping() const { return m_helping; }
    bool idle() const;
    int placeRow() const { return m_placeRow; }
    int itemRow() const { return m_itemRow; }
    int fieldRow() const { return m_fieldRow; }
    QString openPlace() const;
    QString openType() const;
    QString heading() const;
    QString search() const { return m_search; }
    bool wholeVault() const { return m_wholeVault; }
    QString folderSearch() const { return m_folderSearch; }
    QString placesNote() const;
    QString itemsNote() const;
    QString pending() const { return m_editor.isOpen() ? m_editor.pending() : m_pending; }
    QString pendingHelp() const { return m_pendingHelp; }
    void setHintWait(int ms) { m_hint.setInterval(ms); } // for tests
    QString message() const { return m_message; }
    bool refused() const { return m_refused; }
    QString problem() const;
    bool syncing() const { return m_syncing; }
    QString doing() const;
    bool canEdit();
    bool canMake();
    QString secretCopied() const { return m_actions.secretCopied(); }
    bool askOver() const { return m_actions.askOver(); }
    bool checking() const { return m_actions.checking(); }
    QString askMessage() const { return m_actions.askMessage(); }
    bool keeping() const { return m_sealed.waiting(); }
    QString keptNote() const;

signals:
    void changed();
    // A key went down in a pane, whatever it does.
    void keyPressed();
    // The cursor of a pane moved: bring it into view.
    void moved(int pane);
    // Scroll the details by so many half pages.
    void scrolled(int halfPages);
    // What was copied, for a flash: a row's key, in the pane it is in.
    void copied(int pane, const QString &key);
    // Nothing unsaved is in the way any more, after mayClose().
    void closable();
    // The vault is gone. Lists drop their rows now, not when they next draw:
    // a window out of sight may never do that.
    void forgotten();

private:
    // The unsaved draft over a lock
    void lock();
    void keepDraft();
    void bringBack();
    void followSession();
    bool canTell() const;
    QString draftProblem() const;
    bool waitsForDraft();
    bool formIsKept();

    bool toField(int row);
    void clear();
    void load();
    void sync();
    void refresh();
    void choosePane();

    void act(ListKeys::Action action, int count, int rows);
    void moveBy(int rows);
    void moveTo(int row);
    void nextHit(int count);
    void cancel();
    void showPlace(const QString &cursor, const Filter &filter);
    Filter filterOf(int row); // of the sidebar
    void enterPlace();
    void leaveInFolders(bool stay);
    void cursorToOpenPlace();
    QString foundPlace() const;
    void selectItem(int row);
    void setPane(int pane);
    void updateFields();
    QString fieldHere() const;
    void copyHere();
    void leaveSearch();
    void enterText(const QString &keys);

    // The form
    void startEditing();
    void startNew();
    void showForm();
    bool waitsForForm(std::function<void()> then);
    void openForm(std::shared_ptr<Draft> draft, const QString &field);
    void showSaved(const QString &id, bool isNew);

    // Items and folders as a whole
    void changeItem(ListKeys::Action action);
    void changeFolder(ListKeys::Action action);
    bool mayTouch(const QString &id); // the master password was given, if it asks for one
    void showItem(const QString &id);
    bool untouched() const; // since the command that has its answer now
    void showFolder(const QString &id);
    void leaveFolder();
    bool panelOpen() const;
    void closePanels();
    void closeWhenDone();
    QString howToAdd() const;

    void watchPending();
    void offerKeys();
    QString whatItDoes(ListKeys::Action action) const;

    void say(const QString &message);
    void refuse(const QString &message);
    void refuseEmpty();

    Session *const m_session;
    Settings *const m_settings;
    Vault m_vault;
    TerminalLog m_terminal;
    ItemActions m_actions;
    Editor m_editor;
    ChoiceBox m_questions;
    Conflict m_conflict;
    NameBox m_names;
    FolderPicker m_picker;
    SettingsBox m_settingsBox;
    EditFlow m_flow;
    SealedDraft m_sealed;
    Organiser m_organiser;
    ListKeys m_keys;

    int m_epoch = 0; // raised by clear()
    bool m_draftLost = false; // at the last lock, or as nobody was logged in any more
    bool m_problemSaid = false; // draftProblem(), since the unlock
    Session::State m_sessionWas = Session::Starting;
    bool m_unlocking = false;
    bool m_loaded = false, m_loading = false, m_failed = false;
    bool m_firstSync = false, m_syncing = false;
    int m_moves = 0;  // raised with each key and click for the panes
    int m_begun = -1; // what it was when the last command began that moves a cursor once it is done
    bool m_closing = false; // the window, once nothing runs

    int m_pane = ListKeys::Items;
    bool m_foldersBeside = false;
    bool m_touched = false; // a key or a click came since the unlock
    bool m_leftInFolders = false; // the keyboard is there, but nobody went or moved there by key
    int m_paneBefore = ListKeys::Items; // the form opened
    bool m_searching = false, m_helping = false;
    QString m_placeKey = "all", m_fieldKey;
    int m_placeRow = -1, m_itemRow = -1, m_fieldRow = -1;
    QString m_search, m_folderSearch;
    bool m_wholeVault = false;

    QString m_pending, m_message;
    QTimer m_hint; // since the last key of a command begun
    QString m_hinting; // pending(), when it started
    QString m_pendingHelp;
    bool m_refused = false;
    QString m_failure; // of something that ran for a while; stays until Esc
    QString m_folderAfter; // where the cursor goes if the folder it is on is deleted
    bool m_saidEmpty = false; // the message is about an empty list
};
