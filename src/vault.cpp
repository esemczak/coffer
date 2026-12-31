#include "vault.h"

#include <QCollator>
#include <QJsonArray>
#include <QPointer>
#include <QSet>
#include <QTimer>
#include <algorithm>
#include <memory>

#include "vaultchanges.h"

namespace {

// bw leaves archived items out of a list unless asked for them, and then
// gives only those. Without premium, or once it has ended, bw ignores
// `archived`: such an item is then in none of these lists, not even in the
// trash, and can't be shown here. It is still in the vault.
const QList<QByteArray> itemLists{"/list/object/items", "/list/object/items?archived", "/list/object/items?trash",
                                  "/list/object/items?trash&archived"};
const QByteArray folderList = "/list/object/folders";

// The same text without case, accents and ligatures, so a search finds "Żółć"
// by "zolc".
QString fold(const QString &text) {
    QString folded;
    folded.reserve(text.size());
    for (const QChar c : text.normalized(QString::NormalizationForm_KD).toCaseFolded()) {
        if (c.isMark())
            continue;
        // Letters Unicode does not take apart.
        switch (c.unicode()) {
        case u'ł': folded += 'l'; break;
        case u'ø': folded += 'o'; break;
        case u'đ': folded += 'd'; break;
        case u'ı': folded += 'i'; break;
        case u'ß': folded += "ss"; break;
        case u'æ': folded += "ae"; break;
        case u'œ': folded += "oe"; break;
        default: folded += c;
        }
    }
    return folded;
}

QStringList foldedWords(const QString &text) {
    return fold(text).simplified().split(' ', Qt::SkipEmptyParts);
}

bool hasAll(const QString &folded, const QStringList &words) {
    return std::all_of(words.begin(), words.end(), [&](const QString &word) { return folded.contains(word); });
}

bool matches(const Item &item, const Filter &filter) {
    if (filter.type && filter.type != item.type())
        return false;
    if (item.trashed() || filter.place == Filter::Trash)
        return item.trashed() && filter.place == Filter::Trash;
    if (item.archived() || filter.place == Filter::Archive)
        return item.archived() && filter.place == Filter::Archive;
    switch (filter.place) {
    case Filter::Favourites: return item.favourite();
    case Filter::Folder: return item.folderId() == filter.folderId;
    case Filter::NoFolder: return item.folderId().isEmpty();
    default: return true;
    }
}

} // namespace

struct Vault::Loading {
    int number, edits;
    Done done;
    QList<QJsonArray> lists; // of itemLists, then the folders
    qsizetype waiting;
    bool ok = true;
};

Vault::Vault(VaultApi *api, QObject *parent)
    : QObject(parent),
      m_api(api),
      m_items({"name", "subtitle", "type", "favourite", "shared", "archived", "trashed"}),
      m_sidebar({"name", "depth", "filter", "count"}),
      m_changes(std::make_unique<VaultChanges>(api, this)) {}

Vault::~Vault() = default;

void Vault::load(Done done) {
    const auto loading = std::make_shared<Loading>(Loading{++m_started, 0, std::move(done), {}, 0});
    whenSettled([this, loading] { request(loading); });
}

// Right after a save `bw` can still give what was there before.
void Vault::whenSettled(std::function<void()> then) {
    const qint64 wait = m_sinceEdit.isValid() ? m_settleMs - m_sinceEdit.elapsed() : 0;
    if (wait > 0)
        QTimer::singleShot(wait, this, [this, then] { whenSettled(then); });
    else
        then();
}

void Vault::request(const std::shared_ptr<Loading> &loading) {
    const QList<QByteArray> paths = itemLists + QList<QByteArray>{folderList};
    loading->edits = m_edits;
    loading->lists = QList<QJsonArray>(paths.size());
    loading->waiting = paths.size();
    const QPointer<Vault> self(this);
    VaultApi *const api = m_api;
    for (qsizetype i = 0; i < paths.size(); ++i) {
        api->call("GET", paths[i], std::nullopt, [self, loading, i](const ApiReply &reply) {
            const QJsonValue list = reply.data.toObject().value("data");
            if (reply.kind != ApiReply::Ok || !list.isArray())
                loading->ok = false;
            loading->lists[i] = list.toArray();
            if (--loading->waiting == 0 && self)
                self->finish(loading);
        });
    }
}

