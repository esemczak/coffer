#pragma once

#include <QByteArray>
#include <QObject>
#include <QThreadPool>
#include <memory>
#include <optional>

// Keeps one unsaved draft while the vault is locked, encrypted and only in
// memory: AES-256-GCM, with a key that scrypt makes from the master password.
// All of that is OpenSSL's; this only holds the bytes and the keys. What the
// draft is, and when the vault locks, is up to the caller.
//
// Each unlock has a salt and a key of its own. The password is wiped once the
// keys are made, the keys at the lock.
class SealedDraft : public QObject {
    Q_OBJECT

public:
    explicit SealedDraft(QObject *parent = nullptr);
    ~SealedDraft() override; // waits for a key that is being made, as scrypt can't be stopped

    // The vault is being unlocked with this: makes the key for the next seal(),
    // and the one that opens what waits. Not on this thread; made() follows.
    void makeKeys(const QString &password);
    // For locking, and for a password that turned out to be wrong. Wipes the
    // keys, but one that is still being made, and the password with it, only
    // once scrypt is done, as that can't be stopped.
    void dropKeys();
    bool ready() const; // nothing is being made any more, whether or not it worked

    // Encrypts this in place of whatever waited, and wipes it either way. False
    // if it could not: there is no key yet, or OpenSSL failed. Nothing waits then.
    // `owner` tells the account it belongs to: it is bound to that, and not
    // sealed at all if that is empty.
    [[nodiscard]] bool seal(QByteArray &plain, const QByteArray &owner);
    bool waiting() const { return !m_sealed.isEmpty(); }
    bool belongsTo(const QByteArray &owner) const { return !owner.isEmpty() && m_owner == owner; }
    // Whether the last unlock made the key for the next seal().
    bool canSeal() const;
    // Whether both keys were made, so what waits can be tried, and be kept again
    // at the next lock.
    bool canOpen() const;
    // What waited. wipe() it after use. Null, and forgotten too, if the password
    // or the owner was another one or a byte has changed. Null, and it goes on waiting, if
    // not canOpen().
    std::optional<QByteArray> open(const QByteArray &owner);
    void drop();

    static void wipe(QByteArray &bytes);

    // For tests: scrypt's N, as they unlock too often for the real one; where
    // keys are made, to hold that up; and what is kept: salt, nonce, tag, text.
    void setWork(quint64 n) { m_work = m_openingWork = n; }
    void setNextWork(quint64 n) { m_work = n; } // only for the key of the next seal()
    QThreadPool *pool() { return &m_pool; }
    QByteArray sealed() const { return m_sealed; }
    void setSealed(const QByteArray &sealed) { m_sealed = sealed; }

signals:
    void made(); // ready() now

private:
    struct Password;
    struct Key;
    std::shared_ptr<Key> make(const QByteArray &salt, quint64 work, const std::shared_ptr<Password> &password);

    // What OWASP advises for scrypt. It takes 128 MB for as long as it runs.
    quint64 m_work = 1 << 17, m_openingWork = m_work;
    std::shared_ptr<Key> m_key, m_opening; // for the next seal(), and for what waits
    QByteArray m_sealed, m_owner;
    QThreadPool m_pool;
};
