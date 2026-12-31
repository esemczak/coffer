#include "draft.h"

#include <QJsonArray>
#include <QRegularExpression>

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
            return json.isDouble() ? QVariant(json.toInt()) : QVariant();
        case FieldType:
            return json.toInt();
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

Draft::Draft(QJsonObject original, bool isNew) : m_new(isNew) {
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

void Draft::setOriginal(const QJsonObject &original) {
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
        if (target.kind == Target::Text && !isText(target.now))
            return {};
        return target;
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

QVariant Draft::value(const QString &path) const {
    if (const List *const rows = list(path))
        return int(rows->rows.size());
    const Target target = find(path);
    return target.toVariant(target.now);
}

bool Draft::set(const QString &path, const QVariant &value) {
    const Target target = find(path);
    const std::optional<QJsonValue> json = target.toJson(value);
    if (!json || target.readOnly)
        return false;

    if (target.list < 0) {
        if (sameValue(*json, at(m_original, path)))
            m_changes.remove(path);
        else
            m_changes.insert(path, *json);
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
    for (List &list : m_lists) {
        if (path.isEmpty() || list.path != path || index < 0 || index >= list.rows.size())
            continue;
        list.rows.removeAt(index);
        settle(list);
        return true;
    }
    return false;
}

// Back to the original's own rows once they say the same.
void Draft::settle(List &list) {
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
// everything that can be changed here in its usual form.
bool Draft::isSameItem(const QJsonObject &theirs) const {
    if (theirs.value("type") != m_original.value("type") || (!m_new && theirs.value("id") != m_original.value("id")))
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

Draft::Outcome Draft::outcome(const List &list, const QJsonObject &theirs, QList<Row> *merged) const {
    const QJsonValue before = at(m_original, list.path), after = at(theirs, list.path);
    if (!list.changed || sameJson(listOf(list.rows), after))
        return Outcome::Theirs;
    if (sameJson(before, after))
        return Outcome::Mine;
    if (const auto rows = mergeRows(before.toArray(), list.rows, after.toArray(), list.key)) {
        *merged = *rows;
        return Outcome::Merged;
    }
    return Outcome::Differs;
}

// A line for each row, with all that can be changed in it.
QString Draft::text(const List &list, const QJsonArray &rows) const {
    QStringList lines;
    for (const QJsonValue &value : rows) {
        const QJsonObject row = value.toObject();
        QString line, note;
        if (list.path == "fields") {
            const QString name = row.value("name").toString();
            line = (name.isEmpty() ? tr("Custom field") : name) + ": ";
            switch (row.value("type").toInt()) {
            case Linked: {
                const auto shown = Item({{"type", m_type}, {"fields", QJsonArray{row}}}).fields();
                line += shown.isEmpty() ? QString() : shown[0].value;
                note = tr("linked");
                break;
            }
            case Hidden:
                note = tr("hidden");
                [[fallthrough]];
            default:
                line += textOf(row.value("value"));
                if (row.value("type").toInt() == Checkbox)
                    note = tr("checkbox");
            }
        } else {
            const QStringList matches{tr("Base domain"), tr("Host"), tr("Starts with"),
                                      tr("Exact"), tr("Regular expression"), tr("Never")};
            line = textOf(row.value("uri"));
            note = matches.value(row.value("match").toInt(-1));
        }
        lines << (note.isEmpty() ? line : line + " (" + note + ')');
    }
    return lines.join('\n');
}

QList<Draft::Difference> Draft::compare(const QJsonObject &theirs) const {
    if (!isSameItem(theirs))
        return {};
    const bool asks = Item(m_original).reprompt() || Item(theirs).reprompt();

    QList<Difference> all;
    const auto compareValue = [&](const QString &path, const QString &label, bool secret) {
        const auto mine = m_changes.constFind(path);
        const QJsonValue before = at(m_original, path), after = at(theirs, path);
        if (mine == m_changes.constEnd() || sameValue(before, after) || sameValue(*mine, after))
            return;
        const auto shown = [&](const QJsonValue &value) {
            return path != "favorite" ? textOf(value) : value.toBool() ? tr("Yes") : tr("No");
        };
        all << Difference{path, label, shown(*mine), shown(after), secret};
    };
    const auto compareList = [&](const List &list, const QString &label) {
        QList<Row> merged;
        if (list.path.isEmpty() || outcome(list, theirs, &merged) != Outcome::Differs)
            return;
        const QJsonArray before = at(m_original, list.path).toArray(), mine = listOf(list.rows),
                         after = at(theirs, list.path).toArray();
        const auto hidden = [](const QJsonValue &row) { return row.toObject().value("type").toInt() == Hidden; };
        bool secret = false;
        if (list.path == "fields")
            for (const QJsonArray &rows : {before, mine, after})
                secret = secret || asks || std::any_of(rows.begin(), rows.end(), hidden);
        all << Difference{list.path, label, text(list, mine), text(list, after), secret};
    };

    compareValue("name", tr("Name"), false);
    compareValue("folderId", tr("Folder"), false);
    compareValue("favorite", tr("Favourite"), false);
    for (const Item::Field &field : Item::ownFields(m_type))
        compareValue(field.key, field.label, field.secret || field.key == "login.totp"); // here it is the key itself
    compareList(m_lists[0], tr("Websites"));
    compareList(m_lists[1], tr("Custom fields"));
    compareValue("notes", tr("Notes"), asks);
    return all;
}

bool Draft::rebase(const QJsonObject &theirs, const QStringList &keepMine) {
    if (!isSameItem(theirs))
        return false;
    QStringList dropped;
    for (const Difference &difference : compare(theirs))
        if (!keepMine.contains(difference.path))
            dropped << difference.path;

    QMap<QString, QJsonValue> changes;
    for (auto it = m_changes.constBegin(); it != m_changes.constEnd(); ++it)
        if (!dropped.contains(it.key()) && !sameValue(it.value(), at(theirs, it.key())))
            changes.insert(it.key(), it.value());

    std::array<std::optional<QList<Row>>, std::tuple_size_v<decltype(m_lists)>> kept;
    for (size_t i = 0; i < m_lists.size(); ++i) {
        const List &list = m_lists[i];
        if (list.path.isEmpty())
            continue;
        const QJsonArray before = at(m_original, list.path).toArray(), after = at(theirs, list.path).toArray();
        QList<Row> rows;
        switch (outcome(list, theirs, &rows)) {
        case Outcome::Theirs:
            break;
        case Outcome::Mine:
            rows = list.rows;
            for (Row &row : rows)
                if (row.from >= 0)
                    row.json = withMyChanges(after[row.from], before[row.from], row.json);
            kept[i] = rows;
            break;
        case Outcome::Merged:
            kept[i] = rows;
            break;
        case Outcome::Differs:
            if (dropped.contains(list.path))
                break;
            rows = list.rows;
            const QList<int> pairs = pairRows(before, after, list.key);
            for (Row &row : rows)
                row.from = row.from < 0 ? -1 : pairs[row.from];
            kept[i] = rows;
            break;
        }
    }

    setOriginal(theirs);
    m_changes = changes;
    for (size_t i = 0; i < m_lists.size(); ++i) {
        if (kept[i]) {
            m_lists[i].rows = *kept[i];
            settle(m_lists[i]);
        }
    }
    m_new = m_new && theirs.value("id").toString().isEmpty();
    return true;
}