// Nothing may follow `done`: it may delete this.
void Vault::finish(const std::shared_ptr<Loading> &loading) {
    const bool ok = loading->ok && loading->number > m_cleared;
    // A load begun later may have come in already; then this one is out of date.
    if (ok && loading->number > m_loaded) {
        // So it is if something was changed while it was read.
        if (loading->edits != m_edits) {
            whenSettled([this, loading] { request(loading); });
            return;
        }
        m_loaded = loading->number;
        m_stale.clear();
        setItems(loading->lists.first(itemLists.size()));
        setFolders(loading->lists.last());
        showAll();
    }
    if (!ok && loading->number > m_cleared) {
        checkLogin([loading] {
            if (loading->done)
                loading->done(false);
        });
        return;
    }
    if (loading->done)
        loading->done(ok);
}

// `bw` words a refused login as the server does, or not at all, but its status
// is plain. It takes any later sync for done, so this stays until the lock.
void Vault::checkLogin(std::function<void()> then) {
    m_api->call("GET", "/status", std::nullopt,
                [self = QPointer<Vault>(this), then = std::move(then), cleared = m_cleared](const ApiReply &reply) {
                    if (!self)
                        return;
                    if (self->m_cleared == cleared && reply.kind == ApiReply::Ok
                        && reply.data["template"]["status"] == "unauthenticated") {
                        self->m_loginEnded = true;
                        emit self->changed();
                    }
                    if (self && then)
                        then();
                });
}

void Vault::setOffline(bool offline) {
    if (offline && !m_offline) {
        ++m_failedSyncs;
        checkLogin();
    } else if (!offline) {
        m_failedSyncs = 0;
    }
    m_offline = offline;
}

QString Vault::loginNote() const {
    if (m_loginEnded)
        return tr("Your login has ended: it was revoked or has expired. Log out and in again: press Ctrl+L, and Coffer asks "
                  "for your login.");
    return m_failedSyncs > 1 ? tr("If you are online, your login may have ended. Then press Ctrl+L, log out and log in again.")
                             : QString();
}

void Vault::showAll() {
    setPlaces();
    // The sidebar has no such entry any more.
    if ((m_filter.place == Filter::Folder && !m_folderNames.contains(m_filter.folderId))
        || (m_filter.place == Filter::Archive && count({Filter::Archive}) == 0))
        m_filter = {Filter::All, {}, m_filter.type};
    showItems();
    showSidebar();
    emit changed();
}

void Vault::pull(Done done) {
    const QPointer<Vault> self(this);
    m_api->call("POST", "/sync", std::nullopt, [self, done, cleared = m_cleared](const ApiReply &reply) {
        if (!self)
            return;
        // Locked since: there is nothing to load.
        const bool open = self->m_cleared == cleared, ok = open && reply.kind == ApiReply::Ok;
        if (open && !ok) {
            self->m_offline = true;
            ++self->m_failedSyncs;
            self->checkLogin([done] {
                if (done)
                    done(false);
            });
            return;
        }
        if (open) {
            self->m_offline = false;
            self->m_failedSyncs = 0;
        }
        if (done)
            done(ok);
    });
}

void Vault::sync(Done done) {
    pull([this, done](bool ok) {
        if (ok)
            load(done);
        else if (done)
            done(false);
    });
}

QHash<QString, QJsonObject> Vault::allItems() const {
    QHash<QString, QJsonObject> all;
    for (const Entry &entry : m_entries)
        all.insert(entry.item.id(), entry.item.json());
    return all;
}

void Vault::changeContents(QHash<QString, QJsonObject> items, const QHash<QString, QString> &folders) {
    ++m_edits;
    m_sinceEdit.start();
    QJsonArray all, folderList;
    for (const QJsonObject &item : std::as_const(items))
        all.append(item);
    for (auto it = folders.begin(); it != folders.end(); ++it)
        folderList.append(QJsonObject{{"id", it.key()}, {"name", it.value()}});
    setItems({all});
    setFolders(folderList);
    showAll();
}

void Vault::putItem(const QJsonObject &json) {
    auto items = allItems();
    const QString id = json.value("id").toString();
    items.insert(id, json);
    m_stale.remove(id);
    changeContents(items, QHash(m_folderNames));
}

void Vault::removeItem(const QString &id) {
    auto items = allItems();
    items.remove(id);
    changeContents(items, QHash(m_folderNames));
}

void Vault::putFolder(const QString &id, const QString &name) {
    auto folders = m_folderNames;
    folders.insert(id, name);
    changeContents(allItems(), folders);
}

