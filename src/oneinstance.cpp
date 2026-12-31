#include "oneinstance.h"

#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QLocalSocket>
#include <QThread>
#include <QTimer>
#include <QWindow>

#include <algorithm>
#include <cerrno>

#include <fcntl.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

// All that is ever said: this and a token in one line, and the answer.
const QByteArray request = "come forward ", answer = "yes\n";
constexpr qsizetype longestToken = 512;
constexpr int mostAtOnce = 8;

bool isToken(const QByteArray &token) {
    return token.size() <= longestToken
           && std::all_of(token.begin(), token.end(), [](char c) { return c > ' ' && c < 127; });
}

bool isThisUser(const QLocalSocket &socket) {
    ucred peer = {};
    socklen_t size = sizeof peer;
    return getsockopt(int(socket.socketDescriptor()), SOL_SOCKET, SO_PEERCRED, &peer, &size) == 0 && peer.uid == getuid();
}

} // namespace

OneInstance::OneInstance(const QString &dataFolder, const QString &runtimeFolder, QObject *parent)
    : QObject(parent), m_folder(dataFolder), m_runtime(runtimeFolder) {
    m_server.setSocketOptions(QLocalServer::UserAccessOption);
    connect(&m_server, &QLocalServer::newConnection, this, [this] {
        while (QLocalSocket *const socket = m_server.nextPendingConnection())
            hear(socket);
    });
}

OneInstance::~OneInstance() {
    m_server.close(); // while the lock still keeps others from this path
    if (m_fd >= 0)
        close(m_fd);
}

bool OneInstance::lock() {
    int result;
    do
        result = flock(m_fd, LOCK_EX | LOCK_NB);
    while (result != 0 && errno == EINTR);
    return result == 0;
}

OneInstance::Result OneInstance::claim(const QByteArray &token, int waitMs) {
    QDir().mkpath(m_folder);
    // Not passed on to `bw`, which would then hold the lock too.
    m_fd = open(QFile::encodeName(m_folder).constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    struct stat about = {};
    if (m_fd < 0 || fstat(m_fd, &about) != 0)
        return NoFolder;
    if (QDir::isAbsolutePath(m_runtime))
        m_socket = QString("%1/coffer-%2-%3.sock").arg(m_runtime).arg(about.st_dev, 0, 16).arg(about.st_ino, 0, 16);

    const QDeadlineTimer end(waitMs);
    // The other may be starting still, and not listen yet, or be quitting.
    for (;;) {
        if (lock()) {
            listen();
            return First;
        }
        if (errno != EWOULDBLOCK)
            return NoFolder;
        if (ask(token, int(end.remainingTime())))
            return Forwarded;
        if (end.hasExpired())
            return NoAnswer;
        QThread::msleep(50);
    }
}

void OneInstance::listen() {
    if (m_socket.isEmpty())
        return;
    // Left by one that was killed: nobody listens there, as the lock is ours.
    QLocalServer::removeServer(m_socket);
    m_server.listen(m_socket); // or a second start gets no answer
}

bool OneInstance::ask(const QByteArray &token, int waitMs) const {
    if (m_socket.isEmpty() || waitMs <= 0)
        return false;
    const QDeadlineTimer end(waitMs);
    QLocalSocket socket;
    socket.connectToServer(m_socket);
    if (!socket.waitForConnected(waitMs) || !isThisUser(socket))
        return false;
    socket.write(request + (isToken(token) ? token : QByteArray()) + '\n');
    while (socket.bytesAvailable() < answer.size())
        if (!socket.waitForReadyRead(int(end.remainingTime())))
            return false;
    return socket.read(answer.size()) == answer;
}

void OneInstance::hear(QLocalSocket *socket) {
    connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
    connect(socket, &QObject::destroyed, this, [this] { --m_open; });
    if (++m_open > mostAtOnce || !isThisUser(*socket)) {
        socket->abort();
        socket->deleteLater();
        return;
    }
    constexpr qsizetype longest = 1024;
    socket->setReadBufferSize(longest);
    QTimer::singleShot(m_patienceMs, socket, [socket] { socket->abort(); });
    const auto read = [this, socket] {
        const QByteArray said = socket->peek(longest);
        const qsizetype end = said.indexOf('\n');
        if (end < 0 && said.size() < longest)
            return; // more may come
        const QByteArray token = said.mid(request.size(), end - request.size());
        // One line that says this, and nothing after it.
        if (end == said.size() - 1 && said.startsWith(request) && isToken(token) && m_forward && m_forward(token)) {
            socket->write(answer);
            socket->disconnectFromServer();
        } else {
            socket->abort();
        }
    };
    connect(socket, &QLocalSocket::readyRead, this, read);
    if (socket->bytesAvailable() > 0)
        read();
}

void comeForward(QWindow *window, const QByteArray &token) {
    if (window->windowStates() & Qt::WindowMinimized)
        window->setWindowStates(window->windowStates() & ~Qt::WindowMinimized);
    if (window->isActive())
        return;
    // Where Qt takes it from, for this one request.
    if (!token.isEmpty())
        qputenv("XDG_ACTIVATION_TOKEN", token);
    window->requestActivate();
    qunsetenv("XDG_ACTIVATION_TOKEN");
    QTimer::singleShot(500, window, [window] {
        if (!window->isActive())
            window->alert(0); // until it is
    });
}
