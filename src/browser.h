#pragma once

#include <QObject>
#include <QPointer>
#include <functional>

#include "clipboard.h"
#include "listkeys.h"
#include "openitem.h"
#include "session.h"
#include "settings.h"
#include "vault.h"
#include "vimfield.h"

// The main window's three panes: what they show, what has the keyboard, and
// what the keys and the mouse do. QML draws this and moves the keyboard where
// it says. Everything from the vault that a pane shows is held here, so
// forget() takes it out of the window too.
class Browser : public QObject {
    Q_OBJECT
    Q_PROPERTY(RowModel *places READ places CONSTANT)
    Q_PROPERTY(RowModel *items READ items CONSTANT)
    Q_PROPERTY(OpenItem *item READ item CONSTANT)
    Q_PROPERTY(Clipboard *clipboard READ clipboard CONSTANT)

    // Where the keyboard is. An overlay goes before a search or a text, and
    // these before the pane.
    Q_PROPERTY(int pane READ pane NOTIFY changed) // 0 the folders, 1 the items, 2 the details
    Q_PROPERTY(bool searching READ searching NOTIFY changed) // in the pane's search line
    Q_PROPERTY(QString textKey READ textKey NOTIFY changed)  // in this field's text; empty for none
    Q_PROPERTY(bool asking READ asking NOTIFY changed)       // for the master password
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
    // What the last key did. Stays until the next.
    Q_PROPERTY(QString message READ message NOTIFY changed)
    Q_PROPERTY(bool refused READ refused NOTIFY changed) // it did nothing
    Q_PROPERTY(QString problem READ problem NOTIFY changed) // that lasts
    Q_PROPERTY(bool syncing READ syncing NOTIFY changed)
    Q_PROPERTY(QString secretCopied READ secretCopied NOTIFY changed) // the name of the last one
    Q_PROPERTY(bool checking READ checking NOTIFY changed) // the master password
    Q_PROPERTY(QString askMessage READ askMessage NOTIFY changed)

public:
    using Opener = std::function<bool(const QUrl &)>;

    // All three must outlive this.
    Browser(VaultApi *api, Session *session, Settings *settings, QObject *parent = nullptr);

    // What opens a website. Without one nothing does, so no test can start a
    // browser by mistake.
    void setOpener(Opener opener) { m_opener = std::move(opener); }

    // Forgets all that came from the vault, and clears a secret from the
    // clipboard: for locking and quitting.
    Q_INVOKABLE void forget();

    // A key in the pane with the keyboard, which has `rows` rows in sight.
    Q_INVOKABLE void press(int key, int modifiers, const QString &text, bool repeated, int rows);
    // Drops a command begun: something else came in between.
    Q_INVOKABLE void interrupt();

    // The mouse.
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

    // The search lines. startSearch() is also told when one took the keyboard
    // by itself.
    Q_INVOKABLE void startSearch(int pane, bool wholeVault);
    Q_INVOKABLE void setSearch(int pane, const QString &text);
    Q_INVOKABLE void endSearch();

    // From the text field QML makes for `textKey`.
    Q_INVOKABLE void attach(VimField *text);

    Q_INVOKABLE void answer(const QString &password);
    Q_INVOKABLE void cancelAsking();

    Vault *vault() { return &m_vault; }
    RowModel *places() { return m_vault.sidebar(); }
    RowModel *items() { return m_vault.items(); }
    OpenItem *item() { return &m_item; }
    Clipboard *clipboard() { return &m_clipboard; }
    int pane() const { return m_pane; }
    bool searching() const { return m_searching; }
    QString textKey() const { return m_textKey; }
    bool asking() const { return bool(m_asked); }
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
    QString pending() const { return m_pending; }
    QString message() const { return m_message; }
    bool refused() const { return m_refused; }
    QString problem() const;
    bool syncing() const { return m_syncing; }
    QString secretCopied() const { return m_secretCopied; }
    bool checking() const { return m_checking; }
    QString askMessage() const { return m_askMessage; }

signals:
    void changed();
    // The cursor of a pane moved: bring it into view.
    void moved(int pane);
    // Scroll the details by so many half pages.
    void scrolled(int halfPages);
    // What was copied, for a flash: a row's key, in the pane it is in.
    void copied(int pane, const QString &key);
    // The vault is gone. Lists drop their rows now, not when they next draw:
    // a window out of sight may never do that.
    void forgotten();

private:
    void load();
    void sync();
    void refresh();

    void act(ListKeys::Action action, int count, int rows);
    void moveBy(int rows);
    void moveTo(int row);
    void nextHit(int count);
    void cancel();
    void openPlaceRow();
    void selectItem(int row);
    void setPane(int pane);
    void closeText(int towards = 0);
    void enterText(const QString &keys);
    void showText(const QString &key, const QString &keys);
    void updateText();

    void copyHere();
    void copyField(const QString &key);
    void copyKind(ListKeys::Action what);
    void copyPart(const QString &text);
    void deliver(const QString &name, const QString &text, bool secret, int pane, const QString &key);
    QString passwordKey() const;

    QUrl website();
    void openWebsite(bool copyPassword);
    void withPassword(std::function<void()> then);

    void say(const QString &message);
    void refuse(const QString &message);

    Session *const m_session;
    Settings *const m_settings;
    Vault m_vault;
    OpenItem m_item;
    Clipboard m_clipboard;
    ListKeys m_keys;
    Opener m_opener;

    int m_epoch = 0; // raised by forget()
    bool m_loaded = false, m_loading = false, m_failed = false;
    bool m_firstSync = false, m_syncing = false, m_offline = false;

    int m_pane = ListKeys::Items;
    bool m_searching = false, m_helping = false;
    QString m_placeKey = "all", m_fieldKey;
    int m_placeRow = -1, m_itemRow = -1, m_fieldRow = -1;
    QString m_search, m_folderSearch;
    bool m_wholeVault = false;

    QString m_textKey, m_textKeys;
    QPointer<VimField> m_text;

    std::function<void()> m_asked; // what the master password is wanted for
    int m_question = 0;
    bool m_checking = false;
    QString m_askMessage;

    int m_copies = 0; // so an answer that comes late never undoes a newer copy
    QString m_pending, m_message, m_secretCopied;
    bool m_refused = false;
};
