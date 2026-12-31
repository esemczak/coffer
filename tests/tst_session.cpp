#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

#include <csignal>
#include <memory>

#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>

#include "bwengine.h"
#include "fakeengine.h"
#include "session.h"
#include "settings.h"

namespace {

const QString password = "invented password";
// As `bw` words them; none of it may be shown.
const ApiReply wrongPassword{ApiReply::Refused, {}, "Cryptography error, The decryption operation failed"};
const ApiReply wrongPasswordBefore{ApiReply::Refused, {}, "Invalid master password."};
const ApiReply rawError{ApiReply::Refused, {}, "raw <b>server</b> text"};
const ApiReply noAnswer{ApiReply::Unknown, {}, {}};

// With the real client, and the test playing `bw` on the other end.
class WireEngine : public FakeEngine {
public:
    ~WireEngine() override { hangUp(); }
    void start(Done done) override {
        log << "start";
        hangUp();
        int fds[2];
        if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds) != 0)
            qFatal("socketpair failed");
        bw = fds[1];
        fcntl(bw, F_SETFL, O_NONBLOCK);
        client.attach(fds[0]);
        done(true, {});
    }
    void stop(std::function<void()> ended) override {
        log << "stop";
        client.detach();
        ended();
    }
    VaultApi *api() override { return &client; }

    void hangUp() {
        if (bw >= 0)
            close(bw);
        bw = -1;
    }
    QByteArray heard() {
        char buffer[4096];
        const ssize_t n = read(bw, buffer, sizeof buffer);
        return n > 0 ? QByteArray(buffer, n) : QByteArray();
    }

    int bw = -1;
    BwClient client;
};

} // namespace

class SessionTests : public QObject {
    Q_OBJECT

private:
    std::unique_ptr<FakeEngine> m_engine;
    std::unique_ptr<Session> m_session;

    void unlocked() {
        m_session->begin();
        m_session->unlock(password);
        QCOMPARE(m_session->state(), Session::Unlocked);
        m_engine->log.clear();
    }

private slots:
    void init() {
        m_session.reset();
        m_engine = std::make_unique<FakeEngine>();
        m_session = std::make_unique<Session>(m_engine.get());
        m_session->setLockLimit(50);
    }

    void beginsWhereTheAccountIs_data() {
        QTest::addColumn<int>("account");
        QTest::addColumn<QString>("startError");
        QTest::addColumn<int>("state");
        QTest::addColumn<QString>("message");
        QTest::newRow("in") << int(Engine::Account::LoggedIn) << "" << int(Session::Locked) << "";
        QTest::newRow("out") << int(Engine::Account::LoggedOut) << "" << int(Session::LoggedOut) << "";
        QTest::newRow("no bw") << int(Engine::Account::Unknown) << "" << int(Session::Broken) << "No bw.";
        QTest::newRow("no private connection") << int(Engine::Account::LoggedIn) << "No connection."
                                               << int(Session::Broken) << "No connection.";
    }

    void beginsWhereTheAccountIs() {
        QFETCH(int, account);
        QFETCH(QString, startError);
        QFETCH(int, state);
        QFETCH(QString, message);
        m_engine->account = Engine::Account(account);
        m_engine->startError = startError;
        QCOMPARE(m_session->state(), Session::Starting);
        m_session->begin();
        QCOMPARE(int(m_session->state()), state);
        QCOMPARE(m_session->message(), message);
        QCOMPARE(m_session->exposed(), false);

        m_engine->account = Engine::Account::LoggedIn;
        m_engine->startError.clear();
        m_session->retry();
        QCOMPARE(int(m_session->state()), state == Session::Broken ? int(Session::Locked) : state);
        QCOMPARE(m_session->message(), QString());
    }

    // As after a lock, when `bw` has thrown away a login that was revoked.
    void loginEndedMeanwhile_data() {
        QTest::addColumn<bool>("atTheUnlock"); // or already when bw is started again
        QTest::newRow("at the unlock") << true;
        QTest::newRow("at the lock") << false;
    }

    void loginEndedMeanwhile() {
        QFETCH(bool, atTheUnlock);
        m_session->begin();
        if (!atTheUnlock)
            m_session->unlock("invented");
        m_engine->account = Engine::Account::LoggedOut;
        m_engine->startError = "No connection.";
        m_engine->vault.replies["POST /unlock"] = {ApiReply::Refused, {}, "No active account found"};
        m_engine->vault.replies["POST /lock"] = {ApiReply::Unknown, {}, {}};
        atTheUnlock ? m_session->unlock("invented") : m_session->lock();
        QCOMPARE(m_session->state(), Session::LoggedOut);
        QCOMPARE(m_session->message(), QString("Your login has ended: it was revoked or has expired. Log in again."));
        QVERIFY(!m_session->exposed());
    }

    void unlockThenSync_data() {
        QTest::addColumn<bool>("works");
        QTest::newRow("online") << true;
        QTest::newRow("offline") << false;
    }

