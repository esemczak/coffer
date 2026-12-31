#pragma once

#include <QObject>
#include <QPointer>
#include <QTimer>
#include <functional>

#include "engine.h"

struct ApiReply;

// Whether there is an account, and whether its vault is open. Locking shows at
// once here, while `bw` may still need a moment: see exposed().
class Session : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString stage READ stage NOTIFY changed)
    Q_PROPERTY(QString message READ message NOTIFY changed)
    Q_PROPERTY(bool offline READ offline NOTIFY changed)
    Q_PROPERTY(bool loggingIn READ loggingIn NOTIFY changed)
    Q_PROPERTY(QString codeAsked READ codeAsked NOTIFY changed)
    Q_PROPERTY(bool needsMethod READ needsMethod NOTIFY changed)

public:
    enum State { Starting, Broken, LoggedOut, Locked, Unlocking, Unlocked };

    explicit Session(Engine *engine, QObject *parent = nullptr);

    // For tests: how long `bw` may take to confirm a lock before it is ended.
    void setLockLimit(int ms) { m_lockLimitMs = ms; }

    // Gets the master password of each unlock as it is sent, for a key made from
    // it. It must not keep it. Not a signal, as QML could listen to that.
    void setPasswordUse(std::function<void(const QString &)> use) { m_passwordUse = std::move(use); }

    State state() const { return m_state; }
    // Whether being logged out was asked for here, and not found at a start.
    bool logOutAsked() const { return m_logOutAsked; }
    QString stage() const; // the state's name, for QML
    // Whose vault was opened, by what `bw` says after each unlock: its user and
    // its server, in a form only to compare. Empty while that isn't known, and
    // if it can't be learnt; accountTold() comes with the answer.
    QByteArray account() const { return m_account; }
    bool askingAccount() const { return m_askingAccount; }
    // What a reply to GET /status says of that. Empty if anything is missing.
    static QByteArray accountIn(const ApiReply &status);
    // What went wrong, in plain words fit to show; or empty.
    QString message() const { return m_message; }
    // The last sync failed, so the vault may be out of date.
    bool offline() const { return m_offline; }
    bool loggingIn() const { return m_loggingIn; }
    QString codeAsked() const { return m_codeAsked; } // "twoStep", "newDevice" or empty
    // The last login failed because the account has several two-step methods.
    bool needsMethod() const { return m_needsMethod; }
    // `bw` may still hold the vault's keys: from the moment it gets the
    // password until it has confirmed a lock, or is gone.
    bool exposed() const { return m_exposed; }

    // Whether there is something a lock must take away: the vault, or a login
    // under way with its password.
    bool guarded() const { return m_guarded; }

    void begin(); // once, when everything is connected
    Q_INVOKABLE void retry(); // out of Broken

    Q_INVOKABLE void logIn(const QString &server, const QString &email, const QString &password, const QString &method);
    Q_INVOKABLE void logInWithKey(const QString &server, const QString &clientId, const QString &clientSecret);
    Q_INVOKABLE void sendCode(const QString &code);
    Q_INVOKABLE void cancelLogin();
    Q_INVOKABLE void logOut(); // while locked

    Q_INVOKABLE void unlock(const QString &password);
    // Safe at any time. A login under way is given up, and its password dropped.
    void lock();
    // Whether this is the master password, asked while the vault is open. It
    // stays open either way. NoAnswer is also for a vault that isn't, or was
    // locked meanwhile.
    enum Check { Right, Wrong, NoAnswer };
    void checkPassword(const QString &password, std::function<void(Check)> done);

    // Locks, ends `bw`, then runs `done`. Nothing else works afterwards.
    void quit(std::function<void()> done);

signals:
    void changed();
    void stateChanged();
    // Whatever came from the vault must go now.
    void aboutToLock();
    void guardedChanged();
    void accountTold(); // or not: see account()
    // The first sync after an unlock worked: read everything again.
    void synced();
    // `email` is empty after a login with an API key.
    void loggedIn(QString server, QString email);

private:
    // The callback, dropped once this is gone or something newer has begun.
    template <typename F> auto current(F callback) {
        return [self = QPointer<Session>(this), epoch = m_epoch, callback](auto &&...arguments) {
            if (self && self->m_epoch == epoch)
                callback(arguments...);
        };
    }

    void setState(State state);
    void setExposed(bool exposed);
    void dropPassword();
    void updateGuarded();
    // The reason is shown if nobody turns out to be logged in.
    void check(const QString &ifLoggedOut = {});
    void giveUpLogin(const QString &reason);
    void start();
    void whyNoStart(const QString &error);
    void logIn(const Engine::Login &login);
    void forgetLogin();
    void unlocked(const ApiReply &reply);
    void seal();
    void sealed();
    void endEngine();
    void finishQuit();
    void died();
    void lost();

    Engine *const m_engine;
    State m_state = Starting;
    QString m_message;
    bool m_offline = false;
    bool m_loggingIn = false;
    bool m_loggingOut = false;
    QString m_codeAsked;
    bool m_needsMethod = false;
    bool m_exposed = false;
    bool m_guarded = false;
    // From a login with email, until the start after it has unlocked the vault
    // with it. The person would have to type it twice otherwise.
    QString m_password;
    quint64 m_epoch = 0; // raised by whatever makes answers still on their way meaningless
    quint64 m_seals = 0;
    quint64 m_sealing = 0; // the lock being confirmed, or 0
    QTimer m_lockLimit;
    int m_lockLimitMs = 1500;
    std::function<void()> m_quitDone;
    std::function<void(const QString &)> m_passwordUse;
    bool m_logOutAsked = false;
    QByteArray m_account;
    bool m_askingAccount = false;
    bool m_quitting = false;
};
