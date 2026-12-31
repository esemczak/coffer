#include "draft.h"

#include <QJsonArray>
#include <QHash>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <atomic>

namespace {

enum FieldType { Text, Hidden, Checkbox, Linked };

// "login" and "username", or nothing and "name".
std::pair<QString, QString> split(const QString &path) {
    const qsizetype dot = path.indexOf('.');
    return {path.left(qMax(dot, 0)), path.mid(dot + 1)};
}

QJsonValue at(const QJsonObject &json, const QString &path) {
    const auto [part, key] = split(path);
    return part.isEmpty() ? json.value(key) : json.value(part).toObject().value(key);
}

void put(QJsonObject &json, const QString &path, const QJsonValue &value) {
    const auto [part, key] = split(path);
    if (part.isEmpty()) {
        json.insert(key, value);
        return;
    }
    QJsonObject inner = json.value(part).toObject();
    inner.insert(key, value);
    json.insert(part, inner);
}

bool isUnset(const QJsonValue &value) {
    return value.isNull() || value.isUndefined();
}

// Some versions send a card's month as a number.
bool isText(const QJsonValue &value) {
    return isUnset(value) || value.isString() || value.isDouble();
}
QString textOf(const QJsonValue &value) {
    return value.toVariant().toString();
}

bool sameValue(const QJsonValue &a, const QJsonValue &b) {
    if (a.isBool() || b.isBool()) // "favorite", where missing is false
        return a.toBool() == b.toBool();
    return textOf(a) == textOf(b);
}

// A website's match or a field's type, also if it came as text.
std::optional<int> numberOf(const QJsonValue &value) {
    bool ok = false;
    const int number = textOf(value).toInt(&ok);
    return ok ? std::optional(number) : std::nullopt;
}

quint64 nextState() {
    static std::atomic<quint64> last = 0;
    return ++last;
}

// QML sends a whole number as either kind.
std::optional<int> wholeNumber(const QVariant &value) {
    switch (value.typeId()) {
    case QMetaType::Int:
        return value.toInt();
    case QMetaType::LongLong:
    case QMetaType::Double: {
        const double number = value.toDouble();
        if (number >= -1e9 && number <= 1e9 && number == int(number))
            return int(number);
        return std::nullopt;
    }
    default:
        return std::nullopt;
    }
}

bool isNone(const QVariant &value) {
    return !value.isValid() || value.typeId() == QMetaType::Nullptr;
}

} // namespace

// Where a path leads.
struct Draft::Target {
    enum Kind { None, Text, Folder, Flag, Match, FieldType, LinkedId };

    // The JSON to store, or nothing if it can't hold this.
    std::optional<QJsonValue> toJson(const QVariant &value) const {
        const std::optional<int> number = wholeNumber(value);
        switch (kind) {
        case Text:
        case Folder: {
            if (!isNone(value) && value.typeId() != QMetaType::QString && !number)
                return std::nullopt;
            const QString text = number ? QString::number(*number) : value.toString();
            return kind == Folder && text.isEmpty() ? QJsonValue() : QJsonValue(text);
        }
        case Flag:
            return value.typeId() == QMetaType::Bool ? std::optional(QJsonValue(value.toBool())) : std::nullopt;
        case Match:
        case LinkedId:
            if (isNone(value))
                return QJsonValue();
            if (number && (kind == Match ? *number >= 0 && *number <= 5 : *number > 0))
                return *number;
            return std::nullopt;
        case FieldType:
            return number && *number >= ::Text && *number <= Linked ? std::optional(QJsonValue(*number)) : std::nullopt;
        case None:
            break;
        }
        return std::nullopt;
    }

    QVariant toVariant(const QJsonValue &json) const {
        switch (kind) {
        case Text:
        case Folder:
            return textOf(json);
        case Flag:
            return json.toBool();
        case Match:
        case LinkedId:
            return numberOf(json) ? QVariant(*numberOf(json)) : QVariant();
        case FieldType:
            return numberOf(json).value_or(::Text);
        case None:
            break;
        }
        return {};
    }

    Kind kind = None;
    bool readOnly = false;
    int list = -1, row = -1; // for a value in a row
    QString key = {};        // in the row
    QJsonValue now = {};
};

Draft::Draft(QJsonObject original, bool isNew) : m_new(isNew), m_number(nextState()) {
    setOriginal(original);
}

Draft *Draft::edit(const Item &item) {
    return new Draft(item.json(), false);
}