    // Open as soon as `bw` says so. Whoever hears of it asks before the sync.
    void unlockThenSync() {
        QFETCH(bool, works);
        if (!works)
            m_engine->vault.replies["POST /sync"] = rawError;
        QSignalSpy synced(m_session.get(), &Session::synced);
        connect(m_session.get(), &Session::stateChanged, this, [this] {
            if (m_session->state() == Session::Unlocked)
                m_engine->vault.call("GET", "/first", std::nullopt, [](const ApiReply &) {});
        });
        m_session->begin();
        m_engine->vault.hold = true;
        m_session->unlock(password);
        QCOMPARE(m_session->state(), Session::Unlocking);
        QCOMPARE(m_engine->vault.bodies.last(), (QJsonObject{{"password", password}}));
        m_engine->vault.release();
        QCOMPARE(m_session->state(), Session::Unlocked);
        QCOMPARE(m_engine->log, (QStringList{"check", "start", "POST /unlock", "GET /first", "GET /status", "POST /sync"}));
        m_engine->vault.release();
        QVERIFY(m_session->askingAccount() && m_session->account().isEmpty());
        m_engine->vault.release();
        QVERIFY(!m_session->askingAccount() && !m_session->account().isEmpty());
        QCOMPARE(synced.count(), 0);
        QVERIFY(!m_session->offline());
        m_engine->vault.release();
        QCOMPARE(m_session->state(), Session::Unlocked);
        QCOMPARE(m_session->offline(), !works);
        QCOMPARE(synced.count(), works ? 1 : 0);
        QCOMPARE(m_session->message(), QString());
    }

    void accountIsReadFromTheStatus() {
        const QByteArray mine = Session::accountIn(statusReply());
        QVERIFY(!mine.isEmpty());
        QCOMPARE(Session::accountIn(statusReply()), mine);
        const QByteArray other = Session::accountIn(statusReply("user-2")),
                         elsewhere = Session::accountIn(statusReply("user-1", "https://a.example"));
        QVERIFY(!other.isEmpty() && !elsewhere.isEmpty());
        QVERIFY(other != mine && elsewhere != mine && other != elsewhere);

        const auto changed = [](const std::function<void(QJsonObject &)> &change) {
            ApiReply reply = statusReply("user-1", "https://a.example");
            QJsonObject data = reply.data.toObject(), about = data["template"].toObject();
            change(about);
            data["template"] = about;
            reply.data = data;
            return Session::accountIn(reply);
        };
        QCOMPARE(changed([](QJsonObject &about) { about["lastSync"] = "2026-06-01T10:00:00.000Z"; about["userEmail"] = "x"; }),
                 elsewhere); // neither tells whose it is
        for (const char *field : {"userId", "serverUrl", "status"})
            QVERIFY2(changed([&](QJsonObject &about) { about.remove(field); }).isEmpty(), field);
        for (const QJsonValue &wrong : QList<QJsonValue>{QJsonValue::Null, "", 7, QJsonObject()})
            QVERIFY(changed([&](QJsonObject &about) { about["userId"] = wrong; }).isEmpty());
        for (const QJsonValue &wrong : QList<QJsonValue>{"", 7, QJsonObject()})
            QVERIFY(changed([&](QJsonObject &about) { about["serverUrl"] = wrong; }).isEmpty());
        // Then it is not the account that was just unlocked.
        for (const char *status : {"locked", "unauthenticated", "new"})
            QVERIFY2(changed([&](QJsonObject &about) { about["status"] = status; }).isEmpty(), status);
        for (const ApiReply::Kind kind : {ApiReply::Unknown, ApiReply::Refused, ApiReply::Locked}) {
            ApiReply reply = statusReply();
            reply.kind = kind;
            QVERIFY(Session::accountIn(reply).isEmpty());
        }
        QVERIFY(Session::accountIn({ApiReply::Ok, {}, {}}).isEmpty());
        QVERIFY(Session::accountIn({ApiReply::Ok, statusReply().data["template"], {}}).isEmpty());
    }

    // Known until the lock is told of, and read anew at each unlock.
    void accountGoesWithTheLock() {
        QByteArray atTheLock;
        connect(m_session.get(), &Session::aboutToLock, this, [&] { atTheLock = m_session->account(); });
        m_session->begin();
        m_session->unlock(password);
        const QByteArray mine = m_session->account();
        QCOMPARE(mine, Session::accountIn(statusReply()));
        m_session->lock();
        QCOMPARE(atTheLock, mine);
        QVERIFY(m_session->account().isEmpty());
        QSignalSpy told(m_session.get(), &Session::accountTold);
        m_engine->vault.replies["GET /status"] = {ApiReply::Unknown, {}, {}};
        m_session->unlock(password);
        QCOMPARE(told.size(), 1);
        QVERIFY(m_session->account().isEmpty() && !m_session->askingAccount());
        QCOMPARE(m_session->state(), Session::Unlocked);
        m_session->lock();
        m_engine->vault.replies["GET /status"] = statusReply("user-2");
        m_session->unlock(password);
        QCOMPARE(m_session->account(), Session::accountIn(statusReply("user-2")));
    }

