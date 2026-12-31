#include "models.h"

#include <algorithm>

RowModel::RowModel(const QList<QByteArray> &roles, QObject *parent) : QAbstractListModel(parent) {
    m_roles[Qt::UserRole] = "key";
    for (const QByteArray &role : roles)
        m_roles[Qt::UserRole + int(m_roles.size())] = role;
}

QStringList RowModel::keys() const {
    QStringList all;
    all.reserve(m_rows.size());
    for (const Row &row : m_rows)
        all << row.key;
    return all;
}

int RowModel::rowOf(const QString &key) const {
    const auto it = std::find_if(m_rows.begin(), m_rows.end(), [&](const Row &row) { return row.key == key; });
    return it == m_rows.end() ? -1 : int(it - m_rows.begin());
}

int RowModel::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : int(m_rows.size());
}

QVariant RowModel::data(const QModelIndex &index, int role) const {
    if (!checkIndex(index, CheckIndexOption::IndexIsValid) || role < Qt::UserRole)
        return {};
    const Row &row = m_rows[index.row()];
    return role == Qt::UserRole ? QVariant(row.key) : row.values.value(role - Qt::UserRole - 1);
}

QHash<int, QByteArray> RowModel::roleNames() const {
    return m_roles;
}

void RowModel::update(const QList<Row> &rows) {
    QHash<QString, qsizetype> wanted; // key to its row
    wanted.reserve(rows.size());
    for (qsizetype i = 0; i < rows.size(); ++i)
        wanted.insert(rows[i].key, i);
    removeAllBut(wanted);
    sortLike(wanted);
    insertMissing(rows);
    takeValues(rows);
}

void RowModel::removeAllBut(const QHash<QString, qsizetype> &wanted) {
    for (qsizetype last = m_rows.size() - 1; last >= 0; --last) {
        if (wanted.contains(m_rows[last].key))
            continue;
        qsizetype first = last;
        while (first > 0 && !wanted.contains(m_rows[first - 1].key))
            --first;
        beginRemoveRows({}, int(first), int(last));
        m_rows.remove(first, last - first + 1);
        endRemoveRows();
        last = first;
    }
}

// Each step puts one more row in place. A row that has to go further down is
// moved itself, so renaming one item moves one row and not all that follow it.
void RowModel::sortLike(const QHash<QString, qsizetype> &wanted) {
    QList<qsizetype> order;
    order.reserve(m_rows.size());
    for (const Row &row : std::as_const(m_rows))
        order << wanted.value(row.key);
    QList<qsizetype> sorted = order;
    std::sort(sorted.begin(), sorted.end());

    for (qsizetype i = 0; i < order.size(); ++i) {
        if (order[i] == sorted[i])
            continue;
        qsizetype from = i, to = i;
        if (order[i + 1] == sorted[i])
            to = std::lower_bound(sorted.begin(), sorted.end(), order[i]) - sorted.begin();
        else
            from = order.indexOf(sorted[i], i);
        beginMoveRows({}, int(from), int(from), {}, int(to > from ? to + 1 : to));
        m_rows.move(from, to);
        order.move(from, to);
        endMoveRows();
    }
}

void RowModel::insertMissing(const QList<Row> &rows) {
    for (qsizetype i = 0; i < rows.size(); ++i) {
        const QString next = i < m_rows.size() ? m_rows[i].key : QString();
        qsizetype end = i;
        while (end < rows.size() && (i >= m_rows.size() || rows[end].key != next))
            ++end;
        if (end == i)
            continue;
        beginInsertRows({}, int(i), int(end - 1));
        m_rows.insert(i, end - i, Row());
        std::copy(rows.begin() + i, rows.begin() + end, m_rows.begin() + i);
        endInsertRows();
        i = end - 1;
    }
}

void RowModel::takeValues(const QList<Row> &rows) {
    for (qsizetype i = 0; i < rows.size(); ++i) {
        if (m_rows[i].values == rows[i].values)
            continue;
        m_rows[i].values = rows[i].values;
        emit dataChanged(index(int(i)), index(int(i)));
    }
}