// The shape `bw` was seen to accept: tests/live/check_bw.py.
Draft *Draft::create(int type, const QString &folderId) {
    if (type < Item::Login || type > Item::Identity)
        return nullptr;
    QJsonObject json{{"organizationId", QJsonValue()},
                     {"folderId", folderId.isEmpty() ? QJsonValue() : QJsonValue(folderId)},
                     {"type", type},
                     {"name", ""},
                     {"notes", QJsonValue()},
                     {"favorite", false},
                     {"fields", QJsonArray()},
                     {"login", QJsonValue()},
                     {"secureNote", QJsonValue()},
                     {"card", QJsonValue()},
                     {"identity", QJsonValue()},
                     {"reprompt", 0}};
    for (const Item::Field &field : Item::ownFields(type))
        put(json, field.key, QJsonValue());
    if (type == Item::Login)
        put(json, "login.uris", QJsonArray());
    if (type == Item::SecureNote)
        put(json, "secureNote.type", 0);
    return new Draft(json, true);
}

QJsonObject Draft::store() const {
    QJsonObject changes;
    for (auto it = m_changes.begin(); it != m_changes.end(); ++it)
        changes.insert(it.key(), it.value());
    QJsonArray lists;
    for (const List &list : m_lists) {
        QJsonArray rows;
        for (const Row &row : list.rows)
            rows << QJsonObject{{"json", row.json}, {"from", row.from}};
        lists << (list.changed ? QJsonValue(rows) : QJsonValue()); // else they are the original's
    }
    return {{"original", m_original}, {"new", m_new}, {"changes", changes}, {"lists", lists}};
}

Draft *Draft::restore(const QJsonObject &stored) {
    if (!stored.value("original").isObject())
        return nullptr;
    auto *const draft = new Draft(stored.value("original").toObject(), stored.value("new").toBool());
    const QJsonObject changes = stored.value("changes").toObject();
    for (auto it = changes.begin(); it != changes.end(); ++it)
        draft->m_changes.insert(it.key(), it.value());
    const QJsonArray lists = stored.value("lists").toArray();
    for (int i = 0; i < int(draft->m_lists.size()); ++i) {
        List &list = draft->m_lists[i];
        if (list.path.isEmpty() || !lists.at(i).isArray())
            continue;
        list.rows.clear();
        for (const QJsonValue &row : lists.at(i).toArray())
            list.rows << Row{row["json"], row["from"].toInt(-1)};
        draft->settle(list);
    }
    return draft;
}

void Draft::setOriginal(const QJsonObject &original) {
    m_state = nextState();
    m_original = original;
    m_type = original.value("type").toInt();
    m_changes.clear();
    m_lists = {List{"login.uris", "uri", {}}, List{"fields", "name", {}}};
    for (List &list : m_lists) {
        const QJsonValue rows = at(original, list.path);
        const QJsonValue login = original.value("login");
        const bool possible = list.path == "fields" || (m_type == Item::Login && (isUnset(login) || login.isObject()));
        if (possible && (isUnset(rows) || rows.isArray()))
            list.rows = rowsOf(rows.toArray());
        else
            list.path.clear(); // there is no such list to change
    }
}

const Draft::List *Draft::list(const QString &path) const {
    for (const List &list : m_lists)
        if (!path.isEmpty() && list.path == path)
            return &list;
    return nullptr;
}

Draft::Target Draft::find(const QString &path) const {
    Target target;
    for (int i = 0; i < int(m_lists.size()); ++i) {
        const List &list = m_lists[i];
        if (list.path.isEmpty() || !path.startsWith(list.path + '.'))
            continue;
        const QStringList rest = path.mid(list.path.size() + 1).split('.');
        const int row = rest[0].toInt();
        if (rest.size() != 2 || QString::number(row) != rest[0] || row < 0 || row >= list.rows.size()
            || !list.rows[row].json.isObject())
            return {};
        static const QHash<QString, Target::Kind> inSite{{"uri", Target::Text}, {"match", Target::Match}};
        static const QHash<QString, Target::Kind> inField{{"name", Target::Text}, {"value", Target::Text},
                                                          {"type", Target::FieldType}, {"linkedId", Target::LinkedId}};
        target.kind = (list.path == "fields" ? inField : inSite).value(rest[1], Target::None);
        target.list = i;
        target.row = row;
        target.key = rest[1];
        target.now = list.rows[row].json.toObject().value(target.key);
        const bool readable = target.kind == Target::Text ? isText(target.now) : isUnset(target.now) || numberOf(target.now);
        return readable ? target : Target();
    }

    if (path == "favorite") {
        target.kind = Target::Flag;
    } else if (path == "folderId") {
        target.kind = Target::Folder;
    } else if (path == "name" || path == "notes") {
        target.kind = Target::Text;
    } else {
        for (const Item::Field &field : Item::ownFields(m_type))
            if (field.key == path)
                target.kind = Target::Text;
        const QJsonValue part = m_original.value(split(path).first);
        if (target.kind == Target::None || (!isUnset(part) && !part.isObject()))
            return {};
        target.readOnly = m_type == Item::SshKey;
    }
    const QJsonValue original = at(m_original, path);
    if (target.kind == Target::Flag ? !isUnset(original) && !original.isBool() : !isText(original))
        return {}; // not what it should be, so left alone
    target.now = m_changes.value(path, original);
    return target;
}

