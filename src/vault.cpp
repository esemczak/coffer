#include "vault.h"

#include <QCollator>
#include <QJsonArray>
#include <QPointer>
#include <QSet>
#include <algorithm>
#include <memory>

namespace {

// bw leaves archived items out of a list unless asked for them, and then
// gives only those.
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
    int number;
    Done done;
    QList<QJsonArray> lists; // of itemLists, then the folders
    qsizetype waiting;
    bool ok = true;
};

Vault::Vault(VaultApi *api, QObject *parent)
    : QObject(parent),
      m_api(api),
      m_items({"name", "subtitle", "type", "favourite", "shared", "archived", "trashed"}),
      m_sidebar({"name", "depth", "filter", "count"}) {}

void Vault::load(Done done) {
    const QList<QByteArray> paths = itemLists + QList<QByteArray>{folderList};
    const auto loading = std::make_shared<Loading>(
        Loading{++m_started, std::move(done), QList<QJsonArray>(paths.size()), paths.size()});
    const QPointer<Vault> self(this);
    VaultApi *const api = m_api;
    for (qsizetype i = 0; i < paths.size(); ++i) {
        api->call("GET", paths[i], std::nullopt, [self, loading, i](const ApiReply &reply) {
            const QJsonValue list = reply.data.toObject().value("data");
            if (reply.kind != ApiReply::Ok || !list.isArray())
                loading->ok = false;
            loading->lists[i] = list.toArray();
            if (--loading->waiting == 0 && self)
                self->finish(*loading);
        });
    }
}

// Nothing may follow `done`: it may delete this.
void Vault::finish(const Loading &loading) {
    const bool ok = loading.ok && loading.number > m_cleared;
    // A load begun later may have come in already; then this one is out of date.
    if (ok && loading.number > m_loaded) {
        m_loaded = loading.number;
        setItems(loading.lists.first(itemLists.size()));
        setFolders(loading.lists.last());
        setPlaces();
        // The sidebar has no such entry any more.
        if ((m_filter.place == Filter::Folder && !m_folderNames.contains(m_filter.folderId))
            || (m_filter.place == Filter::Archive && count({Filter::Archive}) == 0))
            m_filter = {Filter::All, {}, m_filter.type};
        showItems();
        showSidebar();
        emit changed();
    }
    if (loading.done)
        loading.done(ok);
}

void Vault::sync(Done done) {
    const QPointer<Vault> self(this);
    m_api->call("POST", "/sync", std::nullopt, [self, done, cleared = m_cleared](const ApiReply &reply) {
        if (!self)
            return;
        // Locked since: there is nothing to load.
        if (reply.kind == ApiReply::Ok && self->m_cleared == cleared)
            self->load(done);
        else if (done)
            done(false);
    });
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
    m_items.update({});
    m_sidebar.update({});
    emit changed();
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
        if ((everywhere ? entry.item.trashed() == inTrash : matches(entry.item, m_filter)) && hasAll(entry.folded, m_words))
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

int Vault::count(Filter filter) const {
    return int(std::count_if(m_entries.begin(), m_entries.end(),
                             [&](const Entry &entry) { return matches(entry.item, filter); }));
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
