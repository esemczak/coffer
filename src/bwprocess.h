#pragma once

#include <QObject>
#include <QProcess>
#include <QTimer>
#include <functional>
#include <memory>

class BwClient;

// Runs Bitwarden's `bw`: `bw serve` on a private socket for as long as the app
// is open, and the short commands that log in and out.
//
// How secrets reach it, checked against the real `bw`:
// - The master password for `bw login` goes through an inherited pipe, with
//   `--passwordfile /dev/fd/N`. No environment variable is needed.
// - The API key can only be given in BW_CLIENTID and BW_CLIENTSECRET, set for
//   that one process.
// - `bw login` asks for a code on stderr and reads it from stdin, which may be
//   a pipe. (`--code` would show it to other programs, and does not take the
//   code for a new device.)
//
// One `bw` at a time, as two would overwrite each other's data: start(),
// checkLogin(), login() and logout() each first end whatever runs, and tell its caller that
// it was stopped. A logout cut short this way may have left data behind.
// Callbacks run once, possibly before the function returns, but not after this
// object is gone. They may call it again or delete it.
//
// Lives on the main thread: `bw` is killed when the thread that started it ends.
class BwProcess : public QObject {
    Q_OBJECT

public:
    struct Login {
        QString email, password;
        QString server; // an https address; Bitwarden's US server when empty
        QString method; // two-step login: `bw`'s number for it, needed when the account has several
        QString clientId, clientSecret; // an API key, instead of email and password
    };
    enum class Code {
        TwoStep,
        NewDevice, // mailed to the account's address
    };

    enum class Account {
        LoggedIn,
        LoggedOut,
        Unknown, // it could not be found out, and the error says why
    };

    // dataDir becomes `bw`'s own data folder, with a home for it inside, and is
    // made if missing.
    explicit BwProcess(const QString &dataDir, const QString &program = "bw", QObject *parent = nullptr);
    ~BwProcess() override;

    // For tests: how long to wait for start(), for a short command, for a
    // process to end before killing it, and for the person to find a code.
    void setTimeouts(int startMs, int commandMs, int killMs, int codeMs = 600000);

    // Hands over the socket, to be closed by the receiver, once `bw` has
    // answered on it; or -1 and what went wrong. There is no other way in: a
    // `bw` that can't do this is not started on a network port instead.
    void start(std::function<void(int fd, QString error)> ready);
    // Ends `bw serve`; a login goes on. `ended` runs once nothing that was told
    // to end is left.
    void stop(std::function<void()> ended = {});

    // start() can't tell why `bw serve` ended, which it also does when nobody
    // is logged in. The error is always our own text.
    void checkLogin(std::function<void(Account, QString error)> done);

    // The error of a login that must be tried again with Login::method set.
    static QString needsMethod();

    // askCode runs each time `bw` asks for a code; sendCode() answers it, and
    // the same login goes on.
    void login(const Login &login, std::function<void(Code)> askCode, std::function<void(bool ok, QString error)> done);
    // False, and nothing done, unless a code is being asked for and this can be one.
    bool sendCode(const QString &code);
    void cancelLogin();

    // Not ok means the account's data may still be on disk. Having been logged
    // out already is ok.
    void logout(std::function<void(bool ok, QString error)> done);

signals:
    // `bw serve` ended by itself after a start that worked.
    void died();

private:
    using Ready = std::function<void(int fd, QString error)>;
    using Done = std::function<void(bool ok, QString error)>;
    struct Attempt; // a login under way
    struct Command; // a logout or check under way

    QProcess *newProcess(const QStringList &arguments, int inheritedFd = -1);
    bool makeDataDir() const;

    void launchServe();
    void startFailed(const QString &error);
    // Ends what runs, and returns what tells the callers this cut short, to be
    // called last.
    std::function<void()> endAll();
    Ready endServe();
    void end(QProcess *process);
    void afterEnding(std::function<void()> next);

    // Runs a short command as the one thing `bw` does.
    void command(const QStringList &arguments, Done done);
    // The error is the last line it wrote.
    QProcess *runCommand(const QStringList &arguments, Done done);

    void configureServer(const std::shared_ptr<Attempt> &attempt);
    void launchLogin(const std::shared_ptr<Attempt> &attempt);
    void hearLogin(const std::shared_ptr<Attempt> &attempt);
    void finishLogin(const std::shared_ptr<Attempt> &attempt, bool ok, const QString &error);

    const QString m_dataDir;
    const QString m_program;
    int m_startMs = 30000, m_commandMs = 90000, m_killMs = 1000, m_codeMs = 600000;

    QProcess *m_serve = nullptr;
    QList<QProcess *> m_ending;
    QList<std::function<void()>> m_afterEnding;
    Ready m_ready; // set while a start is under way
    QTimer m_startLimit;
    std::shared_ptr<Attempt> m_login; // set while a login is under way
    std::shared_ptr<Command> m_command; // set while a logout or check is under way
    std::unique_ptr<BwClient> m_probe;
};
