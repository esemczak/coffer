#pragma once

#include <QJsonObject>
#include <QMap>
#include <QObject>
#include <QStringList>
#include <QVariant>

#include <array>

#include "item.h"
#include "rowmerge.h"

// One item being edited: the JSON it came as, whole, and what was changed.
// Saves nothing itself. Nothing here is ever logged.
//
// A path is an Item::Field's key, down to one value: "name", "folderId",
// "favorite", "login.password", "login.uris.0.uri", "login.uris.0.match",
// "fields.1.name", also "value", "type" and "linkedId". Rows are counted as
// they are now, so removing one moves those after it up.
class Draft : public QObject {
    Q_OBJECT

public:
    // Any item will do, and all of it is kept.
    static Draft *edit(const Item &item);
    // Null for a type that can't be made here. The caller owns the draft.
    static Draft *create(int type, const QString &folderId);

    // Text is a QString and never null, "favorite" a bool, a field's type an
    // int, and "match" and "linkedId" an int or, if unset, invalid. For a list,
    // "login.uris" or "fields", it is the number of rows. Invalid if there is
    // no such path.
    QVariant value(const QString &path) const;
    // These change nothing and return false if they can't do it: there is no
    // such path, it can't hold that value, or it is an SSH key's.
    bool set(const QString &path, const QVariant &value);
    bool addRow(const QString &list); // at the end
    bool removeRow(const QString &list, int index);

    bool dirty() const;
    bool isNew() const { return m_new; }
    // Equal to the original where nothing was changed.
    QJsonObject toJson() const;
    // What must be put right before saving, as sentences to show.
    QStringList problems() const;

    // What both sides changed, and not in the same way. The path may be a whole
    // list, with a line for each row. The folder's is its id.
    struct Difference {
        QString path, label, mine, theirs;
        bool secret = false;
    };
    // `theirs` is the server's version of the same item. Empty for any other.
    QList<Difference> compare(const QJsonObject &theirs) const;
    // Makes `theirs` the original and keeps what was changed only here, and of
    // the differences those in `keepMine`. The rest is theirs. For another item
    // this changes nothing and returns false.
    bool rebase(const QJsonObject &theirs, const QStringList &keepMine);

private:
    struct List {
        QString path, key; // `key` is what its rows go by
        QList<Row> rows;
        bool changed = false;
    };
    struct Target;
    enum class Outcome { Theirs, Mine, Merged, Differs };

    Draft(QJsonObject original, bool isNew);

    void setOriginal(const QJsonObject &original);
    Target find(const QString &path) const;
    const List *list(const QString &path) const;
    void settle(List &list);
    Outcome outcome(const List &list, const QJsonObject &theirs, QList<Row> *merged) const;
    QString text(const List &list, const QJsonArray &rows) const;
    bool isSameItem(const QJsonObject &theirs) const;

    QJsonObject m_original;
    int m_type = 0;
    bool m_new = false;
    QMap<QString, QJsonValue> m_changes; // by path, all but the lists
    std::array<List, 2> m_lists;
};
