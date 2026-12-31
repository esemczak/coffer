#pragma once

#include <QObject>
#include <QProcess>
#include <QProcessEnvironment>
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
// - A two-step code can only be given as `--code`, which other programs of this
//   user can see while `bw login` runs. It works once.
//
// One of start(), login() and logout() at a time: each first ends a running
// `bw serve`, as two would overwrite each other's data. Callbacks run once,
// possibly before the function returns, but not after this object is gone.
class BwProcess : public QObject {
    Q_OBJECT

public:
    struct Login {
        QString email, password;
        QString server; // an https address; Bitwarden's US server when empty
        QString method, code; // two-step login: `bw`'s number for the method, and the code
        QString clientId, clientSecret; // an API key, instead of email and password
    };

    // dataDir becomes `bw`'s own data folder, and is made if missing.
    explicit BwProcess(const QString &dataDir, const QString &program = "bw", QObject *parent = nullptr);
    ~BwProcess() override;

    // For tests: how long to wait for the first answer of `bw serve`, for a
    // short command, and for a process to end before killing it.
    void setTimeouts(int startMs, int commandMs, int killMs);

    // Hands over the socket, to be closed by the receiver, once `bw` has
    // answered on it; or -1 and what went wrong. There is no other way in: a
    // `bw` that can't do this is not started on a network port instead.
    void start(std::function<void(int fd, QString error)> ready);
    void stop();

    // needsCode: ask for a two-step code and call again with it.
    void login(const Login &login, std::function<void(bool ok, QString error, bool needsCode)> done);
    void logout(std::function<void()> done);

signals:
    // `bw serve` ended by itself after a start that worked.
    void died();

private:
    using Ready = std::function<void(int fd, QString error)>;
    struct Result {
        bool ok = false;
        QString error;
    };

    QProcess *newProcess(const QStringList &arguments, int inheritedFd = -1);
    bool makeDataDir() const;

    void launchServe();
    void startFailed(const QString &error);
    // Tells `bw serve` to end, and returns the callback of a start this cut short.
    Ready endServe();
    void afterServe(std::function<void()> next);

    void runCommand(const QStringList &arguments, const QMap<QString, QString> &environment, int inheritedFd,
                    std::function<void(Result)> done);
    void runLogin(const Login &login, std::function<void(bool, QString, bool)> done);

    const QString m_dataDir;
    const QString m_program;
    int m_startMs = 30000, m_commandMs = 90000, m_killMs = 1000;

    QProcess *m_serve = nullptr;
    QList<QProcess *> m_ending;
    QList<std::function<void()>> m_afterServe;
    Ready m_ready; // set while a start is under way
    std::unique_ptr<BwClient> m_probe;
};
