#pragma once

#include <QElapsedTimer>
#include <QHash>
#include <QSet>
#include <functional>
#include <memory>

#include "item.h"
#include "models.h"
#include "vaultapi.h"

class VaultChanges;

// Which items the list shows. A place and a type work together.
struct Filter {
    Q_GADGET
    Q_PROPERTY(Place place MEMBER place)
    Q_PROPERTY(QString folderId MEMBER folderId)
    Q_PROPERTY(int type MEMBER type)

public:
    // Only Archive and Trash show what is archived or in the trash.
    enum Place { All, Favourites, Folder, NoFolder, Archive, Trash };
    Q_ENUM(Place)

    Place place = All;
    QString folderId = {}; // for Folder
    int type = 0;          // an Item::Type, or 0 for any

    friend bool operator==(const Filter &a, const Filter &b) {
        return a.place == b.place && a.folderId == b.folderId && a.type == b.type;
    }
    friend bool operator!=(const Filter &a, const Filter &b) { return !(a == b); }
};

// The unlocked vault's contents: loads them, filters and searches them, and
// changes them through changes().
// Nothing here is ever logged.
class Vault : public QObject {
    Q_OBJECT

public:
    using Done = std::function<void(bool)>;

    // `api` must outlive this.
    explicit Vault(VaultApi *api, QObject *parent = nullptr);
    ~Vault() override;

    // Replaces the contents, or on any failure keeps them and reports false.
    // `done` is not called if this object goes first.
    void load(Done done);
    // Has `bw` fetch the changes from the server, then loads them.
    void sync(Done done);
    // Forgets everything, for locking. A load under way comes to nothing, and
    // so does a change: see VaultChanges.
    void clear();
    // It has been read since the last clear.
    bool loaded() const { return m_loaded > m_cleared; }

    VaultChanges *changes() { return m_changes.get(); }
    const VaultChanges *changes() const { return m_changes.get(); }
    // The last sync failed. Then nothing can be changed. Known from the syncs
    // made here; Session makes one of its own.
    bool offline() const { return m_offline; }
    void setOffline(bool offline);
    // The account's login was revoked or has expired: `bw` has forgotten it,
    // and only a new login helps. Asked of `bw` whenever something fails.
    bool loginEnded() const { return m_loginEnded; }
    // What to say of that. After several failed syncs, that it may be so.
    QString loginNote() const;
    // For tests: how long `bw` may still give the old contents after a change.
    void setSettleTime(int ms) { m_settleMs = ms; }

    Filter filter() const { return m_filter; }
    void setFilter(Filter filter);
    // Shows only what has every word of `text`. While there is a text,
    // `wholeVault` looks past the filter, in the archive too. The trash stays
    // apart: with Trash selected that searches all of it and nothing else.
    void setSearch(const QString &text, bool wholeVault = false);
    // Shows only the folders with every word of `text`, and their parents.
    void setFolderSearch(const QString &text);

    QStringList visibleIds() const { return m_items.keys(); }
    // Null if there is none. Good until the next load or clear.
    const Item *item(const QString &id) const;
    // The item's fields, its folder's name among them.
    QList<Item::Field> fields(const QString &id) const;
    // Every folder's id and whole name, in the sidebar's order whatever its
    // search, or those with every word of `search` in it.
    QList<std::pair<QString, QString>> folders(const QString &search = {}) const;
    // Whether every word of `search` is in the text, ignoring case and accents.
    static bool matches(const QString &text, const QString &search);
    bool hasFolder(const QString &id) const { return m_folderNames.contains(id); }
    QString folderName(const QString &id) const { return m_folderNames.value(id); } // the whole one
    QStringList foldersInside(const QString &id) const; // their whole names, all the way down
    // What the sidebar calls this place or type, whatever the search.
    QString name(const Filter &filter) const;
    // Whether this row of the sidebar is one the folder search found, and not
    // only the parent of one.
    bool foundFolder(const QString &key) const;
    // Whatever the search.
    int count(Filter filter) const;

    // Roles: key (the item's id), name, subtitle, type, favourite, shared, archived, trashed.
    RowModel *items() { return &m_items; }
    const RowModel *items() const { return &m_items; }
    // Roles: key, name, depth, filter, count.
    RowModel *sidebar() { return &m_sidebar; }
    const RowModel *sidebar() const { return &m_sidebar; }

signals:
    void changed();

private:
    friend class VaultChanges;
    struct Entry {
        Item item;
        QString folded; // what a search looks in
        RowModel::Row row;
    };
    struct Place {
        RowModel::Row row;
        bool folder = false;
        QString folded = {};
        qsizetype parent = -1; // in m_places
    };
    struct Loading;

    void request(const std::shared_ptr<Loading> &loading);
    void finish(const std::shared_ptr<Loading> &loading);
    // Runs `then` once `bw` gives what the last change here made of it.
    void whenSettled(std::function<void()> then);
    // Has `bw` fetch the changes, and loads nothing.
    // Asks whether the login has ended. `then` follows, unless this goes first.
    void checkLogin(std::function<void()> then = {});
    void pull(Done done);
    void showAll();

    // What a change did, without reading everything again.
    void putItem(const QJsonObject &json);
    void removeItem(const QString &id);
    void putFolder(const QString &id, const QString &name);
    void removeFolder(const QString &id); // its items are in none then
    void changeContents(QHash<QString, QJsonObject> items, const QHash<QString, QString> &folders);
    QHash<QString, QJsonObject> allItems() const;

    void setItems(const QList<QJsonArray> &lists);
    void setFolders(const QJsonArray &list);
    void setPlaces();
    void showItems();
    void showSidebar();

    VaultApi *const m_api;
    int m_started = 0, m_loaded = 0, m_cleared = 0; // the last load that was
    int m_edits = 0; // changes made here
    QElapsedTimer m_sinceEdit;
    int m_settleMs = 250;
    bool m_offline = false;
    int m_failedSyncs = 0; // since the last that worked
    bool m_loginEnded = false;
    QSet<QString> m_stale; // their revisionDate is older than the server's

    QList<Entry> m_entries; // sorted by name
    QHash<QString, qsizetype> m_entryById;
    QList<Place> m_folders; // each after its parent
    QHash<QString, QString> m_folderNames;
    QList<Place> m_places; // the whole sidebar

    Filter m_filter;
    QStringList m_words, m_folderWords; // folded
    bool m_wholeVault = false;

    RowModel m_items, m_sidebar;
    const std::unique_ptr<VaultChanges> m_changes;
};
