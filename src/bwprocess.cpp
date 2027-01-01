#include "bwprocess.h"

#include <QDir>
#include <QFileInfo>
#include <QPointer>
#include <QRegularExpression>
#include <QUrl>

#include <algorithm>
#include <csignal>
#include <utility>

#include <fcntl.h>
#include <linux/close_range.h>
#include <sys/prctl.h>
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

QList<std::pair<QString, QString>> homes(const QString &dataDir) {
    const QString home = dataDir + "/home";
    return {{"HOME", home}, {"XDG_CACHE_HOME", home + "/.cache"}, {"XDG_CONFIG_HOME", home + "/.config"}};
}

// What `bw` needs of our environment, and nothing that moves its data, picks
// another server, loads code into it or turns off certificate checks.
QProcessEnvironment cleanEnvironment(const QString &dataDir) {
    const auto ours = QProcessEnvironment::systemEnvironment();
    QProcessEnvironment environment;
    for (const char *name : {"PATH", "USER", "LOGNAME", "LANG", "LC_ALL", "LC_CTYPE", "TZ", "TMPDIR",
                             "HTTP_PROXY", "HTTPS_PROXY", "NO_PROXY", "http_proxy", "https_proxy", "no_proxy",
                             // For a server with its own certificate.
                             "NODE_EXTRA_CA_CERTS", "SSL_CERT_FILE", "SSL_CERT_DIR"})
        if (ours.contains(name))
            environment.insert(name, ours.value(name));
    environment.insert("BITWARDENCLI_APPDATA_DIR", dataDir);
    // A home of its own. In ours it would connect to the official app, through
    // the socket in ~/.cache/com.bitwarden.desktop.
    for (const auto &[name, folder] : homes(dataDir))
        environment.insert(name, folder);
    // A question becomes an error instead of waiting for a typed answer. Only
    // `bw login` may ask.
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

QString tookTooLong() {
    return BwProcess::tr("bw took too long and was stopped.");
}

QString noDataFolder() {
    return BwProcess::tr("Coffer can't use its data folder.");
}

QString noConnection() {
    return BwProcess::tr("bw did not open a private connection to Coffer.");
}

// `bw`'s questions, as they stand at the start of the last line it wrote.
const QString twoStepPrompt = "? Two-step login code:";
const QString newDevicePrompt = "? New device verification required. Enter OTP sent to login email:";
const QString methodPrompt = "? Two-step login method:";
const QString knownPrompts[] = {twoStepPrompt, newDevicePrompt, methodPrompt};

// All its questions begin like this.
const QString promptMark = "? ";

// Whether this line is a question that isn't one of those. One that is still
// coming in may become one.
bool isUnknownPrompt(const QString &line, bool whole) {
    return line.startsWith(promptMark)
           && std::none_of(std::begin(knownPrompts), std::end(knownPrompts), [&](const QString &known) {
                  return line.startsWith(known) || (!whole && known.startsWith(line));
              });
}

// Nothing of the question: it may hold a secret.
QString unknownPrompt() {
    return BwProcess::tr("bw asked something that Coffer doesn't know, so the login was stopped. An API key may work.");
}

const QString notLoggedIn = "You are not logged in.";
constexpr int longestCode = 200;

// Text without the escape sequences and other control characters around it.
QString plain(const QByteArray &bytes) {
    static const QRegularExpression escapes("\\x1b(?:\\[[0-?]*[ -/]*[@-~]|[^\\[])|[\\x00-\\x09\\x0b-\\x1f\\x7f]");
    return QString::fromUtf8(bytes).remove(escapes);
}

QString lastLine(const QByteArray &bytes) {
    return plain(bytes).trimmed().section('\n', -1).trimmed();
}

} // namespace

struct BwProcess::Attempt {
    Login login;
    std::function<void(Code)> askCode;
    Done done;
    QProcess *process = nullptr; // whichever `bw` runs for it now
    enum { Listening, Asking, Answered } state = Listening;
    QByteArray heard; // from `bw`, since the last answer
    QStringList codes; // sent so far
    QTimer limit;
};

struct BwProcess::Command {
    Done done;
    QProcess *process = nullptr;
};

BwProcess::BwProcess(const QString &dataDir, const QString &program, QObject *parent)
    : QObject(parent), m_dataDir(dataDir), m_program(program) {
    m_startLimit.setSingleShot(true);
    connect(&m_startLimit, &QTimer::timeout, this, [this] {
        if (const Ready cutShort = endServe())
            cutShort(-1, noConnection());
    });
}

