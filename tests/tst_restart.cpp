#include "lockfixture.h"

Q_DECLARE_METATYPE(ApiReply)

// What can go wrong between the lock and the next unlock: `bw` stops, the login
// changes, or no key can be made.
class RestartTests : public LockFixture {
    Q_OBJECT

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }
    void init() { startEditing(); }
    void cleanup() { stopEditing(); }

    // `bw` ends by itself: the draft waits through the restart, in doubt if it
    // was being saved.
    void bwDyingKeepsIt_data() {
        QTest::addColumn<bool>("isNew");
        QTest::addColumn<bool>("saving");
        QTest::addColumn<bool>("arrives");
        QTest::newRow("edit") << false << false << false;
        QTest::newRow("edit, save arrived") << false << true << true;
        QTest::newRow("edit, save not arrived") << false << true << false;
        QTest::newRow("new, save arrived") << true << true << true;
        QTest::newRow("new, save not arrived") << true << true << false;
    }

    void bwDyingKeepsIt() {
        QFETCH(bool, isNew);
        QFETCH(bool, saving);
        QFETCH(bool, arrives);
        openDemo();
        if (isNew) {
            newLogin("Brand new");
        } else {
            edit(github);
            put("name", "Brand new");
        }
        if (saving) {
            m_demo->setDelay(15);
            if (!arrives)
                server()->loseNextChange();
            type(":w");
            press(Qt::Key_Return);
            QVERIFY(editor()->saving());
        }
        emit m_demo->died();
        QCOMPARE(m_backend->session()->state(), Session::Broken);
        QVERIFY(browser()->sealed()->waiting());
        turn();
        QVERIFY2(!readable("Brand new"), qPrintable(m_owner));
        QVERIFY(shown("brokenMessage") && shown("brokenNote"));
        QCOMPARE(text("brokenNote"), QString("Unsaved changes are kept."));
        QTest::qWait(60);
        m_demo->setDelay(1);
        click("tryAgain");
        QTRY_COMPARE(m_backend->session()->state(), Session::Locked);
        QCOMPARE(text("keptNote"), QString("Unsaved changes are kept."));
        unlockByKeys();
        QVERIFY2(isBack(), qPrintable(message()));
        QCOMPARE(draft("name"), QString("Brand new"));
        QCOMPARE(text("formProblem").contains("may or may not"), saving);
        const auto there = [&] { return namesOnServer("items").filter("Brand new").size(); };
        QCOMPARE(there(), arrives ? 1 : 0);
        command(":w");
        if (isNew)
            answer(arrives ? "It is this one" : "Save it again");
        QVERIFY2(!editor()->dirty() && !editor()->draft()->isNew(), qPrintable(text("formProblem")));
        QCOMPARE(there(), 1);
    }

    void bwDyingTwiceKeepsIt() {
        openDemo();
        edit(github);
        put("name", "Typed name");
        const auto die = [this] {
            emit m_demo->died();
            QCOMPARE(m_backend->session()->state(), Session::Broken);
            QCOMPARE(text("brokenNote"), QString("Unsaved changes are kept."));
            click("tryAgain");
            QTRY_COMPARE(m_backend->session()->state(), Session::Locked);
            QCOMPARE(text("keptNote"), QString("Unsaved changes are kept."));
        };
        die();
        die(); // while locked
        {
            Holding holding(browser()->sealed());
            enter("invented");
            QCOMPARE(m_backend->session()->state(), Session::Unlocked);
            die(); // before it was back
        }
        unlockByKeys();
        QVERIFY(isBack());
        die(); // and with the form open again
        unlockByKeys();
        QVERIFY(isBack());
        QCOMPARE(draft("name"), QString("Typed name"));
    }

    // As `bw` really goes: first every request ends without an answer.
    void bwDyingEndsTheRequestsFirst() {
        serve(Fake::items());
        openVault();
        select("alpha");
        type("i");
        settle();
        put("name", "Typed name");
        api().reply("PUT /object/item/alpha", {ApiReply::Unknown, {}, {}});
        api().reply("POST /sync", {ApiReply::Unknown, {}, {}});
        type(":w");
        press(Qt::Key_Return);
        settle();
        emit m_engine->died();
        QCOMPARE(text("brokenNote"), QString("Unsaved changes are kept."));
        click("tryAgain");
        QTRY_COMPARE(m_backend->session()->state(), Session::Locked);
        unlock();
        QTRY_VERIFY(editor()->isOpen());
        QVERIFY(text("formProblem").contains("may or may not"));
        QCOMPARE(writes(), QStringList{"PUT /object/item/alpha"});
    }

    void closingWhileBrokenAsks() {
        openDemo();
        edit(github);
        put("name", "Typed name");
        emit m_demo->died();
        m_window->close();
        QVERIFY(m_window->isVisible());
        QTRY_VERIFY(shown("gateQuestion"));
        QVERIFY(item("gateQuestion")->hasActiveFocus());
        press(Qt::Key_Escape);
        QVERIFY(m_window->isVisible() && !shown("gateQuestion"));
        QVERIFY(item("tryAgain")->hasActiveFocus());
        m_window->close();
        QTRY_VERIFY(shown("gateQuestion"));
        type("k");
        press(Qt::Key_Return);
        QVERIFY(!m_window->isVisible() && !browser()->sealed()->waiting());
    }

    // `bw` came back with nobody logged in.
    void loggedOutByTheRestartDropsIt() {
        serve(Fake::items());
        openVault();
        select("alpha");
        type("i");
        settle();
        put("name", "Typed name");
        emit m_engine->died();
        QVERIFY(browser()->sealed()->waiting());
        m_engine->account = Engine::Account::LoggedOut;
        click("tryAgain");
        QTRY_COMPARE(m_backend->session()->state(), Session::LoggedOut);
        QVERIFY(!browser()->sealed()->waiting());
        // Nobody asked for that, so it is said here, and not to the next account.
        QVERIFY(shown("loginNote"));
        QCOMPARE(text("loginNote"), QString("Unsaved changes were lost."));
        for (const int width : widths) {
            m_window->resize(width, 460);
            checkInside(QString("logged out at %1").arg(width));
        }
        QCOMPARE(notesInFrontOf([this] {
            m_backend->session()->logIn({}, "b@example.com", Fake::masterPassword, {});
            m_engine->account = Engine::Account::LoggedIn;
            m_engine->endLogin(true);
        }), QStringList());
    }

    void lossIsNotToldToTheNextAccount() {
        serve(Fake::items());
        openVault();
        lock();
        settle();
        {
            Holding holding(browser()->sealed());
            unlock();
            select("alpha");
            type("i");
            settle();
            put("name", "Typed name");
            lock();
        }
        QCOMPARE(text("keptNote"), QString("Unsaved changes were lost."));
        settle();
        click("logOut");
        click("reallyLogOut");
        m_engine->endLogin(true);
        QTRY_COMPARE(m_backend->session()->state(), Session::LoggedOut);
        QVERIFY(!shown("loginNote"));
        QCOMPARE(notesInFrontOf([this] {
            m_backend->session()->logIn({}, "b@example.com", Fake::masterPassword, {});
            m_engine->endLogin(true);
        }), QStringList());

        // That one was asked for; the next is not.
        settle();
        select("alpha");
        type("i");
        settle();
        put("name", "Typed later");
        emit m_engine->died();
        m_engine->account = Engine::Account::LoggedOut;
        click("tryAgain");
        QTRY_COMPARE(m_backend->session()->state(), Session::LoggedOut);
        QVERIFY(shown("loginNote"));
    }

    // No memory for scrypt, say: nothing is lost, and the next unlock tries again.
    void keyThatCannotBeMadeKeepsIt() {
        openDemo();
        edit(github);
        put("name", "Typed name");
        lock();
        for (int i = 0; i < 2; ++i) {
            browser()->sealed()->setWork(3); // which scrypt refuses
            enter("invented");
            QCOMPARE(m_backend->session()->state(), Session::Unlocked);
            QTRY_VERIFY(browser()->items()->rowCount() > 0 && !browser()->syncing() && browser()->sealed()->ready());
            done();
            QVERIFY(!editor()->isOpen() && browser()->sealed()->waiting());
            QVERIFY2(message().contains("still kept") && message().contains("Lock and unlock"), qPrintable(message()));
            QVERIFY(browser()->refused() && browser()->problem().contains("still kept"));
            // The vault can be used, but another form would take its place.
            select(vpn);
            type("gg");
            QVERIFY(browser()->item()->id() != vpn);
            select(vpn);
            type("i");
            done();
            QVERIFY(!editor()->isOpen() && message().contains("still kept"));
            type("o");
            QVERIFY(!editor()->busy() && message().contains("still kept"));
            m_window->close();
            QVERIFY(m_window->isVisible() && shown("questionPanel"));
            press(Qt::Key_Escape);
            lock();
            QCOMPARE(text("keptNote"), QString("Unsaved changes are kept."));
        }
        browser()->sealed()->setWork(1024);
        unlockByKeys();
        QVERIFY(isBack());
        QCOMPARE(draft("name"), QString("Typed name"));
        QCOMPARE(browser()->problem(), QString());
    }

    // Another process may log out and in to another account in the same data
    // folder, with the same master password. Only `bw` can tell.
    void anotherAccountWithTheSamePassword_data() {
        QTest::addColumn<bool>("restarted");
        QTest::addColumn<QString>("user"); // empty: the same one
        QTest::addColumn<QJsonValue>("server");
        QTest::newRow("after a restart") << true << "another-user" << QJsonValue();
        QTest::newRow("after a lock") << false << "another-user" << QJsonValue();
        QTest::newRow("the same user on another server") << false << "" << QJsonValue("https://a.example");
    }

    void anotherAccountWithTheSamePassword() {
        QFETCH(bool, restarted);
        QFETCH(QString, user);
        QFETCH(QJsonValue, server);
        const auto items = [this] { return namesOnServer("items"); };
        openDemo();
        newLogin("Typed name");
        if (restarted) {
            emit m_demo->died();
            click("tryAgain");
            QTRY_COMPARE(m_backend->session()->state(), Session::Locked);
        } else {
            lock();
        }
        this->server()->setAccount(user.isEmpty() ? "00c0ffe0-0000-0000-0000-00000000a001" : user, server);
        unlockByKeys();
        QVERIFY(!editor()->isOpen() && !editor()->busy());
        QVERIFY2(message().contains("another account or server") && message().contains("lost"), qPrintable(message()));
        QVERIFY(browser()->refused() && browser()->problem().contains("another account or server"));
        for (const char *telling : {"another-user", "a.example", "example.com", "Typed"})
            QVERIFY2(!message().contains(telling), telling);
        QVERIFY(!readable("Typed name"));
        QVERIFY(!items().contains("Typed name"));
        // Nor later, back in the first.
        lock();
        QVERIFY(!shown("keptNote"));
        this->server()->setAccount("00c0ffe0-0000-0000-0000-00000000a001", {});
        unlockByKeys();
        QVERIFY(!editor()->isOpen());
        // This one's own drafts are kept as ever.
        edit(github);
        put("name", "Typed later");
        lock();
        unlockByKeys();
        QVERIFY(isBack());
    }

    void unknownAccountKeepsIt_data() {
        QTest::addColumn<ApiReply>("status");
        const auto without = [](const char *field) {
            ApiReply reply = statusReply("00c0ffe0-0000-0000-0000-00000000a001");
            QJsonObject about = reply.data["template"].toObject();
            about.remove(field);
            reply.data = QJsonObject{{"object", "template"}, {"template", about}};
            return reply;
        };
        QTest::newRow("no answer") << ApiReply{ApiReply::Unknown, {}, {}};
        QTest::newRow("refused") << ApiReply{ApiReply::Refused, {}, "raw"};
        QTest::newRow("nothing in it") << ApiReply{ApiReply::Ok, {}, {}};
        QTest::newRow("no user") << without("userId");
        QTest::newRow("no server") << without("serverUrl");
        QTest::newRow("no status") << without("status");
        QTest::newRow("another account, not the one unlocked") << statusReply("another-user", QJsonValue::Null, "locked");
    }

    void unknownAccountKeepsIt() {
        QFETCH(ApiReply, status);
        openDemo();
        edit(github);
        put("name", "Typed name");
        lock();
        server()->setStatus(status);
        enter("invented");
        QTRY_VERIFY(browser()->items()->rowCount() > 0 && !browser()->syncing() && browser()->sealed()->ready());
        done();
        QVERIFY(!editor()->isOpen() && browser()->sealed()->waiting());
        QVERIFY2(message().contains("still kept") && message().contains("Lock and unlock"), qPrintable(message()));
        QVERIFY(browser()->problem().contains("still kept") && !readable("Typed name"));
        select(vpn);
        type("i"); // no other form
        done();
        QVERIFY(!editor()->isOpen() && message().contains("still kept"));
        lock();
        QCOMPARE(text("keptNote"), QString("Unsaved changes are kept."));
        server()->setStatus({});
        unlockByKeys();
        QVERIFY(isBack());
        QCOMPARE(draft("name"), QString("Typed name"));
        QCOMPARE(browser()->problem(), QString());
    }

    void sameAccountOnItsOwnServer() {
        openDemo();
        lock();
        server()->setAccount("somebody", "https://a.example");
        unlockByKeys();
        edit(github);
        put("name", "Typed name");
        lock();
        unlockByKeys();
        QVERIFY(isBack());
    }

    // Said while something can be done about it, and not only at the lock.
    void saysThatALockWouldLoseChanges_data() {
        QTest::addColumn<bool>("key");
        QTest::newRow("no key") << false;
        QTest::newRow("no account") << true;
    }

    void saysThatALockWouldLoseChanges() {
        QFETCH(bool, key);
        openDemo();
        QVERIFY(!message().contains("lock") && browser()->problem().isEmpty());
        lock();
        if (key)
            server()->setStatus(ApiReply{ApiReply::Unknown, {}, {}});
        else
            browser()->sealed()->setWork(3);
        unlockByKeys();
        QVERIFY2(message().contains("would be lost at a lock"), qPrintable(message()));
        QVERIFY(browser()->refused());
        type("j"); // it goes on being said
        QVERIFY(browser()->problem().contains("would be lost at a lock"));
        edit(github); // but keeps nobody from anything
        put("name", "Typed name");
        lock();
        QCOMPARE(text("keptNote"), QString("Unsaved changes were lost."));
        server()->setStatus({});
        browser()->sealed()->setWork(1024);
        unlockByKeys();
        QCOMPARE(browser()->problem(), QString());
        QVERIFY(!message().contains("lock"));
        // Whoever can't edit has nothing to lose.
        lock();
        m_settings->setEditingEnabled(false);
        browser()->sealed()->setWork(3);
        unlockByKeys();
        QCOMPARE(browser()->problem(), QString());
        QVERIFY(!browser()->refused());
    }

    // Two things to know: one doesn't hide the other, and both can be read.
    void saysBothThatALockLosesAndThatSyncingFailed_data() {
        QTest::addColumn<bool>("waiting");
        QTest::newRow("nothing kept") << false;
        QTest::newRow("a draft still kept") << true;
    }

    void saysBothThatALockLosesAndThatSyncingFailed() {
        QFETCH(bool, waiting);
        const ApiReply lost{ApiReply::Unknown, {}, {}};
        serve(Fake::items());
        openVault();
        if (waiting) {
            select("alpha");
            type("i");
            settle();
            put("name", "Typed name");
        }
        lock();
        settle();
        browser()->sealed()->setWork(3); // no key
        api().reply("POST /sync", lost);
        unlock();
        QTRY_VERIFY(browser()->sealed()->ready() && !browser()->syncing());
        settle();
        type("j"); // so what the unlock said is over
        QVERIFY(browser()->vault()->offline());
        const QString about = waiting ? "still kept" : "would be lost at a lock";
        QVERIFY2(browser()->problem().contains(about), qPrintable(browser()->problem()));
        QVERIFY2(browser()->problem().contains("Syncing failed"), qPrintable(browser()->problem()));
        for (const int width : widths) {
            m_window->resize(width, 460);
            checkInside(QString("both at %1").arg(width));
            QVERIFY(shown("problem"));
            QVERIFY2(!item("problem")->property("truncated").toBool(), qPrintable(QString::number(width)));
        }
        // Each goes when it is no longer so.
        api().reply("POST /sync", {ApiReply::Ok, {}, {}});
        type("gs");
        settle();
        type("j");
        QVERIFY2(browser()->problem().contains(about) && !browser()->problem().contains("Syncing failed"),
                 qPrintable(browser()->problem()));
    }

    // Never "nothing was saved" of a save that may have arrived.
    void doubtfulDraftComesBackOffline_data() {
        QTest::addColumn<bool>("isNew");
        QTest::addColumn<bool>("read"); // whether the vault could be read
        QTest::newRow("edit") << false << true;
        QTest::newRow("new") << true << true;
        QTest::newRow("edit, vault not read") << false << false;
        QTest::newRow("new, vault not read") << true << false;
    }

    void doubtfulDraftComesBackOffline() {
        QFETCH(bool, isNew);
        QFETCH(bool, read);
        const QByteArray put_ = isNew ? "POST /object/item" : "PUT /object/item/alpha";
        serve(Fake::items());
        openVault();
        select("alpha");
        type(isNew ? "o" : "i");
        settle();
        if (isNew)
            answer("Login");
        put("name", "Typed name");
        const ApiReply lost{ApiReply::Unknown, {}, {}}, ok{ApiReply::Ok, {}, {}};
        api().reply(put_, lost);
        api().reply("POST /sync", lost);
        command(":w");
        settle();
        lock();
        settle();
        if (!read)
            api().reply("GET /list/object/items", lost);
        unlock();
        QTRY_VERIFY(editor()->isOpen());
        settle();
        QVERIFY2(text("formProblem").contains("may or may not"), qPrintable(text("formProblem")));
        for (int i = 0; i < 2; ++i) {
            command(":w");
            settle();
            const QString problem = text("formProblem");
            QVERIFY2(!problem.contains("nothing was saved") && !problem.contains("unsaved"), qPrintable(problem));
            QVERIFY2(problem.contains("may or may not"), qPrintable(problem));
            QVERIFY2(problem.contains("kept here"), qPrintable(problem));
            QVERIFY(editor()->dirty());
        }
        QCOMPARE(writes().size(), 1); // nothing was sent again
        // Online again, saving looks first.
        api().reply("POST /sync", ok);
        api().reply("GET /list/object/items", Fake::listOf(Fake::items()));
        for (const QJsonValue &one : Fake::items())
            if (one["id"] == "alpha")
                api().reply("GET /object/item/alpha", {ApiReply::Ok, one, {}});
        const qsizetype before = api().calls.size();
        command(":w");
        settle();
        QCOMPARE(api().calls.at(before).path, QByteArray("/sync"));
        if (!isNew) {
            QCOMPARE(writes().size(), 2); // it had not arrived, and was asked for
            return;
        }
        QVERIFY(shown("questionPanel"));
        QCOMPARE(writes().size(), 1);
        // And offline once more just then.
        browser()->vault()->setOffline(true);
        api().reply("POST /sync", lost);
        answer("Save it again");
        settle();
        QCOMPARE(writes().size(), 1);
        const QString problem = text("formProblem");
        QVERIFY2(!problem.contains("nothing was saved") && problem.contains("offline")
                     && problem.contains("may still have arrived"), qPrintable(problem));
    }
};

static const bool offscreen = qputenv("QT_QPA_PLATFORM", "offscreen");

QTEST_MAIN(RestartTests)
#include "tst_restart.moc"