void Vault::removeFolder(const QString &id) {
    auto items = allItems();
    for (QJsonObject &item : items) {
        if (item.value("folderId").toString() == id) {
            item.insert("folderId", QJsonValue());
            m_stale << item.value("id").toString(); // some servers may count it as a change
        }
    }
    auto folders = m_folderNames;
    folders.remove(id);
    changeContents(items, folders);
}

void Vault::clear() {
    m_cleared = ++m_started; // a number of its own, so a sync under way sees it too
    m_entries.clear();
    m_entryById.clear();
    m_folders.clear();
    m_folderNames.clear();
    m_places.clear();
    m_filter = {};
    m_words.clear();
    m_folderWords.clear();
    m_wholeVault = false;
    m_offline = m_loginEnded = false;
    m_failedSyncs = 0;
    m_stale.clear();
    m_items.update({});
    m_sidebar.update({});
    emit changed();
    m_changes->clear(); // last: it runs callbacks
}

void Vault::setItems(const QList<QJsonArray> &lists) {
    // An item that moved between the requests is in two lists: the last counts.
    QHash<QString, Item> items;
    for (const QJsonArray &list : lists) {
        for (const QJsonValue &value : list) {
            const Item item(value.toObject());
            if (!item.id().isEmpty())
                items.insert(item.id(), item);
        }
    }

    const QCollator collator{QLocale()};
    struct Sorted {
        QCollatorSortKey name;
        Item item;
    };
    std::vector<Sorted> sorted;
    sorted.reserve(items.size());
    for (const Item &item : std::as_const(items))
        sorted.push_back({collator.sortKey(item.name()), item});
    std::sort(sorted.begin(), sorted.end(), [](const Sorted &a, const Sorted &b) {
        const int order = a.name.compare(b.name);
        return order ? order < 0 : a.item.id() < b.item.id();
    });

    m_entries.clear();
    m_entryById.clear();
    for (const Sorted &one : sorted) {
        const Item &item = one.item;
        m_entryById.insert(item.id(), m_entries.size());
        m_entries.append({item, fold(item.searchText()),
                          {item.id(), {item.name(), item.subtitle(), item.type(), item.favourite(), item.shared(),
                                       item.archived(), item.trashed()}}});
    }
}

// A subfolder is only a name such as "Work/Servers". It goes under the nearest
// folder there is; without one it keeps its whole name.
void Vault::setFolders(const QJsonArray &list) {
    struct Folder {
        QString id, name, label;
        QStringList path;
        QList<qsizetype> children;
    };
    QList<Folder> folders;
    m_folderNames.clear();
    for (const QJsonValue &value : list) {
        const QString id = value["id"].toString(), name = value["name"].toString();
        if (id.isEmpty()) // stands for "No folder"
            continue;
        folders.append({id, name, name, name.split('/', Qt::SkipEmptyParts), {}});
        m_folderNames.insert(id, name);
    }
    const QCollator collator{QLocale()};
    std::sort(folders.begin(), folders.end(), [&](const Folder &a, const Folder &b) {
        const int order = collator.compare(a.name, b.name);
        return order ? order < 0 : a.id < b.id;
    });

    QHash<QString, qsizetype> byPath;
    for (qsizetype i = folders.size() - 1; i >= 0; --i)
        byPath.insert(folders[i].path.join('/'), i); // of two alike, the first
    QList<qsizetype> roots;
    for (qsizetype i = 0; i < folders.size(); ++i) {
        const QStringList &path = folders[i].path;
        qsizetype parent = -1, length = path.size();
        while (parent < 0 && --length > 0)
            parent = byPath.value(path.first(length).join('/'), -1);
        if (parent >= 0)
            folders[i].label = path.sliced(length).join('/');
        (parent < 0 ? roots : folders[parent].children) << i;
    }

    m_folders.clear();
    const auto add = [&](const auto &self, const QList<qsizetype> &siblings, qsizetype parent, int depth) -> void {
        for (const qsizetype i : siblings) {
            const Folder &folder = folders[i];
            const Filter filter{Filter::Folder, folder.id};
            const qsizetype place = m_folders.size();
            m_folders.append({{"folder:" + folder.id,
                               {folder.label, depth, QVariant::fromValue(filter), count(filter)}},
                              true, fold(folder.name), parent});
            self(self, folder.children, place, depth + 1);
        }
    };
    add(add, roots, -1, 0);
}