    void lockedByAListenerIsNotSynced() {
        connect(m_session.get(), &Session::stateChanged, this, [this] {
            if (m_session->state() == Session::Unlocked)
                m_session->lock();
        });
        m_session->begin();
        m_session->unlock(password);
        QCOMPARE(m_session->state(), Session::Locked);
        QCOMPARE(m_engine->log, (QStringList{"check", "start", "POST /unlock", "POST /lock"}));
    }

    void syncEndsWithTheLock() {
        m_session->begin();
        m_engine->vault.hold = true;
        m_session->unlock(password);
        m_engine->vault.release();
        QSignalSpy synced(m_session.get(), &Session::synced);
        m_session->lock();
        m_engine->vault.release();
        QCOMPARE(synced.count(), 0);
    }

    void lostConnectionLocks_data() {
        QTest::addColumn<QString>("during");
        QTest::newRow("sync") << "sync";
        QTest::newRow("another request") << "request";
        QTest::newRow("nothing") << "nothing";
        QTest::newRow("password check") << "check";
    }

    void lostConnectionLocks() {
        QFETCH(QString, during);
        m_session->begin();
        if (during == "sync") {
            m_engine->vault.hold = true;
            m_session->unlock(password);
            m_engine->vault.release();
        } else {
            m_session->unlock(password);
            m_engine->vault.hold = true;
        }
        QCOMPARE(m_session->state(), Session::Unlocked);
        if (during == "request")
            m_engine->vault.call("GET", "/other", std::nullopt, [](const ApiReply &) {});
        QList<Session::Check> right;
        if (during == "check")
            m_session->checkPassword(password, [&](Session::Check check) { right << check; });
        QSignalSpy about(m_session.get(), &Session::aboutToLock);
        m_engine->log.clear();
        m_engine->holdStop = true;
        m_engine->vault.lose();
        QCOMPARE(about.count(), 1);
        QCOMPARE(m_engine->log, QStringList{"stop"});
        QCOMPARE(m_session->state(), Session::Starting);
        QVERIFY(m_session->exposed());
        m_engine->stopping();
        QVERIFY(!m_session->exposed());
        QCOMPARE(m_session->state(), Session::Locked);
        QCOMPARE(m_session->message(), QString("bw stopped answering, so the vault was locked."));
        QCOMPARE(right, during == "check" ? QList<Session::Check>{Session::NoAnswer} : QList<Session::Check>());
    }

    void lostWhileUnlockingOrLocking_data() {
        QTest::addColumn<bool>("locking");
        QTest::newRow("unlocking") << false;
        QTest::newRow("locking") << true;
    }

    void lostWhileUnlockingOrLocking() {
        QFETCH(bool, locking);
        m_session->begin();
        m_engine->vault.hold = true;
        m_session->unlock(password);
        if (locking)
            m_session->lock();
        m_engine->log.clear();
        m_engine->vault.lose();
        QCOMPARE(m_engine->log, (QStringList{"stop", "start"}));
        QCOMPARE(m_session->state(), Session::Locked);
        QVERIFY(!m_session->exposed());
        // Locked when asked to: nothing to explain.
        QCOMPARE(m_session->message().isEmpty(), locking);
    }

    // Nothing to lock, but nothing would answer the next unlock either.
    void lostWhileLocked() {
        m_session->begin();
        m_engine->log.clear();
        m_engine->vault.lose();
        QCOMPARE(m_engine->log, QStringList()); // no restart unasked: it could loop
        QCOMPARE(m_session->state(), Session::Broken);
        QCOMPARE(m_session->message(), QString("bw stopped answering."));
        m_session->retry();
        QCOMPARE(m_engine->log, (QStringList{"check", "start"}));
        QCOMPARE(m_session->state(), Session::Locked);
        QCOMPARE(m_session->message(), QString());
    }

    void lostWithTheLastReply_data() {
        QTest::addColumn<bool>("locking");
        QTest::addColumn<QByteArray>("extra"); // empty: hangs up instead
        QTest::newRow("lock, hung up") << true << QByteArray();
        QTest::newRow("lock, extra bytes") << true << QByteArray("stray");
        QTest::newRow("refused unlock, hung up") << false << QByteArray();
        QTest::newRow("refused unlock, extra bytes") << false << QByteArray("stray");
    }

