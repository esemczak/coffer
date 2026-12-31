#include "bwengine.h"
#include "editfixture.h"
#include "elsewhere.h"

// The whole window, by keys only, over the real `bw` and a server: what was
// done is looked at on another device. Run by tests/live/run-local. All
// invented. The tests share one login and go on from each other's vault.
class TestLiveWindow : public EditFixture {
    Q_OBJECT

    std::unique_ptr<BwEngine> m_bw;
    const QString number = Elsewhere::secret("4111111111111111"), diary = Elsewhere::secret("dear invented diary"),
                  cardCode = Elsewhere::secret("987654321987"); // longer than real ones, to be searched for
    QString m_bank; // the login most tests use

    Session *session() { return m_backend->session(); }
    // Until nothing is saved, read or synced any more.
    void quiet() {
        QTRY_VERIFY_WITH_TIMEOUT(!changes()->busy() && !browser()->syncing() && browser()->doing().isEmpty(), 60000);
        QTest::qWait(50);
    }
    void command(const QString &keys) {
        EditFixture::command(keys);
        quiet();
    }
    void answer(const QString &words) {
        EditFixture::answer(words);
        quiet();
    }
    void toAllItems() {
        press(Qt::Key_Escape);
        type("hhgg");
        QCOMPARE(browser()->openPlace(), "all");
        type("l");
        QCOMPARE(browser()->pane(), int(ListKeys::Items));
    }
    // The keyboard on this item in the list.
    void toItem(const QString &id) {
        toAllItems();
        type("gg");
        for (int i = 0; i < browser()->items()->rowCount() && browser()->item()->id() != id; ++i)
            type("j");
        QCOMPARE(browser()->item()->id(), id);
    }
    void toFolder(const QString &name) {
        type("hhgg");
        for (int i = 0; i < browser()->places()->rowCount() && browser()->heading().compare(name, Qt::CaseInsensitive); ++i)
            type("j");
        QCOMPARE(browser()->heading().toLower(), name.toLower());
    }
    void editItem(const QString &id) {
        toItem(id);
        type("i");
        QTRY_VERIFY2_WITH_TIMEOUT(editor()->isOpen(), qPrintable(message()), 30000);
        quiet();
    }
    void leaveForm() {
        type(":q");
        press(Qt::Key_Return);
        QTRY_VERIFY(!editor()->isOpen());
        quiet();
    }
    // Saves the form, which must lead to the questions about a conflict.
    void saveIntoConflict() {
        type(":w");
        press(Qt::Key_Return);
        QTRY_VERIFY2_WITH_TIMEOUT(browser()->conflict()->isOpen(), qPrintable(message() + editor()->problem()), 30000);
        QTRY_VERIFY(shown("conflict") && !item("conflict")->property("settling").toBool());
    }
    void answerConflict(Conflict::Answer answer) {
        type("gg" + QString(browser()->conflict()->count() + answer, 'j'));
        press(Qt::Key_Return);
        QTRY_VERIFY(!browser()->conflict()->isOpen());
        quiet();
    }
    // At once, with nothing left open.
    void lock() {
        press(Qt::Key_L, Qt::ControlModifier);
        QCOMPARE(session()->state(), Session::Locked);
        QVERIFY(!editor()->isOpen() && !browser()->questions()->isOpen() && !browser()->picker()->isOpen());
        QCOMPARE(browser()->items()->rowCount(), 0);
    }
    // By keys. Effects are off here: with them on, the first key after this
    // would only skip the opening.
    void unlock() {
        QTRY_VERIFY_WITH_TIMEOUT(!session()->exposed(), 10000);
        QTRY_VERIFY(item("masterPassword")->hasActiveFocus());
        type(Elsewhere::password);
        press(Qt::Key_Return);
        QTRY_COMPARE_WITH_TIMEOUT(session()->state(), Session::Unlocked, 30000);
        quiet();
    }
    void giveMasterPassword() {
        QTRY_VERIFY(browser()->asking());
        type(Elsewhere::password);
        press(Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(!browser()->asking(), 30000);
        quiet();
    }
    // Makes an item of this kind with `o`, and returns it as the server has it.
    const QJsonObject make(const QString &kind, const QList<std::pair<QString, QString>> &values) {
        toAllItems();
        type("o");
        answer(kind);
        for (const auto &[key, text] : values)
            put(key, text);
        command(":wq");
        [&] { QVERIFY2(!editor()->isOpen(), qPrintable(editor()->problem())); }();
        return Elsewhere::item(browser()->item()->id());
    }

private slots:
    void initTestCase() {
        start();
        m_settings->setServer(Elsewhere::server); // as if from an earlier login
        m_bw = std::make_unique<BwEngine>(Elsewhere::dataFolder());
        openWindow(m_bw.get());
        QTRY_COMPARE_WITH_TIMEOUT(session()->state(), Session::LoggedOut, 40000);
        QTRY_VERIFY(shown("email") && item("email")->hasActiveFocus());
        type(Elsewhere::email);
        press(Qt::Key_Return);
        type(Elsewhere::password);
        press(Qt::Key_Return);
        QTRY_VERIFY2_WITH_TIMEOUT(session()->state() == Session::Unlocked, qPrintable(session()->message()), 60000);
        quiet();
    }
    void init() { QVERIFY(session()->state() == Session::Unlocked); }
    void cleanup() {
        // What a failed test left open must not take the keys of the next.
        for (int i = 0; i < 5 && QTest::currentTestFailed() && !browser()->idle(); ++i) {
            press(Qt::Key_Escape);
            if (editor()->isOpen())
                command(":q!");
        }
    }
    void cleanupTestCase() {
        m_qml.reset();
        m_backend.reset();
        m_bw.reset();
        stop();
    }

    void editingIsOffAtFirst() {
        type("o");
        QVERIFY(!editor()->busy() && !browser()->names()->isOpen());
        QVERIFY2(message().contains("Editing is off"), qPrintable(message()));
        type("g,");
        QVERIFY(browser()->settingsBox()->isOpen());
        press(Qt::Key_Return);
        answer("Turn editing on");
        QVERIFY(m_settings->editingEnabled());
        press(Qt::Key_Escape);
        QVERIFY(!browser()->settingsBox()->isOpen());
    }

    void makesFolders() {
        type("hh");
        type("o");
        QVERIFY(browser()->names()->isOpen());
        QTest::qWait(50);
        command("Work");
        QVERIFY(!browser()->names()->isOpen());
        QCOMPARE(browser()->heading().toLower(), "work");
        type("O");
        QTest::qWait(50);
        command("Servers");
        QCOMPARE(Elsewhere::folders(), QStringList({"Work", "Work/Servers"}));
    }

    void makesALoginWithAPassword() {
        toFolder("Work");
        type("l");
        type("o");
        answer("Login");
        QVERIFY(editor()->isOpen());
        put("name", "My bank");
        put("login.username", "jo@example.com");

        auto *generator = editor()->generator();
        const QRegularExpression symbol("[^A-Za-z0-9]");
        reach("generate");
        press(Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(generator->ready(), 20000);
        type("gr");
        const QString all = generator->drawn();
        QCOMPARE(all.size(), 20);
        for (const char *kind : {"[A-Z]", "[a-z]", "[0-9]", "[^A-Za-z0-9]"})
            QVERIFY2(all.contains(QRegularExpression(kind)), kind);
        while (generator->row() < Generator::Symbols)
            type("j");
        press(Qt::Key_Space);
        QTRY_VERIFY_WITH_TIMEOUT(generator->ready() && generator->drawn() != all, 20000);
        const QString made = Elsewhere::secret(generator->drawn());
        QCOMPARE(made.size(), 20);
        QVERIFY(!made.contains(symbol));
        while (generator->row() < Generator::Use)
            type("j");
        press(Qt::Key_Return);
        QVERIFY(!generator->isOpen());

        command(":w");
        QVERIFY2(editor()->isOpen() && !editor()->dirty(), qPrintable(editor()->problem()));
        m_bank = browser()->item()->id();
        const QJsonObject there = Elsewhere::item(m_bank);
        QCOMPARE(there["name"].toString(), "My bank");
        QCOMPARE(there["login"]["username"].toString(), "jo@example.com");
        QCOMPARE(there["login"]["password"].toString(), made);
        QCOMPARE(browser()->vault()->folderName(there["folderId"].toString()), "Work");

        // On in the same form.
        reach("notes");
        type("iline one");
        press(Qt::Key_Return);
        type("line two");
        press(Qt::Key_Escape);
        press(Qt::Key_S, Qt::ControlModifier);
        quiet();
        QVERIFY(!editor()->dirty());
        leaveForm();
        QCOMPARE(Elsewhere::item(m_bank)["notes"].toString(), "line one\nline two");
    }

    void mergesAChangeOfAnotherField() {
        editItem(m_bank);
        QVERIFY(Elsewhere::changeLogin(m_bank, "username", "theirs"));
        put("name", "My bank, mine");
        command(":w");
        QVERIFY(!browser()->conflict()->isOpen());
        QVERIFY2(!editor()->dirty(), qPrintable(editor()->problem()));
        const QJsonObject there = Elsewhere::item(m_bank);
        QCOMPARE(there["name"].toString(), "My bank, mine");
        QCOMPARE(there["login"]["username"].toString(), "theirs");

        // On in the same form, which goes by the merged version now.
        QVERIFY(editor()->isOpen());
        QVERIFY(Elsewhere::changeLogin(m_bank, "username", "theirs, later"));
        put("login.username", "mine after the merge");
        saveIntoConflict();
        QCOMPARE(browser()->conflict()->count(), 1);
        QCOMPARE(Elsewhere::login(m_bank)["username"].toString(), "theirs, later");
        answerConflict(Conflict::KeepMine);
        QVERIFY2(!editor()->dirty(), qPrintable(editor()->problem()));
        leaveForm();
        QCOMPARE(Elsewhere::login(m_bank)["username"].toString(), "mine after the merge");
    }

    void asksAboutAChangeOfTheSameField() {
        editItem(m_bank);
        QVERIFY(Elsewhere::changeLogin(m_bank, "username", "theirs again"));
        put("login.username", "mine");
        saveIntoConflict();
        QCOMPARE(browser()->conflict()->count(), 1);
        QCOMPARE(Elsewhere::login(m_bank)["username"].toString(), "theirs again"); // nothing sent yet
        press(Qt::Key_Escape);
        QVERIFY(!browser()->conflict()->isOpen());
        QVERIFY(editor()->isOpen() && editor()->dirty());
        QTest::qWait(50);
        saveIntoConflict();
        answerConflict(Conflict::KeepMine);
        QVERIFY(!editor()->dirty());
        QCOMPARE(Elsewhere::login(m_bank)["username"].toString(), "mine");
        put("name", "My bank");
        command(":wq");
        QVERIFY(!editor()->isOpen());
        QCOMPARE(Elsewhere::item(m_bank)["name"].toString(), "My bank");
    }

    void takesTheirs() {
        editItem(m_bank);
        QVERIFY(Elsewhere::change(m_bank, [](QJsonObject &json) { json["notes"] = "theirs"; }));
        put("notes", "mine");
        saveIntoConflict();
        answerConflict(Conflict::TakeTheirs);
        QVERIFY(!editor()->dirty());
        QCOMPARE(draft("notes"), "theirs");
        leaveForm();
        QCOMPARE(Elsewhere::item(m_bank)["notes"].toString(), "theirs");
    }

    void marksMovesTrashesAndUndoes() {
        toItem(m_bank);
        type("s");
        quiet();
        QCOMPARE(Elsewhere::item(m_bank)["favorite"].toBool(), true);
        type("m");
        QTRY_VERIFY(browser()->picker()->isOpen() && shown("picker"));
        QTest::qWait(50);
        command("Money"); // there is none yet: the picker makes it
        QVERIFY(!browser()->picker()->isOpen());
        QVERIFY(Elsewhere::folders().contains("Money"));
        const QJsonObject before = Elsewhere::item(m_bank);
        QCOMPARE(browser()->vault()->folderName(before["folderId"].toString()), "Money");

        toItem(m_bank);
        type("dd");
        quiet();
        QVERIFY(!Elsewhere::item(m_bank)["deletedDate"].toString().isEmpty());
        QVERIFY(!browser()->items()->keys().contains(m_bank));
        type("u");
        quiet();
        QJsonObject after = Elsewhere::item(m_bank);
        for (QJsonObject json : {before, after})
            QVERIFY(json["deletedDate"].toString().isEmpty());
        after["revisionDate"] = before["revisionDate"];
        QCOMPARE(after, before);
        QVERIFY(browser()->items()->keys().contains(m_bank));
    }

    // "Old" must not be taken for "No folder", which has those letters in it.
    void movesToAFolderByItsName() {
        type("hhgg");
        type("o");
        QTest::qWait(50);
        command("Old");
        toItem(m_bank);
        type("m");
        QTRY_VERIFY(browser()->picker()->isOpen() && shown("picker"));
        QTest::qWait(50);
        command("old");
        QCOMPARE(message(), "Moved to Old.");
        QCOMPARE(browser()->vault()->folderName(Elsewhere::item(m_bank)["folderId"].toString()), "Old");
    }

    void renamesAFolderWithItsSubfolder() {
        toFolder("Work");
        type("cw");
        QVERIFY(browser()->names()->isOpen());
        QTest::qWait(50);
        command("Job");
        QCOMPARE(Elsewhere::folders().filter("Work"), QStringList());
        QCOMPARE(Elsewhere::folders().filter("Job"), QStringList({"Job", "Job/Servers"}));
        toFolder("Job");
        type("dd");
        QVERIFY(browser()->questions()->isOpen());
        QTest::qWait(50);
        press(Qt::Key_Escape);
        QVERIFY(Elsewhere::folders().contains("Job"));
        type("dd");
        answer("Delete the folder");
        QCOMPARE(Elsewhere::folders().filter("Job"), QStringList{"Job/Servers"});
    }

    void makesTheOtherTypes() {
        const QJsonObject note = make("Secure note", {{"name", "A note"}, {"notes", diary}});
        QCOMPARE(note["type"].toInt(), 2);
        QCOMPARE(note["notes"].toString(), diary);
        const QJsonObject card = make("Card", {{"name", "A card"}, {"card.cardholderName", "Jo Example"}, {"card.number", number},
                                               {"card.expMonth", "7"}, {"card.expYear", "2033"}, {"card.code", cardCode}});
        QCOMPARE(card["type"].toInt(), 3);
        QCOMPARE(card["card"]["number"].toString(), number);
        QCOMPARE(card["card"]["expMonth"].toString(), "7");
        QCOMPARE(card["card"]["code"].toString(), cardCode);
        const QJsonObject identity = make("Identity", {{"name", "Me"}, {"identity.firstName", "Jo"},
                                                       {"identity.lastName", "Example"}, {"identity.email", "jo@example.com"}});
        QCOMPARE(identity["type"].toInt(), 4);
        QCOMPARE(identity["identity"]["lastName"].toString(), "Example");
        QCOMPARE(identity["identity"]["email"].toString(), "jo@example.com");
    }

    // Turned on elsewhere while the item is in the form.
    void asksForTheMasterPassword() {
        const QString me = make("Identity", {{"name", "Guarded"}, {"identity.firstName", "Jo"}})["id"].toString();
        editItem(me);
        QVERIFY(Elsewhere::change(me, [](QJsonObject &json) { json["reprompt"] = 1; }));
        put("identity.firstName", "Joanna");
        type(":w");
        press(Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(browser()->asking(), 30000);
        QCOMPARE(Elsewhere::item(me)["identity"]["firstName"].toString(), "Jo"); // nothing saved before it
        giveMasterPassword();
        QVERIFY2(!editor()->dirty(), qPrintable(editor()->problem()));
        leaveForm();
        const QJsonObject there = Elsewhere::item(me);
        QCOMPARE(there["identity"]["firstName"].toString(), "Joanna");
        QCOMPARE(there["reprompt"].toInt(), 1);

        // It was given for this item while it stays open; coming back asks again.
        toItem(m_bank);
        toItem(me);
        type("dd");
        QTRY_VERIFY(browser()->asking());
        QVERIFY(Elsewhere::item(me)["deletedDate"].toString().isEmpty());
        giveMasterPassword();
        QVERIFY(!Elsewhere::item(me)["deletedDate"].toString().isEmpty());

        type("hhG");
        QCOMPARE(browser()->openPlace(), "trash");
        type("lgg");
        QCOMPARE(browser()->item()->id(), me);
        type("D");
        giveMasterPassword();
        answer("Delete for ever");
        QVERIFY(!browser()->vault()->item(me));
        QVERIFY(Elsewhere::item(me).isEmpty());
    }

    void keepsTheFormWhileTheServerIsAway() {
        editItem(m_bank);
        put("name", "My bank, later");
        Elsewhere::stopServer();
        command(":w");
        const bool kept = editor()->isOpen() && editor()->dirty();
        const QString problem = editor()->problem();
        Elsewhere::startServer();
        QVERIFY(kept);
        QVERIFY(!problem.isEmpty());
        QCOMPARE(Elsewhere::item(m_bank)["name"].toString(), "My bank");
        command(":w");
        QVERIFY2(!editor()->dirty(), qPrintable(editor()->problem()));
        leaveForm();
        QCOMPARE(Elsewhere::item(m_bank)["name"].toString(), "My bank, later");
    }

    void archivedItemsHaveAPlaceOfTheirOwn() {
        QVERIFY(!browser()->places()->keys().contains("archive"));
        QVERIFY(Elsewhere::bw("POST", "/archive/item/" + m_bank)["ok"].toBool());
        toAllItems();
        type("gs");
        quiet();
        QVERIFY(!browser()->items()->keys().contains(m_bank));
        QVERIFY(browser()->places()->keys().contains("archive"));
        type("hhgg");
        for (int i = 0; i < browser()->places()->rowCount() && browser()->openPlace() != "archive"; ++i)
            type("j");
        QCOMPARE(browser()->items()->keys(), QStringList{m_bank});
        type("l");
        type("i");
        quiet();
        QVERIFY(!editor()->isOpen());
        QVERIFY(!message().isEmpty());
        QVERIFY(Elsewhere::bw("POST", "/restore/item/" + m_bank)["ok"].toBool());
        type("gs");
        quiet();
        QVERIFY(!browser()->places()->keys().contains("archive"));
        toItem(m_bank);
    }

    void noPortIsOpen() { Elsewhere::checkPorts(); }

    void locksAndOpensAgain() {
        toAllItems();
        const int items = browser()->items()->rowCount();
        editItem(m_bank);
        lock();
        QVERIFY(!anywhere("My bank"));
        unlock();
        QCOMPARE(browser()->items()->rowCount(), items);
        QVERIFY(!editor()->isOpen()); // nothing was changed in it
    }

    void anUnsavedFormComesBackAfterALock() {
        const QString before = Elsewhere::item(m_bank)["name"].toString();
        editItem(m_bank);
        put("name", "My bank, over a lock");
        lock();
        QVERIFY(!anywhere("My bank"));
        unlock();
        QTRY_VERIFY2_WITH_TIMEOUT(editor()->isOpen(), qPrintable(message()), 10000);
        quiet();
        QVERIFY(editor()->dirty());
        QCOMPARE(draft("name"), "My bank, over a lock");
        QCOMPARE(Elsewhere::item(m_bank)["name"].toString(), before);
        command(":w");
        QVERIFY2(!editor()->dirty(), qPrintable(editor()->problem()));
        QCOMPARE(Elsewhere::item(m_bank)["name"].toString(), "My bank, over a lock");
        leaveForm();
    }

    // The save may arrive or not, but is there once in the end.
    void aLockDuringASave_data() {
        QTest::addColumn<bool>("isNew");
        QTest::newRow("edit") << false;
        QTest::newRow("new") << true;
    }

    void aLockDuringASave() {
        QFETCH(bool, isNew);
        const QString name = isNew ? "Made during a lock" : "My bank, saved during a lock";
        if (isNew) {
            toAllItems();
            type("o");
            answer("Login");
        } else {
            editItem(m_bank);
        }
        put("name", name);
        type(":w");
        press(Qt::Key_Return);
        QVERIFY(changes()->busy() && editor()->saving());
        lock();
        unlock();
        QTRY_VERIFY2_WITH_TIMEOUT(editor()->isOpen(), qPrintable(message()), 10000);
        quiet();
        QVERIFY2(editor()->problem().contains("may or may not"), qPrintable(editor()->problem()));
        const auto there = [&] {
            QList<QJsonObject> found;
            for (const QString &id : browser()->items()->keys())
                if (const QJsonObject one = Elsewhere::item(id); one["name"] == name)
                    found << one;
            return found;
        };
        // Synced, so that what arrived is among the items asked for.
        std::optional<bool> synced;
        browser()->vault()->sync([&](bool ok) { synced = ok; });
        QTRY_VERIFY_WITH_TIMEOUT(synced.has_value(), 30000);
        QVERIFY(*synced);
        const QList<QJsonObject> before = there();
        qInfo("the save that the lock cut off %s", before.isEmpty() ? "did not arrive" : "arrived");
        command(":w"); // looks first
        if (isNew) {
            QVERIFY(browser()->questions()->isOpen());
            answer(before.isEmpty() ? "Save it again" : "It is this one");
        }
        QVERIFY2(!editor()->dirty(), qPrintable(editor()->problem()));
        leaveForm();
        const QList<QJsonObject> after = there();
        QCOMPARE(after.size(), 1);
        if (!before.isEmpty())
            QCOMPARE(after[0]["revisionDate"], before[0]["revisionDate"]); // not saved twice
    }

    void noSecretIsInAFile() { Elsewhere::checkLeaks(); }

    void quits() {
        QSignalSpy finished(m_backend.get(), &Backend::finished);
        type("Q");
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
        QCOMPARE(Elsewhere::programs(), 1);
    }
};

QTEST_MAIN(TestLiveWindow)
#include "tst_livewindow.moc"
