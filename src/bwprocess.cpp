#include "bwprocess.h"

#include <QDir>
#include <QFileInfo>
#include <QPointer>
#include <QRegularExpression>
#include <QTimer>
#include <QUrl>

#include <utility>

#include <fcntl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <unistd.h>

#include "bwclient.h"

namespace {

QString missingProgram() {
    return BwProcess::tr("bw is missing or can't be run. Run bin/get-bw to install it.");
}

QString stopped() {
    return BwProcess::tr("bw was stopped.");
}

// What `bw` needs of our environment, and nothing that moves its data, picks
// another server, loads code into it or turns off certificate checks.
QProcessEnvironment cleanEnvironment(const QString &dataDir) {
    const auto ours = QProcessEnvironment::systemEnvironment();
    QProcessEnvironment environment;
    for (const char *name : {"PATH", "HOME", "USER", "LOGNAME", "LANG", "LC_ALL", "LC_CTYPE", "TZ", "TMPDIR",
                             "HTTP_PROXY", "HTTPS_PROXY", "NO_PROXY", "http_proxy", "https_proxy", "no_proxy",
                             // For a server with its own certificate.
                             "NODE_EXTRA_CA_CERTS", "SSL_CERT_FILE", "SSL_CERT_DIR"})
        if (ours.contains(name))
            environment.insert(name, ours.value(name));
    environment.insert("BITWARDENCLI_APPDATA_DIR", dataDir);
    // A question becomes an error instead of waiting for a typed answer.
    environment.insert("BW_NOINTERACTION", "true");
    return environment;
}

// `bw` reads a password up to the first line break, and Node counts the two
// Unicode ones.
bool isOneLine(const QString &text) {
    static const QRegularExpression lineBreak("[\\r\\n\\x{2028}\\x{2029}]");
    return !text.contains(lineBreak);
}

// The read end of a pipe holding one line, or -1.
int pipeWithLine(const QString &text) {
    int fds[2];
    // Non-blocking, so a line longer than the pipe holds fails instead of
    // hanging. `bw` opens /dev/fd/N anew, without the flag.
    if (pipe2(fds, O_CLOEXEC | O_NONBLOCK) != 0)
        return -1;
    const QByteArray line = text.toUtf8() + '\n';
    const bool written = write(fds[1], line.constData(), line.size()) == line.size();
    close(fds[1]);
    if (written)
        return fds[0];
    close(fds[0]);
    return -1;
}

// An https address without a user name or password in it, or nothing.
QString serverAddress(const QString &text) {
    if (text.trimmed().isEmpty())
        return "https://vault.bitwarden.com";
    const QUrl url(text.trimmed(), QUrl::StrictMode);
    if (!url.isValid() || url.scheme() != "https" || url.host().isEmpty() || !url.userInfo().isEmpty())
        return {};
    return url.toString(QUrl::FullyEncoded);
}

} // namespace

BwProcess::BwProcess(const QString &dataDir, const QString &program, QObject *parent)
    : QObject(parent), m_dataDir(dataDir), m_program(program) {}

BwProcess::~BwProcess() {
    m_ready = {};
    m_probe.reset();
    // A killed process is gone in moments, and QProcess would wait for it (and
    // complain) in its own destructor anyway.
    for (auto *process : findChildren<QProcess *>()) {
        process->disconnect(this);
        process->kill();
        process->waitForFinished(1000);
        // Not deleted at once: it may be the one now signalling.
        process->setParent(nullptr);
        process->deleteLater();
    }
}

void BwProcess::setTimeouts(int startMs, int commandMs, int killMs) {
    m_startMs = startMs;
    m_commandMs = commandMs;
    m_killMs = killMs;
}

void BwProcess::start(Ready ready) {
    const Ready cutShort = endServe();
    m_ready = std::move(ready);
    afterServe([this] {
        // Stopped, or started again, while the last one was ending?
        if (m_ready && !m_serve)
            launchServe();
    });
    if (cutShort)
        cutShort(-1, stopped());
}

void BwProcess::stop() {
    if (const Ready cutShort = endServe())
        cutShort(-1, stopped());
}

void BwProcess::login(const Login &login, std::function<void(bool, QString, bool)> done) {
    const Ready cutShort = endServe();
    afterServe([this, login, done = std::move(done)] { runLogin(login, done); });
    if (cutShort)
        cutShort(-1, stopped());
}

