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

struct LoggedIn {
    int calls = 0;
    bool ok = false;
    QString error;
    bool needsCode = false;
};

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

    LoggedIn login(const BwProcess::Login &login) {
        LoggedIn result;
        m_bw->login(login, [&result](bool ok, const QString &error, bool needsCode) {
            result = {result.calls + 1, ok, error, needsCode};
        });
        [&] { QTRY_COMPARE(result.calls, 1); }();
        return result;
    }

private slots:
    void init() {
        m_root = std::make_unique<QTemporaryDir>();
        m_data = m_root->filePath("app/bw");
        m_bw = std::make_unique<BwProcess>(m_data, QFINDTESTDATA("fake-bw"));
        m_bw->setTimeouts(10000, 10000, 100);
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
        QCOMPARE(made[0]["core"].toInt(-1), 0);
        QCOMPARE(made[0]["folder"].toString(), m_data);
        QCOMPARE(made[0]["mode"].toInt(), 0700);

        BwClient client;
        client.attach(started.fd);
        QString status;
        client.call("GET", "/status", std::nullopt,
                    [&](const ApiReply &reply) { status = reply.data.toObject()["status"].toString(); });
        QTRY_COMPARE(status, QString("locked"));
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
                                     "BITWARDENCLI_DEBUG", "XDG_CONFIG_HOME"};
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
        const QStringList names = strings(calls().constFirst()["env"]);
        for (const QByteArray &name : dropped)
            QVERIFY2(!names.contains(name), name);
        QVERIFY(names.contains("PATH"));
        QVERIFY(names.contains("NODE_EXTRA_CA_CERTS")); // for a server with its own certificate
    }

    void passwordNeverInArguments() {
        const LoggedIn result = login({"a@example.com", password, "https://vault.example.com", {}, {}, {}, {}});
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
        const LoggedIn result = login(key);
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
        QTest::addColumn<QString>("code");
        QTest::addColumn<QByteArray>("answer");
        QTest::addColumn<bool>("needsCode");
        // As the real bw words them.
        QTest::newRow("no code yet") << "" << QByteArray("Code is required.") << true;
        QTest::newRow("several methods") << "" << QByteArray("Login failed. No provider selected.") << true;
        QTest::newRow("wrong code") << "123456" << QByteArray("Two-step token is invalid. Try again.") << true;
        QTest::newRow("wrong code, Vaultwarden") << "123456" << QByteArray("Invalid TOTP code! Server time: x") << true;
        // It wants the code it mails to a new device, and only takes it typed.
        QTest::newRow("new device") << "123456" << QByteArray("Code is required.") << false;
        QTest::newRow("wrong password") << "" << QByteArray("Username or password is incorrect. Try again") << false;
    }

    void loginAsksForCode() {
        QFETCH(QString, code);
        QFETCH(QByteArray, answer);
        QFETCH(bool, needsCode);
        tell("login", answer);
        const LoggedIn result = login({"a@example.com", password, {}, "0", code, {}, {}});
        QVERIFY(!result.ok);
        QCOMPARE(result.needsCode, needsCode);
        QVERIFY(!result.error.isEmpty());
        const QStringList arguments = strings(calls().constLast()["args"]);
        QCOMPARE(arguments.contains("--code=" + code), !code.isEmpty());
        QCOMPARE(arguments.contains("--method=0"), true);
    }

    void loginErrorHidesSecrets() {
        tell("login", "Could not use " + password.toUtf8());
        const LoggedIn result = login({"a@example.com", password, {}, {}, {}, {}, {}});
        QVERIFY(!result.ok);
        QVERIFY(!result.error.isEmpty());
        QVERIFY(!result.error.contains(password));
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
        const LoggedIn result = login({email, password, server, {}, {}, {}, {}});
        QVERIFY(!result.ok);
        QVERIFY(!result.needsCode);
        QVERIFY(!result.error.isEmpty());
        QVERIFY(calls().isEmpty());
    }

    void loginTakesTooLong() {
        tell("login", "hang");
        m_bw->setTimeouts(10000, 500, 100);
        const LoggedIn result = login({"a@example.com", password, {}, {}, {}, {}, {}});
        QVERIFY(!result.ok);
        QVERIFY(!result.error.isEmpty());
    }

    void logoutEndsServeFirst() {
        const Started started = start();
        QSignalSpy died(m_bw.get(), &BwProcess::died);
        const qint64 serve = calls().constFirst()["pid"].toInteger();
        bool done = false, serveGone = false;
        m_bw->logout([&] {
            done = true;
            serveGone = gone(serve);
        });
        QTRY_VERIFY(done);
        QVERIFY(serveGone);
        QCOMPARE(strings(calls().constLast()["args"]), QStringList{"logout"});
        QCOMPARE(died.count(), 0);
        close(started.fd);
    }

    void missingProgram() {
        m_bw = std::make_unique<BwProcess>(m_data, m_root->filePath("no-such-bw"));
        const Started started = start();
        QCOMPARE(started.fd, -1);
        QVERIFY(started.error.contains("bin/get-bw"));
        QVERIFY(login({"a@example.com", password, {}, {}, {}, {}, {}}).error.contains("bin/get-bw"));
        bool done = false;
        m_bw->logout([&] { done = true; });
        QTRY_VERIFY(done);
    }

    // The start is cut short before the program turns out to be missing.
    void missingProgramWhileEnding() {
        m_bw = std::make_unique<BwProcess>(m_data, m_root->filePath("no-such-bw"));
        int started = 0;
        m_bw->start([&](int, const QString &) { ++started; });
        QThread::msleep(50); // it has failed, but the event loop has not heard
        QVERIFY(login({"a@example.com", password, {}, {}, {}, {}, {}}).error.contains("bin/get-bw"));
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