BwProcess::~BwProcess() {
    m_ready = {};
    m_login.reset();
    m_command.reset();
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

void BwProcess::setTimeouts(int startMs, int commandMs, int killMs, int codeMs) {
    m_startMs = startMs;
    m_commandMs = commandMs;
    m_killMs = killMs;
    m_codeMs = codeMs;
}

void BwProcess::start(Ready ready) {
    const auto tellCutShort = endAll();
    m_ready = std::move(ready);
    m_startLimit.start(m_startMs);
    afterEnding([this] {
        // Stopped, or started again, while the last one was ending?
        if (m_ready && !m_serve)
            launchServe();
    });
    tellCutShort();
}

void BwProcess::stop(std::function<void()> ended) {
    const Ready cutShort = endServe();
    if (ended)
        afterEnding(std::move(ended));
    if (cutShort)
        cutShort(-1, stopped());
}

void BwProcess::checkLogin(std::function<void(Account, QString)> done) {
    command({"login", "--check"}, [done = std::move(done)](bool ok, const QString &error) {
        if (ok)
            done(Account::LoggedIn, {});
        else if (error == notLoggedIn)
            done(Account::LoggedOut, {});
        else if (QStringList{missingProgram(), noDataFolder(), tookTooLong(), stopped()}.contains(error))
            done(Account::Unknown, error);
        else
            done(Account::Unknown, tr("bw could not tell whether you are logged in."));
    });
}

void BwProcess::login(const Login &login, std::function<void(Code)> askCode, Done done) {
    const auto tellCutShort = endAll();
    const auto attempt = std::make_shared<Attempt>();
    attempt->login = login;
    attempt->askCode = std::move(askCode);
    attempt->done = std::move(done);
    m_login = attempt;
    afterEnding([this, attempt] {
        if (m_login == attempt)
            configureServer(attempt);
    });
    tellCutShort();
}

QString BwProcess::needsMethod() {
    return tr("This account has several two-step login methods. Choose the method to use.");
}

void BwProcess::cancelLogin() {
    if (m_login)
        finishLogin(m_login, false, tr("The login was cancelled."));
}

void BwProcess::logout(Done done) {
    command({"logout"}, [done = std::move(done)](bool ok, const QString &error) {
        if (ok || error == notLoggedIn)
            done(true, {});
        else
            done(false, error.isEmpty() ? tr("bw could not log out.") : error);
    });
}

void BwProcess::command(const QStringList &arguments, Done done) {
    const auto tellCutShort = endAll();
    const auto command = std::make_shared<Command>();
    command->done = std::move(done);
    m_command = command;
    afterEnding([this, command, arguments] {
        if (m_command != command)
            return;
        command->process = runCommand(arguments, [this, command](bool ok, const QString &error) {
            if (m_command != command)
                return;
            m_command.reset();
            command->done(ok, error);
        });
    });
    tellCutShort();
}

QProcess *BwProcess::newProcess(const QStringList &arguments, int inheritedFd) {
    auto *process = new QProcess(this);
    process->setProgram(m_program);
    process->setArguments(arguments);
    process->setProcessEnvironment(cleanEnvironment(m_dataDir));
    process->setStandardInputFile(QProcess::nullDevice());
    // `bw login` prints the session key, and `bw serve` may print anything.
    process->setStandardOutputFile(QProcess::nullDevice());
    process->setChildProcessModifier([inheritedFd, parent = getpid()] {
        // Between fork and exec: system calls only.
        // `bw` must not outlive a Coffer that was killed. If that has already
        // happened, no signal will come.
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (getppid() != parent)
            _exit(1);
        // Nothing else of ours is for it. Marked, not closed: QProcess still
        // needs its own pipe up to the exec.
        close_range(3, ~0U, CLOSE_RANGE_CLOEXEC);
        // Not 0: where dumps are piped to a program, as to systemd-coredump, the
        // kernel minds only 1, and that program logs the environment, which has
        // the API key at a login.
        const rlimit noCore{1, 1};
        setrlimit(RLIMIT_CORE, &noCore);
        if (inheritedFd >= 0)
            fcntl(inheritedFd, F_SETFD, 0);
    });
    return process;
}

bool BwProcess::makeDataDir() const {
    constexpr auto owner = QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner;
    QDir().mkpath(QFileInfo(m_dataDir).absolutePath());
    QStringList folders{m_dataDir};
    for (const auto &[name, folder] : homes(m_dataDir))
        folders << folder;
    return std::all_of(folders.begin(), folders.end(), [owner](const QString &folder) {
        QDir().mkdir(folder, owner);
        return QFile::setPermissions(folder, owner) && QFileInfo(folder).isDir();
    });
}

void BwProcess::launchServe() {
    if (!makeDataDir()) {
        startFailed(noDataFolder());
        return;
    }
    int fds[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds) != 0) {
        startFailed(noConnection());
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
            startFailed(noConnection());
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
                ready(-1, noConnection());
            }
            return;
        }
        m_startLimit.stop();
        const Ready ready = std::exchange(m_ready, {});
        m_probe.release()->deleteLater();
        ready(ours, {});
    });
}

