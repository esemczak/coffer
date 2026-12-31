#include "rowmerge.h"

#include <QHash>
#include <QJsonObject>
#include <QSet>

namespace {

QSet<QString> keysOf(const QJsonObject &a, const QJsonObject &b) {
    const QStringList first = a.keys(), second = b.keys();
    QSet<QString> all(first.begin(), first.end());
    all.unite(QSet<QString>(second.begin(), second.end()));
    return all;
}

QString nameOf(const QJsonValue &row, const QString &key) {
    return row.toObject().value(key).toVariant().toString();
}

// Where each text is in a list.
using Places = QHash<QString, QList<int>>;

QStringList meanings(const QJsonArray &rows) {
    QStringList all;
    for (const QJsonValue &row : rows)
        all << meaning(row);
    return all;
}
QStringList names(const QJsonArray &rows, const QString &key) {
    QStringList all;
    for (const QJsonValue &row : rows)
        all << nameOf(row, key);
    return all;
}
Places placesOf(const QStringList &texts) {
    Places places;
    for (int i = 0; i < texts.size(); ++i)
        places[texts[i]] << i;
    return places;
}

QList<int> pair(const QStringList &before, const QStringList &after, const QStringList &oldNames,
                const QStringList &newNames) {
    QList<int> pairs(before.size(), -1);
    QSet<int> taken;
    const auto pairUp = [&](int from, int to) {
        pairs[from] = to;
        taken << to;
    };
    // Equal rows, if there are as many on both sides: which is which of those
    // makes no difference.
    const Places old = placesOf(before), now = placesOf(after);
    for (auto it = old.begin(); it != old.end(); ++it) {
        const QList<int> there = now.value(it.key());
        if (there.size() == it.value().size())
            for (qsizetype i = 0; i < there.size(); ++i)
                pairUp(it.value()[i], there[i]);
    }
    // Then a changed row, by a name no other has on either side.
    const Places oldPlaces = placesOf(oldNames), newPlaces = placesOf(newNames);
    for (int i = 0; i < before.size(); ++i) {
        const QList<int> there = newPlaces.value(oldNames[i]);
        if (pairs[i] < 0 && !oldNames[i].isEmpty() && oldPlaces[oldNames[i]].size() == 1 && there.size() == 1
            && !taken.contains(there[0]))
            pairUp(i, there[0]);
    }
    return pairs;
}

} // namespace

// Each text with its length, so that no two values run together alike.
QString meaning(const QJsonValue &value) {
    const auto sized = [](const QString &text) { return QString::number(text.size()) + ':' + text; };
    QString all;
    switch (value.type()) {
    case QJsonValue::Bool:
        return value.toBool() ? "true" : "false";
    case QJsonValue::Double:
    case QJsonValue::String: {
        const QString text = value.toVariant().toString();
        return text.isEmpty() ? QString() : '"' + text;
    }
    case QJsonValue::Array: {
        const QJsonArray array = value.toArray();
        for (const QJsonValue &part : array)
            all += sized(meaning(part));
        return all.isEmpty() ? all : '[' + all;
    }
    case QJsonValue::Object: {
        const QJsonObject object = value.toObject();
        for (auto it = object.begin(); it != object.end(); ++it)
            if (const QString part = meaning(it.value()); !part.isEmpty())
                all += sized(it.key()) + sized(part);
        return all.isEmpty() ? all : '{' + all;
    }
    case QJsonValue::Null:
    case QJsonValue::Undefined:
        break;
    }
    return {};
}

bool sameJson(const QJsonValue &a, const QJsonValue &b) {
    return meaning(a) == meaning(b);
}

QList<Row> rowsOf(const QJsonArray &list) {
    QList<Row> rows;
    for (const QJsonValue &json : list)
        rows << Row{json, int(rows.size())};
    return rows;
}

QJsonArray listOf(const QList<Row> &rows) {
    QJsonArray list;
    for (const Row &row : rows)
        list << row.json;
    return list;
}

