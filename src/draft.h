#pragma once

#include <QJsonObject>
#include <QMap>
#include <QObject>
#include <QStringList>
#include <QVariant>

#include <array>
#include <optional>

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

    // The path of what Item::fields() shows under `key`, as the rows are now:
    // "folderId" for "folder", "fields.1.value" for "fields.1", or its
    // "linkedId" if it is a linked field. Empty if there is none that can be read.
    QString pathOf(const QString &key) const;

    // Text is a QString and never null, "favorite" a bool, a field's type an
    // int, and "match" and "linkedId" an int or, if unset, invalid. For a list,
    // "login.uris" or "fields", it is the number of rows. Invalid if there is
    // no such path.
    QVariant value(const QString &path) const;
    // These change nothing and return false if they can't do it: there is no
    // such path, it can't hold that value, or it is an SSH key's. Nor can they,
    // or rebase(), while VaultChanges saves the draft: what comes back is
    // compared with it as it was sent.
    [[nodiscard]] bool set(const QString &path, const QVariant &value);
    [[nodiscard]] bool addRow(const QString &list); // at the end
    [[nodiscard]] bool removeRow(const QString &list, int index);
    bool isAdded(const QString &list, int index) const; // here, and not a row of the original

    // The whole draft, readable, and that draft again: for keeping one while the
    // vault is locked. The caller owns the draft. Null if this isn't one.
    QJsonObject store() const;
    static Draft *restore(const QJsonObject &stored);

    bool dirty() const;
    bool isNew() const { return m_new; }
    // Equal to the original where nothing was changed.
    QJsonObject toJson() const;
    // What must be put right before saving, as sentences to show.
    QStringList problems() const;

    // One website or custom field, in words.
    struct ListRow {
        QString label, value; // a website has no value
        QString note;         // such as "hidden", or how a website is matched
        bool secret = false;  // the value is
    };

    // What both sides changed, and not in the same way. The folder's is its id.
    //
    // A list that can't be merged for certain is one difference: `mine` and
    // `theirs` have a line for each row, and choosing a side takes all its rows
    // and none of the other's, those no one disagrees about too. The form must
    // say so, and show the rows that each choice loses.
    struct Difference {
        QString path, label, mine, theirs;
        bool secret = false; // for a list, if any of its values is
        bool wholeList = false;
        QList<ListRow> lostKeepingMine;   // rows of theirs
        QList<ListRow> lostKeepingTheirs; // rows of mine
    };

    // The draft as it was then against one version of the server's.
    class Comparison {
    public:
        // Empty if the two can be merged without asking.
        QList<Difference> differences() const { return m_differences; }
        QJsonObject theirs() const { return m_theirs; }

    private:
        friend class Draft;
        QList<Difference> m_differences;
        QJsonObject m_theirs;
        quint64 m_state = 0; // the draft's
        // My rows as they go into theirs, for each list that has any.
        std::array<std::optional<QList<Row>>, 2> m_rows;
    };

    // Null if `theirs` can't be compared: it is another item or type, has no
    // revisionDate, or holds something other than it should where this could
    // change it. That is not "no conflict": nothing may be saved then.
    //
    // A draft from create() has no id, so it takes any item of its type, for
    // one that turns out to have been saved. The caller must be sure that it is
    // the right one: after a rebase the draft is an edit of that item.
    [[nodiscard]] std::optional<Comparison> compare(const QJsonObject &theirs) const;
    // Makes the compared version the original and keeps what was changed only
    // here, and of the differences those in `keepMine`. The rest is theirs.
    // Changes nothing and returns false if the draft was changed or rebased
    // since, or it is another draft's: compare again, and ask again. Also if
    // `keepMine` has anything but the paths of differences.
    //
    // It also takes a version that is now shared, in the trash or archived. Ask
    // Item::canEdit() of toJson() before saving.
    [[nodiscard]] bool rebase(const Comparison &comparison, const QStringList &keepMine);

private:
    friend class VaultChanges;
    struct List {
        QString path, key; // `key` is what its rows go by
        QList<Row> rows;
        bool changed = false;
    };
    struct Target;

    Draft(QJsonObject original, bool isNew);

    void setOriginal(const QJsonObject &original);
    Target find(const QString &path) const;
    const List *list(const QString &path) const;
    void settle(List &list);
    // Null if theirs will do as it is.
    std::optional<QList<Row>> myRows(const List &list, const QJsonObject &theirs, bool *differs) const;
    ListRow inWords(const List &list, const QJsonValue &row) const;
    Difference listDifference(const List &list, const QString &label, const QJsonObject &theirs) const;
    bool isSameItem(const QJsonObject &theirs) const;

    QJsonObject m_original;
    int m_type = 0;
    bool m_new = false;
    bool m_held = false; // being saved
    const quint64 m_number; // no other draft's, not even a deleted one's
    quint64 m_state = 0; // never the same twice, in any draft
    QMap<QString, QJsonValue> m_changes; // by path, all but the lists
    std::array<List, 2> m_lists;
};
