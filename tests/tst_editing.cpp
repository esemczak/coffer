#include "editfixture.h"

// Editing items in the real window: into the form, back into the vault, and
// what happens when somebody else was faster or no answer came.
class EditingTests : public EditFixture {
    Q_OBJECT

private:
    // GitHub's username and password changed here, and there too.
    void makeConflict() {
        edit(github);
        put("login.username", "mine-user");
        put("login.password", "mine-pass");
        type("j"); // or it would still show
        server()->changeElsewhere(github, signedIn("their-user", "their-pass"));
        command(":w");
        QVERIFY2(shown("conflict"), qPrintable(text("formProblem")));
    }
    // A new login that arrives, though the answer is lost.
    void makeDoubt() {
        select(vpn);
        type("o");
        answer("Login");
        put("name", "Brand new");
        put("login.username", "somebody");
        server()->loseNextAnswer();
        command(":w");
    }
    QString side(int row, const QString &which) {
        return part("difference" + QString::number(row), which)->property("text").toString();
    }

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }
    void init() { startEditing(); }
    void cleanup() { stopEditing(); }

    // Into the form

    void editingSyncsFirst() {
        openDemo();
        m_demo->setDelay(25);
        server()->changeElsewhere(github, {{"name", "GitHub, as it is elsewhere"}});
        select(github);
        type("i");
        QCOMPARE(message(), QString("Reading the item…"));
        QVERIFY(!editor()->isOpen());
        type("i"); // once is enough
        QCOMPARE(message(), QString("Reading the item…"));
        done();
        QVERIFY(editor()->isOpen());
        QCOMPARE(draft("name"), QString("GitHub, as it is elsewhere"));
    }

    void escGivesUpReading() {
        openDemo();
        m_demo->setDelay(25);
        select(github);
        type("i");
        press(Qt::Key_Escape);
        QVERIFY(message() != "Reading the item…");
        QCOMPARE(browser()->pane(), int(ListKeys::Items));
        type("i"); // and changed the mind again
        QCOMPARE(message(), QString("Reading the item…"));
        done();
        QVERIFY(editor()->isOpen());
        command(":q");
        type("i");
        type("d"); // half a command is none, and Esc is for the opening
        press(Qt::Key_Escape);
        QCOMPARE(message(), QString("The item was not opened."));
        done();
        QVERIFY(!editor()->isOpen());
        type("i");
        QTest::mouseClick(m_window, Qt::LeftButton, {}, middle(item("place:folder:" + home)));
        done();
        QVERIFY(!editor()->isOpen());
        QCOMPARE(browser()->openPlace(), "folder:" + home);
    }

    // What is typed for a form that isn't there yet is no command.
    void keysWhileReadingDoNothing_data() {
        QTest::addColumn<QString>("typed");
        QTest::newRow("a password") << "hunter2";
        QTest::newRow("to the trash") << "jdd";
        QTest::newRow("half a command") << "d";
        QTest::newRow("a number") << "3";
        QTest::newRow("copying") << "yyyp";
        QTest::newRow("a search") << "/abc";
        QTest::newRow("another form") << "o";
        QTest::newRow("panels") << "?g,ms";
    }

    void keysWhileReadingDoNothing() {
        QFETCH(QString, typed);
        openDemo();
        m_demo->setDelay(60);
        select(github);
        clearClip();
        const bool terminal = m_settings->terminal(), effects = m_settings->effects();
        const int trashed = browser()->vault()->count({Filter::Trash});
        type("i");
        type(typed);
        QVERIFY(!editor()->isOpen()); // or this proves nothing
        QCOMPARE(browser()->pane(), int(ListKeys::Items));
        QCOMPARE(message(), QString("Reading the item…"));
        QVERIFY(browser()->idle()); // no search, help, panel or half a command
        QVERIFY(!editor()->busy());
        done();
        QVERIFY(editor()->isOpen());
        QCOMPARE(editor()->pending(), QString());
        QCOMPARE(browser()->item()->id(), github);
        QCOMPARE(clip(), QString("before"));
        QVERIFY(m_settings->terminal() == terminal && m_settings->effects() == effects);
        QCOMPARE(browser()->vault()->count({Filter::Trash}), trashed);
        QVERIFY(!editor()->dirty());
    }

    void lockingWhileReading_data() {
        QTest::addColumn<bool>("window"); // which takes the key first, or the list
        QTest::newRow("window") << true;
        QTest::newRow("list") << false;
    }

    void lockingWhileReading() {
        QFETCH(bool, window);
        openDemo();
        m_demo->setDelay(60);
        select(github);
        type("i");
        if (window)
            press(Qt::Key_L, Qt::ControlModifier);
        else
            browser()->press(Qt::Key_L, Qt::ControlModifier, "\x0c", false, 10);
        QCOMPARE(m_backend->session()->state(), Session::Locked);
    }

    void quittingWhileReading() {
        openDemo();
        m_demo->setDelay(60);
        select(github);
        type("i");
        type("Q");
        settle();
        QVERIFY(!m_window->isVisible());
    }

    void commandsAfterGivingUp() {
        openDemo();
        m_demo->setDelay(60);
        select(github);
        type("i");
        press(Qt::Key_Escape);
        type("s"); // the item is still being read
        QVERIFY(browser()->refused());
        QCOMPARE(message(), QString("The item is still being opened. Wait a moment."));
        done();
        type("s");
        QVERIFY(!browser()->refused());
        type("s"); // now something is being saved
        QCOMPARE(message(), QString("The last change is still being saved. Wait a moment."));
        done();
    }

    void itemGoneWhileReading() {
        openDemo();
        server()->changeElsewhere(github, {});
        select(github);
        type("i");
        done();
        QVERIFY(!editor()->isOpen());
        QVERIFY(browser()->refused() && message().contains("no longer"));
    }

    // The first to notice a revoked login may be a save. The form stays, and
    // says what to do and what that costs.
    void savingWithAnEndedLogin() {
        openDemo();
        edit(github);
        put("name", "Mine");
        server()->endLogin();
        for (int i = 0; i < 2; ++i) {
            command(":w");
            QTRY_VERIFY(!editor()->saving());
            QVERIFY(editor()->isOpen() && editor()->dirty());
            QCOMPARE(draft("name"), QString("Mine"));
            QVERIFY2(text("formProblem").contains("login has ended"), qPrintable(text("formProblem")));
            QVERIFY2(text("formProblem").contains("loses the unsaved changes"), qPrintable(text("formProblem")));
            QVERIFY(!text("formProblem").contains("401"));
            QCOMPARE(text("formProblem").count("login has ended"), 1);
        }
    }

    void organisingWithAnEndedLogin() {
        openDemo();
        select(github);
        server()->endLogin();
        type("s");
        done();
        press(Qt::Key_Escape);
        type("j");
        QVERIFY2(browser()->problem().contains("login has ended"), qPrintable(browser()->problem()));
    }

    void offlineBlocksEditing() {
        serve(Fake::items());
        openVault();
        api().reply("POST /sync", {ApiReply::Unknown, {}, {}});
        type("gs");
        settle();
        for (const char *keys : {"i", "o", "s", "m", "dd"}) {
            select("alpha");
            type(keys);
            settle();
            QVERIFY(!editor()->busy() && browser()->idle());
            QVERIFY2(message().contains("offline"), qPrintable(QString(keys) + ": " + message()));
            QVERIFY(browser()->refused());
        }
        QVERIFY(!shown("editItem") && !shown("newItem"));
        browser()->clickPlace(browser()->places()->rowOf("folder:f-work"));
        for (const char *keys : {"o", "O", "cw", "dd"}) {
            type(keys);
            QVERIFY(browser()->idle());
            QVERIFY2(message().contains("offline"), qPrintable(QString(keys) + ": " + message()));
        }
        QCOMPARE(writes(), QStringList());
    }

    void readOnlyUntilEnabled() {
        m_settings->setEditingEnabled(false);
        openDemo();
        const auto refuses = [&](const char *keys) {
            type(keys);
            done();
            QVERIFY2(message().contains("Editing is off") && message().contains("g,"),
                     qPrintable(QString(keys) + ": " + message()));
            QVERIFY(browser()->refused() && browser()->idle());
        };
        const auto items = namesOnServer("items"), folders = namesOnServer("folders");
        for (const int pane : {ListKeys::Items, ListKeys::Details}) {
            select(github);
            browser()->goTo(pane);
            for (const char *keys : {"i", "o", "m", "s", "dd", "u"})
                refuses(keys);
        }
        QVERIFY(!shown("editItem") && !shown("newItem"));
        folder(work);
        for (const char *keys : {"o", "O", "cw", "dd"})
            refuses(keys);
        place("trash");
        browser()->goTo(ListKeys::Items);
        for (const char *keys : {"r", "D"})
            refuses(keys);
        QCOMPARE(namesOnServer("items"), items);
        QCOMPARE(namesOnServer("folders"), folders);
    }

    void repromptAsksBeforeEditing() {
        openDemo();
        select(guarded);
        type("i");
        done();
        QVERIFY(browser()->asking() && !editor()->isOpen());
        type("invented");
        press(Qt::Key_Return);
        done();
        QVERIFY(editor()->isOpen());
        QCOMPARE(draft("name"), QString("Cloud console"));
    }

    void editAndNewByMouse() {
        openDemo();
        for (const int width : widths) {
            m_window->resize(width, 600);
            select(github);
            QTest::qWait(20);
            click("newItem");
            done();
            answer("Card");
            QVERIFY(editor()->isOpen() && editor()->draft()->isNew());
            command(":q");
            browser()->goTo(ListKeys::Details);
            QTest::qWait(20);
            checkInside(QString("buttons at %1").arg(width));
            click("editItem");
            done();
            QVERIFY2(editor()->isOpen(), qPrintable(QString::number(width)));
            QCOMPARE(draft("name"), QString("GitHub"));
            command(":q");
        }
        // Not where it can't work.
        m_window->resize(1420, 800);
        for (const QString &id : {sshKey, shared}) {
            select(id);
            QTest::qWait(5);
            QVERIFY(!shown("editItem") && shown("newItem"));
        }
        place("trash");
        browser()->goTo(ListKeys::Items);
        QTest::qWait(5);
        QVERIFY(!shown("editItem"));
    }

    // Back into the vault

    void savingKeepsTheFormOpen() {
        openDemo();
        edit(github);
        put("login.username", "someone-else");
        type("j");
        const QString row = editor()->current();
        press(Qt::Key_S, Qt::ControlModifier);
        done();
        QCOMPARE(loginOnServer(github, "username"), QString("someone-else"));
        QVERIFY(editor()->isOpen() && !editor()->dirty() && !editor()->saving());
        QCOMPARE(editor()->current(), row);
        QCOMPARE(message(), QString("Saved."));
        QCOMPARE(text("formProblem"), QString());
        // And on from there, without a conflict with itself.
        put("name", "GitHub II");
        command(":w");
        QVERIFY(editor()->isOpen() && !editor()->dirty());
        QCOMPARE(onServer(github)["name"].toString(), QString("GitHub II"));
        put("name", "GitHub III");
        command(":wq");
        QVERIFY(!editor()->isOpen());
        QCOMPARE(onServer(github)["name"].toString(), QString("GitHub III"));
        QCOMPARE(browser()->item()->id(), github);

        edit(github);
        put("name", "GitHub IV");
        command(":q");
        answer("Save");
        QVERIFY(!editor()->isOpen());
        QCOMPARE(onServer(github)["name"].toString(), QString("GitHub IV"));
        QVERIFY(log().contains("GITHUB IV"));
    }

    void savingKeepsCursorAndMode() {
        openDemo();
        edit(github);
        reach("name");
        type("0li");
        type("X");
        press(Qt::Key_S, Qt::ControlModifier);
        done();
        QVERIFY(editor()->isOpen() && !editor()->dirty());
        type("Y"); // still in insert mode, after the X
        QCOMPARE(draft("name"), QString("GXYitHub"));
        press(Qt::Key_Escape);
        QCOMPARE(onServer(github)["name"].toString(), QString("GXitHub"));
        command(":w");

        // A website added and left empty is neither saved nor still there.
        const int sites = editor()->draft()->value("login.uris").toInt();
        reach("add:login.uris");
        press(Qt::Key_Return);
        QTest::qWait(1);
        press(Qt::Key_Escape);
        QCOMPARE(editor()->draft()->value("login.uris").toInt(), sites + 1);
        put("name", "Sited");
        type("A!");
        press(Qt::Key_S, Qt::ControlModifier);
        done();
        QVERIFY(editor()->isOpen() && !editor()->dirty());
        QCOMPARE(editor()->draft()->value("login.uris").toInt(), sites);
        QCOMPARE(onServer(github)["login"].toObject()["uris"].toArray().size(), sites);
        type("?");
        QCOMPARE(draft("name"), QString("Sited!?"));
        press(Qt::Key_Escape);
        QCOMPARE(text("formProblem"), QString());
        command(":wq");
        QVERIFY(!editor()->isOpen());
        QCOMPARE(onServer(github)["name"].toString(), QString("Sited!?"));
    }

    void savingShowsAndCannotBeDoubled() {
        openDemo();
        edit(github);
        put("name", "Slow");
        m_demo->setDelay(40);
        type(":w");
        press(Qt::Key_Return);
        QTest::qWait(5);
        QCOMPARE(text("doing"), QString("Saving…"));
        QCOMPARE(text("formState"), QString("Saving…"));
        QVERIFY(!log().contains("SLOW")); // not before it is so
        press(Qt::Key_S, Qt::ControlModifier);
        done();
        QVERIFY(log().contains("SLOW"));
        QVERIFY(!shown("doing"));
    }

    void newItemIsSelected() {
        openDemo();
        folder(home);
        browser()->goTo(ListKeys::Items);
        type("o");
        answer("Secure note");
        put("name", "Aaa of the house");
        command(":w");
        QVERIFY2(editor()->isOpen(), "it stays, as an edit");
        QVERIFY(!editor()->draft()->isNew());
        QCOMPARE(browser()->openPlace(), "folder:" + home);
        const QString made = browser()->item()->id();
        QCOMPARE(onServer(made)["name"].toString(), QString("Aaa of the house"));
        QCOMPARE(onServer(made)["folderId"].toString(), home);
        put("name", "Bbb of the house");
        command(":wq");
        QCOMPARE(namesOnServer("items").filter("of the house"), QStringList{"Bbb of the house"});
        QCOMPARE(browser()->item()->id(), made);
        QCOMPARE(browser()->pane(), int(ListKeys::Items));

        // Made elsewhere than what is open: the list goes there.
        browser()->startSearch(ListKeys::Items, false);
        type("bbb");
        press(Qt::Key_Return);
        type("o");
        answer("Secure note");
        put("name", "Elsewhere");
        reach("folderId");
        type("ll");
        const QString folder = draft("folderId");
        QVERIFY(folder != home);
        command(":wq");
        QCOMPARE(browser()->openPlace(), folder.isEmpty() ? QString("none") : "folder:" + folder);
        const Item *open = browser()->vault()->item(browser()->item()->id());
        QCOMPARE(open ? open->name() : QString(), QString("Elsewhere"));
    }

    // Changed elsewhere

    void conflictRowByRow() {
        openDemo();
        makeConflict();
        QCOMPARE(side(0, "mine"), QString("mine-user"));
        QCOMPARE(side(0, "theirs"), QString("their-user"));
        QCOMPARE(side(1, "mine"), dots);
        QCOMPARE(side(1, "theirs"), dots);
        QVERIFY(!anywhere("mine-pass") && !anywhere("their-pass"));
        type("gr");
        QCOMPARE(side(1, "theirs"), QString("their-pass"));
        QVERIFY(!inAccessibleText("their-pass") && !inAccessibleText("mine-pass"));
        type("gr");
        QVERIFY(!anywhere("their-pass"));

        type("ggh"); // mine
        type("jj"); // Save choices, but one has no side yet
        press(Qt::Key_Return);
        done();
        QVERIFY(shown("conflict") && !text("conflictMessage").isEmpty());
        QCOMPARE(loginOnServer(github, "username"), QString("their-user"));
        type("ggjl"); // theirs
        type("j");
        press(Qt::Key_Return);
        done();
        QVERIFY(!shown("conflict"));
        QVERIFY(editor()->isOpen() && !editor()->dirty());
        QCOMPARE(loginOnServer(github, "username"), QString("mine-user"));
        QCOMPARE(loginOnServer(github, "password"), QString("their-pass"));
        QVERIFY(!log().contains("their-", Qt::CaseInsensitive) && !log().contains("mine-", Qt::CaseInsensitive));
    }

    void conflictKeepMineOrTakeTheirs() {
        openDemo();
        makeConflict();
        click("keepMine");
        done();
        QCOMPARE(loginOnServer(github, "username"), QString("mine-user"));
        QCOMPARE(loginOnServer(github, "password"), QString("mine-pass"));
        put("login.username", "again");
        put("notes", "only here");
        server()->changeElsewhere(github, signedIn("theirs-again", "mine-pass"));
        command(":w");
        click("takeTheirs");
        done();
        QCOMPARE(draft("login.username"), QString("theirs-again"));
        QCOMPARE(loginOnServer(github, "username"), QString("theirs-again"));
        QVERIFY(onServer(github)["notes"].toString().startsWith("only here")); // nobody disagreed
    }

    void conflictEscSavesNothing() {
        openDemo();
        makeConflict();
        press(Qt::Key_Escape);
        done();
        QVERIFY(!shown("conflict") && editor()->isOpen() && editor()->dirty() && !editor()->saving());
        QCOMPARE(draft("login.username"), QString("mine-user"));
        QVERIFY(text("formProblem").contains("Nothing was saved"));
        QCOMPARE(loginOnServer(github, "username"), QString("their-user"));
        command(":wq"); // asks once more, and closes only when saved
        QVERIFY(shown("conflict"));
        click("keepMine");
        done();
        QVERIFY(!editor()->isOpen());
        QCOMPARE(loginOnServer(github, "username"), QString("mine-user"));
    }

    void secondConflictAsksAgain() {
        openDemo();
        makeConflict();
        server()->changeElsewhere(github, signedIn("third-user", "third-pass"));
        click("keepMine");
        done();
        QVERIFY(shown("conflict"));
        QCOMPARE(side(0, "theirs"), QString("third-user"));
        QCOMPARE(loginOnServer(github, "username"), QString("third-user"));
        press(Qt::Key_Escape);
        QCOMPARE(draft("login.username"), QString("mine-user"));
    }

    void noDifferencesNoQuestion() {
        openDemo();
        edit(github);
        put("name", "Mine");
        server()->changeElsewhere(github, {{"notes", "theirs"}});
        command(":w");
        QVERIFY(!shown("conflict"));
        QVERIFY(!editor()->dirty());
        QCOMPARE(onServer(github)["name"].toString(), QString("Mine"));
        QCOMPARE(onServer(github)["notes"].toString(), QString("theirs"));
        QCOMPARE(draft("notes"), QString("theirs"));
    }

    void wholeListSaysWhatIsLost() {
        openDemo();
        const auto field = [](const char *name, const char *value, int type) {
            return QJsonObject{{"name", name}, {"value", value}, {"type", type}};
        };
        server()->changeElsewhere(github, {{"fields", QJsonArray{field("Pin", "old-pin", 1), field("Team", "One", 0)}}});
        edit(github);
        put("fields.0.value", "my-pin");
        reach("add:fields");
        press(Qt::Key_Return);
        QTest::qWait(1);
        type("iOnly mine");
        press(Qt::Key_Escape);
        server()->changeElsewhere(github, {{"fields", QJsonArray{field("Pin", "their-pin", 1), field("Only theirs", "Two", 0)}}});
        command(":w");
        QVERIFY(shown("conflict"));
        const QString ifMine = side(0, "lostKeepingMine"), ifTheirs = side(0, "lostKeepingTheirs");
        QVERIFY2(ifMine.contains("Only theirs") && ifMine.contains("Two"), qPrintable(ifMine));
        QVERIFY2(ifTheirs.contains("Only mine") && !ifTheirs.contains("Only theirs"), qPrintable(ifTheirs));
        for (const char *secret : {"my-pin", "their-pin", "old-pin"})
            QVERIFY(!anywhere(secret));
        type("gr");
        QVERIFY(anywhere("their-pin") && !inAccessibleText("their-pin"));
        for (const int width : widths) {
            m_window->resize(width, 460);
            QTest::qWait(20);
            QVERIFY(item("conflictBox")->width() <= width && item("conflictBox")->height() <= 460);
        }
        press(Qt::Key_Escape);
        done();
        QCOMPARE(onServer(github)["fields"].toArray().at(1)["name"].toString(), QString("Only theirs"));
    }

    void whatCannotBeSavedIsKept() {
        openDemo();
        edit(github);
        put("name", "Mine");
        server()->changeElsewhere(github, {{"type", 2}});
        command(":w");
        QVERIFY(!shown("conflict") && editor()->isOpen() && editor()->dirty());
        QVERIFY2(text("formProblem").contains("nothing was saved"), qPrintable(text("formProblem")));
        command(":q!");

        edit(vpn);
        put("name", "Mine");
        server()->changeElsewhere(vpn, {{"organizationId", "o"}});
        command(":w");
        QVERIFY(!shown("conflict") && editor()->isOpen() && editor()->dirty());
        QVERIFY2(text("formProblem").contains("organisation"), qPrintable(text("formProblem")));
        QCOMPARE(onServer(vpn)["name"].toString(), QString("VPN"));
        QCOMPARE(draft("name"), QString("Mine"));
        command(":q!");

        edit(looseEnd);
        put("name", "Mine");
        server()->changeElsewhere(looseEnd, {});
        command(":wq");
        QVERIFY(editor()->isOpen() && editor()->dirty());
        QVERIFY(text("formProblem").contains("no longer"));
        QCOMPARE(draft("name"), QString("Mine"));
    }

    // No answer

    void lostAnswerOfAnEdit() {
        openDemo();
        edit(github);
        put("name", "Arrived");
        server()->loseNextAnswer();
        command(":w");
        QVERIFY(!editor()->dirty());
        QCOMPARE(message(), QString("Saved."));
        QCOMPARE(onServer(github)["name"].toString(), QString("Arrived"));
    }

    void lostAnswerThatIsIt() {
        openDemo();
        const auto before = namesOnServer("items").size();
        makeDoubt();
        QVERIFY(shown("questionPanel"));
        QCOMPARE(namesOnServer("items").size(), before + 1);
        QVERIFY(editor()->dirty() && editor()->draft()->isNew());
        press(Qt::Key_Return); // where the cursor starts is harmless
        done();
        QVERIFY(!shown("questionPanel") && editor()->isOpen() && editor()->dirty());
        QCOMPARE(namesOnServer("items").size(), before + 1);
        QVERIFY(!text("formProblem").isEmpty());

        command(":w"); // looks and asks first, and sends nothing
        QVERIFY(shown("questionPanel"));
        QCOMPARE(namesOnServer("items").size(), before + 1);
        answer("somebody");
        QVERIFY(editor()->isOpen() && !editor()->dirty() && !editor()->draft()->isNew());
        QCOMPARE(namesOnServer("items").size(), before + 1);
        put("name", "Brand newer");
        command(":wq");
        QCOMPARE(namesOnServer("items").filter("Brand new"), QStringList{"Brand newer"});
        const Item *open = browser()->vault()->item(browser()->item()->id());
        QCOMPARE(open ? open->name() : QString(), QString("Brand newer"));
    }

    void lostAnswerThatIsAnother() {
        openDemo();
        makeDoubt();
        answer("second");
        QVERIFY(!shown("questionPanel") && !editor()->dirty());
        QCOMPARE(namesOnServer("items").filter("Brand new").size(), 2);
        command(":w");
        QCOMPARE(namesOnServer("items").filter("Brand new").size(), 2);
    }

    // Offline since: another :w must not make a second item.
    void lostAnswerAndOffline() {
        serve(Fake::items());
        openVault();
        select("alpha");
        type("o");
        settle();
        answer("Login");
        put("name", "Lost");
        api().reply("POST /object/item", {ApiReply::Unknown, {}, {}});
        api().reply("POST /sync", {ApiReply::Unknown, {}, {}});
        api().reply("POST /sync", {ApiReply::Unknown, {}, {}});
        api().reply("POST /sync", {ApiReply::Ok, {}, {}});
        for (int i = 0; i < 3; ++i) {
            QVERIFY(!shown("questionPanel"));
            command(":w");
            settle();
            QVERIFY(editor()->isOpen() && editor()->dirty());
            QCOMPARE(writes(), QStringList{"POST /object/item"});
            const QString problem = text("formProblem"); // the first save may have arrived
            QVERIFY2(i == 2 || (problem.contains("may or may not") && problem.contains("kept here")), qPrintable(problem));
            QVERIFY2(!problem.contains("nothing was saved") && !problem.contains("unsaved"), qPrintable(problem));
        }
        QVERIFY(shown("questionPanel")); // looked, and found none
        press(Qt::Key_Escape);
        settle();
        QCOMPARE(writes(), QStringList{"POST /object/item"});
        QVERIFY(editor()->dirty());

        // And offline just as it is to be saved again.
        command(":w");
        settle();
        browser()->vault()->setOffline(true);
        api().reply("POST /sync", {ApiReply::Unknown, {}, {}});
        answer("Save it again");
        settle();
        QCOMPARE(writes(), QStringList{"POST /object/item"});
        const QString problem = text("formProblem");
        QVERIFY2(!problem.contains("nothing was saved") && problem.contains("may still have arrived")
                     && problem.contains("kept here"), qPrintable(problem));
    }

    // A sync failed while the form was open
    void savesOnceBackOnline() {
        serve(Fake::items());
        openVault();
        select("alpha");
        type("i");
        settle();
        QVERIFY(editor()->isOpen());
        put("name", "Alpha II");
        browser()->vault()->setOffline(true);
        const QJsonObject before = editor()->draft()->toJson();
        api().reply("POST /sync", {ApiReply::Unknown, {}, {}});
        api().reply("POST /sync", {ApiReply::Ok, {}, {}});
        command(":w");
        settle();
        QVERIFY(text("formProblem").contains("offline"));
        // gs does nothing in a form.
        QVERIFY2(!text("formProblem").contains("Sync") && text("formProblem").contains("Saving again tries the connection"),
                 qPrintable(text("formProblem")));
        QCOMPARE(writes(), QStringList());
        QJsonObject saved = before;
        saved["revisionDate"] = "2026-06-02T10:00:00.000Z";
        api().reply("PUT /object/item/alpha", {ApiReply::Ok, saved, {}});
        command(":w"); // the connection is back
        settle();
        QCOMPARE(writes(), QStringList{"PUT /object/item/alpha"});
        QVERIFY(editor()->isOpen() && !editor()->dirty());
        QCOMPARE(text("formProblem"), QString());
    }

    // An edit whose answer was lost, and then the connection: the next save
    // finds out first, and sends nothing if it had arrived.
    void doubtfulEditIsLookedFor() {
        serve(Fake::items());
        openVault();
        select("alpha");
        type("i");
        settle();
        put("name", "Alpha II");
        QJsonObject saved = editor()->draft()->toJson();
        saved["revisionDate"] = "2026-06-02T10:00:00.000Z";
        api().reply("PUT /object/item/alpha", {ApiReply::Unknown, {}, {}});
        api().reply("POST /sync", {ApiReply::Unknown, {}, {}});
        command(":w");
        settle();
        QVERIFY(editor()->dirty() && text("formProblem").contains("may or may not"));
        command(":w"); // still away
        settle();
        QVERIFY(editor()->dirty());
        QCOMPARE(writes().size(), 1);
        api().reply("POST /sync", {ApiReply::Ok, {}, {}});
        QJsonArray items = Fake::items();
        for (qsizetype i = 0; i < items.size(); ++i)
            if (items[i].toObject()["id"] == "alpha")
                items[i] = saved;
        serve(items);
        api().reply("GET /object/item/alpha", {ApiReply::Ok, saved, {}});
        command(":w");
        settle();
        QCOMPARE(writes().size(), 1);
        QVERIFY2(editor()->isOpen() && !editor()->dirty(), qPrintable(text("formProblem")));
    }

    // "Save it again" allows one send, not every later one.
    void refusedSecondSaveAsksAgain() {
        serve(Fake::items());
        openVault();
        select("alpha");
        type("o");
        settle();
        answer("Login");
        put("name", "Lost");
        api().reply("POST /object/item", {ApiReply::Unknown, {}, {}});
        api().reply("POST /object/item", {ApiReply::Refused, {}, {}});
        api().reply("POST /sync", {ApiReply::Ok, {}, {}});
        command(":w");
        settle();
        if (!shown("questionPanel")) {
            command(":w");
            settle();
        }
        answer("second");
        settle();
        QCOMPARE(writes().size(), 2);
        QVERIFY(editor()->dirty() && text("formProblem").contains("refused"));
        command(":w");
        settle();
        QVERIFY(shown("questionPanel"));
        QCOMPARE(writes().size(), 2);
        press(Qt::Key_Escape);
    }

    void nothingSentNothingLogged() {
        openDemo();
        makeConflict();
        const QString before = onServer(github)["revisionDate"].toString();
        click("takeTheirs");
        done();
        QVERIFY(editor()->isOpen() && !editor()->dirty());
        QCOMPARE(onServer(github)["revisionDate"].toString(), before);
        QVERIFY(!log().contains("patched", Qt::CaseInsensitive));
        // Nor for a draft with nothing in it to save.
        command(":wq");
        QVERIFY(!log().contains("patched", Qt::CaseInsensitive));
    }

    // The row that was clicked, though the save moves all rows about.
    void clickWaitsForItsRow() {
        openDemo();
        m_demo->setDelay(5);
        edit(github);
        put("name", "Zzz last now");
        server()->changeElsewhere(vpn, {{"name", "Aaa first now"}});
        browser()->clickItem(browser()->items()->rowOf(looseEnd));
        answer("Save");
        QVERIFY(!editor()->isOpen());
        QCOMPARE(onServer(github)["name"].toString(), QString("Zzz last now"));
        QCOMPARE(browser()->item()->id(), looseEnd);
    }

    // The click has the last word.
    void clickOnARowThatIsGoneSaysSo() {
        openDemo();
        browser()->startSearch(ListKeys::Items, false);
        type("tax notes");
        press(Qt::Key_Return);
        edit(taxes);
        put("name", "Renamed"); // which the search does not find any more
        QVERIFY(browser()->items()->rowOf(taxes) >= 0);
        browser()->clickItem(browser()->items()->rowOf(taxes));
        answer("Save");
        QVERIFY(!editor()->isOpen());
        QCOMPARE(onServer(taxes)["name"].toString(), QString("Renamed"));
        QVERIFY(browser()->items()->rowOf(taxes) < 0);
        QCOMPARE(message(), QString("The item is no longer in this list."));
        QVERIFY(browser()->refused());
    }

    // The other version asks for the master password

    void conflictAsksThePasswordFirst() {
        openDemo();
        edit(github);
        put("login.username", "mine-user");
        QVERIFY(anywhere("Rotate the deploy key")); // no secret yet
        QJsonObject theirs = signedIn("their-user", "their-pass");
        theirs["reprompt"] = 1;
        theirs["notes"] = "their-notes";
        server()->changeElsewhere(github, theirs);
        command(":w");
        QVERIFY(browser()->asking() && !shown("conflict"));
        QVERIFY(!anywhere("their-pass") && !anywhere("their-notes"));
        QCOMPARE(draft("notes").contains("their-notes"), false);

        type("wrong");
        press(Qt::Key_Return);
        done();
        QVERIFY(browser()->asking() && !shown("conflict"));
        press(Qt::Key_Escape); // cancelled: nothing shown, merged or saved
        done();
        QVERIFY(!browser()->asking() && !shown("conflict"));
        QVERIFY(editor()->isOpen() && editor()->dirty() && !editor()->saving());
        QVERIFY2(text("formProblem").contains("master password"), qPrintable(text("formProblem")));
        QCOMPARE(draft("login.username"), QString("mine-user"));
        QVERIFY(draft("notes").contains("Rotate the deploy key"));
        QCOMPARE(loginOnServer(github, "username"), QString("their-user"));
        QVERIFY(!anywhere("their-pass") && !anywhere("their-notes"));

        command(":w"); // asks again
        QVERIFY(browser()->asking());
        type("invented");
        press(Qt::Key_Return);
        done();
        QVERIFY(!browser()->asking() && shown("conflict"));
        QVERIFY(!anywhere("their-pass") && !anywhere("their-notes"));
        click("keepMine");
        done();
        QCOMPARE(loginOnServer(github, "username"), QString("mine-user"));
        QCOMPARE(onServer(github)["reprompt"].toInt(), 1);
        QVERIFY(editor()->isOpen() && !editor()->dirty());
        QVERIFY(!anywhere("their-notes") && !anywhere("Rotate the deploy key") && !anywhere("Platform"));
        reach("fields.1.value");
        QTest::qWait(10);
        QVERIFY(!anywhere("Platform"));
        type("gr");
        QVERIFY(anywhere("Platform"));
    }

    void mergeWithoutDifferencesAsksThePasswordToo() {
        openDemo();
        edit(github);
        put("name", "Mine");
        server()->changeElsewhere(github, {{"reprompt", 1}, {"notes", "their-notes"}});
        command(":w");
        QVERIFY(browser()->asking());
        QVERIFY(!anywhere("their-notes") && !draft("notes").contains("their-notes"));
        press(Qt::Key_Escape);
        done();
        QVERIFY(editor()->dirty() && !draft("notes").contains("their-notes") && !anywhere("their-notes"));
        QCOMPARE(onServer(github)["name"].toString(), QString("GitHub"));

        command(":wq");
        type("invented");
        QVERIFY(browser()->asking());
        press(Qt::Key_Return);
        done();
        QVERIFY(!editor()->isOpen() && !shown("conflict"));
        QCOMPARE(onServer(github)["name"].toString(), QString("Mine"));
        QCOMPARE(onServer(github)["notes"].toString(), QString("their-notes"));

        // With the form left open its secrets are dots.
        server()->changeElsewhere(vpn, {{"reprompt", 1}, {"notes", "vpn-notes"}});
        select(vpn);
        type("i"); // read again, so it is known before the form opens
        done();
        QVERIFY(!editor()->isOpen() && !anywhere("vpn-notes"));
    }

    void candidateAsksThePasswordFirst() {
        openDemo();
        makeDoubt();
        QVERIFY(shown("questionPanel"));
        press(Qt::Key_Return);
        done();
        QString made;
        for (const QString &one : browser()->items()->keys())
            if (browser()->vault()->item(one)->name() == "Brand new")
                made = one;
        QVERIFY(!made.isEmpty());
        server()->changeElsewhere(made, {{"reprompt", 1}, {"notes", "their-notes"}});
        const auto items = namesOnServer("items").size();
        command(":w");
        answer("somebody");
        QVERIFY(browser()->asking() && !anywhere("their-notes"));
        press(Qt::Key_Escape);
        done();
        QVERIFY(editor()->dirty() && editor()->draft()->isNew() && !editor()->saving());
        QVERIFY(text("formProblem").contains("master password"));
        QVERIFY(!anywhere("their-notes") && draft("notes").isEmpty());

        command(":w");
        answer("somebody");
        type("invented");
        press(Qt::Key_Return);
        done();
        if (shown("conflict")) {
            QVERIFY(!anywhere("their-notes"));
            click("takeTheirs");
            done();
        }
        QVERIFY(editor()->isOpen() && !editor()->dirty() && !editor()->draft()->isNew());
        QVERIFY(!anywhere("their-notes"));
        QCOMPARE(onServer(made)["notes"].toString(), QString("their-notes"));
        QCOMPARE(namesOnServer("items").size(), items);
    }

    void lockingEndsThePasswordQuestion() {
        openDemo();
        edit(github);
        put("name", "Mine-name");
        server()->changeElsewhere(github, {{"reprompt", 1}, {"notes", "their-notes"}});
        command(":w");
        QVERIFY(browser()->asking());
        type("invented");
        press(Qt::Key_Return); // and the answer comes too late
        m_backend->lock();
        QTest::qWait(30);
        QVERIFY(!browser()->asking() && !editor()->busy() && !shown("conflict"));
        for (const char *text : {"their-notes", "Mine-name", "GitHub", "invented"})
            QVERIFY2(!anywhere(text), text);
        unlockDemo();
        QTRY_VERIFY(editor()->isOpen()); // as it was before the question
        QVERIFY(!browser()->asking() && !editor()->saving() && !shown("conflict"));
        QCOMPARE(draft("name"), QString("Mine-name"));
        QCOMPARE(onServer(github)["name"].toString(), QString("GitHub"));
    }

    // Locking

    void lockingClosesEverything() {
        openDemo();
        makeConflict();
        type("gr");
        QVERIFY(anywhere("their-pass"));
        m_backend->lock();
        QVERIFY(!shown("conflict") && !editor()->busy());
        QTest::qWait(20);
        for (const char *text : {"their-pass", "mine-pass", "their-user", "mine-user", "GitHub"})
            QVERIFY2(!anywhere(text), text);
        unlockDemo();
        QTRY_VERIFY(editor()->isOpen()); // the draft alone
        QVERIFY(!shown("conflict") && !anywhere("their-pass") && !anywhere("mine-pass"));
        command(":q!");
        QCOMPARE(loginOnServer(github, "username"), QString("their-user"));

        makeDoubt();
        QVERIFY(shown("questionPanel"));
        m_backend->lock();
        QTest::qWait(20);
        QVERIFY(!shown("questionPanel"));
        QVERIFY(!anywhere("Brand new") && !anywhere("somebody"));
        unlockDemo();
        QTRY_VERIFY(editor()->isOpen());
        QVERIFY(!shown("questionPanel"));
        command(":q!");

        m_demo->setDelay(20);
        edit(vpn);
        put("name", "Never told");
        type(":w");
        press(Qt::Key_Return);
        m_backend->lock();
        QTest::qWait(80);
        QVERIFY(!anywhere("Never told") && !anywhere("Saved."));
        unlockDemo();
        QTRY_VERIFY(editor()->isOpen());
        QVERIFY(!editor()->saving() && !anywhere("Saved."));
        command(":q!");
        select(github);
        type("i");
        m_backend->lock();
        QTest::qWait(80);
        QVERIFY(!editor()->isOpen());
    }

    // Settings

    void settingsByKey() {
        m_settings->setEditingEnabled(false);
        openDemo();
        for (const int pane : {0, 1, 2}) {
            browser()->goTo(pane);
            type("g,");
            QVERIFY(shown("settingsPanel"));
            type("dd"); // nothing for the panes behind
            press(Qt::Key_Escape);
            QVERIFY(!shown("settingsPanel"));
            QCOMPARE(browser()->pane(), pane);
        }
        type("g,");
        press(Qt::Key_Space);
        QVERIFY(shown("questionPanel") && !m_settings->editingEnabled());
        QVERIFY(anywhere("Bitwarden's own tool forgets a login's 'Auto-fill on page load' choice whenever that login is "
                         "edited, moved or made a favourite. Coffer can't see or keep it."));
        press(Qt::Key_Return); // the harmless one
        QVERIFY(!m_settings->editingEnabled() && shown("settingsPanel"));
        press(Qt::Key_Return);
        answer("Turn editing on");
        QVERIFY(m_settings->editingEnabled() && shown("settingsPanel"));
        press(Qt::Key_Space); // off again at once
        QVERIFY(!m_settings->editingEnabled() && !shown("questionPanel"));
        type("jl");
        QCOMPARE(m_settings->idleMinutes(), 20);
        type("2h");
        QCOMPARE(m_settings->idleMinutes(), 10);
        type("99h");
        QCOMPARE(m_settings->idleMinutes(), 1);
        type("99l");
        QCOMPARE(m_settings->idleMinutes(), 1440);
        const bool effects = m_settings->effects(), terminal = m_settings->terminal();
        type("j");
        press(Qt::Key_Space);
        QVERIFY(m_settings->effects() != effects);
        press(Qt::Key_Space);
        type("j");
        press(Qt::Key_Return);
        QVERIFY(m_settings->terminal() != terminal);
        m_backend->lock();
        QVERIFY(!shown("settingsPanel"));
        unlockDemo();
        QVERIFY(!shown("settingsPanel"));
    }

    // A screen reader is told each setting with its value, as it is now.
    void settingsAreReadOut() {
        openDemo();
        type("g,");
        QVERIFY(shown("settingsPanel"));
        const auto name = [this](const char *row) {
            return QAccessible::queryAccessibleInterface(item(row))->text(QAccessible::Name);
        };
        for (const bool on : {true, false}) {
            const QString is = on ? "On" : "Off";
            m_settings->setEditingEnabled(on);
            m_settings->setIdleMinutes(on ? 15 : 20);
            m_settings->setEffects(on);
            m_settings->setTerminal(on);
            const QStringList names{name("setting:editing"), name("setting:idle"), name("setting:effects"), name("setting:terminal")};
            const QStringList expected{"Editing the vault: " + is, on ? "Lock when idle for: 15 min" : "Lock when idle for: 20 min",
                                       "Effects: " + is, "Terminal, where there is room: " + is};
            for (int row = 0; row < expected.size(); ++row) // each of them, though one is wrong
                QTest::qCompare(names[row], expected[row], "said", "expected", __FILE__, __LINE__);
        }
    }

    void settingsByMouse() {
        openDemo();
        for (const int width : widths) {
            m_window->resize(width, 460);
            m_settings->setEditingEnabled(false);
            browser()->goTo(ListKeys::Sidebar);
            QTest::qWait(20);
            click("openSettings");
            QTest::qWait(20);
            QVERIFY(shown("settingsPanel"));
            checkInside(QString("settings at %1").arg(width));
            click("setting:editing");
            QTest::qWait(20);
            QVERIFY(shown("questionPanel"));
            checkInside(QString("editing question at %1").arg(width));
            QVERIFY(item("questionPanelBox")->height() <= 460);
            QTRY_VERIFY(exists("choice1"));
            click("choice1");
            QVERIFY(m_settings->editingEnabled());
            m_settings->setIdleMinutes(15);
            click("idleMore");
            QCOMPARE(m_settings->idleMinutes(), 20);
            click("idleLess");
            click("idleLess");
            QCOMPARE(m_settings->idleMinutes(), 10);
            const bool terminal = m_settings->terminal();
            click("setting:terminal");
            QVERIFY(m_settings->terminal() != terminal);
            click("settingsClose");
            QVERIFY(!shown("settingsPanel"));
        }
    }
};

static const bool offscreen = qputenv("QT_QPA_PLATFORM", "offscreen");

QTEST_MAIN(EditingTests)
#include "tst_editing.moc"
