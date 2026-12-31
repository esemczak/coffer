#include <QInputMethodEvent>

#include "lockfixture.h"

// An unsaved draft over a lock, in the real window with real keys: it comes
// back whole.
class LockingTests : public LockFixture {
    Q_OBJECT

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }
    void init() { startEditing(); }
    void cleanup() { stopEditing(); }

    void draftSurvivesLock_data() {
        QTest::addColumn<QString>("what");
        for (const char *what : {"a changed edit", "a new item", "a custom field", "the notes", "an item with re-prompt",
                                 "while inserting", "on a row without a text", "a one-time code secret"})
            QTest::newRow(what) << what;
    }

    void draftSurvivesLock() {
        QFETCH(QString, what);
        openDemo();
        QString id = github, row, value;
        int at = -1; // the cursor's place, if there is a text
        if (what == "a changed edit") {
            edit(id);
            put("login.password", "typed-pass");
            put(row = "login.username", value = "typed-user");
            type("03l");
            at = 3;
        } else if (what == "a new item") {
            newLogin("Typed name");
            id.clear();
            put("notes", "typed note");
            reach(row = "name");
            type("$");
            value = "Typed name";
            at = 9;
        } else if (what == "a custom field") {
            edit(id);
            put(row = "fields.1.value", value = "typed-team");
            type("0l");
            at = 1;
        } else if (what == "the notes") {
            edit(id = taxes);
            reach(row = "notes");
            type("ggOtyped line");
            press(Qt::Key_Escape);
            type("j0w");
            value = "typed line\nKeep the receipts.\nAll of them.";
            at = 11 + 5;
        } else if (what == "an item with re-prompt") {
            select(id = guarded);
            type("i");
            done();
            type("invented");
            press(Qt::Key_Return);
            done();
            QVERIFY(editor()->isOpen());
            put(row = "login.password", value = "typed-pass");
            type("0ll");
        } else if (what == "while inserting") {
            edit(id);
            put(row = "name", "typed-name");
            type("0llix");
            value = "tyxped-name";
            at = 3;
        } else if (what == "a one-time code secret") {
            edit(id);
            put(row = "login.totp", value = "TYPEDSEED");
            type("0ll");
        } else {
            edit(id);
            reach(row = "favorite");
            press(Qt::Key_Space);
            value = draft(row);
        }
        QCOMPARE(draft(row), value);
        const QJsonObject before = editor()->draft()->toJson();
        lock();
        QCOMPARE(text("keptNote"), QString("Unsaved changes are kept."));
        QVERIFY(shown("keptNote"));
        QTest::qWait(20);
        unlockByKeys();
        QVERIFY2(isBack(), qPrintable(message()));
        QVERIFY(!browser()->refused());
        QCOMPARE(text("formProblem"), QString()); // nothing in doubt
        QCOMPARE(editor()->draft()->toJson(), before);
        QCOMPARE(editor()->draft()->isNew(), id.isEmpty());
        QCOMPARE(editor()->current(), row);
        QVERIFY(shown("editForm"));
        if (id == github)
            QCOMPARE(browser()->item()->id(), id);
        if (what == "a changed edit")
            QCOMPARE(drawn("login.password"), dots);
        const bool secret = at < 0 && what != "on a row without a text";
        if (secret) { // hidden again, and with its place still known
            QVERIFY(!editor()->typing() && !editor()->revealed());
            QCOMPARE(drawn(row), dots);
            QVERIFY(!anywhere(value));
            press(Qt::Key_Return);
            QTest::qWait(5);
            at = 2;
        }
        if (at >= 0) {
            QVERIFY(field()->hasActiveFocus());
            QCOMPARE(field()->text(), value);
            QCOMPARE(field()->mode(), QString("normal"));
            QCOMPARE(field()->cursorStart(), at);
            type("rZ"); // it is no picture
            value[at] = 'Z';
            QCOMPARE(draft(row), value);
        }
        command(":w");
        QVERIFY2(!editor()->dirty(), qPrintable(text("formProblem")));
        const QJsonObject saved = editor()->draft()->toJson();
        QCOMPARE(onServer(saved["id"].toString()), saved);
        QVERIFY(id.isEmpty() || saved["id"] == id);
    }

    void unchangedFormIsClosed() {
        openDemo();
        edit(github);
        lock();
        QVERIFY(!browser()->sealed()->waiting() && !shown("keptNote"));
        unlockByKeys();
        QVERIFY(!editor()->busy());
        newLogin("x");
        type("dd"); // empty again
        QVERIFY(!editor()->dirty());
        lock();
        QVERIFY(!browser()->sealed()->waiting() && !shown("keptNote"));
    }

    // What the form knows beyond the draft: a value that was hidden once stays
    // so, and rows still know which of the item's own they are.
    void formRemembersItsRows() {
        openDemo();
        edit(github);
        reach("fields.0.type");
        type("h"); // the recovery code, as plain text
        reach("login.uris.0.uri");
        type("yyccone.example");
        press(Qt::Key_Escape);
        reach("add:login.uris");
        press(Qt::Key_Return);
        lock();
        server()->changeElsewhere(github, {{"notes", "their notes"}});
        unlockByKeys();
        QVERIFY(isBack());
        const QString code = draft("fields.0.value");
        QVERIFY(!code.isEmpty());
        QCOMPARE(draft("fields.0.type"), QString("0"));
        QCOMPARE(drawn("fields.0.value"), dots);
        QVERIFY(!anywhere(code));
        QVERIFY(draft("notes") != "their notes"); // it was not read anew
        reach("login.uris.0.match");
        type("dd");
        command(":w"); // the empty website is left out, and theirs merged
        QVERIFY2(!editor()->dirty() && !shown("conflict"), qPrintable(text("formProblem")));
        const QJsonObject now = onServer(github);
        QCOMPARE(now["notes"].toString(), QString("their notes"));
        QCOMPARE(now["fields"].toArray()[0].toObject()["type"].toInt(), 0);
        for (const QJsonValue &site : now["login"].toObject()["uris"].toArray())
            QVERIFY(!site["uri"].toString().isEmpty() && site["uri"] != "one.example");
    }

    // The lock comes while a second conflict is asked about, and the form was
    // merged with the first: its rows are others than when the save began.
    void lockAfterAMerge() {
        openDemo();
        edit(github);
        reach("add:login.uris");
        press(Qt::Key_Return);
        put("name", "Mine");
        const QJsonArray fields{QJsonObject{{"name", "Plain"}, {"value", "their-plain"}, {"type", 0}},
                                QJsonObject{{"name", "Recovery"}, {"value", "their-hidden"}, {"type", 1}},
                                QJsonObject{{"name", "Third"}, {"value", "their-third"}, {"type", 0}}};
        QJsonObject theirs = signedIn("their-user", "their-pass"); // without a website
        theirs.insert("fields", fields);
        theirs.insert("name", "Theirs");
        server()->changeElsewhere(github, theirs);
        command(":w");
        QVERIFY(shown("conflict"));
        server()->changeElsewhere(github, {{"name", "Theirs again"}});
        click("keepMine");
        done();
        QVERIFY(shown("conflict"));
        lock();
        unlockByKeys();
        QVERIFY(isBack());
        QCOMPARE(editor()->draft()->value("login.uris").toInt(), 1); // the empty one
        for (const char *row : {"fields.0.value", "fields.1.value", "fields.2.value"})
            QCOMPARE(drawn(row), dots); // which was hidden before is not known
        command(":w");
        click("keepMine");
        done();
        QVERIFY2(!editor()->dirty(), qPrintable(text("formProblem")));
        const QJsonObject now = onServer(github);
        QCOMPARE(now["name"].toString(), QString("Mine"));
        QCOMPARE(now["fields"].toArray(), fields);
        QCOMPARE(now["login"].toObject()["uris"].toArray(), QJsonArray());
    }

    void whatIsBeingComposedIsKept() {
        openDemo();
        edit(github);
        reach("name");
        type("cc");
        QInputMethodEvent event("zqhalf", {});
        QCoreApplication::sendEvent(field(), &event);
        QVERIFY(field()->composing());
        lock();
        QVERIFY(!readable("zqhalf"));
        unlockByKeys();
        QVERIFY(isBack());
        QCOMPARE(draft("name"), QString("zqhalf"));
    }

    // The draft is back as it was before the question, and in doubt if it was.
    void lockDuringAQuestion() {
        openDemo();
        edit(github);
        put("login.username", "mine-user");
        server()->changeElsewhere(github, signedIn("their-user", "their-pass"));
        command(":w");
        QVERIFY(shown("conflict"));
        type("l");
        lock();
        QVERIFY(!readable("mine-user") && !readable("their-user"));
        unlockByKeys();
        QVERIFY(isBack() && !shown("conflict"));
        QCOMPARE(draft("login.username"), QString("mine-user"));
        command(":w");
        QVERIFY(shown("conflict")); // asked again from the beginning
        press(Qt::Key_Escape);
        command(":q!");

        newLogin("Brand new");
        server()->loseNextAnswer();
        command(":w");
        QVERIFY(shown("questionPanel"));
        lock();
        unlockByKeys();
        QVERIFY(isBack() && !shown("questionPanel"));
        QVERIFY(text("formProblem").contains("may or may not"));
        lock(); // and still so after another
        unlockByKeys();
        QVERIFY(text("formProblem").contains("may or may not"));
        command(":w");
        answer("It is this one");
        QCOMPARE(namesOnServer("items").filter("Brand new").size(), 1);
    }

    void lockDuringTheQuestionBeforeLeaving() {
        openDemo();
        edit(github);
        put("name", "Typed name");
        command(":q");
        QVERIFY(shown("choicePanel"));
        lock();
        unlockByKeys();
        QVERIFY(isBack() && !shown("choicePanel"));
        reach("generate");
        press(Qt::Key_Return);
        done();
        QVERIFY(shown("generatorPanel"));
        type("gr");
        const QString made = editor()->generator()->drawn();
        QVERIFY(made.size() > 4);
        lock();
        QVERIFY(!readable(made));
        unlockByKeys();
        QVERIFY(isBack() && !shown("generatorPanel"));
        QCOMPARE(editor()->current(), QString("generate"));
    }

    void twoLocksInARow() {
        openDemo();
        edit(github);
        put("name", "Typed name");
        lock();
        {
            // Before it was back.
            Holding holding(browser()->sealed());
            enter("invented");
            QTRY_VERIFY(browser()->items()->rowCount() > 0 && !browser()->syncing());
            QVERIFY(!editor()->isOpen());
            // Nothing may come under the form meanwhile, and no key ends up in it.
            for (const char *keys : {"i", "o", "/", "dd", "?", "g,"}) {
                type(keys);
                QVERIFY2(!editor()->busy() && !browser()->searching() && !browser()->helping(), keys);
                QVERIFY2(browser()->idle() && message().contains("coming back"), keys);
            }
            browser()->newItem();
            browser()->editItem();
            QVERIFY(browser()->idle() && !editor()->busy());
            lock();
            QCOMPARE(text("keptNote"), QString("Unsaved changes are kept."));
        }
        unlockByKeys();
        QVERIFY(isBack());
        lock(); // at once, with nothing more changed
        unlockByKeys();
        QVERIFY(isBack());
        put("login.username", "typed-too");
        lock();
        press(Qt::Key_L, Qt::ControlModifier); // twice, with no unlock
        m_backend->lock();
        unlockByKeys();
        QVERIFY(isBack());
        QCOMPARE(draft("name"), QString("Typed name"));
        QCOMPARE(draft("login.username"), QString("typed-too"));
        command(":w");
        QCOMPARE(onServer(github)["name"].toString(), QString("Typed name"));
        lock();
        QVERIFY(!shown("keptNote"));
    }

    void idleAndSleepToo_data() {
        QTest::addColumn<QString>("reason");
        for (const char *reason : {"idle", "sleep", "screen"})
            QTest::newRow(reason) << reason;
    }

    void idleAndSleepToo() {
        QFETCH(QString, reason);
        openDemo();
        edit(github);
        put("name", "Typed name");
        emit m_signals->shouldLock(reason);
        QCOMPARE(m_backend->session()->state(), Session::Locked);
        QVERIFY(browser()->sealed()->waiting());
        turn();
        QVERIFY2(!readable("Typed name"), qPrintable(m_owner));
        unlockByKeys();
        QVERIFY(isBack());
        QCOMPARE(draft("name"), QString("Typed name"));
    }

    void whatCannotBeSavedAnyMoreComesBack_data() {
        QTest::addColumn<QJsonObject>("change");
        QTest::addColumn<QString>("why");
        QTest::newRow("gone") << QJsonObject() << "no longer in the vault";
        QTest::newRow("in the trash") << QJsonObject{{"deletedDate", "2026-06-01T10:00:00.000Z"}} << "in the trash";
        QTest::newRow("shared") << QJsonObject{{"organizationId", "org"}} << "organisation";
    }

    void whatCannotBeSavedAnyMoreComesBack() {
        QFETCH(QJsonObject, change);
        QFETCH(QString, why);
        openDemo();
        edit(github);
        put("name", "Typed name");
        lock();
        server()->changeElsewhere(github, change);
        unlockByKeys();
        QVERIFY(isBack());
        QCOMPARE(draft("name"), QString("Typed name"));
        command(":w");
        QVERIFY2(text("formProblem").contains(why), qPrintable(text("formProblem")));
        QVERIFY(editor()->isOpen() && editor()->dirty());
    }

    void changedMeanwhileIsFoundByTheSave() {
        openDemo();
        edit(github);
        put("login.username", "mine-user");
        lock();
        server()->changeElsewhere(github, signedIn("their-user", "their-pass"));
        unlockByKeys();
        QCOMPARE(draft("login.username"), QString("mine-user"));
        command(":w");
        QVERIFY(shown("conflict"));
    }

    // Then saving reads the vault first, and the folder has its name again.
    void savesOnceTheVaultCanBeRead() {
        serve(Fake::items());
        openVault();
        select("alpha");
        type("i");
        settle();
        const QString folder = draft("folderId"), name = drawn("folderId");
        QVERIFY(!folder.isEmpty() && name != "Unknown");
        put("name", "Typed name");
        QJsonObject saved = editor()->draft()->toJson();
        saved["revisionDate"] = "2026-06-02T10:00:00.000Z";
        lock();
        settle();
        const ApiReply lost{ApiReply::Unknown, {}, {}};
        api().reply("GET /list/object/items", lost);
        unlock();
        QTRY_VERIFY(editor()->isOpen());
        settle();
        QCOMPARE(drawn("folderId"), QString("Unknown"));
        reach("folderId");
        for (const char *key : {"l", "h", "3l"}) { // from there no step leads anywhere
            type(key);
            QCOMPARE(draft("folderId"), folder);
            if (editor()->choices()->isOpen() || browser()->picker()->isOpen())
                press(Qt::Key_Escape);
            QVERIFY(editor()->isOpen());
        }
        command(":w");
        settle();
        QVERIFY2(text("formProblem").contains("could not be read, so nothing was saved"), qPrintable(text("formProblem")));
        QCOMPARE(writes(), QStringList());
        api().reply("GET /list/object/items", Fake::listOf(Fake::items()));
        api().reply("PUT /object/item/alpha", {ApiReply::Ok, saved, {}});
        command(":w");
        settle();
        QVERIFY2(!editor()->dirty(), qPrintable(text("formProblem")));
        QCOMPARE(writes(), QStringList{"PUT /object/item/alpha"});
        QCOMPARE(drawn("folderId"), name);
        QCOMPARE(draft("folderId"), folder);
        QCOMPARE(browser()->problem(), QString()); // it was read
        command(":q");
        QVERIFY(browser()->items()->rowCount() > 0);
    }

    // The mouse does nothing to the item either while a form is on its way.
    void clicksWaitForTheDraft() {
        openDemo();
        edit(github);
        put("name", "Typed name");
        lock();
        Holding holding(browser()->sealed());
        enter("invented");
        QTRY_VERIFY(browser()->items()->rowCount() > 0 && !browser()->syncing());
        QVERIFY(browser()->item()->item());
        const QString before = clip();
        const int pane = browser()->pane();
        const auto field = browser()->fieldRow();
        const QList<std::function<void()>> clicks{
            [this] { browser()->copyRow(1); }, [this] { browser()->openSite(1); }, [this] { browser()->openText(1); },
            [this] { browser()->clickField(1); }, [this] { browser()->toggleSecrets(); },
            [this] { browser()->clickItem(2); }, [this] { browser()->clickPlace(2); },
            [this] { browser()->startSearch(ListKeys::Items, false); }, [this] { browser()->openSettings(); },
            [this] { browser()->help(true); }};
        const QString item = browser()->item()->id();
        const bool secrets = browser()->item()->revealed();
        for (int i = 0; i < clicks.size(); ++i) {
            browser()->clicked();
            clicks[i]();
            const QByteArray which = QByteArray::number(i);
            QVERIFY2(message().contains("coming back"), which);
            QVERIFY2(clip() == before && m_opened.isEmpty(), which);
            QVERIFY2(browser()->pane() == pane && browser()->fieldRow() == field && browser()->idle(), which);
            QVERIFY2(browser()->item()->id() == item && browser()->item()->revealed() == secrets, which);
        }
        holding.release();
        QTRY_VERIFY(isBack());
        QCOMPARE(editor()->current(), QString("name"));
    }

    // The vault can't be read: the draft is back all the same.
    void comesBackWithoutTheVault() {
        serve(Fake::items());
        openVault();
        select("alpha");
        type("i");
        settle();
        put("name", "Typed name");
        lock();
        settle();
        api().reply("GET /list/object/items", {ApiReply::Unknown, {}, {}});
        api().reply("POST /sync", {ApiReply::Unknown, {}, {}});
        enter(Fake::masterPassword);
        QTRY_VERIFY(editor()->isOpen());
        settle();
        QCOMPARE(draft("name"), QString("Typed name"));
        QCOMPARE(writes(), QStringList());
    }
};

static const bool offscreen = qputenv("QT_QPA_PLATFORM", "offscreen");

QTEST_MAIN(LockingTests)
#include "tst_locking.moc"
