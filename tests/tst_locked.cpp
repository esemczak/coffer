#include "lockfixture.h"

// While an unsaved draft is kept: nobody can read it, and what becomes of it.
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
            return browser()->sealed()->seal(text, "somebody");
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
        QTRY_VERIFY(!m_backend->session()->account().isEmpty());
        const QByteArray first = m_backend->session()->account();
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
        const QByteArray second = m_backend->session()->account();
        QVERIFY(!second.isEmpty() && second != first); // or this shows nothing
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
