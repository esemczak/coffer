#include "rowmerge.h"

#include <QJsonObject>
#include <QSet>

#include <algorithm>
#include <functional>

namespace {

QSet<QString> keysOf(const QJsonObject &a, const QJsonObject &b) {
    const QStringList first = a.keys(), second = b.keys();
    QSet<QString> all(first.begin(), first.end());
    all.unite(QSet<QString>(second.begin(), second.end()));
    return all;
}

bool isNothing(const QJsonValue &value) {
    if (value.isArray())
        return value.toArray().isEmpty();
    if (value.isObject()) {
        for (const QJsonValue &part : value.toObject())
            if (!isNothing(part))
                return false;
        return true;
    }
    return value.isNull() || value.isUndefined() || (value.isString() && value.toString().isEmpty());
}

QString nameOf(const QJsonValue &row, const QString &key) {
    return row.toObject().value(key).toString();
}

qsizetype countOf(const QJsonArray &rows, const std::function<bool(const QJsonValue &)> &matches) {
    return std::count_if(rows.begin(), rows.end(), matches);
}

} // namespace

bool sameJson(const QJsonValue &a, const QJsonValue &b) {
    if (a.isObject() && b.isObject()) {
        const QJsonObject first = a.toObject(), second = b.toObject();
        for (const QString &key : keysOf(first, second))
            if (!sameJson(first.value(key), second.value(key)))
                return false;
        return true;
    }
    if (a.isArray() && b.isArray()) {
        const QJsonArray first = a.toArray(), second = b.toArray();
        return std::equal(first.begin(), first.end(), second.begin(), second.end(),
                          [](const QJsonValue &x, const QJsonValue &y) { return sameJson(x, y); });
    }
    return a == b || (isNothing(a) && isNothing(b));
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
    QList<int> pairs(before.size(), -1);
    QSet<int> taken;
    const auto pairUp = [&](qsizetype row, const std::function<bool(const QJsonValue &)> &matches) {
        for (int i = 0; i < after.size(); ++i) {
            if (!taken.contains(i) && matches(after[i])) {
                taken << i;
                pairs[row] = i;
                return;
            }
        }
    };
    // Equal rows, if there are as many on both sides: which is which of those
    // makes no difference.
    for (qsizetype i = 0; i < before.size(); ++i) {
        const auto equal = [&](const QJsonValue &row) { return sameJson(row, before[i]); };
        if (countOf(before, equal) == countOf(after, equal))
            pairUp(i, equal);
    }
    // Then a changed row, by a name no other has on either side.
    for (qsizetype i = 0; i < before.size(); ++i) {
        const QString name = nameOf(before[i], key);
        const auto namesake = [&](const QJsonValue &row) { return nameOf(row, key) == name; };
        if (pairs[i] < 0 && !name.isEmpty() && countOf(before, namesake) == 1 && countOf(after, namesake) == 1)
            pairUp(i, namesake);
    }
    return pairs;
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

    const QList<int> pairs = pairRows(before, theirs, key);
    QList<int> unexplained; // rows of theirs that are new, or changed beyond recognition
    for (int i = 0; i < theirs.size(); ++i)
        if (!pairs.contains(i))
            unexplained << i;
    const auto takeEqual = [&](const QJsonValue &row) {
        for (const int i : std::as_const(unexplained))
            if (sameJson(theirs[i], row))
                return unexplained.removeOne(i);
        return false;
    };
    const auto nameIsTaken = [&](const QJsonValue &row) {
        const QString name = nameOf(row, key);
        return !name.isEmpty() && std::any_of(unexplained.cbegin(), unexplained.cend(),
                                              [&](int i) { return nameOf(theirs[i], key) == name; });
    };

    QList<Row> result = rowsOf(theirs);
    for (qsizetype i = 0; i < before.size(); ++i) {
        if (!kept[i] || sameJson(kept[i]->json, before[i]))
            continue;
        const QJsonValue &row = kept[i]->json;
        const int there = pairs[i];
        if (there < 0) {
            if (!takeEqual(row))
                return std::nullopt; // they removed or changed it
        } else if (sameJson(theirs[there], before[i])) {
            if (nameOf(row, key) != nameOf(before[i], key) && nameIsTaken(row))
                return std::nullopt;
            result[there].json = withMyChanges(theirs[there], before[i], row);
        } else if (!sameJson(theirs[there], row)) {
            return std::nullopt;
        }
    }

    QList<Row> added;
    for (const Row &row : mine) {
        if (row.from >= 0 || takeEqual(row.json))
            continue;
        if (nameIsTaken(row.json))
            return std::nullopt;
        added << row;
    }

    QSet<int> removed;
    for (qsizetype i = 0; i < before.size(); ++i) {
        if (kept[i])
            continue;
        const int there = pairs[i];
        // One of theirs may be this row, changed: that is for the user to see.
        if (there < 0 ? !unexplained.isEmpty() : !sameJson(theirs[there], before[i]))
            return std::nullopt;
        if (there >= 0)
            removed << there;
    }
    result.removeIf([&](const Row &row) { return removed.contains(row.from); });
    return result + added;
}
