#pragma once

#include <QJsonArray>
#include <QList>
#include <QString>

#include <optional>

// Lists inside an item, its websites and custom fields, compared and merged row
// by row. The rows have no ids, so what can't be told for certain is not merged.

// What a value says, however it is said: equal for two that say the same.
// Missing, null, an empty text and an empty list or object are all nothing, and
// a number is the same as its text. Holds secrets if the value does.
QString meaning(const QJsonValue &value);
bool sameJson(const QJsonValue &a, const QJsonValue &b);

struct Row {
    QJsonValue json;
    int from = -1; // which row of the original it was, or -1 for a new one
};

QList<Row> rowsOf(const QJsonArray &list);
QJsonArray listOf(const QList<Row> &rows);

// `original` with what `mine` changed in `before` changed in it too.
QJsonValue withMyChanges(const QJsonValue &original, const QJsonValue &before, const QJsonValue &mine);

// For each row of `before`, where it is in `after`, or -1 if that is not
// certain. `key` is what a row goes by, such as "name".
QList<int> pairRows(const QJsonArray &before, const QJsonArray &after, const QString &key);

// `theirs` with my changes to `before` made in it, each row then from `theirs`.
// Null if the two sets of changes may touch the same row.
std::optional<QList<Row>> mergeRows(const QJsonArray &before, const QList<Row> &mine, const QJsonArray &theirs,
                                    const QString &key);