QString Draft::pathOf(const QString &key) const {
    if (key == "folder")
        return "folderId";
    if (find(key).kind != Target::None && key != "folderId" && key != "favorite")
        return key;
    if (find(key + ".uri").kind != Target::None)
        return key + ".uri";
    if (find(key + ".value").kind == Target::None)
        return {};
    if (value(key + ".type").toInt() != Linked)
        return key + ".value";
    const QString link = key + ".linkedId";
    return find(link).kind == Target::None ? QString() : link;
}

QVariant Draft::value(const QString &path) const {
    if (const List *const rows = list(path))
        return int(rows->rows.size());
    const Target target = find(path);
    return target.toVariant(target.now);
}

bool Draft::set(const QString &path, const QVariant &value) {
    const Target target = find(path);
    const std::optional<QJsonValue> json = target.toJson(value);
    if (!json || target.readOnly || m_held)
        return false;

    if (target.list < 0) {
        if (sameValue(*json, at(m_original, path)))
            m_changes.remove(path);
        else
            m_changes.insert(path, *json);
        m_state = nextState();
        return true;
    }

    List &list = m_lists[target.list];
    Row &row = list.rows[target.row];
    QJsonObject values = row.json.toObject();
    const QJsonValue original = row.from < 0 ? QJsonValue(QJsonValue::Undefined)
                                             : at(m_original, list.path).toArray()[row.from].toObject().value(target.key);
    const bool back = row.from >= 0 && target.toVariant(original) == target.toVariant(*json);
    values.insert(target.key, back ? original : *json); // a missing one goes missing again
    row.json = values;
    settle(list);
    return true;
}

bool Draft::addRow(const QString &path) {
    if (m_held)
        return false;
    for (List &list : m_lists) {
        if (path.isEmpty() || list.path != path)
            continue;
        list.rows << Row{path == "fields" ? QJsonObject{{"name", ""}, {"value", ""}, {"type", Text}}
                                          : QJsonObject{{"match", QJsonValue()}, {"uri", ""}}};
        settle(list);
        return true;
    }
    return false;
}

bool Draft::removeRow(const QString &path, int index) {
    if (m_held)
        return false;
    for (List &list : m_lists) {
        if (path.isEmpty() || list.path != path || index < 0 || index >= list.rows.size())
            continue;
        list.rows.removeAt(index);
        settle(list);
        return true;
    }
    return false;
}

bool Draft::isAdded(const QString &path, int index) const {
    const List *const rows = list(path);
    return rows && index >= 0 && index < rows->rows.size() && rows->rows[index].from < 0;
}

// Back to the original's own rows once they say the same.
void Draft::settle(List &list) {
    m_state = nextState();
    const QJsonValue original = at(m_original, list.path);
    list.changed = !sameJson(listOf(list.rows), original);
    if (!list.changed)
        list.rows = rowsOf(original.toArray());
}

bool Draft::dirty() const {
    return !m_changes.isEmpty() || std::any_of(m_lists.begin(), m_lists.end(), [](const List &list) { return list.changed; });
}

QJsonObject Draft::toJson() const {
    QJsonObject json = m_original;
    for (auto it = m_changes.begin(); it != m_changes.end(); ++it)
        put(json, it.key(), it.value());
    // An emptied list too: `bw` keeps the rows it has if there is no list.
    for (const List &list : m_lists)
        if (list.changed)
            put(json, list.path, listOf(list.rows));
    return json;
}