    void lostWithTheLastReply() {
        QFETCH(bool, locking);
        QFETCH(QByteArray, extra);
        WireEngine engine;
        Session session(&engine);
        session.begin();
        session.unlock(password);
        if (locking)
            session.lock();
        const auto say = [&](int status, const QByteArray &body, const QByteArray &after = {}) {
            const QByteArray bytes = "HTTP/1.1 " + QByteArray::number(status) + " X\r\nContent-Length: "
                                     + QByteArray::number(body.size()) + "\r\n\r\n" + body + after;
            QCOMPARE(write(engine.bw, bytes.constData(), bytes.size()), bytes.size());
        };
        if (locking) {
            say(200, R"({"success":true})");
            QByteArray heard;
            QTRY_VERIFY((heard += engine.heard()).contains("POST /lock "));
            say(200, R"({"success":true})", extra);
        } else {
            say(400, R"({"success":false,"message":"Cryptography error, The decryption operation failed"})", extra);
        }
        if (extra.isEmpty())
            engine.hangUp();
        engine.log.clear();
        QTRY_COMPARE(session.state(), Session::Broken);
        QCOMPARE(session.message(), QString("bw stopped answering."));
        QVERIFY(!session.exposed());
        QTest::qWait(30);
        QCOMPARE(engine.log, QStringList());
        session.retry();
        QCOMPARE(session.state(), Session::Locked);
    }

    // The old `bw` still runs, and has to go.
    void retryEndsADeafBw() {
        QTemporaryDir dir;
        const QString data = dir.filePath("bw");
        QVERIFY(QDir().mkpath(data));
        for (const auto &[name, text] : {std::pair<QString, QByteArray>{"account", "in"}, {"stray", "/lock"}, {"serve", "stubborn"}}) {
            QFile file(data + "/" + name);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(text);
        }
        const auto served = [&] {
            QFile file(data + "/calls");
            QList<int> pids;
            if (file.open(QIODevice::ReadOnly))
                for (const QByteArray &line : file.readAll().split('\n')) {
                    const auto call = QJsonDocument::fromJson(line).object();
                    if (call["args"][0].toString() == "serve")
                        pids << call["pid"].toInt();
                }
            return pids;
        };
        BwEngine engine(data, QFINDTESTDATA("fake-bw"));
        Session session(&engine);
        session.begin();
        QTRY_COMPARE(session.state(), Session::Locked);
        session.unlock(password);
        QTRY_COMPARE(session.state(), Session::Unlocked);
        session.lock();
        QTRY_COMPARE(session.state(), Session::Broken);
        QTest::qWait(50);
        QCOMPARE(served().size(), 1);
        QCOMPARE(kill(served()[0], 0), 0);
        session.retry();
        QTRY_COMPARE(session.state(), Session::Locked);
        QTRY_COMPARE(served().size(), 2);
        QCOMPARE(kill(served()[0], 0), -1);
        session.unlock(password);
        QTRY_COMPARE(session.state(), Session::Unlocked);
    }

    // Otherwise the lock would go ahead of the unlock, and leave it open.
    void lockedByAListenerIsNotUnlocked() {
        connect(m_session.get(), &Session::stateChanged, this, [this] {
            if (m_session->state() == Session::Unlocking)
                m_session->lock();
        });
        m_session->begin();
        m_session->unlock(password);
        QCOMPARE(m_session->state(), Session::Locked);
        QCOMPARE(m_engine->log, (QStringList{"check", "start", "POST /lock"}));
        QVERIFY(!m_session->exposed());
    }

    void lockSaysWhyTheLoginEnded_data() {
        QTest::addColumn<int>("account"); // as found afterwards
        QTest::newRow("cancelled") << int(Engine::Account::LoggedOut);
        QTest::newRow("got through just before") << int(Engine::Account::LoggedIn);
        QTest::newRow("can't be told") << int(Engine::Account::Unknown);
    }

    void lockSaysWhyTheLoginEnded() {
        QFETCH(int, account);
        m_engine->account = Engine::Account::LoggedOut;
        m_session->begin();
        m_session->logIn({}, "a@example.com", password, {});
        m_engine->account = Engine::Account(account);
        m_session->lock();
        if (m_engine->account == Engine::Account::LoggedOut) {
            QCOMPARE(m_session->state(), Session::LoggedOut);
            QCOMPARE(m_session->message(),
                     QString("The login was cancelled because the screen locked or you were away."));
            m_session->logIn({}, "a@example.com", password, {});
            QCOMPARE(m_session->message(), QString());
        } else {
            QCOMPARE(m_session->message(), account == int(Engine::Account::Unknown) ? QString("No bw.") : QString());
        }
    }

    void wrongPassword_data() {
        QTest::addColumn<ApiReply>("reply");
        QTest::addColumn<QString>("message");
        QTest::newRow("wrong") << ::wrongPassword << "Wrong master password.";
        QTest::newRow("wrong, older wording") << wrongPasswordBefore << "Wrong master password.";
        QTest::newRow("unknown wording") << rawError
                                         << "The vault could not be unlocked. Check the password and try again.";
    }

