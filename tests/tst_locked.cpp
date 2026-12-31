#include "lockfixture.h"

// While an unsaved draft is kept: nobody can read it, and what becomes of it
// when something goes wrong meanwhile.
class LockedTests : public LockFixture {
    Q_OBJECT

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }
    void init() { startEditing(); }
    void cleanup() { stopEditing(); }

    // Or what is kept could be opened without the password.
    void noKeyWhileLocked() {
        openDemo();
        const auto hasKey = [this] {
            QByteArray text = "invented";
            return browser()->sealed()->seal(text);
        };
        QVERIFY(hasKey());
        browser()->sealed()->drop();
        lock();
        QVERIFY(!hasKey());
        enter("wrong");
        QTRY_VERIFY(browser()->sealed()->pool()->waitForDone(0));
        QVERIFY(!hasKey());
        unlockByKeys();
        edit(github);
        put("name", "Typed name");
        lock();
        QVERIFY(browser()->sealed()->waiting() && !hasKey());
    }

    void lockDuringASave_data() {
        QTest::addColumn<bool>("isNew");
        QTest::addColumn<bool>("arrives");
        QTest::newRow("edit, arrived") << false << true;
        QTest::newRow("edit, not arrived") << false << false;
        QTest::newRow("new, arrived") << true << true;
        QTest::newRow("new, not arrived") << true << false;
    }

    void lockDuringASave() {
        QFETCH(bool, isNew);
        QFETCH(bool, arrives);
        openDemo();
        const auto items = namesOnServer("items").size();
        if (isNew) {
            newLogin("Brand new");
        } else {
            edit(github);
            put("name", "Brand new");
        }
        m_demo->setDelay(15);
        if (!arrives)
            server()->loseNextChange();
        type(":w");
        press(Qt::Key_Return);
        QVERIFY(editor()->saving());
        lock(); // at once: it waits for nothing
        QCOMPARE(text("keptNote"), QString("Unsaved changes are kept."));
        QTest::qWait(60);
        QVERIFY(!readable("Brand new"));
        m_demo->setDelay(1);
        unlockByKeys();
        QVERIFY2(isBack(), qPrintable(message()));
        QVERIFY(!editor()->saving());
        QVERIFY2(text("formProblem").contains("may or may not"), qPrintable(text("formProblem")));
        QCOMPARE(draft("name"), QString("Brand new"));
        const auto there = [&] { return namesOnServer("items").filter("Brand new").size(); };
        QTest::qWait(30);
        QCOMPARE(there(), arrives ? 1 : 0); // nothing was sent again by itself
        const QString revision = isNew ? QString() : onServer(github)["revisionDate"].toString();

        command(":w");
        if (isNew) {
            QVERIFY(shown("questionPanel"));
            QCOMPARE(there(), arrives ? 1 : 0); // it only looked
            answer(arrives ? "It is this one" : "Save it again");
        }
        QVERIFY2(!editor()->dirty() && !editor()->draft()->isNew(), qPrintable(text("formProblem")));
        QCOMPARE(there(), 1);
        QCOMPARE(namesOnServer("items").size(), items + (isNew ? 1 : 0));
        if (!isNew)
            QCOMPARE(onServer(github)["revisionDate"].toString() == revision, arrives);
    }

    void lockClears() {
        openDemo();
        type("/");
        type("git");
        press(Qt::Key_Return);
        QCOMPARE(browser()->search(), QString("git"));
        const QString shownSecret = loginOnServer(github, "password");
        select(github);
        type("yp");
        QCOMPARE(clip(), shownSecret);
        QVERIFY(clipIsSecret());
        browser()->goTo(ListKeys::Details);
        type("gr");
        QVERIFY(readable(shownSecret));
        edit(github);
        reach("favorite");
        type("gr");
        put("name", "Marked-name");
        put("notes", "marked-notes");
        type("Gdgg"); // one line, whatever there was
        type("ccmarked-notes");
        press(Qt::Key_Return);
        type("marked-second");
        press(Qt::Key_Escape);
        put("login.password", "marked-pass");
        put("login.username", "marked-register");
        type("dd"); // into the register, and the history
        put("fields.0.value", "marked-hidden");
        put("fields.1.name", "marked-label");
        for (const char *text : {"marked-pass", "marked-name", "marked-notes", "GitHub", "git"})
            QVERIFY2(readable(text), text);
        type(":marked-command");
        lock();
        const QStringList marks{"marked", shownSecret, "GitHub", "Personal", "Recovery"};
        const auto nothing = [&](const char *when) {
            for (const QString &mark : marks)
                QVERIFY2(!readable(mark), qPrintable(when + (": " + mark) + " in " + m_owner));
            QVERIFY(!everythingReadable().contains("git"));
        };
        nothing("at once");
        QCOMPARE(clip(), QString()); // at once
        QCOMPARE(browser()->items()->rowCount() + browser()->places()->rowCount() + editor()->rows()->rowCount(), 0);
        QCOMPARE(browser()->search() + browser()->secretCopied() + log(), QString());
        QTest::qWait(40);
        nothing("later");
        QCOMPARE(text("keptNote"), QString("Unsaved changes are kept.")); // no name, no type
        QAccessible::setActive(true);
        QVERIFY(!inAccessibleText("marked"));
        QAccessible::setActive(false);
        QVERIFY(!browser()->sealed()->sealed().contains("marked"));

        unlockByKeys();
        QVERIFY(isBack());
        QCOMPARE(browser()->search(), QString());
        QCOMPARE(draft("notes"), QString("marked-notes\nmarked-second"));
        reach("login.username");
        type("p"); // the register is empty, and so is the history
        type("u");
        QCOMPARE(draft("login.username"), QString());
    }

    void wrongPasswordKeepsIt() {
        openDemo();
        edit(github);
        put("name", "Typed name");
        lock();
        for (int i = 0; i < 2; ++i) {
            enter("wrong");
            QCOMPARE(m_backend->session()->state(), Session::Locked);
            QCOMPARE(text("unlockMessage"), QString("Wrong master password."));
            QCOMPARE(text("keptNote"), QString("Unsaved changes are kept."));
            QTRY_VERIFY(browser()->sealed()->ready());
            QTest::qWait(20);
            QVERIFY(!editor()->isOpen() && !readable("Typed name"));
        }
        unlockByKeys();
        QVERIFY(isBack());
        QCOMPARE(draft("name"), QString("Typed name"));
    }

    // The account's master password was changed.
    void anotherPasswordCannotOpenIt() {
        openDemo();
        edit(github);
        put("name", "Typed name");
        lock();
        unlockByKeys("changed since");
        QVERIFY(!editor()->isOpen() && !browser()->sealed()->waiting());
        QVERIFY2(message().contains("could not be brought back"), qPrintable(message()));
        QVERIFY(browser()->refused());
        QVERIFY(browser()->problem().contains("could not be brought back")); // also after the next key
        QVERIFY(browser()->idle());
        lock();
        QVERIFY(!shown("keptNote"));
    }

    void anotherAccountGetsNothing() {
        openDemo();
        edit(github);
        put("name", "Typed name");
        lock();
        click("logOut");
        QVERIFY(shown("logOutLoses"));
        click("reallyLogOut");
        QTRY_COMPARE(m_backend->session()->state(), Session::LoggedOut);
        QVERIFY(!browser()->sealed()->waiting());
        m_backend->session()->logIn({}, "b@example.com", "invented", {});
        QTRY_VERIFY(!m_backend->session()->codeAsked().isEmpty());
        m_backend->session()->sendCode("123456");
        QTRY_COMPARE(m_backend->session()->state(), Session::Unlocked);
        QTRY_VERIFY(browser()->items()->rowCount() > 0 && !browser()->syncing() && browser()->sealed()->ready());
        done();
        QVERIFY(!editor()->isOpen() && !readable("Typed name"));
        QVERIFY(!message().contains("unsaved") && browser()->problem().isEmpty());

        // The unlock right after a login makes a key too.
        edit(github);
        put("name", "Typed later");
        lock();
        QCOMPARE(text("keptNote"), QString("Unsaved changes are kept."));
        unlockByKeys();
        QVERIFY(isBack());
        QCOMPARE(draft("name"), QString("Typed later"));
    }

    void lockBeforeTheKeyIsReady() {
        openDemo();
        lock();
        {
            Holding holding(browser()->sealed());
            enter("invented");
            QTRY_VERIFY(browser()->items()->rowCount() > 0 && !browser()->syncing());
            edit(github);
            put("name", "Typed name");
            lock();
            QVERIFY(!browser()->sealed()->waiting());
            QVERIFY(shown("keptNote"));
            QCOMPARE(text("keptNote"), QString("Unsaved changes were lost."));
            QVERIFY(!readable("Typed name"));
        }
        QTest::qWait(20);
        QVERIFY(!browser()->sealed()->waiting());
        unlockByKeys();
        QVERIFY(!editor()->isOpen());
        lock(); // it was said
        QVERIFY(!shown("keptNote"));
    }

    void closingWhileLockedAsks() {
        openDemo();
        for (const int width : {1420, 360}) {
            m_window->resize(width, 460);
            edit(github);
            put("name", "Typed name");
            m_window->close(); // open, it asks as ever
            QTRY_VERIFY(shown("choicePanel"));
            press(Qt::Key_Escape);
            lock();
            m_window->close();
            QVERIFY(m_window->isVisible());
            QTRY_VERIFY(shown("gateQuestion"));
            QVERIFY(item("gateQuestion")->hasActiveFocus());
            const QString asked = browser()->questions()->text();
            QVERIFY2(asked.contains("lost"), qPrintable(asked));
            for (const char *telling : {"GitHub", "Typed", "login"})
                QVERIFY(!(asked + browser()->questions()->options().join(' ')).contains(telling, Qt::CaseInsensitive));
            checkInside(QString("the question at %1").arg(width));
            press(Qt::Key_Return); // where the cursor starts is harmless
            QVERIFY(m_window->isVisible() && !shown("gateQuestion"));
            unlockByKeys(); // the keyboard is back in the field
            QVERIFY(isBack());
            command(":q!");
        }
        edit(github);
        put("name", "Typed name");
        lock();
        m_window->close();
        QTRY_VERIFY(shown("gateQuestion"));
        QSignalSpy finished(m_backend.get(), &Backend::finished);
        type("k");
        press(Qt::Key_Return);
        QVERIFY(!m_window->isVisible());
        QVERIFY(!browser()->sealed()->waiting());
        QTRY_COMPARE(finished.size(), 1);
    }

    // Before the form is back there is something to lose too.
    void closingWhileItComesBackAsks() {
        openDemo();
        edit(github);
        put("name", "Typed name");
        lock();
        Holding holding(browser()->sealed());
        enter("invented");
        QTRY_VERIFY(browser()->items()->rowCount() > 0 && !browser()->syncing());
        m_window->close();
        QVERIFY(m_window->isVisible() && shown("questionPanel"));
        holding.release();
        QTRY_VERIFY(isBack());
        QVERIFY(!shown("questionPanel")); // that is no longer so
        m_window->close();
        QTRY_VERIFY(shown("choicePanel"));
    }

    void closingWithNothingKept() {
        openDemo();
        lock();
        m_window->close();
        QVERIFY(!m_window->isVisible());
    }

    void failedLogOutKeepsIt() {
        serve(Fake::items());
        openVault();
        select("alpha");
        type("i");
        settle();
        put("name", "Typed name");
        lock();
        settle();
        click("logOut");
        click("reallyLogOut");
        m_engine->endLogin(false, "no");
        QTRY_COMPARE(m_backend->session()->state(), Session::Locked);
        QCOMPARE(text("keptNote"), QString("Unsaved changes are kept."));
        unlock();
        QTRY_VERIFY(editor()->isOpen());
        QCOMPARE(draft("name"), QString("Typed name"));
    }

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

    // It never was another's business, on screens of any width.
    void theNoteFits() {
        openDemo();
        edit(github);
        put("name", "Typed name");
        lock();
        for (const int width : widths) {
            m_window->resize(width, 460);
            checkInside(QString("locked at %1").arg(width));
            QVERIFY(shown("keptNote"));
        }
        emit m_demo->died();
        for (const int width : widths) {
            m_window->resize(width, 460);
            checkInside(QString("broken at %1").arg(width));
            QVERIFY(shown("brokenNote"));
        }
    }
};

static const bool offscreen = qputenv("QT_QPA_PLATFORM", "offscreen");

QTEST_MAIN(LockedTests)
#include "tst_locked.moc"
