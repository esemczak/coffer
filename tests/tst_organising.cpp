#include <QQuickStyle>

#include "editfixture.h"

// Items and folders as a whole, by keys: folder, favourite, trash, and the
// folders themselves.
class OrganisingTests : public EditFixture {
    Q_OBJECT

    FolderPicker *picker() { return browser()->picker(); }
    // What the picker lists, by its keys.
    QStringList choices() { return picker()->rows()->keys(); }
    void enter(const QString &text) { // in place of what is selected or empty
        type(text);
        press(Qt::Key_Return);
        done();
    }
    void sync() {
        bool over = false;
        browser()->vault()->sync([&](bool) { over = true; });
        QTRY_VERIFY(over);
        done();
    }
    QString nameTyped() { return text("folderName"); }
    QString madeFolder(const QString &name) {
        for (const auto &[id, whole] : browser()->vault()->folders())
            if (whole == name)
                return id;
        return {};
    }
    QString folderOf(const QString &item) { return onServer(item)["folderId"].toString(); }

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }
    void init() { startEditing(); }
    void cleanup() { stopEditing(); }

    // Items

    void movesAnItem() {
        openDemo();
        folder(work);
        select(github);
        const int row = browser()->itemRow();
        type("m");
        QVERIFY(shown("picker"));
        QCOMPARE(choices().value(picker()->row()), work); // where it is
        QVERIFY(anywhere("GitHub"));
        enter("per");
        QVERIFY(!shown("picker"));
        QCOMPARE(folderOf(github), personal);
        QCOMPARE(message(), QString("Moved to Personal."));
        QVERIFY(log().toUpper().contains("GITHUB BEAMED TO SECTOR PERSONAL"));
        QVERIFY(browser()->items()->rowOf(github) < 0); // it left what is open
        QCOMPARE(browser()->itemRow(), qMin(row, browser()->items()->rowCount() - 1));
        QCOMPARE(browser()->pane(), int(ListKeys::Items));

        place("all");
        select(github);
        type("m");
        type("no folder");
        press(Qt::Key_Return);
        done();
        QCOMPARE(folderOf(github), QString());
        QCOMPARE(message(), QString("Moved out of its folder."));
        QCOMPARE(browser()->item()->id(), github);

        type("m");
        press(Qt::Key_Escape);
        QVERIFY(!shown("picker"));
        type("m");
        type("ddu"); // is text here, not commands
        QCOMPARE(text("pickerText"), QString("ddu"));
        press(Qt::Key_Escape);
        QVERIFY(browser()->vault()->item(github));
    }

    void pickerFiltersAndCreates() {
        openDemo();
        select(github);
        type("m");
        const int all = int(choices().size());
        type("SERV");
        QCOMPARE(choices(), (QStringList{servers, staging, "create"}));
        QVERIFY(anywhere("Create “SERV”"));
        press(Qt::Key_Down);
        press(Qt::Key_N, Qt::ControlModifier);
        QCOMPARE(picker()->row(), 2);
        press(Qt::Key_Down); // no further
        QCOMPARE(picker()->row(), 2);
        press(Qt::Key_P, Qt::ControlModifier);
        press(Qt::Key_Up);
        press(Qt::Key_Up);
        QCOMPARE(picker()->row(), 0);
        press(Qt::Key_A, Qt::ControlModifier);
        type("Work/Servers"); // the exact one, so nothing to create
        QCOMPARE(choices(), (QStringList{servers, staging}));
        press(Qt::Key_A, Qt::ControlModifier);
        press(Qt::Key_Backspace);
        QCOMPARE(choices().size(), all);

        type("Cafe");
        m_demo->setDelay(20);
        press(Qt::Key_Return);
        press(Qt::Key_Return); // once only
        QVERIFY(anywhere("Making the folder"));
        type("x");
        done();
        QVERIFY(!shown("picker"));
        QCOMPARE(namesOnServer("folders").filter("Cafe"), QStringList{"Cafe"});
        QCOMPARE(folderOf(github), madeFolder("Cafe"));
        QVERIFY(log().toUpper().contains("NEW SECTOR CHARTED: CAFE"));

        // Accents don't matter for finding, but a name without them is another.
        m_demo->setDelay(1);
        browser()->picker()->ask({"x", {}, [](const QString &) {}});
        picker()->setText("càfé");
        QCOMPARE(choices(), (QStringList{madeFolder("Cafe"), "create"}));
        picker()->close();
    }

    // "No folder" never gets ahead of a folder that was meant.
    void pickerStartsOnWhatWasMeant() {
        const QJsonArray folders{Fake::folder("f-bold", "Bold"), Fake::folder("f-notes", "Notes"), Fake::folder("f-old", "Old"),
                                 Fake::folder("f-work", "Work")};
        QJsonArray items = Fake::items();
        for (qsizetype i = 0; i < items.size(); ++i)
            if (items[i].toObject()["id"] == "alpha")
                items[i] = Fake::with(items[i].toObject(), {{"folderId", "f-work"}});
        serve(items, folders);
        openVault();
        select("alpha");
        type("m");
        const auto at = [&](const QString &text) {
            press(Qt::Key_A, Qt::ControlModifier);
            press(Qt::Key_Backspace);
            type(text);
            return choices().value(picker()->row());
        };
        QCOMPARE(at("no"), QString("f-notes"));
        QCOMPARE(choices(), (QStringList{"f-notes", "none", "create"}));
        QCOMPARE(at("o"), QString("f-bold"));
        QCOMPARE(choices(), (QStringList{"f-bold", "f-notes", "f-old", "f-work", "none", "create"}));
        QCOMPARE(at("Old"), QString("f-old")); // the exact one, below Bold
        QCOMPARE(at("old"), QString("f-old")); // whatever its case
        QCOMPARE(at(""), QString("f-work"));   // nothing typed: where it is
        QCOMPARE(choices().first(), QString("none"));

        // Only "No folder" and "Create" are left: neither, until one is chosen.
        QCOMPARE(at("no f"), QString());
        QCOMPARE(choices(), (QStringList{"none", "create"}));
        press(Qt::Key_Return);
        settle();
        QVERIFY(shown("picker") && !text("pickerProblem").isEmpty());
        QCOMPARE(writes(), QStringList());
        press(Qt::Key_Down);
        QCOMPARE(choices().value(picker()->row()), QString("none"));
        QCOMPARE(text("pickerProblem"), QString());
        QCOMPARE(at("no folder"), QString("none")); // its whole name is clear
        QCOMPARE(at("Fresh"), QString("create"));
        press(Qt::Key_Escape);
    }

    void pickerByMouseAtEveryWidth() {
        openDemo();
        const QStringList targets{personal, home, personal, home};
        for (int i = 0; i < widths.size(); ++i) {
            m_window->resize(widths[i], 600);
            select(github);
            type("m");
            QTest::qWait(20);
            checkInside(QString("picker at %1").arg(widths[i]));
            click("pick:" + targets[i]);
            done();
            QCOMPARE(folderOf(github), targets[i]);
        }
    }

    void pickerInTheForm() {
        openDemo();
        edit(github);
        reach("folderId");
        press(Qt::Key_Return);
        QVERIFY(shown("picker"));
        enter("Brand new place");
        QVERIFY(editor()->isOpen());
        QCOMPARE(draft("folderId"), madeFolder("Brand new place"));
        QVERIFY(!draft("folderId").isEmpty());
        QCOMPARE(folderOf(github), work); // not before it is saved
        command(":w");
        QCOMPARE(folderOf(github), madeFolder("Brand new place"));
    }

    void pickerKeepsTheTextWhenItFails() {
        serve(Fake::items());
        openVault();
        select("alpha");
        type("m");
        type("Fresh");
        api().reply("POST /object/folder", {ApiReply::Refused, {}, {}});
        press(Qt::Key_Return);
        settle();
        QVERIFY(shown("picker") && !picker()->busy());
        QVERIFY(!text("pickerProblem").isEmpty());
        QCOMPARE(text("pickerText"), QString("Fresh"));
        QCOMPARE(writes(), QStringList{"POST /object/folder"}); // and the item was not moved
    }

    // It is about the item it was opened for, whatever a sync brings.
    void pickerKeepsItsItem() {
        openDemo();
        select(github);
        type("m");
        type("per");
        server()->changeElsewhere(id("64"), {{"name", "Aaa first now"}});
        sync();
        QCOMPARE(text("pickerText"), QString("per"));
        press(Qt::Key_Return);
        done();
        QCOMPARE(folderOf(github), personal);

        type("m");
        server()->changeElsewhere(github, {});
        sync();
        QVERIFY2(!shown("picker"), qPrintable(changes()->refusal(VaultChanges::Organise, github) + message() + picker()->heading()));
        QVERIFY(browser()->refused() && message().contains("no longer"));
    }

    void favourites() {
        openDemo();
        const bool before = onServer(vpn)["favorite"].toBool();
        select(vpn);
        type("s");
        QCOMPARE(text("doing"), QString("Saving…"));
        done();
        QCOMPARE(onServer(vpn)["favorite"].toBool(), !before);
        QCOMPARE(browser()->item()->id(), vpn);
        type("s");
        done();
        QCOMPARE(onServer(vpn)["favorite"].toBool(), before);
        // In the favourites it goes, and the cursor to a neighbour.
        place("favourites");
        select(github);
        const QStringList keys = browser()->items()->keys();
        const int row = int(keys.indexOf(github));
        type("s");
        done();
        QVERIFY(browser()->items()->rowOf(github) < 0);
        QCOMPARE(browser()->item()->id(), keys.value(row + 1, keys.value(row - 1)));
    }

    void undoTrash() {
        openDemo();
        const QStringList keys = browser()->items()->keys();
        const int row = int(keys.indexOf(github));
        select(github);
        type("dd");
        done();
        QVERIFY(!onServer(github)["deletedDate"].isNull());
        QVERIFY(browser()->items()->rowOf(github) < 0);
        QCOMPARE(browser()->item()->id(), keys[row + 1]);
        QVERIFY(message().contains("u brings it back"));
        QVERIFY(log().toUpper().contains("OUT OF THE AIRLOCK: GITHUB"));
        type("u");
        done();
        QVERIFY(onServer(github)["deletedDate"].isNull());
        QCOMPARE(browser()->item()->id(), github);
        QVERIFY(log().toUpper().contains("BACK FROM THE DEAD: GITHUB"));
        type("u");
        done();
        QVERIFY(browser()->refused() && message().contains("nothing to undo"));

        // Only the last one, and never an earlier while that is on its way.
        select(vpn);
        type("dd");
        done();
        m_demo->setDelay(20);
        select(looseEnd);
        type("ddu");
        QVERIFY(browser()->refused());
        done();
        QVERIFY(!onServer(vpn)["deletedDate"].isNull() && !onServer(looseEnd)["deletedDate"].isNull());
        type("u");
        done();
        QVERIFY(!onServer(vpn)["deletedDate"].isNull() && onServer(looseEnd)["deletedDate"].isNull());
    }

    void inTheTrash() {
        openDemo();
        // Not outside of it.
        select(github);
        for (const char *keys : {"r", "D"}) {
            type(keys);
            done();
            QVERIFY2(!shown("questionPanel") && browser()->vault()->item(github), keys);
        }
        select(github);
        type("dd");
        done();
        place("trash");
        browser()->goTo(ListKeys::Items);
        select(github);
        type("dd");
        QVERIFY(browser()->refused() && message().contains("in the trash already"));
        type("i");
        done();
        QVERIFY(!editor()->isOpen() && browser()->refused());
        type("r");
        done();
        QVERIFY(onServer(github)["deletedDate"].isNull());

        select(gone);
        const QString name = browser()->vault()->item(gone)->name();
        type("D");
        QVERIFY(shown("questionPanel"));
        QVERIFY(anywhere("“" + name + "”"));
        press(Qt::Key_Return); // keeps it
        done();
        QVERIFY(!onServer(gone).isEmpty());
        type("D");
        answer("Delete for ever");
        QVERIFY(onServer(gone).isEmpty());
        QCOMPARE(message(), QString("Deleted for ever."));
        type("u");
        QVERIFY(browser()->refused());
    }

    // A question acts on what it named, or not at all.
    void deleteForeverKeepsItsItem() {
        openDemo();
        select(github);
        type("dd");
        done();
        place("trash");
        browser()->goTo(ListKeys::Items);
        select(gone);
        type("D");
        QVERIFY(shown("questionPanel"));
        server()->changeElsewhere(gone, {{"deletedDate", QJsonValue()}}); // restored elsewhere
        sync();
        answer("Delete for ever");
        QVERIFY(browser()->refused());
        QVERIFY(!onServer(gone).isEmpty() && !onServer(github).isEmpty());
    }

    void passwordBeforeDeleting() {
        openDemo();
        select(guarded);
        type("dd");
        QVERIFY(browser()->asking());
        press(Qt::Key_Escape);
        done();
        QVERIFY(onServer(guarded)["deletedDate"].isNull());
        type("dd");
        enter("invented");
        QVERIFY(!onServer(guarded)["deletedDate"].isNull());
        place("trash");
        browser()->goTo(ListKeys::Items);
        select(gone);
        select(guarded);
        type("D");
        QVERIFY(browser()->asking() && !shown("questionPanel"));
        enter("invented");
        QVERIFY(!browser()->asking() && shown("questionPanel"));
        answer("Delete for ever");
        QVERIFY(onServer(guarded).isEmpty());
    }

    void saysWhyNot() {
        openDemo();
        for (const char *keys : {"m", "s", "dd", "i"}) {
            select(shared);
            type(keys);
            done();
            QVERIFY2(browser()->refused() && message().contains("organisation"), qPrintable(keys + message()));
            QVERIFY(browser()->idle());
        }
        select(sshKey);
        type("i");
        QVERIFY(browser()->refused() && message().contains("SSH"));
        browser()->clickPlace(browser()->places()->rowOf("all"));
        for (const char *keys : {"O", "cw", "dd"}) {
            type(keys);
            QVERIFY2(browser()->refused() && message().contains("works on folders"), keys);
        }
        type("m");
        QVERIFY(browser()->refused() && message().contains("works on items"));
    }

    void nothingIsBegunTwice() {
        openDemo();
        m_demo->setDelay(20);
        select(github);
        type("dddd"); // held too long: the next item must not go as well
        done();
        int trashed = 0;
        for (const QString &one : {github, vpn, looseEnd, taxes, guarded})
            trashed += !onServer(one)["deletedDate"].isNull();
        QVERIFY(!onServer(github)["deletedDate"].isNull());
        QCOMPARE(trashed, 1);
        type("ss");
        done();
        QVERIFY(browser()->idle());
    }

    // Folders

    void newFolderPlaces() {
        openDemo();
        browser()->goTo(ListKeys::Sidebar);
        browser()->clickPlace(browser()->places()->rowOf("folder:" + servers));
        type("o");
        QVERIFY(shown("namePanel"));
        QCOMPARE(nameTyped(), QString("Work/"));
        press(Qt::Key_Escape);
        browser()->clickPlace(browser()->places()->rowOf("folder:" + work));
        type("O");
        QCOMPARE(nameTyped(), QString("Work/"));
        press(Qt::Key_Escape);
        type("o");
        QCOMPARE(nameTyped(), QString());
        press(Qt::Key_Return); // no name, no folder
        done();
        QVERIFY(shown("namePanel") && !text("nameProblem").isEmpty());
        press(Qt::Key_Escape);

        type("O");
        enter("Printers");
        QVERIFY(!shown("namePanel"));
        QVERIFY(namesOnServer("folders").contains("Work/Printers"));
        QCOMPARE(browser()->openPlace(), "folder:" + madeFolder("Work/Printers"));
        QVERIFY(browser()->pane() == ListKeys::Sidebar && item("placesPane")->hasActiveFocus());
        QVERIFY(log().toUpper().contains("NEW SECTOR CHARTED"));
        type("o"); // the same name again
        enter("Work/Printers");
        type("\x1b");
        press(Qt::Key_Escape);
        QCOMPARE(namesOnServer("folders").count("Work/Printers"), 1);

        browser()->clickPlace(browser()->places()->rowOf("trash"));
        type("o");
        QCOMPARE(nameTyped(), QString());
        press(Qt::Key_Escape);
    }

    void renameTakesSubfoldersAlong() {
        openDemo();
        browser()->clickPlace(browser()->places()->rowOf("folder:" + work));
        type("cw");
        QVERIFY(shown("namePanel"));
        QCOMPARE(nameTyped(), QString("Work"));
        QVERIFY(anywhere("subfolders are renamed"));
        enter("Job"); // over the selection
        const QStringList names = namesOnServer("folders");
        for (const char *name : {"Job", "Job/Servers", "Job/Servers/Staging", "Job/Clients"})
            QVERIFY2(names.contains(name), name);
        QVERIFY(names.filter("Work").isEmpty());
        QCOMPARE(browser()->openPlace(), "folder:" + work);
        QVERIFY(log().toUpper().contains("SECTOR NOW GOES BY: JOB"));

        browser()->clickPlace(browser()->places()->rowOf("folder:" + servers));
        type("cw");
        QCOMPARE(nameTyped(), QString("Job/Servers"));
        enter("Machines"); // only the last part was selected
        QVERIFY(namesOnServer("folders").contains("Job/Machines"));
        QVERIFY(namesOnServer("folders").contains("Job/Machines/Staging"));
    }

    void stoppedRenameGoesOn() {
        serve(Fake::items());
        openVault();
        browser()->clickPlace(browser()->places()->rowOf("folder:f-work"));
        type("cw");
        api().reply("PUT /object/folder/f-work", {ApiReply::Ok, Fake::folder("f-work", "Job"), {}});
        api().reply("PUT /object/folder/f-servers", {ApiReply::Refused, {}, {}});
        api().reply("PUT /object/folder/f-servers", {ApiReply::Ok, Fake::folder("f-servers", "Job/Servers"), {}});
        type("Job");
        press(Qt::Key_Return);
        settle();
        QVERIFY(!shown("namePanel") && shown("questionPanel"));
        QVERIFY(anywhere("Work/Servers"));
        QCOMPARE(writes().size(), 2);
        serve(Fake::items(), {Fake::folder("f-work", "Job"), Fake::folder("f-servers", "Work/Servers"), Fake::folder("f-home", "Home")});
        type("G");
        press(Qt::Key_Return);
        QTRY_COMPARE(writes().size(), 3);
        settle();
        QVERIFY(!shown("questionPanel"));
        QVERIFY2(writes().size() == 3, qPrintable(message() + browser()->questions()->text()));
        QCOMPARE(message(), QString("Folder renamed."));
    }

    void folderDeleteKeepsItems() {
        openDemo();
        browser()->clickPlace(browser()->places()->rowOf("folder:" + work));
        const QStringList places = browser()->places()->keys();
        type("dd");
        QVERIFY(shown("questionPanel"));
        press(Qt::Key_Return); // keeps it
        done();
        QVERIFY(namesOnServer("folders").contains("Work"));
        type("dd");
        answer("Delete the folder");
        const QStringList names = namesOnServer("folders");
        QVERIFY(!names.contains("Work") && names.contains("Work/Servers"));
        QVERIFY(!onServer(github).isEmpty() && onServer(github)["deletedDate"].isNull());
        QCOMPARE(folderOf(github), QString());
        QCOMPARE(browser()->openPlace(), places[places.indexOf("folder:" + work) + 1]);
        QCOMPARE(browser()->pane(), int(ListKeys::Sidebar));
    }

    void subfoldersAreMentioned() {
        openDemo();
        browser()->clickPlace(browser()->places()->rowOf("folder:" + work));
        type("dd");
        QVERIFY(anywhere("Work/Clients") && anywhere("Work/Servers, Work/Servers/Staging"));
        QVERIFY(anywhere("The items in it stay"));
        press(Qt::Key_Escape);
        browser()->clickPlace(browser()->places()->rowOf("folder:" + home));
        type("dd");
        QVERIFY(!anywhere("Its subfolders stay"));
    }

    // The rest

    void emptyListsSayHowToAdd() {
        openDemo();
        browser()->clickPlace(browser()->places()->rowOf("folder:" + home));
        type("O");
        enter("Attic");
        QVERIFY2(text("itemsNote").contains("Press l and then o"), qPrintable(text("itemsNote")));
        type("l");
        QVERIFY2(text("itemsNote").contains("Press o to add"), qPrintable(text("itemsNote")));
        type("o");
        done();
        QVERIFY(shown("choicePanel"));
        press(Qt::Key_Escape);
        m_settings->setEditingEnabled(false);
        QVERIFY(text("itemsNote").contains("g,"));
    }

    void failuresStayInSight() {
        serve(Fake::items());
        openVault();
        api().reply("GET /object/item/alpha", {ApiReply::Ok, Fake::items()[0], {}});
        for (const auto &one : Fake::items())
            if (one.toObject()["id"] == "alpha")
                api().reply("GET /object/item/alpha", {ApiReply::Ok, one, {}});
        api().reply("PUT /object/item/alpha", {ApiReply::Refused, {}, {}});
        select("alpha");
        type("s");
        settle();
        QVERIFY(browser()->refused());
        QVERIFY(!browser()->problem().isEmpty());
        QVERIFY(!log().toUpper().contains("ALPHA BEAMED"));
        type("j");
        QVERIFY(!browser()->problem().isEmpty()); // still
        press(Qt::Key_Escape);
        QVERIFY(browser()->problem().isEmpty());
    }

    void lockingClosesEverything() {
        openDemo();
        const auto locked = [&](const QStringList &secrets) {
            m_backend->lock();
            QTest::qWait(30);
            for (const char *panel : {"picker", "namePanel", "questionPanel", "settingsPanel"})
                QVERIFY2(!shown(panel), panel);
            for (const QString &one : secrets)
                QVERIFY2(!anywhere(one), qPrintable(one));
            unlockDemo();
            QVERIFY(browser()->idle());
        };
        select(github);
        type("m");
        type("Secret plan");
        locked({"Secret plan", "GitHub", "Personal"});
        browser()->clickPlace(browser()->places()->rowOf("folder:" + work));
        type("cw");
        type("Secret plan");
        locked({"Secret plan", "Work/Servers"});
        browser()->clickPlace(browser()->places()->rowOf("folder:" + work));
        type("dd");
        locked({"Work/Servers", "“Work”"});

        // While it runs: what comes later does nothing here.
        m_demo->setDelay(20);
        select(github);
        type("m");
        type("Late place");
        press(Qt::Key_Return);
        locked({"Late place"});
        QCOMPARE(folderOf(github), work);
        select(vpn);
        type("dd");
        m_backend->lock();
        QTest::qWait(60);
        QVERIFY(!anywhere("airlock") && message().isEmpty());
        unlockDemo();
        type("u");
        QVERIFY(browser()->refused());
    }

    // Late answers move no cursor that somebody has moved since

    void lateUndoLeavesTheCursor() {
        openDemo();
        select(github);
        type("dd");
        done();
        m_demo->setDelay(30);
        select(vpn);
        type("u");
        type("k");
        const QString here = browser()->item()->id();
        QVERIFY(here != github && here != vpn);
        type("d");
        done();
        QCOMPARE(browser()->item()->id(), here);
        type("d"); // of the item that the first d was typed on
        done();
        QVERIFY(onServer(github)["deletedDate"].isNull());
        QVERIFY(!onServer(here)["deletedDate"].isNull());
    }

    void lateUndoLeavesQuestionsAlone() {
        openDemo();
        select(github);
        type("dd");
        done();
        m_demo->setDelay(30);
        type("u");
        select(guarded);
        type("dd");
        QVERIFY(browser()->asking());
        done();
        QVERIFY(browser()->asking());
        QCOMPARE(browser()->item()->id(), guarded);
        press(Qt::Key_Escape);
    }

    void lateRenameLeavesTheCursor() {
        openDemo();
        browser()->clickPlace(browser()->places()->rowOf("folder:" + work));
        m_demo->setDelay(30);
        type("cw");
        type("Job");
        press(Qt::Key_Return);
        press(Qt::Key_Escape);
        type("lj");
        const QString here = browser()->item()->id();
        QVERIFY(browser()->itemRow() == 1);
        type("d");
        done();
        QCOMPARE(browser()->item()->id(), here);
        QCOMPARE(browser()->pane(), int(ListKeys::Items));
        // And without a key since, the open item stays selected all the same.
        m_demo->setDelay(1);
        press(Qt::Key_Escape);
        browser()->goTo(ListKeys::Sidebar);
        type("cw");
        enter("Work");
        QCOMPARE(browser()->item()->id(), here);
        QCOMPARE(browser()->openPlace(), "folder:" + work);
    }

    void lateFolderLeavesTheCursor() {
        openDemo();
        browser()->clickPlace(browser()->places()->rowOf("folder:" + work));
        m_demo->setDelay(30);
        type("O");
        type("New");
        press(Qt::Key_Return);
        press(Qt::Key_Escape);
        type("lj");
        const QString here = browser()->item()->id();
        done();
        QCOMPARE(browser()->item()->id(), here);
        QCOMPARE(browser()->openPlace(), "folder:" + work);
    }

    // A sync that takes the item away leaves no half command for the next one.
    void goneItemEndsTheCommand() {
        openDemo();
        select(github);
        server()->changeElsewhere(github, {});
        type("d");
        sync();
        const QString next = browser()->item()->id();
        QVERIFY(next != github && !next.isEmpty());
        QCOMPARE(browser()->pending(), QString());
        type("d");
        done();
        QVERIFY(onServer(next)["deletedDate"].isNull());
    }

    void pickerWaitsWhenItsFolderIsGone() {
        openDemo();
        const auto dropFolder = [&](const QString &folder) {
            server()->call("DELETE", "/object/folder/" + folder.toLatin1(), std::nullopt, [](const ApiReply &) {});
            sync();
        };
        for (const char *filter : {"", "schoo"}) {
            const QString doomed = *filter ? id("09") : personal;
            select(github);
            type("m");
            type(filter);
            for (int i = 0; i < 30 && choices().value(picker()->row()) != doomed; ++i)
                press(i < 15 ? Qt::Key_Up : Qt::Key_Down);
            QCOMPARE(choices().value(picker()->row()), doomed);
            dropFolder(doomed);
            QVERIFY(shown("picker"));
            QCOMPARE(picker()->row(), -1);
            QVERIFY(text("pickerProblem").contains("no longer"));
            press(Qt::Key_Return); // chooses nothing
            done();
            QVERIFY(shown("picker"));
            QCOMPARE(folderOf(github), work);
            press(Qt::Key_Down);
            QCOMPARE(picker()->row(), 0);
            press(Qt::Key_Escape);
        }
    }

    void failedCreateIsSaidAfterEsc() {
        serve(Fake::items());
        openVault();
        select("alpha");
        type("m");
        type("Fresh");
        api().reply("POST /object/folder", {ApiReply::Refused, {}, {}});
        api().hold = true;
        press(Qt::Key_Return);
        press(Qt::Key_Escape);
        QVERIFY(!shown("picker"));
        api().release();
        settle();
        QVERIFY(browser()->refused() && !message().isEmpty());
        QVERIFY(!browser()->problem().isEmpty());
    }

    void turningEditingOffStopsARename() {
        openDemo();
        browser()->clickPlace(browser()->places()->rowOf("folder:" + work));
        m_demo->setDelay(30);
        type("cw");
        type("Job");
        press(Qt::Key_Return);
        QTRY_COMPARE(browser()->vault()->folderName(work), QString("Job"));
        m_settings->setEditingEnabled(false);
        done();
        const QStringList names = namesOnServer("folders");
        QVERIFY(names.contains("Job") && names.contains("Work/Servers/Staging"));
        QVERIFY(shown("questionPanel"));
        QVERIFY(anywhere("Editing is off") && anywhere("Not renamed: "));
    }

    // The window waits for a change that runs, and closes after it.
    void closingWaits() {
        openDemo();
        m_demo->setDelay(20);
        select(github);
        type("dd");
        QVERIFY(!browser()->mayClose());
        QSignalSpy closable(browser(), &Browser::closable);
        done();
        QTest::qWait(10);
        QCOMPARE(closable.size(), 1);
        QVERIFY(browser()->mayClose());
    }
};

QTEST_MAIN(OrganisingTests)
#include "tst_organising.moc"