    void wrongPassword() {
        QFETCH(ApiReply, reply);
        QFETCH(QString, message);
        m_engine->vault.replies["POST /unlock"] = reply;
        m_session->begin();
        m_session->unlock(password);
        QCOMPARE(m_session->state(), Session::Locked);
        QCOMPARE(m_session->message(), message);
        QVERIFY(!m_session->exposed());
        QVERIFY(!m_engine->log.contains("POST /sync"));

        m_engine->vault.replies.clear();
        m_session->unlock(password);
        QCOMPARE(m_session->state(), Session::Unlocked);
        QCOMPARE(m_session->message(), QString());
    }

    // The vault may be open in there, so that `bw` has to go.
    void unansweredUnlockEndsBw() {
        m_engine->vault.replies["POST /unlock"] = noAnswer;
        m_session->begin();
        m_engine->holdStop = true;
        m_session->unlock(password);
        QCOMPARE(m_engine->log.last(), QString("stop"));
        QVERIFY(m_session->exposed());
        m_engine->stopping();
        QVERIFY(!m_session->exposed());
        QCOMPARE(m_engine->log.last(), QString("start"));
        QCOMPARE(m_session->state(), Session::Locked);
        QVERIFY(m_session->message().contains("did not answer"));
    }

    void checkPasswordKeepsVaultOpen_data() {
        QTest::addColumn<ApiReply>("reply");
        QTest::addColumn<Session::Check>("expected");
        QTest::newRow("wrong") << ::wrongPassword << Session::Wrong;
        QTest::newRow("wrong, older wording") << wrongPasswordBefore << Session::Wrong;
        QTest::newRow("unknown wording") << rawError << Session::Wrong;
        QTest::newRow("no answer") << ApiReply{ApiReply::Unknown, {}, "raw"} << Session::NoAnswer;
        QTest::newRow("locked by itself") << ApiReply{ApiReply::Locked, {}, "raw"} << Session::NoAnswer;
    }

    void checkPasswordKeepsVaultOpen() {
        QFETCH(ApiReply, reply);
        QFETCH(Session::Check, expected);
        QList<Session::Check> answers;
        const auto note = [&](Session::Check check) { answers << check; };
        m_session->begin();
        m_session->checkPassword(password, note); // it isn't open yet
        QCOMPARE(answers, QList<Session::Check>{Session::NoAnswer});
        QVERIFY(!m_engine->log.contains("POST /unlock"));
        unlocked();
        m_session->checkPassword(password, note);
        m_engine->vault.replies["POST /unlock"] = reply;
        m_session->checkPassword("other", note);
        QCOMPARE(answers, (QList<Session::Check>{Session::NoAnswer, Session::Right, expected}));
        QCOMPARE(m_session->state(), Session::Unlocked);
        QCOMPARE(m_engine->log, (QStringList{"POST /unlock", "POST /unlock"}));
    }

    void checkPasswordEndsWithTheLock() {
        unlocked();
        m_engine->vault.hold = true;
        QList<Session::Check> answers;
        m_session->checkPassword(password, [&](Session::Check check) { answers << check; });
        m_session->lock();
        m_engine->vault.release();
        QCOMPARE(answers, QList<Session::Check>{Session::NoAnswer});
    }

    void lockEmitsFirst() {
        unlocked();
        m_engine->vault.hold = true;
        connect(m_session.get(), &Session::aboutToLock, this, [this] { m_engine->log << "about to lock"; });
        m_session->lock();
        m_session->lock();
        QCOMPARE(m_engine->log, (QStringList{"about to lock", "POST /lock"}));
        QCOMPARE(m_session->state(), Session::Locked);
        // The keys are gone only once `bw` says so.
        QVERIFY(m_session->exposed());
        m_engine->vault.release();
        QVERIFY(!m_session->exposed());
        QTest::qWait(80);
        QVERIFY(!m_engine->log.contains("stop"));
    }

    void failedLockEndsBw_data() {
        QTest::addColumn<bool>("answers");
        QTest::newRow("refused") << true;
        QTest::newRow("no answer in time") << false;
    }

    void failedLockEndsBw() {
        QFETCH(bool, answers);
        unlocked();
        m_engine->vault.replies["POST /lock"] = rawError;
        m_engine->vault.hold = !answers;
        m_engine->holdStop = true;
        m_session->lock();
        QTRY_COMPARE(m_engine->log, (QStringList{"POST /lock", "stop"}));
        QCOMPARE(m_session->state(), Session::Starting);
        QVERIFY(m_session->exposed());
        m_engine->stopping();
        QVERIFY(!m_session->exposed());
        QCOMPARE(m_engine->log.last(), QString("start"));
        QCOMPARE(m_session->state(), Session::Locked);
        QCOMPARE(m_session->message(), QString());
    }

    void lockWhileUnlocking_data() {
        QTest::addColumn<bool>("syncing");
        QTest::newRow("before the answer") << false;
        QTest::newRow("during the sync") << true;
    }

