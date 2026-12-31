#pragma once

#include <QAbstractListModel>
#include <QVariant>

// A list of rows, each known by its key. New contents change the rows in
// place, so the selection and scroll position of a view on it survive.
class RowModel : public QAbstractListModel {
    Q_OBJECT

public:
    struct Row {
        QString key;
        QVariantList values; // one for each role after "key"
    };

    // Each row has the role "key", then these.
    explicit RowModel(const QList<QByteArray> &roles, QObject *parent = nullptr);

    void update(const QList<Row> &rows);
    QStringList keys() const;
    // -1 if it is not here.
    Q_INVOKABLE int rowOf(const QString &key) const;

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

private:
    void removeAllBut(const QHash<QString, qsizetype> &wanted);
    void sortLike(const QHash<QString, qsizetype> &wanted);
    void insertMissing(const QList<Row> &rows);
    void takeValues(const QList<Row> &rows);

    QHash<int, QByteArray> m_roles;
    QList<Row> m_rows;
};