void Vault::setPlaces() {
    m_places.clear();
    const auto add = [this](const QString &key, const QString &name, const Filter &filter) {
        m_places << Place{{key, {name, 0, QVariant::fromValue(filter), count(filter)}}};
    };
    add("all", tr("All items"), {});
    add("favourites", tr("Favourites"), {Filter::Favourites});
    const qsizetype before = m_places.size();
    for (Place folder : std::as_const(m_folders)) {
        if (folder.parent >= 0)
            folder.parent += before;
        m_places << folder;
    }
    add("none", tr("No folder"), {Filter::NoFolder});
    add("type:1", tr("Logins"), {Filter::All, {}, Item::Login});
    add("type:2", tr("Secure notes"), {Filter::All, {}, Item::SecureNote});
    add("type:3", tr("Cards"), {Filter::All, {}, Item::Card});
    add("type:4", tr("Identities"), {Filter::All, {}, Item::Identity});
    add("type:5", tr("SSH keys"), {Filter::All, {}, Item::SshKey});
    if (count({Filter::Archive}) > 0)
        add("archive", tr("Archive"), {Filter::Archive});
    add("trash", tr("Trash"), {Filter::Trash});
}

void Vault::setFilter(Filter filter) {
    if (filter == m_filter)
        return;
    m_filter = filter;
    showItems();
    emit changed();
}

void Vault::setSearch(const QString &text, bool wholeVault) {
    m_words = foldedWords(text);
    m_wholeVault = wholeVault;
    showItems();
    emit changed();
}

void Vault::setFolderSearch(const QString &text) {
    m_folderWords = foldedWords(text);
    showSidebar();
    emit changed();
}

void Vault::showItems() {
    const bool everywhere = m_wholeVault && !m_words.isEmpty();
    const bool inTrash = m_filter.place == Filter::Trash;
    QList<RowModel::Row> rows;
    for (const Entry &entry : std::as_const(m_entries))
        if ((everywhere ? entry.item.trashed() == inTrash : ::matches(entry.item, m_filter)) && hasAll(entry.folded, m_words))
            rows << entry.row;
    m_items.update(rows);
}

void Vault::showSidebar() {
    QSet<qsizetype> shown;
    for (qsizetype i = 0; i < m_places.size(); ++i) {
        const Place &place = m_places[i];
        if (m_folderWords.isEmpty() || (place.folder && hasAll(place.folded, m_folderWords)))
            for (qsizetype at = i; at >= 0; at = m_places[at].parent)
                shown << at;
    }
    QList<RowModel::Row> rows;
    for (qsizetype i = 0; i < m_places.size(); ++i)
        if (shown.contains(i))
            rows << m_places[i].row;
    m_sidebar.update(rows);
}

const Item *Vault::item(const QString &id) const {
    const auto it = m_entryById.find(id);
    return it == m_entryById.end() ? nullptr : &m_entries[*it].item;
}

QList<Item::Field> Vault::fields(const QString &id) const {
    const Item *const found = item(id);
    return found ? found->fields(m_folderNames.value(found->folderId())) : QList<Item::Field>();
}

QList<std::pair<QString, QString>> Vault::folders(const QString &search) const {
    const QStringList words = foldedWords(search);
    QList<std::pair<QString, QString>> all;
    for (const Place &folder : m_folders) {
        const QString id = folder.row.values[2].value<Filter>().folderId;
        if (hasAll(folder.folded, words))
            all.emplace_back(id, m_folderNames.value(id));
    }
    return all;
}

bool Vault::matches(const QString &text, const QString &search) {
    return hasAll(fold(text), foldedWords(search));
}

QStringList Vault::foldersInside(const QString &id) const {
    QStringList inside;
    const QString around = folderName(id) + '/';
    for (const auto &[other, name] : folders())
        if (other != id && name.startsWith(around))
            inside << name;
    return inside;
}

int Vault::count(Filter filter) const {
    return int(std::count_if(m_entries.begin(), m_entries.end(),
                             [&](const Entry &entry) { return ::matches(entry.item, filter); }));
}

QString Vault::name(const Filter &filter) const {
    for (const Place &place : m_places)
        if (place.row.values[2].value<Filter>() == filter)
            return place.row.values[0].toString();
    return {};
}

bool Vault::foundFolder(const QString &key) const {
    return std::any_of(m_places.begin(), m_places.end(), [&](const Place &place) {
        return place.row.key == key && place.folder && hasAll(place.folded, m_folderWords);
    });
}