void BwProcess::startFailed(const QString &error) {
    m_startLimit.stop();
    const Ready ready = std::exchange(m_ready, {});
    m_probe.reset();
    if (ready)
        ready(-1, error);
}

std::function<void()> BwProcess::endAll() {
    const Ready start = endServe();
    const auto login = std::exchange(m_login, {});
    if (login)
        end(login->process);
    const auto command = std::exchange(m_command, {});
    if (command)
        end(command->process);
    return [start, login, command] {
        if (start)
            start(-1, stopped());
        if (login)
            login->done(false, stopped());
        if (command)
            command->done(false, stopped());
    };
}

BwProcess::Ready BwProcess::endServe() {
    m_startLimit.stop();
    Ready cutShort = std::exchange(m_ready, {});
    m_probe.reset();
    end(std::exchange(m_serve, nullptr));
    return cutShort;
}

void BwProcess::end(QProcess *process) {
    if (!process || process->state() == QProcess::NotRunning)
        return;
    m_ending.append(process);
    const auto ended = [this, process] {
        m_ending.removeOne(process);
        if (!m_ending.isEmpty())
            return;
        const QPointer<BwProcess> self(this);
        for (const auto &next : std::exchange(m_afterEnding, {}))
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
    if (process->state() == QProcess::Starting) {
        // Not `bw` yet, but a copy of us, which would run our signal handlers.
        process->kill();
        return;
    }
    process->terminate();
    QTimer::singleShot(m_killMs, process, &QProcess::kill);
}

void BwProcess::afterEnding(std::function<void()> next) {
    if (m_ending.isEmpty())
        next();
    else
        m_afterEnding.append(std::move(next));
}

QProcess *BwProcess::runCommand(const QStringList &arguments, Done done) {
    if (!makeDataDir()) {
        done(false, noDataFolder());
        return nullptr;
    }
    auto *process = newProcess(arguments);
    connect(process, &QProcess::errorOccurred, this, [process, done](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        process->deleteLater();
        done(false, missingProgram());
    });
    connect(process, &QProcess::finished, this, [process, done](int code, QProcess::ExitStatus status) {
        process->deleteLater();
        if (process->property("tookTooLong").toBool())
            done(false, tookTooLong());
        else
            done(status == QProcess::NormalExit && code == 0, lastLine(process->readAllStandardError()));
    });
    QTimer::singleShot(m_commandMs, process, [process] {
        process->setProperty("tookTooLong", true);
        process->kill();
    });
    process->start();
    return process;
}

void BwProcess::configureServer(const std::shared_ptr<Attempt> &attempt) {
    const Login &login = attempt->login;
    const QString server = serverAddress(login.server);
    QString problem;
    if (server.isEmpty())
        problem = tr("The server address must start with https:// and hold no password.");
    else if (login.clientId.isEmpty() ? login.email.isEmpty() || login.password.isEmpty()
                                      : login.clientSecret.isEmpty())
        problem = tr("Something is missing.");
    else if (!isOneLine(login.password))
        problem = tr("This password can't be passed to bw.");
    if (!problem.isEmpty()) {
        finishLogin(attempt, false, problem);
        return;
    }
    // Before logging in: `bw` takes it only while logged out.
    attempt->process = runCommand({"config", "server", server}, [this, attempt](bool ok, const QString &error) {
        if (m_login != attempt)
            return;
        attempt->process = nullptr;
        if (ok)
            launchLogin(attempt);
        else
            finishLogin(attempt, false, error);
    });
}

void BwProcess::launchLogin(const std::shared_ptr<Attempt> &attempt) {
    const Login &login = attempt->login;
    const bool withKey = !login.clientId.isEmpty();
    QStringList arguments{"login", "--raw"};
    int pipe = -1;
    if (withKey) {
        arguments << "--apikey";
    } else {
        pipe = pipeWithLine(login.password);
        if (pipe < 0) {
            finishLogin(attempt, false, tr("This password can't be passed to bw."));
            return;
        }
        arguments << "--passwordfile" << "/dev/fd/" + QString::number(pipe);
        if (!login.method.isEmpty())
            arguments << "--method=" + login.method;
        arguments << "--" << login.email;
    }

    auto *process = newProcess(arguments, pipe);
    auto environment = process->processEnvironment();
    if (withKey) {
        environment.insert("BW_CLIENTID", login.clientId);
        environment.insert("BW_CLIENTSECRET", login.clientSecret);
    } else {
        // Let it ask for codes, and read them from a pipe.
        environment.remove("BW_NOINTERACTION");
        process->setStandardInputFile({});
        // It breaks its question off at this width, and hearLogin() takes the
        // first line break for the end of the answer.
        environment.insert("CLI_WIDTH", "10000");
    }
    process->setProcessEnvironment(environment);

    attempt->process = process;
    attempt->limit.setSingleShot(true);
    connect(&attempt->limit, &QTimer::timeout, this, [this, weak = std::weak_ptr<Attempt>(attempt)] {
        const auto attempt = weak.lock();
        if (!attempt)
            return;
        // For single sign-on `bw` says nothing, and waits for a browser.
        finishLogin(attempt, false,
                    attempt->state == Attempt::Asking     ? tr("No code was entered in time.")
                    : !attempt->login.clientId.isEmpty() ? tookTooLong()
                                                         : tr("bw did not finish the login in time and was stopped. It may have waited "
                                                              "for something that Coffer doesn't know, such as single sign-on. "
                                                              "An API key may work."));
    });
    connect(process, &QProcess::readyReadStandardError, this, [this, attempt] { hearLogin(attempt); });
    connect(process, &QProcess::errorOccurred, this, [this, attempt, process](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        process->deleteLater();
        finishLogin(attempt, false, missingProgram());
    });
    connect(process, &QProcess::finished, this,
            [this, attempt, process](int code, QProcess::ExitStatus status) {
                process->deleteLater();
                const bool ok = status == QProcess::NormalExit && code == 0;
                // After a question, or while it repeats the answer, there is
                // no error text, only the question and maybe the code.
                attempt->heard += process->readAllStandardError();
                QString error = attempt->state == Attempt::Listening ? lastLine(attempt->heard) : QString();
                for (const QString &prompt : knownPrompts)
                    if (error.contains(prompt))
                        error.clear();
                const QStringList lines = plain(attempt->heard).split('\n');
                if (attempt->state == Attempt::Listening
                    && std::any_of(lines.begin(), lines.end(), [](const QString &line) { return isUnknownPrompt(line, true); }))
                    error = unknownPrompt();
                finishLogin(attempt, ok, error);
            });
    attempt->limit.start(m_commandMs);
    process->start();
    if (pipe >= 0)
        close(pipe);
}

void BwProcess::hearLogin(const std::shared_ptr<Attempt> &attempt) {
    if (m_login != attempt)
        return;
    attempt->heard += attempt->process->readAllStandardError();
    if (attempt->state == Attempt::Answered) {
        // It draws the question again with each character of the answer, all on
        // one line. What follows that line is new.
        const qsizetype end = attempt->heard.indexOf('\n');
        if (end < 0)
            return;
        attempt->heard.remove(0, end + 1);
        attempt->state = Attempt::Listening;
    }
    if (attempt->state != Attempt::Listening)
        return;

    const QStringList lines = plain(attempt->heard).split('\n');
    for (const QString &line : lines) {
        if (line.startsWith(methodPrompt)) {
            finishLogin(attempt, false, needsMethod());
            return;
        }
        if (isUnknownPrompt(line, &line != &lines.constLast())) {
            finishLogin(attempt, false, unknownPrompt());
            return;
        }
    }
    const bool twoStep = lines.constLast().startsWith(twoStepPrompt);
    if (twoStep || lines.constLast().startsWith(newDevicePrompt)) {
        attempt->state = Attempt::Asking;
        attempt->limit.start(m_codeMs);
        attempt->askCode(twoStep ? Code::TwoStep : Code::NewDevice);
    }
}

bool BwProcess::sendCode(const QString &code) {
    if (!m_login || m_login->state != Attempt::Asking)
        return false;
    // `bw` would take a control character for a key press.
    const QString text = code.trimmed();
    if (text.isEmpty() || text.size() > longestCode || !isOneLine(text) || !std::all_of(text.begin(), text.end(), [](QChar c) { return c.isPrint(); }))
        return false;
    m_login->state = Attempt::Answered;
    m_login->heard.clear();
    m_login->codes << text;
    m_login->limit.start(m_commandMs);
    m_login->process->write(text.toUtf8() + '\n');
    return true;
}

void BwProcess::finishLogin(const std::shared_ptr<Attempt> &attempt, bool ok, const QString &error) {
    if (m_login != attempt)
        return;
    // Kept: the caller's reference may be m_login itself.
    const auto login = std::exchange(m_login, {});
    login->limit.stop();
    end(login->process);

    QString text = ok ? QString() : error;
    const QStringList secrets = QStringList{login->login.password, login->login.clientSecret} + login->codes;
    // Looked for as it would stand in the text, which plain() has been over.
    for (const QString &secret : secrets)
        if (const QString shown = plain(secret.toUtf8()).trimmed(); !shown.isEmpty() && text.contains(shown))
            text.clear();
    if (!ok && text.isEmpty())
        text = tr("bw could not log in.");
    login->done(ok, text);
}