    void lockWhileUnlocking() {
        QFETCH(bool, syncing);
        m_session->begin();
        m_engine->vault.hold = true;
        m_session->unlock(password);
        if (syncing) {
            m_engine->vault.release(); // the unlock
            m_engine->vault.release(); // the account
        }
        m_session->lock();
        QCOMPARE(m_session->state(), Session::Locked);
        QCOMPARE(m_engine->log.last(), QString("POST /lock"));
        m_engine->vault.release();
        QCOMPARE(m_session->state(), Session::Locked);
        QVERIFY(m_session->exposed());
        m_engine->vault.release();
        QVERIFY(!m_session->exposed());
        QCOMPARE(m_session->state(), Session::Locked);
        QCOMPARE(m_engine->log.last(), QString("POST /lock"));
    }

    void unlockRightAfterLock() {
        unlocked();
        m_engine->vault.hold = true;
        m_session->lock();
        m_session->unlock(password);
        m_engine->vault.release(); // the lock
        QVERIFY(m_session->exposed());
        m_engine->vault.release();
        m_engine->vault.release();
        QCOMPARE(m_session->state(), Session::Unlocked);
        QVERIFY(m_session->exposed());
        QTest::qWait(80);
        QCOMPARE(m_session->state(), Session::Unlocked);
    }

    void logsIn() {
        m_engine->account = Engine::Account::LoggedOut;
        m_session->begin();
        QSignalSpy saved(m_session.get(), &Session::loggedIn);
        m_session->logIn(" https://vault.example.com ", " a@example.com ", " " + password, "0");
        QVERIFY(m_session->loggingIn());
        QCOMPARE(m_engine->given.email, QString("a@example.com"));
        QCOMPARE(m_engine->given.password, " " + password);
        QCOMPARE(m_engine->given.method, QString("0"));
        m_session->sendCode("1"); // not asked for
        m_engine->ask(Engine::Code::TwoStep);
        QCOMPARE(m_session->codeAsked(), QString("twoStep"));
        m_session->sendCode("bad");
        QCOMPARE(m_session->codeAsked(), QString("twoStep"));
        QVERIFY(!m_session->message().isEmpty());
        m_session->sendCode("123456");
        QCOMPARE(m_session->codeAsked(), QString());
        QCOMPARE(m_session->message(), QString());
        m_engine->ask(Engine::Code::NewDevice);
        QCOMPARE(m_session->codeAsked(), QString("newDevice"));
        m_session->sendCode("654321");
        QCOMPARE(m_engine->codes, (QStringList{"123456", "654321"}));
        m_engine->endLogin(true);
        QVERIFY(!m_session->loggingIn());
        QCOMPARE(saved.count(), 1);
        QCOMPARE(saved[0], (QVariantList{"https://vault.example.com", "a@example.com"}));
    }

    // The password just given, and only once.
    void loginUnlocks() {
        m_engine->account = Engine::Account::LoggedOut;
        m_session->begin();
        m_session->logIn({}, "a@example.com", password, {});
        m_engine->endLogin(true);
        QCOMPARE(m_session->state(), Session::Unlocked);
        QCOMPARE(m_engine->vault.bodies.first(), (QJsonObject{{"password", password}}));
        QCOMPARE(m_engine->log.count("POST /unlock"), 1);
        // Every later start waits for the person.
        m_engine->account = Engine::Account::LoggedIn;
        emit m_engine->died();
        m_session->retry();
        QCOMPARE(m_session->state(), Session::Locked);
        QCOMPARE(m_engine->log.count("POST /unlock"), 1);
    }

    void keyLoginAsksForThePassword() {
        m_engine->account = Engine::Account::LoggedOut;
        m_session->begin();
        m_session->logInWithKey({}, "user.1", "secret");
        QVERIFY(m_session->guarded());
        m_engine->endLogin(true);
        QCOMPARE(m_session->state(), Session::Locked);
        QVERIFY(!m_session->guarded());
        QVERIFY(!m_engine->log.contains("POST /unlock"));
    }

    void loginPasswordIsDropped_data() {
        QTest::addColumn<QString>("by");
        for (const char *by : {"failed login", "cancel", "lock during login", "lock during start", "failed start",
                               "quit during login", "quit during start"})
            QTest::newRow(by) << by;
    }

