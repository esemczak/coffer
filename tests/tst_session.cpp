#include <QFile>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

#include "bwengine.h"
#include "fakeengine.h"
#include "session.h"
#include "settings.h"

namespace {

const QString password = "invented password";
// As `bw` words them; none of it may be shown.
const ApiReply wrongPassword{ApiReply::Refused, {}, "Invalid master password."};
const ApiReply rawError{ApiReply::Refused, {}, "raw <b>server</b> text"};
const ApiReply noAnswer{ApiReply::Unknown, {}, {}};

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

    void unlockThenSync_data() {
        QTest::addColumn<bool>("synced");
        QTest::newRow("online") << true;
        QTest::newRow("offline") << false;
    }

    void unlockThenSync() {
        QFETCH(bool, synced);
        if (!synced)
            m_engine->vault.replies["POST /sync"] = rawError;
        m_session->begin();
        m_engine->vault.hold = true;
        m_session->unlock(password);
        QCOMPARE(m_session->state(), Session::Unlocking);
        QCOMPARE(m_engine->vault.bodies.last(), (QJsonObject{{"password", password}}));
        m_engine->vault.release();
        QCOMPARE(m_session->state(), Session::Unlocking); // not before the sync was tried
        m_engine->vault.release();
        QCOMPARE(m_session->state(), Session::Unlocked);
        QCOMPARE(m_engine->log, (QStringList{"check", "start", "POST /unlock", "POST /sync"}));
        QCOMPARE(m_session->offline(), !synced);
        QCOMPARE(m_session->message(), QString());
    }

    void wrongPassword_data() {
        QTest::addColumn<ApiReply>("reply");
        QTest::addColumn<QString>("message");
        QTest::newRow("wrong") << ::wrongPassword << "Wrong master password.";
        QTest::newRow("something else") << rawError << "The vault could not be unlocked.";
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

    void checkPasswordKeepsVaultOpen() {
        QList<bool> answers;
        const auto note = [&](bool right) { answers << right; };
        m_session->begin();
        m_session->checkPassword(password, note); // it isn't open yet
        QCOMPARE(answers, QList<bool>{false});
        QVERIFY(!m_engine->log.contains("POST /unlock"));
        unlocked();
        m_session->checkPassword(password, note);
        m_engine->vault.replies["POST /unlock"] = ::wrongPassword;
        m_session->checkPassword("other", note);
        QCOMPARE(answers, (QList<bool>{false, true, false}));
        QCOMPARE(m_session->state(), Session::Unlocked);
        QCOMPARE(m_engine->log, (QStringList{"POST /unlock", "POST /unlock"}));
    }

    void checkPasswordEndsWithTheLock() {
        unlocked();
        m_engine->vault.hold = true;
        QList<bool> answers;
        m_session->checkPassword(password, [&](bool right) { answers << right; });
        m_session->lock();
        m_engine->vault.release();
        QCOMPARE(answers, QList<bool>{false});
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
        if (syncing)
            m_engine->vault.release();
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
        QCOMPARE(m_session->state(), Session::Locked);
        QVERIFY(!m_session->loggingIn());
        QCOMPARE(saved.count(), 1);
        QCOMPARE(saved[0], (QVariantList{"https://vault.example.com", "a@example.com"}));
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
        QCOMPARE(m_session->message(), QString());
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
        QTRY_COMPARE(session.state(), Session::Locked);
        session.unlock(password);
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