void BwProcess::logout(std::function<void()> done) {
    const Ready cutShort = endServe();
    afterServe([this, done = std::move(done)] {
        runCommand({"logout"}, {}, -1, [done](const Result &) { done(); });
    });
    if (cutShort)
        cutShort(-1, stopped());
}

QProcess *BwProcess::newProcess(const QStringList &arguments, int inheritedFd) {
    auto *process = new QProcess(this);
    process->setProgram(m_program);
    process->setArguments(arguments);
    process->setProcessEnvironment(cleanEnvironment(m_dataDir));
    process->setStandardInputFile(QProcess::nullDevice());
    // `bw login` prints the session key, and `bw serve` may print anything.
    process->setStandardOutputFile(QProcess::nullDevice());
    process->setChildProcessModifier([inheritedFd] {
        // Between fork and exec: system calls only.
        const rlimit noCore{0, 0};
        setrlimit(RLIMIT_CORE, &noCore);
        if (inheritedFd >= 0)
            fcntl(inheritedFd, F_SETFD, 0);
    });
    return process;
}

bool BwProcess::makeDataDir() const {
    constexpr auto owner = QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner;
    QDir().mkpath(QFileInfo(m_dataDir).absolutePath());
    QDir().mkdir(m_dataDir, owner);
    return QFile::setPermissions(m_dataDir, owner) && QFileInfo(m_dataDir).isDir();
}

void BwProcess::launchServe() {
    if (!makeDataDir()) {
        startFailed(tr("Coffer can't use its data folder."));
        return;
    }
    int fds[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds) != 0) {
        startFailed(tr("bw did not open a private connection to Coffer."));
        return;
    }
    const int ours = fds[0], theirs = fds[1];

    // A question on a second handle to the same socket shows that `bw` serves
    // it. The first handle is then passed on.
    m_probe = std::make_unique<BwClient>(m_startMs);
    m_probe->attach(fcntl(ours, F_DUPFD_CLOEXEC, 0));

    auto *process = newProcess({"serve", "--hostname", "fd+connected://" + QString::number(theirs)}, theirs);
    process->setStandardErrorFile(QProcess::nullDevice());
    m_serve = process;
    connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart || m_serve != process)
            return;
        m_serve = nullptr;
        process->deleteLater();
        startFailed(missingProgram());
    });
    connect(process, &QProcess::finished, this, [this, process] {
        process->deleteLater();
        if (m_serve != process)
            return;
        m_serve = nullptr;
        if (m_ready)
            startFailed(tr("bw did not open a private connection to Coffer."));
        else
            emit died();
    });
    const QPointer<BwProcess> self(this);
    process->start();
    close(theirs);
    if (!self || m_serve != process) {
        // It could not start, which was already reported.
        close(ours);
        return;
    }

    m_probe->call("GET", "/status", std::nullopt, [this, ours](const ApiReply &reply) {
        if (!m_ready || reply.kind != ApiReply::Ok) {
            close(ours);
            // The socket of a program that can't be run closes before QProcess
            // reports that: leave it to say so. Otherwise, unless something
            // else has already, the start ends here.
            if (m_ready && m_serve->state() != QProcess::Starting) {
                const Ready ready = endServe();
                ready(-1, tr("bw did not open a private connection to Coffer."));
            }
            return;
        }
        const Ready ready = std::exchange(m_ready, {});
        m_probe.release()->deleteLater();
        ready(ours, {});
    });
}

void BwProcess::startFailed(const QString &error) {
    const Ready ready = std::exchange(m_ready, {});
    m_probe.reset();
    if (ready)
        ready(-1, error);
}

BwProcess::Ready BwProcess::endServe() {
    Ready cutShort = std::exchange(m_ready, {});
    m_probe.reset();
    if (auto *process = std::exchange(m_serve, nullptr)) {
        m_ending.append(process);
        const auto ended = [this, process] {
            m_ending.removeOne(process);
            if (!m_ending.isEmpty())
                return;
            const QPointer<BwProcess> self(this);
            for (const auto &next : std::exchange(m_afterServe, {}))
                if (self)
                    next();
        };
        connect(process, &QProcess::finished, this, ended);
        // One that never ran doesn't finish.
        connect(process, &QProcess::errorOccurred, this, [process, ended](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) {
                process->deleteLater();
                ended();
            }
        });
        process->terminate();
        QTimer::singleShot(m_killMs, process, &QProcess::kill);
    }
    return cutShort;
}