    void loginPasswordIsDropped() {
        QFETCH(QString, by);
        m_engine->account = Engine::Account::LoggedOut;
        m_session->begin();
        m_engine->holdStart = true;
        m_session->logIn({}, "a@example.com", password, {});
        // From here on the account counts as logged in, so what follows starts
        // `bw` and would unlock with a password still kept.
        m_engine->account = Engine::Account::LoggedIn;
        if (by == "failed login") {
            m_engine->endLogin(false, "Wrong.");
            QVERIFY(!m_session->guarded());
            m_session->logInWithKey({}, "user.1", "secret");
            m_engine->endLogin(true);
        } else if (by == "cancel") {
            m_session->cancelLogin();
        } else if (by == "lock during login") {
            m_session->lock();
        } else if (by == "quit during login") {
            m_session->quit([] {});
        } else {
            m_engine->endLogin(true);
            QCOMPARE(m_session->state(), Session::Starting);
            if (by == "lock during start")
                m_session->lock();
            if (by == "quit during start")
                m_session->quit([] {});
        }
        if (m_engine->starting)
            std::exchange(m_engine->starting, {})(by != "failed start", by == "failed start" ? "No." : "");
        if (by == "failed start") {
            QCOMPARE(m_session->state(), Session::Broken);
            m_session->retry();
            std::exchange(m_engine->starting, {})(true, {});
        }
        if (!by.startsWith("quit"))
            QCOMPARE(m_session->state(), Session::Locked);
        QVERIFY(!m_engine->log.contains("POST /unlock"));
        QVERIFY(!m_session->guarded()); // nothing kept
    }

    void cancelClearsTheMessage() {
        m_engine->account = Engine::Account::LoggedOut;
        m_session->begin();
        m_session->logIn({}, "a@example.com", password, {});
        m_engine->ask(Engine::Code::TwoStep);
        m_session->sendCode("bad");
        QVERIFY(!m_session->message().isEmpty());
        m_session->cancelLogin();
        QCOMPARE(m_session->state(), Session::LoggedOut);
        QCOMPARE(m_session->message(), QString());
    }

    void failedLoginSaysWhy() {
        m_engine->account = Engine::Account::LoggedOut;
        m_session->begin();
        QSignalSpy saved(m_session.get(), &Session::loggedIn);
        m_session->logIn({}, "a@example.com", password, {});
        m_engine->endLogin(false, BwProcess::needsMethod());
        QCOMPARE(m_session->state(), Session::LoggedOut);
        QCOMPARE(m_session->message(), BwProcess::needsMethod());
        QVERIFY(m_session->needsMethod());
        m_session->logInWithKey({}, " ", "secret");
        QVERIFY(!m_session->loggingIn());
        m_session->logInWithKey({}, " user.1 ", " secret ");
        QCOMPARE(m_engine->given.clientId, QString("user.1"));
        QCOMPARE(m_engine->given.clientSecret, QString("secret"));
        QVERIFY(m_engine->given.password.isEmpty());
        QVERIFY(!m_session->needsMethod());
        QCOMPARE(saved.count(), 0);
    }

    // It may have got through just before, so the account is looked at again.
    void givenUpLogin_data() {
        QTest::addColumn<bool>("lock");
        QTest::addColumn<bool>("gotThrough");
        QTest::newRow("cancelled") << false << false;
        QTest::newRow("locked") << true << false;
        QTest::newRow("locked, too late") << true << true;
    }

    void givenUpLogin() {
        QFETCH(bool, lock);
        QFETCH(bool, gotThrough);
        m_engine->account = Engine::Account::LoggedOut;
        m_session->begin();
        m_session->logIn({}, "a@example.com", password, {});
        m_engine->ask(Engine::Code::TwoStep);
        if (gotThrough)
            m_engine->account = Engine::Account::LoggedIn;
        lock ? m_session->lock() : m_session->cancelLogin();
        QVERIFY(m_engine->log.contains("cancel"));
        QCOMPARE(m_session->state(), gotThrough ? Session::Locked : Session::LoggedOut);
        QVERIFY(!m_session->loggingIn());
        QCOMPARE(m_session->codeAsked(), QString());
        // Cancel needs no explaining.
        QCOMPARE(m_session->message(),
                 lock && !gotThrough ? QString("The login was cancelled because the screen locked or you were away.")
                                     : QString());
    }

    void logsOut() {
        m_session->begin();
        m_session->logOut();
        QCOMPARE(m_session->state(), Session::Starting);
        m_engine->endLogin(false, "raw text");
        QCOMPARE(m_session->state(), Session::Locked);
        QVERIFY(m_session->message().contains("may still be on this computer"));
        m_session->logOut();
        m_engine->endLogin(true);
        QCOMPARE(m_session->state(), Session::LoggedOut);
        QCOMPARE(m_session->message(), QString());
    }

    void deadBwIsALock() {
        unlocked();
        QSignalSpy about(m_session.get(), &Session::aboutToLock);
        emit m_engine->died();
        QCOMPARE(about.count(), 1);
        QCOMPARE(m_session->state(), Session::Broken);
        QVERIFY(!m_session->message().isEmpty());
        QVERIFY(!m_session->exposed());
        m_session->retry();
        QCOMPARE(m_session->state(), Session::Locked);
    }

    void quitLocksAndStops_data() {
        QTest::addColumn<bool>("answers");
        QTest::newRow("obliging") << true;
        QTest::newRow("hanging") << false;
    }