QStringList Draft::problems() const {
    QStringList all;
    if (value("name").toString().trimmed().isEmpty())
        all << tr("The item needs a name.");
    static const QRegularExpression month("\\A(0?[1-9]|1[0-2])\\z");
    const QString expiry = value("card.expMonth").toString();
    if (!expiry.isEmpty() && !month.match(expiry).hasMatch())
        all << tr("The expiry month must be a number from 1 to 12.");
    return all;
}

// Whether it can be compared: this item, or a new one's saved self, with
// a revision to save against and everything that can be changed here in its
// usual form.
bool Draft::isSameItem(const QJsonObject &theirs) const {
    if (theirs.value("type") != m_original.value("type") || (!m_new && theirs.value("id") != m_original.value("id")))
        return false;
    if (theirs.value("revisionDate").toString().isEmpty())
        return false;
    const Draft other(theirs, false);
    if (!other.list("fields") || (m_type == Item::Login && !other.list("login.uris")))
        return false;
    QStringList paths{"name", "notes", "folderId", "favorite"};
    for (const Item::Field &field : Item::ownFields(m_type))
        paths << field.key;
    return std::all_of(paths.begin(), paths.end(),
                       [&](const QString &path) { return other.find(path).kind != Target::None; });
}

std::optional<QList<Row>> Draft::myRows(const List &list, const QJsonObject &theirs, bool *differs) const {
    const QJsonValue there = at(theirs, list.path);
    if (!list.changed || sameJson(listOf(list.rows), there))
        return std::nullopt;
    const QJsonArray before = at(m_original, list.path).toArray(), after = there.toArray();
    QList<Row> rows = list.rows;
    if (sameJson(before, after)) {
        for (Row &row : rows)
            if (row.from >= 0)
                row.json = withMyChanges(after[row.from], before[row.from], row.json);
        return rows;
    }
    if (const auto merged = mergeRows(before, rows, after, list.key))
        return merged;
    *differs = true;
    const QList<int> pairs = pairRows(before, after, list.key);
    for (Row &row : rows)
        row.from = row.from < 0 ? -1 : pairs[row.from];
    return rows;
}

Draft::ListRow Draft::inWords(const List &list, const QJsonValue &json) const {
    const QJsonObject row = json.toObject();
    if (list.path != "fields") {
        const QStringList matches{tr("Base domain"), tr("Host"), tr("Starts with"),
                                  tr("Exact"), tr("Regular expression"), tr("Never")};
        return {textOf(row.value("uri")), {}, matches.value(numberOf(row.value("match")).value_or(-1))};
    }
    const QString name = textOf(row.value("name"));
    ListRow words{name.isEmpty() ? tr("Custom field") : name, textOf(row.value("value")), {}};
    switch (numberOf(row.value("type")).value_or(Text)) {
    case Hidden:
        words.note = tr("hidden");
        break;
    case Checkbox:
        words.note = tr("checkbox");
        break;
    case Linked: {
        const QJsonObject link{{"type", Linked}, {"linkedId", numberOf(row.value("linkedId")).value_or(0)}};
        const auto shown = Item({{"type", m_type}, {"fields", QJsonArray{link}}}).fields();
        words.value = shown.isEmpty() ? QString() : shown[0].value;
        words.note = tr("linked");
    }
    }
    return words;
}