void BwProcess::afterServe(std::function<void()> next) {
    if (m_ending.isEmpty())
        next();
    else
        m_afterServe.append(std::move(next));
}

void BwProcess::runCommand(const QStringList &arguments, const QMap<QString, QString> &environment, int inheritedFd,
                           std::function<void(Result)> done) {
    if (!makeDataDir()) {
        done({false, tr("Coffer can't use its data folder.")});
        return;
    }
    auto *process = newProcess(arguments, inheritedFd);
    auto variables = process->processEnvironment();
    for (auto it = environment.begin(); it != environment.end(); ++it)
        variables.insert(it.key(), it.value());
    process->setProcessEnvironment(variables);

    connect(process, &QProcess::errorOccurred, this, [process, done](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        process->deleteLater();
        done({false, missingProgram()});
    });
    connect(process, &QProcess::finished, this, [process, done](int code, QProcess::ExitStatus status) {
        process->deleteLater();
        if (process->property("tookTooLong").toBool()) {
            done({false, tr("bw took too long and was stopped.")});
            return;
        }
        // The last line is its answer; notes about its files may come before.
        const QString said = QString::fromUtf8(process->readAllStandardError()).trimmed();
        done({status == QProcess::NormalExit && code == 0, said.section('\n', -1).trimmed()});
    });
    QTimer::singleShot(m_commandMs, process, [process] {
        process->setProperty("tookTooLong", true);
        process->kill();
    });
    process->start();
}

void BwProcess::runLogin(const Login &login, std::function<void(bool, QString, bool)> done) {
    const bool withKey = !login.clientId.isEmpty();
    const QString server = serverAddress(login.server);
    QString problem;
    if (server.isEmpty())
        problem = tr("The server address must start with https:// and hold no password.");
    else if (withKey ? login.clientSecret.isEmpty() : login.email.isEmpty() || login.password.isEmpty())
        problem = tr("Something is missing.");
    else if (!isOneLine(login.password))
        problem = tr("This password can't be passed to bw.");
    if (!problem.isEmpty()) {
        done(false, problem, false);
        return;
    }

    // The server first: `bw` takes it only while logged out.
    runCommand({"config", "server", server}, {}, -1, [this, login, withKey, done](const Result &configured) {
        const QString failed = tr("bw could not log in.");
        if (!configured.ok) {
            done(false, configured.error.isEmpty() ? failed : configured.error, false);
            return;
        }

        QStringList arguments{"login", "--raw"};
        QMap<QString, QString> environment;
        int pipe = -1;
        if (withKey) {
            arguments << "--apikey";
            environment = {{"BW_CLIENTID", login.clientId}, {"BW_CLIENTSECRET", login.clientSecret}};
        } else {
            pipe = pipeWithLine(login.password);
            if (pipe < 0) {
                done(false, tr("This password can't be passed to bw."), false);
                return;
            }
            arguments << "--passwordfile" << "/dev/fd/" + QString::number(pipe);
            if (!login.method.isEmpty())
                arguments << "--method=" + login.method;
            if (!login.code.isEmpty())
                arguments << "--code=" + login.code;
            arguments << "--" << login.email;
        }

        runCommand(arguments, environment, pipe, [login, failed, done](const Result &result) {
            if (result.ok) {
                done(true, {}, false);
                return;
            }
            QString error = result.error;
            for (const QString &secret : {login.password, login.clientSecret, login.code})
                if (!secret.isEmpty() && error.contains(secret))
                    error.clear();
            if (error.isEmpty())
                error = failed;

            const bool wantsCode = error.startsWith("Code is required");
            if (wantsCode && !login.code.isEmpty()) {
                // Not two-step login, whose code it had: the one mailed to
                // confirm a new device, which `bw` takes only from a terminal.
                done(false, tr("Bitwarden wants to confirm this new device, which bw can't do here. Use an API key."),
                     false);
                return;
            }
            // Bitwarden and Vaultwarden each have their own words for a wrong code.
            static const QRegularExpression aboutCode("two-?step|totp|no provider selected",
                                                      QRegularExpression::CaseInsensitiveOption);
            const bool needsCode = wantsCode || error.contains(aboutCode);
            done(false, wantsCode ? tr("Enter the code for two-step login.") : error, needsCode);
        });
        if (pipe >= 0)
            close(pipe);
    });
}
