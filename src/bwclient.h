#pragma once

#include <QQueue>
#include <QSocketNotifier>
#include <QTimer>
#include <memory>

#include "httpframe.h"
#include "vaultapi.h"

// The vault over the private socket to `bw serve`, one request at a time.
// Nothing here is ever logged: requests and replies hold secrets.
class BwClient : public VaultApi {
    Q_OBJECT

public:
    // A request may run for timeoutMs, and a sync three times as long: on a
    // network that drops everything, the kernel gives up after about 127
    // seconds, and `bw` then says so itself. Waiting for its turn is free.
    explicit BwClient(int timeoutMs = 60000, QObject *parent = nullptr);
    ~BwClient() override;

    // Takes ownership of fd, a connected socket, and lets go of any earlier one.
    void attach(int fd);
    // Closes the socket. The running call ends as Unknown, waiting ones as Refused.
    void detach();

    void call(const QByteArray &method, const QByteArray &path, const std::optional<QJsonObject> &body,
              Done done) override;

private:
    struct Request {
        QByteArray bytes;
        bool write = false; // changes the vault
        int limitMs = 0;
        Done done;
    };
    struct Finished {
        Done done;
        ApiReply reply;
    };
    struct LaterDeleter {
        void operator()(QSocketNotifier *notifier) const;
    };
    using Notifier = std::unique_ptr<QSocketNotifier, LaterDeleter>;

    // The same, when it was not asked for: tells of it first, so that nobody
    // takes the calls' ends for the whole story.
    void lose();
    // Closes the socket and returns every call's end, for the caller to run
    // once nothing of this object is needed any more.
    QList<Finished> disconnectAll();
    static void run(const QList<Finished> &finished);

    void sendNext();
    void send();
    void receive();
    bool socketQuiet() const;

    const int m_timeoutMs;
    int m_fd = -1;
    Notifier m_readable, m_writable;
    QTimer m_timeout;
    HttpFrame::Parser m_parser;
    QQueue<Request> m_waiting;
    std::optional<Request> m_running;
    qsizetype m_sent = 0; // bytes of the running request the socket has taken
};
