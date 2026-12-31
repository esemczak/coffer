#pragma once

#include <QByteArray>
#include <QLocalServer>
#include <QObject>
#include <QString>
#include <functional>

class QLocalSocket;
class QWindow;

// One Coffer for each data folder, as two would run a `bw` each on the same
// data: a lock in one leaves the other open, and a logout deletes the data
// under it.
//
// The lock is the kernel's, on the folder itself: it goes with the process,
// however that ends, and holds for any program that opens the same folder,
// whatever path leads there. A socket in the session's runtime folder, for this
// user only, takes one thing: "come forward", with the launcher's activation
// token. Without a runtime folder the lock holds all the same.
class OneInstance : public QObject {
    Q_OBJECT

public:
    enum Result {
        First,     // this process holds the lock, until it ends
        Forwarded, // another does, and comes forward
        NoAnswer,  // another does, and said nothing
        NoFolder,  // the folder can't be made or locked
    };
    // False to give no answer, as while quitting.
    using Forward = std::function<bool(const QByteArray &token)>;

    // `runtimeFolder` may be empty.
    OneInstance(const QString &dataFolder, const QString &runtimeFolder, QObject *parent = nullptr);
    ~OneInstance() override;

    // Before anything is done with the folder. Waits this long at most for the
    // one that has the lock to answer, or to finish quitting.
    Result claim(const QByteArray &token, int waitMs = 5000);
    void setForward(Forward forward) { m_forward = std::move(forward); }

    // For tests: how long a connection may take to say what it wants.
    void setPatience(int ms) { m_patienceMs = ms; }
    QString socketPath() const { return m_socket; }

private:
    bool lock();
    void listen();
    void hear(QLocalSocket *socket);
    bool ask(const QByteArray &token, int waitMs) const;

    QString m_folder, m_runtime, m_socket;
    int m_fd = -1, m_patienceMs = 1000;
    QLocalServer m_server;
    int m_open = 0;
    Forward m_forward;
};

// Brings the window to the front and gives it the keyboard, or if the
// compositor doesn't, has it ask for attention. Nothing in it changes.
void comeForward(QWindow *window, const QByteArray &token);