QJsonValue withMyChanges(const QJsonValue &original, const QJsonValue &before, const QJsonValue &mine) {
    if (!original.isObject() || !before.isObject() || !mine.isObject())
        return sameJson(before, mine) ? original : mine;
    QJsonObject result = original.toObject();
    const QJsonObject old = before.toObject(), now = mine.toObject();
    for (const QString &key : keysOf(old, now))
        if (!sameJson(old.value(key), now.value(key)))
            result.insert(key, now.value(key)); // removes it if it is missing now
    return result;
}

QList<int> pairRows(const QJsonArray &before, const QJsonArray &after, const QString &key) {
    return pair(meanings(before), meanings(after), names(before, key), names(after, key));
}

std::optional<QList<Row>> mergeRows(const QJsonArray &before, const QList<Row> &mine, const QJsonArray &theirs,
                                    const QString &key) {
    // Mine are in the old order, new ones last, unless an earlier merge kept
    // my order. Then the order is a change too, and not one to merge.
    QList<const Row *> kept(before.size(), nullptr);
    int last = -1;
    bool addedOne = false;
    for (const Row &row : mine) {
        if (row.from < 0) {
            addedOne = true;
            continue;
        }
        if (addedOne || row.from <= last)
            return std::nullopt;
        last = row.from;
        kept[row.from] = &row;
    }

    const QStringList old = meanings(before), now = meanings(theirs), oldNames = names(before, key),
                      newNames = names(theirs, key);
    const QList<int> pairs = pair(old, now, oldNames, newNames);

    // Rows of theirs that are new, or changed beyond recognition.
    QHash<QString, int> unexplained, unexplainedNames;
    qsizetype unexplainedCount = theirs.size();
    const QSet<int> explained(pairs.begin(), pairs.end());
    for (int i = 0; i < theirs.size(); ++i) {
        if (explained.contains(i)) {
            --unexplainedCount;
        } else {
            ++unexplained[now[i]];
            ++unexplainedNames[newNames[i]];
        }
    }
    const auto takeEqual = [&](const QString &row, const QString &name) {
        const auto it = unexplained.find(row);
        if (it == unexplained.end() || *it == 0)
            return false;
        --*it;
        --unexplainedNames[name];
        --unexplainedCount;
        return true;
    };
    const auto nameIsTaken = [&](const QString &name) { return !name.isEmpty() && unexplainedNames.value(name) > 0; };

    QList<Row> result = rowsOf(theirs);
    for (qsizetype i = 0; i < before.size(); ++i) {
        if (!kept[i])
            continue;
        const QString row = meaning(kept[i]->json), name = nameOf(kept[i]->json, key);
        if (row == old[i])
            continue;
        const int there = pairs[i];
        if (there < 0) {
            if (!takeEqual(row, name))
                return std::nullopt; // they removed or changed it
        } else if (now[there] == old[i]) {
            if (name != oldNames[i] && nameIsTaken(name))
                return std::nullopt;
            result[there].json = withMyChanges(theirs[there], before[i], kept[i]->json);
        } else if (now[there] != row) {
            return std::nullopt;
        }
    }

    QList<Row> added;
    for (const Row &row : mine) {
        const QString name = nameOf(row.json, key);
        if (row.from >= 0 || takeEqual(meaning(row.json), name))
            continue;
        if (nameIsTaken(name))
            return std::nullopt;
        added << row;
    }

    QSet<int> removed;
    for (qsizetype i = 0; i < before.size(); ++i) {
        if (kept[i])
            continue;
        const int there = pairs[i];
        // One of theirs may be this row, changed: that is for the user to see.
        if (there < 0 ? unexplainedCount > 0 : now[there] != old[i])
            return std::nullopt;
        if (there >= 0)
            removed << there;
    }
    result.removeIf([&](const Row &row) { return removed.contains(row.from); });
    return result + added;
}
