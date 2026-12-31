#pragma once

#include <QObject>
#include <QTimer>
#include <functional>
#include <optional>

#include "vault.h"

// The item in the details pane: its fields as they may be seen now. A hidden
// secret is not in `fields` at all, only dots that say nothing of its length.
class OpenItem : public QObject {
    Q_OBJECT
    // Roles: key, label, value (what to draw), kind ("title", "text", "secret"
    // or "code"), shown (false while a secret is hidden), site.
    Q_PROPERTY(RowModel *fields READ rows CONSTANT)
    Q_PROPERTY(QString type READ type NOTIFY changed) // in words
    Q_PROPERTY(QString note READ note NOTIFY changed) // what else there is to say of it
    // The one-time code that shows: how long it is good, and of how much.
    // 0 while none shows.
    Q_PROPERTY(int codeLeft READ codeLeft NOTIFY codeLeftChanged)
    Q_PROPERTY(int codePeriod READ codePeriod NOTIFY codeLeftChanged)

public:
    // Both must outlive this.
    OpenItem(VaultApi *api, const Vault *vault, QObject *parent = nullptr);

    // Another item than before is hidden, and needs its password again. The
    // same one is read again.
    void open(const QString &id);
    void clear();

    QString id() const { return m_id; }
    const Item *item() const { return m_vault->item(m_id); }
    // The item's name as the first, then Vault's.
    QList<Item::Field> fields() const;
    std::optional<Item::Field> field(const QString &key) const;
    // A one-time code is one too.
    static bool isSecret(const Item::Field &field);
    static bool isCopiedAsSecret(const Item::Field &field) { return isSecret(field) || field.free; }
    static bool isCode(const Item::Field &field);
    static bool hasLines(const Item::Field &field); // may have more than one

    // Whether the master password has to be given before a secret is shown or
    // copied, and that it was.
    bool needsPassword() const;
    void permit() { m_permitted = true; }

    bool revealed() const { return m_revealed; }
    void reveal(bool shown);
    // Shows one secret while the keyboard is in its text; empty for none.
    void peek(const QString &key);
    QString code() const { return m_code; } // that shows, or empty
    bool codeFailed() const { return m_codeFailed; } // none was to be had for this period

    // Asks for the item's one-time code: empty if there was none to be had.
    // Never answers after clear().
    void requestCode(std::function<void(const QString &)> done);
    // If the period of the one that shows is over, asks for the next. Runs by
    // itself, too.
    void refreshCode() { if (!m_code.isEmpty()) tick(); }
    // One just asked for, to show without asking again; empty if none came.
    void takeCode(const QString &code);

    // Whether the window can be seen. If not, no code is kept: it would have to
    // be renewed again and again. Back in sight, it is asked for at once.
    void setInSight(bool inSight);
    bool inSight() const { return m_inSight; }
    // Somebody is back: if there was no code to be had, tries once more.
    void lookAgain();

    // For tests: milliseconds since 1970.
    void setClock(std::function<qint64()> clock) { m_clock = std::move(clock); }

    RowModel *rows() { return &m_rows; }
    QString type() const;
    QString note() const;
    int codeLeft() const { return m_codeLeft; }
    int codePeriod() const { return m_codeLeft ? period() : 0; }

signals:
    void changed();
    void codeLeftChanged();

private:
    bool isShown(const Item::Field &field) const;
    int period() const; // of its codes, in seconds
    qint64 round() const; // the number of the period now
    void requestCode(int tries, std::function<void(const QString &)> done);
    void update();
    void updateCode();
    void tick();
    void setCodeLeft(int seconds);

    VaultApi *const m_api;
    const Vault *const m_vault;
    std::function<qint64()> m_clock;
    RowModel m_rows;
    QString m_id;
    bool m_permitted = false;
    bool m_revealed = false;
    bool m_inSight = true;
    QString m_peeked;
    int m_opened = 0;  // raised by open() of another item
    int m_cleared = 0; // raised by clear()

    QString m_code;
    qint64 m_codeRound = 0;
    bool m_codeAsked = false;
    bool m_codeFailed = false;
    int m_codeLeft = 0;
    QTimer m_ticker;
};
