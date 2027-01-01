#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QTemporaryDir>
#include <QtTest>

#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <unistd.h>

#include "bwclient.h"
#include "bwprocess.h"

namespace {

const QString password = QString::fromUtf8("invented pass wörd");
const QString secret = "invented-secret";

struct Started {
    int calls = 0;
    int fd = -1;
    QString error;
};

struct Outcome {
    int calls = 0;
    bool ok = false;
    QString error;
};

using Code = BwProcess::Code;

bool gone(qint64 pid) {
    return kill(pid_t(pid), 0) != 0 && errno == ESRCH;
}

} // namespace

class BwProcessTests : public QObject {
    Q_OBJECT

private:
    std::unique_ptr<QTemporaryDir> m_root;
    std::unique_ptr<BwProcess> m_bw;
    QString m_data;

    void tell(const QString &name, const QByteArray &what) {
        QVERIFY(QDir().mkpath(m_data));
        QFile file(m_data + "/" + name);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(what);
    }

    QList<QJsonObject> calls() {
        QList<QJsonObject> found;
        QFile file(m_data + "/calls");
        if (file.open(QIODevice::ReadOnly))
            for (const QByteArray &line : file.readAll().split('\n'))
                if (!line.isEmpty())
                    found << QJsonDocument::fromJson(line).object();
        return found;
    }

    static QStringList strings(const QJsonValue &value) { return value.toVariant().toStringList(); }

    Started start() {
        Started result;
        m_bw->start([&result](int fd, const QString &error) { result = {result.calls + 1, fd, error}; });
        [&] { QTRY_COMPARE(result.calls, 1); }();
        return result;
    }

    // Starts a login whose prompts are listed in m_asked, and answered with
    // m_codes as far as those go.
    void beginLogin(const BwProcess::Login &login) {
        m_asked.clear();
        m_login = {};
        m_bw->login(
            login,
            [this](Code code) {
                m_asked << code;
                if (!m_codes.isEmpty())
                    m_bw->sendCode(m_codes.takeFirst());
            },
            [this](bool ok, const QString &error) { m_login = {m_login.calls + 1, ok, error}; });
    }

    Outcome login(const BwProcess::Login &login) {
        beginLogin(login);
        [&] { QTRY_COMPARE(m_login.calls, 1); }();
        return m_login;
    }

    Outcome logout() {
        Outcome result;
        m_bw->logout([&result](bool ok, const QString &error) { result = {result.calls + 1, ok, error}; });
        [&] { QTRY_COMPARE(result.calls, 1); }();
        return result;
    }

    QStringList codes() {
        QFile file(m_data + "/codes");
        return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()).split('\n', Qt::SkipEmptyParts)
                                              : QStringList();
    }

    const BwProcess::Login m_account{"a@example.com", password, {}, {}, {}, {}};
    QList<Code> m_asked;
    QStringList m_codes;
    Outcome m_login;