    void quitLocksAndStops() {
        QFETCH(bool, answers);
        unlocked();
        m_engine->vault.hold = !answers;
        m_engine->holdStop = true;
        int done = 0;
        m_session->quit([&] { ++done; });
        m_session->quit([&] { ++done; });
        QTRY_COMPARE(m_engine->log, (QStringList{"POST /lock", "stop"}));
        QCOMPARE(done, 0);
        m_engine->stopping();
        QCOMPARE(done, 1);
        QCOMPARE(m_engine->log.last(), QString("stop"));
        m_session->unlock(password);
        m_session->retry();
        QCOMPARE(m_engine->log.last(), QString("stop"));
    }

    void quitFromAnywhere() {
        int done = 0;
        m_engine->account = Engine::Account::LoggedOut;
        m_session->begin();
        m_session->logIn({}, "a@example.com", password, {});
        m_session->quit([&] { ++done; });
        QCOMPARE(m_engine->log.mid(2), (QStringList{"cancel", "stop"}));
        QCOMPARE(done, 1);
    }

    // The person asked for the data to be gone.
    void quitWaitsForLogout() {
        int done = 0;
        m_session->begin();
        m_session->logOut();
        m_session->quit([&] { ++done; });
        QCOMPARE(done, 0);
        QCOMPARE(m_engine->log.last(), QString("logout"));
        m_engine->endLogin(true);
        QCOMPARE(done, 1);
    }

    void answersAfterItIsGone() {
        m_session->begin();
        m_engine->vault.hold = true;
        m_session->unlock(password);
        m_session->lock();
        m_session.reset();
        m_engine->drop();
        m_engine.reset();
    }

    // Everything but `bw` itself is real here.
    void drivesTheRealEngine() {
        QTemporaryDir dir;
        const QString data = dir.filePath("bw");
        BwEngine engine(data, QFINDTESTDATA("fake-bw"));
        Session session(&engine);
        session.begin();
        QTRY_COMPARE(session.state(), Session::LoggedOut);
        session.logIn({}, "a@example.com", password, {});
        QTRY_COMPARE(session.state(), Session::Unlocked);
        session.lock();
        QTRY_VERIFY(!session.exposed());
        QCOMPARE(session.state(), Session::Locked);
        session.logOut();
        QTRY_COMPARE(session.state(), Session::LoggedOut);
        session.retry();
        bool ended = false;
        session.quit([&] { ended = true; });
        QTRY_VERIFY(ended);
    }

    // `bw` takes the request and never answers it.
    void silentBwLocks_data() {
        QTest::addColumn<QByteArray>("path");
        QTest::newRow("sync") << QByteArray("/sync");
        QTest::newRow("another request") << QByteArray("/list/object/items");
    }

    void silentBwLocks() {
        QFETCH(QByteArray, path);
        QTemporaryDir dir;
        const QString data = dir.filePath("bw");
        QVERIFY(QDir().mkpath(data));
        for (const auto &[name, text] : {std::pair<QString, QByteArray>{"account", "in"}, {"mute", path}}) {
            QFile file(data + "/" + name);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(text);
        }
        BwEngine engine(data, QFINDTESTDATA("fake-bw"), 300);
        Session session(&engine);
        session.begin();
        QTRY_COMPARE(session.state(), Session::Locked);
        session.unlock(password);
        QTRY_COMPARE(session.state(), Session::Unlocked);
        if (path != "/sync")
            engine.api()->call("GET", path, std::nullopt, [](const ApiReply &) {});
        QTRY_COMPARE(session.state(), Session::Locked);
        QVERIFY2(session.message().contains("stopped answering"), qPrintable(session.message()));
        QVERIFY(!session.exposed());
        session.unlock(password); // on the new connection
        QTRY_COMPARE(session.state(), Session::Unlocked);
    }

    void settingsKeepTheirValues() {
        QTemporaryDir dir;
        const QString file = dir.filePath("settings.ini");
        {
            Settings settings(file);
            QCOMPARE(settings.idleMinutes(), 15);
            QVERIFY(settings.effects() && settings.terminal() && !settings.editingEnabled());
            QSignalSpy changed(&settings, &Settings::changed);
            settings.setServer("https://vault.example.com");
            settings.setEmail("a@example.com");
            settings.setEffects(false);
            settings.setEffects(false);
            QCOMPARE(changed.count(), 3);
        }
        Settings settings(file);
        QCOMPARE(settings.server(), QString("https://vault.example.com"));
        QCOMPARE(settings.email(), QString("a@example.com"));
        QVERIFY(!settings.effects());
        for (const auto &[written, read] : {std::pair{"0", 1}, {"-5", 1}, {"never", 15}, {"99999999", 1440}}) {
            settings.setProperty("idleMinutes", 15);
            QSettings(file, QSettings::IniFormat).setValue("idleMinutes", written);
            QCOMPARE(Settings(file).idleMinutes(), read);
        }
    }
};

QTEST_GUILESS_MAIN(SessionTests)
#include "tst_session.moc"