Draft::Difference Draft::listDifference(const List &list, const QString &label, const QJsonObject &theirs) const {
    const bool fields = list.path == "fields", asks = Item(m_original).reprompt() || Item(theirs).reprompt();
    const QJsonArray before = at(m_original, list.path).toArray(), mine = listOf(list.rows),
                     after = at(theirs, list.path).toArray();
    const auto typeOf = [](const QJsonValue &row) { return numberOf(row.toObject().value("type")).value_or(Text); };

    // What is hidden anywhere is secret on both sides, by its name or its value.
    QSet<QString> hiddenNames, hiddenValues;
    bool anyHidden = false;
    if (fields) {
        for (const QJsonArray &rows : {before, mine, after}) {
            for (const QJsonValue &row : rows) {
                if (typeOf(row) != Hidden)
                    continue;
                anyHidden = true;
                hiddenNames << textOf(row.toObject().value("name"));
                hiddenValues << textOf(row.toObject().value("value"));
            }
        }
        hiddenValues.remove({});
    }
    struct Side {
        QList<ListRow> rows;
        QStringList lines, meanings;
        QHash<QString, int> left; // how many of each row the other hasn't matched
    };
    const auto read = [&](const QJsonArray &rows) {
        Side side;
        for (const QJsonValue &json : rows) {
            ListRow row = inWords(list, json);
            row.secret = fields && typeOf(json) != Linked
                         && (asks || typeOf(json) == Hidden || hiddenNames.contains(textOf(json.toObject().value("name")))
                             || hiddenValues.contains(row.value));
            side.lines << row.label + (fields ? ": " + row.value : QString()) + (row.note.isEmpty() ? QString() : " (" + row.note + ')');
            side.meanings << meaning(json);
            ++side.left[side.meanings.last()];
            side.rows << row;
        }
        return side;
    };
    const Side ours = read(mine), others = read(after);

    // The rows of `from` that `to` lacks. One that reads the same there differs
    // in something the words don't say.
    bool unsaid = ours.lines == others.lines;
    const auto lost = [&](const Side &from, const Side &to) {
        QHash<QString, int> left = to.left;
        const QSet<QString> lines(to.lines.begin(), to.lines.end());
        QList<ListRow> all;
        for (qsizetype i = 0; i < from.rows.size(); ++i) {
            if (int &count = left[from.meanings[i]]; count > 0) {
                --count;
                continue;
            }
            ListRow row = from.rows[i];
            if (lines.contains(from.lines[i]) && !to.left.contains(from.meanings[i])) {
                unsaid = true;
                row.note += (row.note.isEmpty() ? "" : ", ") + tr("other details differ");
            }
            all << row;
        }
        return all;
    };
    Difference difference{list.path, label, {}, {}, fields && (asks || anyHidden), true, lost(others, ours), lost(ours, others)};
    const QStringList more = unsaid ? QStringList{tr("Other details differ.")} : QStringList();
    difference.mine = (ours.lines + more).join('\n');
    difference.theirs = (others.lines + more).join('\n');
    return difference;
}

std::optional<Draft::Comparison> Draft::compare(const QJsonObject &theirs) const {
    if (!isSameItem(theirs))
        return std::nullopt;
    Comparison result;
    result.m_theirs = theirs;
    result.m_state = m_state;
    const bool asks = Item(m_original).reprompt() || Item(theirs).reprompt();

    const auto compareValue = [&](const QString &path, const QString &label, bool secret) {
        const auto mine = m_changes.constFind(path);
        const QJsonValue before = at(m_original, path), after = at(theirs, path);
        if (mine == m_changes.constEnd() || sameValue(before, after) || sameValue(*mine, after))
            return;
        const auto shown = [&](const QJsonValue &value) {
            return path != "favorite" ? textOf(value) : value.toBool() ? tr("Yes") : tr("No");
        };
        result.m_differences << Difference{path, label, shown(*mine), shown(after), secret, false, {}, {}};
    };
    const auto compareList = [&](size_t index, const QString &label) {
        const List &list = m_lists[index];
        if (list.path.isEmpty())
            return;
        bool differs = false;
        result.m_rows[index] = myRows(list, theirs, &differs);
        if (differs)
            result.m_differences << listDifference(list, label, theirs);
    };

    compareValue("name", tr("Name"), false);
    compareValue("folderId", tr("Folder"), false);
    compareValue("favorite", tr("Favourite"), false);
    for (const Item::Field &field : Item::ownFields(m_type))
        compareValue(field.key, field.label, field.secret || field.key == "login.totp"); // here it is the key itself
    compareList(0, tr("Websites"));
    compareList(1, tr("Custom fields"));
    compareValue("notes", tr("Notes"), asks);
    return result;
}

bool Draft::rebase(const Comparison &comparison, const QStringList &keepMine) {
    if (m_held || comparison.m_state != m_state)
        return false;
    QSet<QString> dropped;
    for (const Difference &difference : comparison.m_differences)
        dropped << difference.path;
    for (const QString &path : keepMine)
        if (!dropped.contains(path))
            return false;
    dropped.subtract(QSet<QString>(keepMine.begin(), keepMine.end()));

    QMap<QString, QJsonValue> changes;
    for (auto it = m_changes.constBegin(); it != m_changes.constEnd(); ++it)
        if (!dropped.contains(it.key()) && !sameValue(it.value(), at(comparison.m_theirs, it.key())))
            changes.insert(it.key(), it.value());

    setOriginal(comparison.m_theirs);
    m_changes = changes;
    for (size_t i = 0; i < m_lists.size(); ++i) {
        if (comparison.m_rows[i] && !dropped.contains(m_lists[i].path)) {
            m_lists[i].rows = *comparison.m_rows[i];
            settle(m_lists[i]);
        }
    }
    m_new = m_new && comparison.m_theirs.value("id").toString().isEmpty();
    return true;
}
