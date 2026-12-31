#include "bwclient.h"

#include <QJsonDocument>
#include <QPointer>
#include <QRegularExpression>

#include <cerrno>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {

// For a change to the vault, `bw` answers 400 both when it was turned down and
// when the server's answer got lost, after perhaps saving it. Only its own
// check of the item and a 4xx from the server say for certain it was not made.
// The rest of the message may be any text of the server's, or of something in
// between, so one status that leaves it open outweighs all else in there.
//
// `reason` is left empty then: that text is no word of the server's on this.
ApiReply::Kind failedWrite(const QString &message, QString *reason) {
    static const QRegularExpression statusCode("(?:status code |\"statusCode\"\\s*:\\s*)([0-9]{3})\\b");
    bool refused = message == "Not found.";
    for (auto it = statusCode.globalMatch(message); it.hasNext();) {
        const int status = it.next().captured(1).toInt();
        if (status < 400 || status >= 500 || status == 408)
            return ApiReply::Unknown;
        refused = true;
    }
    *reason = message;
    // Bitwarden's servers and Vaultwarden word this differently.
    if (message.contains("is out of date"))
        return ApiReply::Conflict;
    return refused ? ApiReply::Refused : ApiReply::Unknown;
}

ApiReply unknown() {
    return {ApiReply::Unknown, {}, BwClient::tr("No usable answer came back, so this may or may not have been done.")};
}

ApiReply closed() {
    return {ApiReply::Refused, {}, BwClient::tr("The connection to bw is closed."), {}, false};
}

ApiReply interpret(const HttpFrame::Reply &reply, bool write) {
    const QJsonObject json = QJsonDocument::fromJson(reply.body).object();
    const QJsonValue success = json.value("success");
    if (success.isBool() && success.toBool() && reply.status == 200)
        return {ApiReply::Ok, json.value("data"), {}};
    const QString message = json.value("message").toString();
    if (!success.isBool() || success.toBool() || message.isEmpty())
        return unknown();
    if (message == "Vault is locked.")
        return {ApiReply::Locked, {}, message};
    if (!write)
        return {ApiReply::Refused, {}, message};
    QString reason;
    const auto kind = failedWrite(message, &reason);
    if (kind != ApiReply::Unknown)
        return {kind, {}, message};
    ApiReply open = unknown();
    open.reason = reason;
    return open;
}

} // namespace

// Not at once: it may be the notifier now signalling.
void BwClient::LaterDeleter::operator()(QSocketNotifier *notifier) const {
    notifier->setEnabled(false);
    notifier->deleteLater();
}

BwClient::BwClient(int timeoutMs, QObject *parent) : VaultApi(parent), m_timeoutMs(timeoutMs) {
    m_timeout.setSingleShot(true);
    connect(&m_timeout, &QTimer::timeout, this, &BwClient::lose);
}

BwClient::~BwClient() {
    detach();
}

void BwClient::attach(int fd) {
    const auto finished = disconnectAll();
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    m_fd = fd;
    m_readable.reset(new QSocketNotifier(fd, QSocketNotifier::Read));
    m_writable.reset(new QSocketNotifier(fd, QSocketNotifier::Write));
    m_writable->setEnabled(false);
    connect(m_readable.get(), &QSocketNotifier::activated, this, &BwClient::receive);
    connect(m_writable.get(), &QSocketNotifier::activated, this, &BwClient::send);
    run(finished);
}

void BwClient::detach() {
    run(disconnectAll());
}

void BwClient::lose() {
    const auto finished = disconnectAll();
    emit lost();
    run(finished);
}

void BwClient::call(const QByteArray &method, const QByteArray &path, const std::optional<QJsonObject> &body,
                    Done done) {
    const QByteArray bytes = HttpFrame::request(method, path, body);
    if (bytes.isEmpty()) {
        run({{std::move(done), {ApiReply::Refused, {}, tr("This request can't be sent."), {}, false}}});
        return;
    }
    if (m_fd < 0) {
        run({{std::move(done), closed()}});
        return;
    }
    // These change what `bw` holds in memory, not the vault.
    const bool write = method != "GET" && path != "/unlock" && path != "/lock" && path != "/sync";
    const bool sync = method == "POST" && path == "/sync";
    m_waiting.enqueue({bytes, write, sync ? 3 * m_timeoutMs : m_timeoutMs, std::move(done)});
    sendNext();
}

QList<BwClient::Finished> BwClient::disconnectAll() {
    m_timeout.stop();
    m_readable.reset();
    m_writable.reset();
    if (m_fd >= 0)
        ::close(m_fd);
    m_fd = -1;
    m_parser = {};

    QList<Finished> finished;
    if (m_running)
        finished.append({std::move(m_running->done), m_sent > 0 ? unknown() : closed()});
    m_running.reset();
    for (Request &request : m_waiting)
        finished.append({std::move(request.done), closed()});
    m_waiting.clear();
    return finished;
}

void BwClient::run(const QList<Finished> &finished) {
    for (const Finished &call : finished)
        if (call.done)
            call.done(call.reply);
}

void BwClient::sendNext() {
    if (m_running || m_waiting.isEmpty())
        return;
    // Input nobody asked for would be taken as the answer to this request.
    if (!socketQuiet()) {
        lose();
        return;
    }
    m_running = m_waiting.dequeue();
    m_sent = 0;
    m_timeout.start(m_running->limitMs);
    send();
}

// Open, with nothing to read.
bool BwClient::socketQuiet() const {
    char byte;
    ssize_t n;
    do {
        n = recv(m_fd, &byte, 1, MSG_PEEK | MSG_DONTWAIT);
    } while (n < 0 && errno == EINTR);
    return n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK);
}

void BwClient::send() {
    const QByteArray &bytes = m_running->bytes;
    while (m_sent < bytes.size()) {
        const ssize_t n = ::send(m_fd, bytes.constData() + m_sent, bytes.size() - m_sent, MSG_NOSIGNAL);
        if (n >= 0) {
            m_sent += n;
        } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
            m_writable->setEnabled(true);
            return;
        } else if (errno != EINTR) {
            lose();
            return;
        }
    }
    m_writable->setEnabled(false);
}

void BwClient::receive() {
    // Between requests there is nothing to read but a closed socket or input
    // nobody asked for.
    if (!m_running) {
        lose();
        return;
    }

    bool ended = false;
    char buffer[65536];
    while (!ended) {
        const ssize_t n = recv(m_fd, buffer, sizeof buffer, 0);
        if (n > 0)
            m_parser.feed(QByteArray(buffer, n));
        else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
            break;
        else if (n == 0 || errno != EINTR)
            ended = true;
    }

    const auto reply = m_parser.take();
    const bool sent = m_sent == m_running->bytes.size();
    if (!reply || !sent) {
        // A reply to half a request leaves the other half in the way.
        if (reply || ended || m_parser.broken())
            lose();
        return;
    }

    const Finished finished{std::move(m_running->done), interpret(*reply, m_running->write)};
    m_running.reset();
    m_timeout.stop();
    if (ended || !m_parser.idle()) {
        const QPointer<BwClient> self(this);
        run(QList<Finished>{finished} + disconnectAll());
        if (self)
            emit lost();
        return;
    }
    const QPointer<BwClient> self(this);
    run({finished});
    if (self)
        sendNext();
}