private slots:
    void init() {
        m_root = std::make_unique<QTemporaryDir>();
        m_data = m_root->filePath("app/bw");
        m_bw = std::make_unique<BwProcess>(m_data, QFINDTESTDATA("fake-bw"));
        m_bw->setTimeouts(10000, 10000, 100);
        m_codes.clear();
    }

    void cleanup() {
        m_bw.reset();
        for (const QJsonObject &call : calls())
            QVERIFY(gone(call["pid"].toInteger()));
    }

    void passesPrivateSocket() {
        const Started started = start();
        QCOMPARE(started.error, QString());
        QVERIFY(started.fd >= 0);
        QVERIFY(fcntl(started.fd, F_GETFD) & FD_CLOEXEC);

        const auto made = calls();
        QCOMPARE(made.size(), 1);
        const QStringList arguments = strings(made[0]["args"]);
        QCOMPARE(arguments.size(), 3);
        QCOMPARE(arguments.mid(0, 2), (QStringList{"serve", "--hostname"}));
        QVERIFY(QRegularExpression("^fd\\+connected://[0-9]+$").match(arguments[2]).hasMatch());
        QCOMPARE(made[0]["core"].toInt(-1), 1); // 0 would still reach systemd-coredump, which logs the environment
        QCOMPARE(made[0]["folder"].toString(), m_data);
        QCOMPARE(made[0]["mode"].toInt(), 0700);

        BwClient client;
        client.attach(started.fd);
        QString status;
        client.call("GET", "/status", std::nullopt,
                    [&](const ApiReply &reply) { status = reply.data["template"]["status"].toString(); });
        QTRY_COMPARE(status, QString("locked"));
    }

    void inheritsOnlyItsDescriptor() {
        // One of ours that a child would get by default.
        const int stray = open("/dev/null", O_RDONLY);
        QVERIFY(stray > 2);
        const Started started = start();
        close(started.fd);
        QVERIFY(login(m_account).ok);
        close(stray);

        const auto made = calls();
        QCOMPARE(made.size(), 3);
        for (const QJsonObject &call : made) {
            const QStringList arguments = strings(call["args"]);
            QStringList expected; // config needs none
            if (arguments[0] == "serve")
                expected << arguments[2].section('/', -1);
            else if (arguments[0] == "login")
                expected << arguments[arguments.indexOf("--passwordfile") + 1].section('/', -1);
            QCOMPARE(strings(call["fds"]), expected);
            QCOMPARE(call["death"].toInt(), SIGKILL);
        }
    }

    void closesExistingDataFolder() {
        QVERIFY(QDir().mkpath(m_data));
        QVERIFY(QFile::setPermissions(m_data, QFile::Permissions(0x7755)));
        const Started started = start();
        close(started.fd);
        QCOMPARE(calls().constFirst()["mode"].toInt(), 0700);
    }

    void passesOnlyWhatItNeeds() {
        const QByteArrayList dropped{"BW_SESSION", "BW_CLIENTSECRET", "NODE_OPTIONS", "NODE_TLS_REJECT_UNAUTHORIZED",
                                     "BITWARDENCLI_DEBUG", "XDG_DATA_HOME"};
        for (const QByteArray &name : dropped)
            qputenv(name, "x");
        qputenv("BITWARDENCLI_APPDATA_DIR", "/nonexistent");
        qputenv("NODE_EXTRA_CA_CERTS", "/nonexistent.pem");
        const Started started = start();
        for (const QByteArray &name : dropped)
            qunsetenv(name);
        qunsetenv("BITWARDENCLI_APPDATA_DIR");
        qunsetenv("NODE_EXTRA_CA_CERTS");
        close(started.fd);

        QCOMPARE(calls().constFirst()["folder"].toString(), m_data);
        // A home of its own: in ours it would talk to the official app.
        const QJsonObject homes = calls().constFirst()["homes"].toObject();
        QCOMPARE(homes.size(), 3);
        for (const QString &name : homes.keys()) {
            const QJsonArray home = homes[name].toArray();
            QVERIFY2(home[0].toString().startsWith(m_data + "/"), qPrintable(name + ": " + home[0].toString()));
            QCOMPARE(home[1].toInt(), 0700);
        }
        const QStringList names = strings(calls().constFirst()["env"]);
        for (const QByteArray &name : dropped)
            QVERIFY2(!names.contains(name), name);
        QVERIFY(names.contains("PATH"));
        QVERIFY(names.contains("NODE_EXTRA_CA_CERTS")); // for a server with its own certificate
    }

    void passwordNeverInArguments() {
        const Outcome result = login({"a@example.com", password, "https://vault.example.com", {}, {}, {}});
        QVERIFY2(result.ok, qPrintable(result.error));
        const auto made = calls();
        QCOMPARE(made.size(), 2);
        QCOMPARE(strings(made[0]["args"]), (QStringList{"config", "server", "https://vault.example.com"}));
        QCOMPARE(strings(made[1]["args"]).constFirst(), QString("login"));
        QCOMPARE(strings(made[1]["args"]).constLast(), QString("a@example.com"));
        QCOMPARE(made[1]["password"].toString(), password);
        for (const QJsonObject &call : made) {
            QVERIFY(!strings(call["args"]).join(' ').contains(password));
            // Nor in the environment: only the pipe carries it.
            for (const QString &name : strings(call["env"]))
                QVERIFY2(!name.startsWith("BW_") || name == "BW_NOINTERACTION", qPrintable(name));
        }
    }

    void apiKeyNeverInArguments() {
        BwProcess::Login key;
        key.clientId = "user.1";
        key.clientSecret = secret;
        const Outcome result = login(key);
        QVERIFY2(result.ok, qPrintable(result.error));
        const auto made = calls();
        QCOMPARE(made.size(), 2);
        QCOMPARE(strings(made[0]["args"]).constLast(), QString("https://vault.bitwarden.com"));
        QVERIFY(!strings(made[0]["env"]).contains("BW_CLIENTSECRET"));
        QVERIFY(strings(made[1]["args"]).contains("--apikey"));
        QCOMPARE(strings(made[1]["key"]), (QStringList{"user.1", secret}));
        for (const QJsonObject &call : made)
            QVERIFY(!strings(call["args"]).join(' ').contains(secret));
    }

    void loginAsksForCode_data() {
        QTest::addColumn<QByteArray>("prompts");
        QTest::addColumn<QList<Code>>("asked");
        QTest::newRow("none") << QByteArray() << QList<Code>{};
        QTest::newRow("two-step") << QByteArray("two-step") << QList<Code>{Code::TwoStep};
        QTest::newRow("new device") << QByteArray("device") << QList<Code>{Code::NewDevice};
        QTest::newRow("both") << QByteArray("two-step device") << QList<Code>{Code::TwoStep, Code::NewDevice};
        QTest::newRow("twice") << QByteArray("two-step two-step") << QList<Code>{Code::TwoStep, Code::TwoStep};
    }

    void loginAsksForCode() {
        QFETCH(QByteArray, prompts);
        QFETCH(QList<Code>, asked);
        tell("prompts", prompts);
        const QStringList typed = QStringList{" 123456\n", "654321"}.mid(0, asked.size());
        m_codes = typed;
        const Outcome result = login({"a@example.com", password, {}, "0", {}, {}});
        QVERIFY2(result.ok, qPrintable(result.error));
        QCOMPARE(m_asked, asked);
        QCOMPARE(codes(), (QStringList{"123456", "654321"}.mid(0, asked.size())));
        // One and the same process, with no code in its arguments.
        QCOMPARE(calls().size(), 2);
        const QStringList arguments = strings(calls().constLast()["args"]);
        QVERIFY(arguments.contains("--method=0"));
        QVERIFY(!arguments.join(' ').contains("123456"));
    }

    void loginErrorAfterCode_data() {
        QTest::addColumn<QByteArray>("answer");
        QTest::addColumn<QString>("error"); // none: any text of our own
        QTest::newRow("plain") << QByteArray("Two-step token is invalid. Try again.")
                               << "Two-step token is invalid. Try again.";
        QTest::newRow("coloured") << QByteArray("\x1b[31mTry again.\x1b[39m") << "Try again.";
        QTest::newRow("holds the code") << QByteArray("123456 is wrong") << QString();
        QTest::newRow("holds the code, coloured") << QByteArray("123\x1b[31m456 is wrong") << QString();
        QTest::newRow("holds the password") << password.toUtf8() << QString();
        QTest::newRow("holds the prompt") << QByteArray("? Two-step login code: 12") << QString();
    }

    void loginErrorAfterCode() {
        QFETCH(QByteArray, answer);
        QFETCH(QString, error);
        tell("prompts", "two-step");
        tell("login", answer);
        m_codes = {"123456"};
        const Outcome result = login(m_account);
        QVERIFY(!result.ok);
        QCOMPARE(m_asked.size(), 1);
        if (error.isEmpty()) {
            QVERIFY(!result.error.isEmpty());
            for (const QString &part : {QString("123"), QString("Two-step"), password, QString("\x1b")})
                QVERIFY2(!result.error.contains(part), qPrintable(result.error));
        } else {
            QCOMPARE(result.error, error);
        }
    }

    void loginNeedsMethod() {
        tell("prompts", "method");
        const Outcome result = login(m_account);
        QVERIFY(!result.ok);
        QVERIFY(result.error.contains("method"));
        QVERIFY(m_asked.isEmpty());
    }

    void sendsOnlyUsableCodes() {
        m_bw->sendCode("111111"); // no login at all
        tell("prompts", "two-step");
        beginLogin(m_account);
        m_bw->sendCode("222222"); // not asked yet
        QTRY_COMPARE(m_asked.size(), 1);
        for (const QString &bad : {QString(), QString(" \n"), QString("12\n34"), QString("12\r34"), QString("12\x03"),
                                   QString(201, '1')})
            m_bw->sendCode(bad);
        QTest::qWait(100);
        QCOMPARE(m_login.calls, 0);
        m_bw->sendCode("333333");
        m_bw->sendCode("444444"); // already answered
        QTRY_COMPARE(m_login.calls, 1);
        QVERIFY(m_login.ok);
        QCOMPARE(codes(), QStringList{"333333"});
        QCOMPARE(m_asked.size(), 1);
    }

    void timeWaitingForCodeIsNotCounted() {
        tell("prompts", "two-step");
        m_bw->setTimeouts(10000, 1000, 100);
        beginLogin(m_account);
        QTRY_COMPARE(m_asked.size(), 1);
        QTest::qWait(1200);
        QCOMPARE(m_login.calls, 0);
        m_bw->sendCode("123456");
        QTRY_COMPARE(m_login.calls, 1);
        QVERIFY2(m_login.ok, qPrintable(m_login.error));
    }

    void waitsForCodeOnlySoLong() {
        tell("prompts", "two-step");
        m_bw->setTimeouts(10000, 10000, 100, 200);
        const Outcome result = login(m_account);
        QCOMPARE(m_asked.size(), 1);
        QVERIFY(!result.ok);
        QVERIFY(!result.error.isEmpty());
    }

    void loginTakesTooLongAfterCode() {
        tell("prompts", "two-step");
        tell("login", "hang");
        m_bw->setTimeouts(10000, 500, 100);
        m_codes = {"123456"};
        const Outcome result = login(m_account);
        QCOMPARE(m_asked, QList<Code>{Code::TwoStep});
        QVERIFY(!result.ok);
        QVERIFY(!result.error.contains("123456"));
    }

    void cancelsLogin_data() {
        QTest::addColumn<bool>("asked");
        QTest::newRow("at once") << false;
        QTest::newRow("at the prompt") << true;
    }

    void cancelsLogin() {
        QFETCH(bool, asked);
        tell("prompts", "two-step");
        beginLogin(m_account);
        if (asked)
            QTRY_COMPARE(m_asked.size(), 1);
        m_bw->cancelLogin();
        QCOMPARE(m_login.calls, 1);
        QVERIFY(!m_login.ok);
        QVERIFY(!m_login.error.isEmpty());
        m_bw->cancelLogin();
        m_bw->sendCode("123456");
        // The next one starts only once the first is gone.
        const Outcome first = m_login;
        m_codes = {"654321"};
        QVERIFY(login(m_account).ok);
        QCOMPARE(first.calls, 1);
        QCOMPARE(codes(), QStringList{"654321"});
    }

    void startCancelsLogin() {
        tell("prompts", "two-step");
        beginLogin(m_account);
        QTRY_COMPARE(m_asked.size(), 1);
        const Started started = start();
        QVERIFY(started.fd >= 0);
        close(started.fd);
        QCOMPARE(m_login.calls, 1);
        QVERIFY(!m_login.ok);
    }

    void askingMayCancelOrDelete_data() {
        QTest::addColumn<bool>("destroy");
        QTest::newRow("cancel") << false;
        QTest::newRow("delete") << true;
    }

    void askingMayCancelOrDelete() {
        QFETCH(bool, destroy);
        tell("prompts", "two-step");
        int asked = 0, done = 0;
        m_bw->login(
            m_account,
            [&](Code) {
                ++asked;
                destroy ? m_bw.reset() : m_bw->cancelLogin();
            },
            [&](bool, const QString &) { ++done; });
        QTRY_COMPARE(asked, 1);
        QTest::qWait(150);
        QCOMPARE(done, destroy ? 0 : 1);
    }

    void loginErrorHidesSecrets() {
        tell("login", "Could not use " + password.toUtf8());
        const Outcome result = login(m_account);
        QVERIFY(!result.ok);
        QVERIFY(!result.error.isEmpty());
        QVERIFY(!result.error.contains(password));
    }

    // The filter has to find a password that lost its tab and outer spaces on
    // the way through the error text.
    void loginErrorHidesStrippedSecrets() {
        tell("login", "Could not use  in\tvented ");
        auto account = m_account;
        account.password = " in\tvented ";
        const Outcome result = login(account);
        QVERIFY(!result.ok);
        QVERIFY(!result.error.isEmpty());
        QVERIFY2(!result.error.contains("vented"), qPrintable(result.error));
    }

    void loginRefusesBadInput_data() {
        QTest::addColumn<QString>("email");
        QTest::addColumn<QString>("password");
        QTest::addColumn<QString>("server");
        QTest::newRow("plain http") << "a@example.com" << password << "http://vault.example.com";
        QTest::newRow("no scheme") << "a@example.com" << password << "vault.example.com";
        QTest::newRow("password in address") << "a@example.com" << password << "https://a:b@vault.example.com";
        QTest::newRow("no email") << "" << password << "";
        QTest::newRow("no password") << "a@example.com" << "" << "";
        QTest::newRow("two-line password") << "a@example.com" << "one\ntwo" << "";
    }

    void loginRefusesBadInput() {
        QFETCH(QString, email);
        QFETCH(QString, password);
        QFETCH(QString, server);
        const Outcome result = login({email, password, server, {}, {}, {}});
        QVERIFY(!result.ok);
        QVERIFY(!result.error.isEmpty());
        QVERIFY(calls().isEmpty());
    }

    void loginTakesTooLong() {
        tell("login", "hang");
        m_bw->setTimeouts(10000, 500, 100);
        const Outcome result = login(m_account);
        QVERIFY(!result.ok);
        // With single sign-on bw says nothing and waits for a browser.
        QVERIFY2(result.error.contains("single sign-on") && result.error.contains("API key"), qPrintable(result.error));
    }

    void loginWithAKeyTakesTooLong() {
        tell("login", "hang");
        m_bw->setTimeouts(10000, 500, 100);
        BwProcess::Login key;
        key.clientId = "user.invented";
        key.clientSecret = "invented-key";
        const Outcome result = login(key);
        QVERIFY(!result.ok);
        QVERIFY2(!result.error.contains("API key"), qPrintable(result.error)); // it has one
    }

    void unknownQuestionEndsTheLogin_data() {
        QTest::addColumn<QByteArray>("prompts");
        QTest::addColumn<QList<Code>>("asked");
        QTest::newRow("a text") << QByteArray("address") << QList<Code>{};
        QTest::newRow("begins like a known one") << QByteArray("like-known") << QList<Code>{};
        QTest::newRow("a choice") << QByteArray("domain") << QList<Code>{};
        QTest::newRow("after a code") << QByteArray("two-step domain") << QList<Code>{Code::TwoStep};
        QTest::newRow("bw ends right after it") << QByteArray("address-and-end") << QList<Code>{};
    }

    void unknownQuestionEndsTheLogin() {
        QFETCH(QByteArray, prompts);
        QFETCH(QList<Code>, asked);
        tell("prompts", prompts);
        m_codes = {"123456"};
        const Outcome result = login(m_account); // long before any time limit
        QCOMPARE(m_asked, asked);
        QVERIFY(!result.ok);
        QCOMPARE(result.error, QString("bw asked something that Coffer doesn't know, so the login was stopped. "
                                       "An API key may work."));
        QTRY_VERIFY(gone(calls().constLast()["pid"].toInteger()));
    }

    void loginEndMayDelete_data() {
        QTest::addColumn<QByteArray>("prompts");
        QTest::addColumn<bool>("cancel");
        QTest::newRow("success") << QByteArray() << false;
        QTest::newRow("no code in time") << QByteArray("two-step") << false;
        QTest::newRow("no method") << QByteArray("method") << false;
        QTest::newRow("cancelled") << QByteArray("two-step") << true;
    }

    void loginEndMayDelete() {
        QFETCH(QByteArray, prompts);
        QFETCH(bool, cancel);
        tell("prompts", prompts);
        m_bw->setTimeouts(10000, 10000, 100, 100);
        int done = 0;
        m_bw->login(m_account, [](Code) {}, [&](bool, const QString &) {
            ++done;
            m_bw.reset();
        });
        if (cancel)
            m_bw->cancelLogin();
        QTRY_COMPARE(done, 1);
        QTest::qWait(50);
        QCOMPARE(done, 1);
    }

    void checksLogin_data() {
        QTest::addColumn<QByteArray>("answer");
        QTest::addColumn<int>("account");
        QTest::addColumn<QString>("error"); // part of it
        QTest::newRow("in") << QByteArray("in") << int(BwProcess::Account::LoggedIn) << "";
        QTest::newRow("out") << QByteArray() << int(BwProcess::Account::LoggedOut) << "";
        QTest::newRow("its own error") << QByteArray("a@example.com broke") << int(BwProcess::Account::Unknown)
                                       << "could not tell";
        QTest::newRow("too long") << QByteArray("hang") << int(BwProcess::Account::Unknown) << "too long";
        QTest::newRow("missing") << QByteArray("missing") << int(BwProcess::Account::Unknown) << "bin/get-bw";
    }

    void checksLogin() {
        QFETCH(QByteArray, answer);
        QFETCH(int, account);
        QFETCH(QString, error);
        if (answer == "missing")
            m_bw = std::make_unique<BwProcess>(m_data, m_root->filePath("no-such-bw"));
        tell("account", answer);
        m_bw->setTimeouts(10000, answer == "hang" ? 300 : 10000, 100);
        int calls = 0, found = -1;
        QString said;
        m_bw->checkLogin([&](BwProcess::Account result, const QString &text) {
            ++calls;
            found = int(result);
            said = text;
        });
        QTRY_COMPARE(calls, 1);
        QCOMPARE(found, account);
        QCOMPARE(said.isEmpty(), error.isEmpty());
        QVERIFY2(said.contains(error), qPrintable(said));
        QVERIFY(!said.contains("a@example.com"));
        if (answer != "missing")
            QCOMPARE(this->calls().constLast()["folder"].toString(), m_data);
    }

    void stopTellsWhenAllIsGone() {
        tell("serve", "stubborn");
        close(start().fd);
        const qint64 pid = calls().constFirst()["pid"].toInteger();
        bool ended = false, wasGone = false;
        m_bw->stop([&] {
            ended = true;
            wasGone = gone(pid);
        });
        QVERIFY(!ended);
        QTRY_VERIFY(ended);
        QVERIFY(wasGone);
        ended = false;
        m_bw->stop([&] { ended = true; }); // nothing left to end
        QVERIFY(ended);
    }

    void logoutEndsServeFirst() {
        const Started started = start();
        QSignalSpy died(m_bw.get(), &BwProcess::died);
        const qint64 serve = calls().constFirst()["pid"].toInteger();
        bool done = false, serveGone = false;
        m_bw->logout([&](bool ok, const QString &) {
            done = ok;
            serveGone = gone(serve);
        });
        QTRY_VERIFY(done);
        QVERIFY(serveGone);
        QCOMPARE(strings(calls().constLast()["args"]), QStringList{"logout"});
        QCOMPARE(died.count(), 0);
        close(started.fd);
    }

    void logoutReportsFailure_data() {
        QTest::addColumn<QByteArray>("answer");
        QTest::addColumn<bool>("ok");
        QTest::newRow("already out") << QByteArray("You are not logged in.") << true;
        QTest::newRow("error") << QByteArray("Something else.") << false;
        QTest::newRow("silent error") << QByteArray("silent") << false;
        QTest::newRow("too long") << QByteArray("hang") << false;
    }

    void logoutReportsFailure() {
        QFETCH(QByteArray, answer);
        QFETCH(bool, ok);
        tell("logout", answer);
        m_bw->setTimeouts(10000, answer == "hang" ? 300 : 10000, 100);
        const Outcome result = logout();
        QCOMPARE(result.ok, ok);
        QCOMPARE(result.error.isEmpty(), ok);
    }

    void startCutsLogoutShort_data() {
        QTest::addColumn<bool>("running");
        QTest::newRow("before it runs") << false;
        QTest::newRow("while it runs") << true;
    }

    // Two at a time would overwrite each other's data.
    void startCutsLogoutShort() {
        QFETCH(bool, running);
        tell("logout", "hang");
        close(start().fd);
        Outcome result;
        m_bw->logout([&](bool ok, const QString &error) { result = {result.calls + 1, ok, error}; });
        if (running)
            QTRY_COMPARE(calls().size(), 2);
        const Started again = start();
        QVERIFY(again.fd >= 0);
        close(again.fd);
        QCOMPARE(result.calls, 1);
        QVERIFY(!result.ok);
        const auto made = calls();
        QCOMPARE(made.size(), running ? 3 : 2);
        for (int i = 0; i < made.size() - 1; ++i)
            QVERIFY(gone(made[i]["pid"].toInteger()));
    }

    void unusableDataFolder() {
        QVERIFY(QDir().mkpath(m_root->filePath("app")));
        QFile inTheWay(m_data);
        QVERIFY(inTheWay.open(QIODevice::WriteOnly));
        QVERIFY(!start().error.isEmpty());
        for (const Outcome &result : {login(m_account), logout()}) {
            QVERIFY(!result.ok);
            QVERIFY(!result.error.isEmpty());
        }
        QVERIFY(inTheWay.remove());
    }

    void missingProgram() {
        m_bw = std::make_unique<BwProcess>(m_data, m_root->filePath("no-such-bw"));
        const Started started = start();
        QCOMPARE(started.fd, -1);
        QVERIFY(started.error.contains("bin/get-bw"));
        QVERIFY(login(m_account).error.contains("bin/get-bw"));
        const Outcome result = logout();
        QVERIFY(!result.ok);
        QVERIFY(result.error.contains("bin/get-bw"));
    }

    // The start is cut short before the program turns out to be missing.
    void missingProgramWhileEnding() {
        m_bw = std::make_unique<BwProcess>(m_data, m_root->filePath("no-such-bw"));
        int started = 0;
        m_bw->start([&](int, const QString &) { ++started; });
        QThread::msleep(50); // it has failed, but the event loop has not heard
        QVERIFY(login(m_account).error.contains("bin/get-bw"));
        QCOMPARE(started, 1);
    }

    void noPrivateMode() {
        tell("serve", "exit");
        QSignalSpy died(m_bw.get(), &BwProcess::died);
        const Started started = start();
        QCOMPARE(started.fd, -1);
        QVERIFY(!started.error.isEmpty());
        QTest::qWait(200);
        QCOMPARE(calls().size(), 1);
        QCOMPARE(died.count(), 0);
    }

    void neverAnswers() {
        tell("serve", "silent");
        m_bw->setTimeouts(500, 10000, 100);
        const Started started = start();
        QCOMPARE(started.fd, -1);
        QVERIFY(!started.error.isEmpty());
        QTRY_VERIFY(gone(calls().constFirst()["pid"].toInteger()));
    }

    // Whatever it is that holds the start up; here, the last bw won't end.
    void startHasDeadline() {
        tell("serve", "stubborn");
        close(start().fd);
        m_bw->setTimeouts(300, 10000, 20000);
        Started again;
        m_bw->start([&](int fd, const QString &error) { again = {again.calls + 1, fd, error}; });
        QTRY_COMPARE_WITH_TIMEOUT(again.calls, 1, 2000);
        QCOMPARE(again.fd, -1);
        QVERIFY(!again.error.isEmpty());
    }

    void stopEndsIt_data() {
        QTest::addColumn<QByteArray>("serve");
        QTest::newRow("obliging") << QByteArray();
        QTest::newRow("stubborn") << QByteArray("stubborn");
    }

    // With the real wait before the kill.
    void stopEndsIt() {
        QFETCH(QByteArray, serve);
        tell("serve", serve);
        m_bw->setTimeouts(10000, 10000, 1000);
        QSignalSpy died(m_bw.get(), &BwProcess::died);
        const Started started = start();
        close(started.fd);
        const qint64 pid = calls().constFirst()["pid"].toInteger();
        m_bw->stop();
        QTRY_VERIFY_WITH_TIMEOUT(gone(pid), 3000);
        QCOMPARE(died.count(), 0);
    }

    void stopCutsStartShort() {
        tell("serve", "silent");
        Started result;
        m_bw->start([&](int fd, const QString &error) { result = {result.calls + 1, fd, error}; });
        QTRY_COMPARE(calls().size(), 1);
        m_bw->stop();
        QCOMPARE(result.calls, 1);
        QCOMPARE(result.fd, -1);
        QVERIFY(!result.error.isEmpty());
    }

    void startsAgain() {
        close(start().fd);
        const Started again = start();
        QVERIFY(again.fd >= 0);
        close(again.fd);
        const auto made = calls();
        QCOMPARE(made.size(), 2);
        QVERIFY(gone(made[0]["pid"].toInteger()));
    }

    void tellsWhenItDies() {
        const Started started = start();
        QSignalSpy died(m_bw.get(), &BwProcess::died);
        BwClient client;
        client.attach(started.fd);
        int kind = -1;
        client.call("GET", "/die", std::nullopt, [&](const ApiReply &reply) { kind = reply.kind; });
        QTRY_COMPARE(died.count(), 1);
        QTRY_COMPARE(kind, int(ApiReply::Unknown));
    }

    void deletingDropsStart() {
        tell("serve", "silent");
        int started = 0;
        m_bw->start([&](int, const QString &) { ++started; });
        QTRY_COMPARE(calls().size(), 1);
        m_bw.reset();
        QTest::qWait(20);
        QCOMPARE(started, 0);
    }

    void callbackMayDelete_data() {
        QTest::addColumn<QString>("program");
        QTest::newRow("started") << QFINDTESTDATA("fake-bw");
        QTest::newRow("missing") << "/nonexistent/bw";
        QTest::newRow("missing from PATH") << "no-such-bw";
    }

    void callbackMayDelete() {
        QFETCH(QString, program);
        int calls = 0;
        QPointer<BwProcess> bw(new BwProcess(m_data, program));
        bw->start([&](int fd, const QString &) {
            ++calls;
            if (fd >= 0)
                close(fd);
            delete bw;
        });
        QTRY_COMPARE(calls, 1);
        QVERIFY(!bw);
    }
};

QTEST_GUILESS_MAIN(BwProcessTests)
#include "tst_bwprocess.moc"
