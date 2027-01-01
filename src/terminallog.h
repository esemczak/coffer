#pragma once

#include <QAbstractListModel>
#include <QTimer>
#include <optional>
#include <utility>

#include "vault.h"

// The lines of the terminal along the bottom: jokes about what just happened.
//
// It can't be handed a secret. Events come by name, with an id, a field's key,
// a number or a yes or no. The names of items, folders and Bitwarden's own
// fields it looks up in the vault itself, so any other text given for an id
// finds nothing, and is not repeated. Custom fields it doesn't name.
class TerminalLog : public QAbstractListModel {
    Q_OBJECT
    // How many characters a line has room for, and how many lines are in sight.
    // Set by QML.
    Q_PROPERTY(int columns MEMBER m_columns)
    Q_PROPERTY(int rows MEMBER m_rows)

public:
    enum Kind { Plain, Bright, Bad, Output }; // Output: of a command, without a prompt
    static constexpr int most = 200; // lines

    // `vault` must outlive this.
    explicit TerminalLog(const Vault *vault, QObject *parent = nullptr);

    void unlocked();
    void denied(); // a password was wrong
    void vaultRead();
    void syncStarted();
    void syncEnded(bool worked);
    void effectsTurned(bool on);

    // The cursor came to an item. Told a moment later, if it stayed there.
    void reached(const QString &itemId);
    void setMoment(int ms) { m_reaching.setInterval(ms); } // for tests
    // The one the vault shows now. An item of the last one is not told of any more.
    void placeOpened();
    void placeReached(); // that too, but only told a moment later, if it stays so
    void searched(int hits); // never for what
    void secretsTurned(bool shown);
    void siteOpened(const QString &itemId);

    // `seconds` until it is cleared from the clipboard, or 0 for never.
    void fieldCopied(const QString &itemId, const QString &fieldKey, bool whole, int seconds);
    void rowCopied(const QString &rowKey); // the name of an item, or of a row of the sidebar
    void clipboardCleared();

    // Only once it has happened. The names are looked up as they are now.
    void itemSaved(const QString &itemId);
    void itemTrashed(const QString &itemId);
    void itemRestored(const QString &itemId);
    void itemMoved(const QString &itemId); // to the folder it is in now
    void folderMade(const QString &folderId);
    void folderRenamed(const QString &folderId);

    // What the keys typed so far can become: keys and what they do, in columns
    // as ls prints them. Only for texts of the app's own.
    void offered(const QString &typed, const QList<std::pair<QString, QString>> &options);

    // For locking and quitting.
    void clear();

    // Roles: text, kind, and number, which no other line has or had.
    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

signals:
    void happened(int kind);

private:
    struct Line {
        QString text;
        Kind kind;
        int number;
    };

    void say(const QString &text, Kind kind = Plain);
    void joke();
    void tellPlace();
    void dropItem();
    void tellReached(); // now, a place and an item that are still due
    QString itemName(const QString &id) const;
    void tellOf(const QString &line, const QString &name); // if there is one

    const Vault *const m_vault;
    QList<Line> m_lines;
    int m_number = 0;
    int m_columns = 80, m_rows = 5;
    QTimer m_reaching;
    QString m_reached; // the last item told of, or about to be
    bool m_due = false;
    std::optional<Filter> m_place; // the last told of
    bool m_placeDue = false;
};
