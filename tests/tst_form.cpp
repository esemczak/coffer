#include <QInputMethodEvent>

#include "browsefixture.h"

#include <QStyleHints>

#include "editor.h"

namespace {

const auto Items = ListKeys::Items, Details = ListKeys::Details;
const QString dots = QString::fromUtf8("••••••••••••");
const QList<int> widths{1420, 700, 460, 360};

QStringList spoken; // what screen readers were told of changes

void hear(QAccessibleEvent *event) {
    if (event->type() == QAccessible::TextInserted)
        spoken << static_cast<QAccessibleTextInsertEvent *>(event)->textInserted();
    else if (event->type() == QAccessible::TextUpdated)
        spoken << static_cast<QAccessibleTextUpdateEvent *>(event)->textInserted();
    else if (event->type() == QAccessible::ValueChanged)
        spoken << static_cast<QAccessibleValueChangeEvent *>(event)->value().toString();
}

} // namespace

// The form in which items are edited and made, with real keys in the real window.
class FormTests : public BrowseFixture {
    Q_OBJECT

private:
    int m_saves = 0;
    QJsonObject m_sent;
    std::function<void(bool, QString)> m_answer;

    Editor *editor() { return browser()->editor(); }
    const Draft *open() { // or an empty one, so a test fails and goes on
        static const std::unique_ptr<Draft> none(Draft::create(Item::SecureNote, {}));
        return editor()->draft() ? editor()->draft() : none.get();
    }
    void takeSaves() {
        m_saves = 0;
        editor()->setSaver([this](Draft *draft, std::function<void(bool, QString)> done) {
            ++m_saves;
            m_sent = draft->toJson();
            m_answer = std::move(done);
        });
    }
    // As if the vault had it now.
    void takeIn() {
        QJsonObject now = m_sent;
        now["id"] = now["id"].toString("made");
        now["revisionDate"] = "2026-06-01T10:00:00.000Z";
        auto *draft = const_cast<Draft *>(editor()->draft());
        const auto compared = draft->compare(now);
        QVERIFY(compared && draft->rebase(*compared, {}) && !draft->dirty());
    }
    void edit(const QString &id) {
        select(id);
        type("i");
        settle();
        QVERIFY(editor()->isOpen());
        QVERIFY(shown("editForm"));
    }
    // Puts the form's cursor on this row, with keys only.
    void reach(const QString &key) {
        for (int i = 0; i < 60 && editor()->current() != key; ++i)
            press(Qt::Key_Tab);
        for (int i = 0; i < 60 && editor()->current() != key; ++i)
            press(Qt::Key_Backtab, Qt::ShiftModifier);
        QCOMPARE(editor()->current(), key);
        settle();
    }
    QString mode() { return text("barMode"); }
    QString draft(const QString &path) { return open()->value(path).toString(); }
    QString drawn(const QString &key) {
        const auto *rows = editor()->rows();
        return rows->index(rows->rowOf(key)).data(rows->roleNames().key("value")).toString();
    }
    // As by hand: what the first click opened is there for the next.
    void quickClicks(const QList<QPoint> &places, int gap = 60) {
        QTest::lastMouseTimestamp += 5000;
        for (const QPoint &at : places) {
            QElapsedTimer time;
            time.start();
            for (const bool down : {true, false})
                qt_handleMouseEvent(m_window, at, m_window->mapToGlobal(at), down ? Qt::LeftButton : Qt::NoButton,
                                    Qt::LeftButton, down ? QEvent::MouseButtonPress : QEvent::MouseButtonRelease, {},
                                    QTest::lastMouseTimestamp += down ? gap - 20 : 20);
            settle();
            QTest::qWait(int(qMax<qint64>(0, gap - time.elapsed())));
        }
        QTest::lastMouseTimestamp += 5000;
    }
    // A box takes no click before this.
    void waitFor(const QString &box) { QTRY_VERIFY(!item(box)->property("settling").toBool()); }
    bool typesHere() {
        auto *field = find(m_window->contentItem(), "formText");
        return field && field->hasActiveFocus();
    }
    void command(const QString &keys) {
        type(keys);
        press(Qt::Key_Return);
        settle();
    }
    void compose(const QString &preedit) {
        QInputMethodEvent event(preedit, {});
        QCoreApplication::sendEvent(item("formText"), &event);
    }
    void answerChoice(int row) {
        QVERIFY(shown("choicePanel"));
        QTRY_VERIFY(exists("choice" + QString::number(row))); // it is made with the next frame
        waitFor("choicePanel");
        click("choice" + QString::number(row));
        settle();
    }

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }
    void init() {
        start();
        QGuiApplication::styleHints()->setMouseDoubleClickInterval(200); // so a box is not waited for long
        m_settings->setEditingEnabled(true);
        serve(Fake::items());
        m_answer = {};
        m_sent = {};
    }
    void cleanup() {
        QCOMPARE(writes(), QStringList());
        m_answer = {};
        stop();
    }

    void editingCanBeOff() {
        m_settings->setEditingEnabled(false);
        openVault();
        for (const int pane : {Items, Details}) {
            select("alpha");
            browser()->goTo(pane);
            for (const char *keys : {"i", "o"}) {
                type("gg");
                type(keys);
                QVERIFY(message().contains("Editing is off"));
                QVERIFY(browser()->refused());
                QVERIFY(!editor()->busy());
            }
        }
    }

    void formOpensInNormalMode() {
        openVault();
        edit("alpha");
        QCOMPARE(browser()->pane(), int(Details));
        QVERIFY(typesHere());
        QCOMPARE(mode(), QString("NORMAL"));
        QCOMPARE(editor()->current(), QString("name"));
        type("x");
        QCOMPARE(draft("name"), QString("lpha"));
        type("iAB");
        QCOMPARE(mode(), QString("INSERT"));
        QCOMPARE(draft("name"), QString("ABlpha"));
        QVERIFY(editor()->dirty());
        press(Qt::Key_Escape);
        QCOMPARE(mode(), QString("NORMAL"));
        type("uu");
        QCOMPARE(draft("name"), QString("Alpha"));
        QVERIFY(!editor()->dirty());
    }

    void startsOnTheFieldUnderTheCursor() {
        openVault();
        for (const auto &[field, row] : QList<std::pair<QString, QString>>{
                 {"login.username", "login.username"}, {"login.uris.1", "login.uris.1.uri"},
                 {"fields.1", "fields.1.value"}, {"fields.2", "fields.2.linkedId"}, {"folder", "folderId"}, {"notes", "notes"}}) {
            selectField("alpha", field);
            type("i");
            settle();
            QCOMPARE(editor()->current(), row);
            command(":q"); // on a row without a text too
            QVERIFY(!editor()->isOpen());
            QCOMPARE(browser()->pane(), int(Details));
        }
    }

    void everyFieldIsThere_data() {
        QTest::addColumn<QString>("id");
        QTest::addColumn<QStringList>("rows");
        QTest::newRow("login") << "alpha" << QStringList{
            "name", "login.username", "login.password", "generate", "login.totp", "login.uris.0.uri", "login.uris.0.match",
            "login.uris.1.uri", "login.uris.1.match", "add:login.uris", "notes", "folderId", "favorite", "fields.0.name",
            "fields.0.type", "fields.0.value", "fields.1.name", "fields.1.type", "fields.1.value", "fields.2.name",
            "fields.2.type", "fields.2.linkedId", "add:fields"};
        QTest::newRow("note") << "diary" << QStringList{"name", "notes", "folderId", "favorite", "add:fields"};
        QTest::newRow("card") << "bank" << QStringList{
            "name", "card.cardholderName", "card.number", "card.brand", "card.expMonth", "card.expYear", "card.code", "notes",
            "folderId", "favorite", "add:fields"};
        QStringList identity{"name"};
        for (const Item::Field &field : Item::ownFields(Item::Identity))
            identity << field.key;
        QTest::newRow("identity") << "me" << identity + QStringList{"notes", "folderId", "favorite", "add:fields"};
    }

    void everyFieldIsThere() {
        QFETCH(QString, id);
        openVault();
        edit(id);
        QTEST(editor()->rows()->keys(), "rows");
    }

    void sshKeysAndSharedItemsAreRefused() {
        serve({Fake::items()[7], Fake::login("ours", "Ours", {}, {{"organizationId", "o"}}), Fake::thing(9, "odd", "Odd")},
              Fake::folders(), {Fake::login("gone", "Gone", {}, {{"deletedDate", "2026-01-01"}})});
        openVault();
        const auto refuses = [&](const QString &id, const QString &why) {
            select(id);
            type("i");
            QVERIFY(!editor()->isOpen());
            QVERIFY(browser()->refused());
            QVERIFY2(message().contains(why), qPrintable(message()));
        };
        refuses("ssh", "SSH");
        refuses("ours", "organisation");
        refuses("odd", "kind");
        browser()->clickPlace(browser()->places()->rowOf("trash"));
        refuses("gone", "trash");
    }

    void tabMovesBetweenFields() {
        openVault();
        edit("alpha");
        press(Qt::Key_Tab);
        QCOMPARE(editor()->current(), QString("login.username"));
        QVERIFY(typesHere());
        type("A!");
        QCOMPARE(mode(), QString("INSERT"));
        press(Qt::Key_Tab); // from insert mode too
        QCOMPARE(editor()->current(), QString("login.password"));
        QCOMPARE(draft("login.username"), QString("ann@example.com!"));
        QCOMPARE(mode(), QString("NORMAL"));
        press(Qt::Key_Backtab, Qt::ShiftModifier);
        QCOMPARE(editor()->current(), QString("login.username"));
        type("jjj");
        QCOMPARE(editor()->current(), QString("login.totp"));
        type("kkkkkkk");
        QCOMPARE(editor()->current(), QString("name"));
        const QStringList keys = editor()->rows()->keys();
        for (const QString &key : keys) {
            QCOMPARE(editor()->current(), key);
            press(Qt::Key_Tab);
        }
        QCOMPARE(editor()->current(), keys.last());
        type("gg");
        QCOMPARE(editor()->current(), keys.first());
    }

    void offersTheKeysOfTheForm() {
        openVault();
        edit("alpha");
        reach("login.password"); // hidden, so the keys are for the form
        browser()->setHintWait(25);
        browser()->terminal()->clear();
        type("g");
        QTest::qWait(150);
        QStringList lines;
        auto *log = browser()->terminal();
        for (int row = 0; row < log->rowCount(); ++row)
            lines << log->index(row).data(log->roleNames().key("line")).toString();
        const QString all = lines.join('|');
        QVERIFY2(all.contains("gg  to the top") && all.contains("gr  show or hide"), qPrintable(all));
        QVERIFY2(!all.contains("gx") && !all.contains("gs"), qPrintable(all)); // they do nothing here
    }

    void escInNormalModeDoesNotClose() {
        openVault();
        edit("alpha");
        press(Qt::Key_Escape);
        press(Qt::Key_Escape);
        QVERIFY(editor()->isOpen());
        reach("favorite");
        press(Qt::Key_Escape);
        press(Qt::Key_Escape);
        QVERIFY(editor()->isOpen());
        QVERIFY(!editor()->busy() || !editor()->choices()->isOpen());
    }

    void leavingDirtyDraftAsks() {
        openVault();
        edit("alpha");
        type("x");
        command(":q");
        QVERIFY(shown("choicePanel"));
        QCOMPARE(editor()->choices()->options(), (QStringList{"Save", "Discard", "Stay"}));
        type("x"); // is no key of the question, nor of the form
        press(Qt::Key_Escape); // stays
        QVERIFY(editor()->isOpen() && !shown("choicePanel"));
        QCOMPARE(draft("name"), QString("lpha"));
        QVERIFY(typesHere());
        command(":q");
        press(Qt::Key_Return); // the first answer is the harmless one
        QVERIFY(editor()->isOpen());

        command(":q");
        type("gg");
        api().reply("PUT /object/item/alpha", {ApiReply::Refused, {}, {}});
        press(Qt::Key_Return);
        settle();
        QVERIFY(editor()->isOpen());
        QVERIFY(text("formProblem").contains("refused"));
        api().calls.clear();
        QCOMPARE(draft("name"), QString("lpha"));

        takeSaves();
        command(":q");
        answerChoice(0);
        QCOMPARE(m_saves, 1);
        QVERIFY(editor()->saving());
        takeIn();
        m_answer(true, {});
        settle();
        QVERIFY(!editor()->isOpen());

        edit("alpha");
        type("x");
        command(":q");
        answerChoice(1);
        QVERIFY(!editor()->isOpen());
        QCOMPARE(m_saves, 1);
        QCOMPARE(browser()->vault()->item("alpha")->name(), QString("Alpha"));

        edit("alpha");
        type("x");
        command(":q!");
        QVERIFY(!editor()->busy());
        QVERIFY(item("itemsPane")->hasActiveFocus());
    }

    void clicksElsewhereAskFirst() {
        openVault();
        const auto clicks = QList<std::pair<QString, std::function<bool()>>>{
            {"item:diary", [this] { return browser()->item()->id() == "diary"; }},
            {"place:folder:f-home", [this] { return browser()->openPlace() == "folder:f-home"; }},
            {"itemSearch", [this] { return browser()->searching(); }},
        };
        for (const auto &[target, arrived] : clicks) {
            browser()->clickPlace(browser()->places()->rowOf("all"));
            edit("alpha");
            click(target); // nothing to lose
            settle();
            QVERIFY(!editor()->busy());
            QVERIFY2(arrived(), qPrintable(target));

            browser()->endSearch();
            browser()->clickPlace(browser()->places()->rowOf("all"));
            edit("alpha");
            type("x");
            click(target);
            settle();
            QVERIFY(editor()->isOpen() && shown("choicePanel"));
            QVERIFY(!arrived());
            press(Qt::Key_Escape);
            settle();
            QVERIFY(typesHere());
            QCOMPARE(draft("name"), QString("lpha"));
            click(target);
            QVERIFY(!arrived());
            answerChoice(1);
            QVERIFY(!editor()->busy());
            QVERIFY2(arrived(), qPrintable(target));
            browser()->endSearch();
        }
        // Both clicks of a double click are for the item.
        browser()->clickPlace(browser()->places()->rowOf("all"));
        edit("alpha");
        type("x");
        browser()->clickItem(browser()->items()->rowOf("diary"));
        browser()->goTo(Details);
        answerChoice(1);
        QCOMPARE(browser()->item()->id(), QString("diary"));
        QCOMPARE(browser()->pane(), int(Details));
        // And who stays goes nowhere later.
        edit("alpha");
        type("x");
        browser()->clickItem(browser()->items()->rowOf("diary"));
        press(Qt::Key_Escape);
        command(":q!");
        QCOMPARE(browser()->item()->id(), QString("alpha"));
    }

    void waitingClicksKeepTheirRow_data() {
        QTest::addColumn<QString>("target");
        QTest::addColumn<bool>("gone");
        for (const bool gone : {false, true}) {
            const char *how = gone ? "gone" : "moved";
            QTest::addRow("folder %s", how) << "place:folder:f-home" << gone;
            QTest::addRow("item %s", how) << "item:diary" << gone;
        }
    }
    void waitingClicksKeepTheirRow() {
        QFETCH(QString, target);
        QFETCH(bool, gone);
        openVault();
        edit("alpha");
        type("x");
        click(target);
        QVERIFY(shown("choicePanel"));
        // Meanwhile a sync puts others above them, or takes them away.
        QJsonArray items{Fake::login("aaa", "Aaa", {})}, folders{Fake::folder("f-attic", "Attic")};
        for (const QJsonValue &one : Fake::items())
            if (!gone || one["id"] != "diary")
                items << one;
        for (const QJsonValue &one : Fake::folders())
            if (!gone || one["id"] != "f-home")
                folders << one;
        serve(items, folders);
        browser()->vault()->load({});
        settle();
        answerChoice(1);
        QVERIFY(!editor()->isOpen());
        const bool folder = target.startsWith("place:");
        QCOMPARE(browser()->openPlace(), QString(folder && !gone ? "folder:f-home" : "all"));
        if (!folder || gone)
            QCOMPARE(browser()->item()->id(), QString(gone ? "alpha" : "diary"));
        QCOMPARE(browser()->pane(), int(folder && !gone ? ListKeys::Sidebar : ListKeys::Items));
        QCOMPARE(message(), !gone ? QString() : folder ? QString("The folder is no longer in this list.")
                                                       : QString("The item is no longer in this list."));
    }

    void doubleClickAnswersNothing_data() {
        QTest::addColumn<int>("under"); // the answer that comes to be there
        QTest::addColumn<int>("x");
        QTest::addColumn<int>("clicks");
        QTest::addColumn<int>("gap"); // between them, in milliseconds
        const auto row = [](const char *where, int under, int x, int clicks, int gap) {
            QTest::addRow("%d on %s, %d ms", clicks, where, gap) << under << x << clicks << gap;
        };
        for (const int clicks : {2, 3, 4}) {
            row("Save", 0, 200, clicks, 60);
            row("Discard", 1, 200, clicks, 60);
        }
        row("Discard", 1, 200, 4, 300); // longer in all than a double click may take
        row("Stay", 2, 200, 3, 60);
        row("the place beside", 1, 60, 3, 60);
    }
    void doubleClickAnswersNothing() {
        QFETCH(int, under);
        QFETCH(int, x);
        QFETCH(int, clicks);
        QFETCH(int, gap);
        if (gap > 100)
            QGuiApplication::styleHints()->setMouseDoubleClickInterval(400);
        openVault();
        takeSaves();
        m_window->resize(700, 500);
        edit("alpha");
        type("x");
        command(":q");
        QTRY_VERIFY(exists("choice0") && exists("choice2"));
        settle();
        const QPoint at(x, middle(item("choice" + QString::number(under))).y());
        const auto *box = item("choicePanelBox");
        QCOMPARE(box->contains(box->mapFromScene(at)), x == 200);
        press(Qt::Key_Escape);
        settle();
        QString id;
        for (const QString &one : browser()->items()->keys())
            if (auto *row = find(m_window->contentItem(), "item:" + one); row && row->contains(row->mapFromScene(at)))
                id = one;
        QVERIFY(!id.isEmpty() && id != "alpha");

        quickClicks(QList<QPoint>(clicks, at), gap);
        QVERIFY(shown("choicePanel"));
        QVERIFY(editor()->isOpen() && !editor()->saving());
        QCOMPARE(m_saves, 0);
        QCOMPARE(draft("name"), QString("lpha"));
        // One more click is meant for what is there.
        waitFor("choicePanel");
        QTest::mouseClick(m_window, Qt::LeftButton, {}, at);
        settle();
        QVERIFY(!shown("choicePanel"));
        QCOMPARE(m_saves, int(x == 200 && under == 0));
        QCOMPARE(editor()->isOpen(), x != 200 || under != 1);
        if (!editor()->isOpen())
            QCOMPARE(browser()->item()->id(), id);
        else if (!m_saves)
            QCOMPARE(draft("name"), QString("lpha"));
    }

    // The other boxes, opened by the first click of two.
    void doubleClickLeavesTheBoxOpen() {
        for (int kinds = 0; kinds < 16; ++kinds) {
            QByteArray path = "GET /generate?length=20";
            const char *names[] = {"uppercase", "lowercase", "number", "special"};
            for (int i = 0; i < 4; ++i)
                if (kinds & (1 << i))
                    path += QByteArray("&") + names[i] + "=true";
            api().reply(path, {ApiReply::Ok, QJsonObject{{"object", "string"}, {"data", "made-FIRST-1"}}, {}});
        }
        openVault();
        quickClicks(QList<QPoint>(3, middle(item("barHints"))));
        QVERIFY(shown("help"));
        waitFor("help");
        QTest::mouseClick(m_window, Qt::LeftButton, {}, {5, 5});
        QVERIFY(!shown("help"));

        select("guarded");
        settle();
        QTest::mouseMove(m_window, middle(item("field:login.password")));
        settle();
        quickClicks(QList<QPoint>(3, middle(part("field:login.password", "toggle"))));
        QVERIFY(shown("askPanel"));
        waitFor("askPanel");
        QTest::mouseClick(m_window, Qt::LeftButton, {}, {5, 5});
        QVERIFY(!shown("askPanel"));

        edit("alpha");
        reach("generate");
        press(Qt::Key_Return);
        settle();
        // So high that one of the lines comes to be under the button.
        const int away = middle(item("form:generate")).y() - middle(item("generatorLine2")).y();
        press(Qt::Key_Escape);
        m_window->resize(1420, m_window->height() + 2 * away);
        settle();
        const QPoint at(800, middle(item("form:generate")).y());
        quickClicks({at, at, at, at, at}); // an even number of them would undo itself in the panel
        QVERIFY(shown("generatorPanel"));
        QString under;
        for (int i = 0; i < 7; ++i) {
            const QString line = "generatorLine" + QString::number(i);
            if (item(line)->contains(item(line)->mapFromScene(at)))
                under = line;
            if (i >= 1 && i <= 4)
                QCOMPARE(item(line)->property("value").toString(), QString("Yes"));
        }
        QVERIFY(!under.isEmpty()); // or this shows nothing
        // Later, quick clicks count one by one, also across a border.
        waitFor("generatorPanel");
        const auto digits = [&] { return item("generatorLine3")->property("value").toString(); };
        const auto symbols = [&] { return item("generatorLine4")->property("value").toString(); };
        quickClicks(QList<QPoint>(2, middle(item("generatorLine3"))));
        QCOMPARE(digits(), QString("Yes"));
        const QPoint border = item("generatorLine4")->mapToScene({100, 0}).toPoint();
        quickClicks({border - QPoint(0, 2), border + QPoint(0, 2)});
        QCOMPARE(digits(), QString("No"));
        QCOMPARE(symbols(), QString("No"));
        quickClicks({border - QPoint(0, 2), border + QPoint(0, 2)});
        QCOMPARE(digits() + symbols(), QString("YesYes"));
        click("generatorLine6");
        QVERIFY(!shown("generatorPanel"));
        QCOMPARE(draft("login.password"), QString("made-FIRST-1"));
    }

    void doubleClickPressesNoButtonOfTheGenerator_data() {
        QTest::addColumn<QString>("button");
        for (const char *button : {"generatorShow", "shorter", "longer"})
            QTest::newRow(button) << button;
    }
    void doubleClickPressesNoButtonOfTheGenerator() {
        QFETCH(QString, button);
        for (const char *length : {"19", "20", "21"})
            api().reply(QByteArray("GET /generate?length=") + length + "&uppercase=true&lowercase=true&number=true&special=true",
                        {ApiReply::Ok, QJsonObject{{"object", "string"}, {"data", "made-FIRST-1"}}, {}});
        openVault();
        edit("alpha");
        reach("generate");
        press(Qt::Key_Return);
        settle();
        // So high that the button comes to be under the one that opens this.
        const int away = middle(item("form:generate")).y() - middle(item(button)).y();
        press(Qt::Key_Escape);
        m_window->resize(1420, m_window->height() + 2 * away);
        settle();
        const QPoint at(middle(item(button)).x(), middle(item("form:generate")).y());
        quickClicks({at, at});
        QVERIFY(shown("generatorPanel"));
        QVERIFY(item(button)->contains(item(button)->mapFromScene(at)));
        QCOMPARE(text("generated"), dots);
        QCOMPARE(item("generatorLine0")->property("value").toString(), QString("20"));
        waitFor("generatorPanel");
        QTest::mouseClick(m_window, Qt::LeftButton, {}, at);
        settle();
        QCOMPARE(text("generated"), button == "generatorShow" ? QString("made-FIRST-1") : dots);
        QCOMPARE(item("generatorLine0")->property("value").toString(),
                 QString(button == "shorter" ? "19" : button == "longer" ? "21" : "20"));
    }

    void closingTheWindowAsksFirst() {
        openVault();
        QSignalSpy finished(m_backend.get(), &Backend::finished);
        edit("alpha");
        type("x");
        m_window->close();
        settle();
        QVERIFY(m_window->isVisible() && shown("choicePanel"));
        press(Qt::Key_Escape);
        QVERIFY(m_window->isVisible() && editor()->isOpen());
        type("iQ"); // is only a letter here
        QVERIFY(m_window->isVisible());
        press(Qt::Key_Escape);

        // During a save it waits, and stays if that fails.
        takeSaves();
        press(Qt::Key_S, Qt::ControlModifier);
        m_window->close();
        QVERIFY(m_window->isVisible());
        m_answer(false, "No.");
        settle();
        QVERIFY(m_window->isVisible() && editor()->isOpen());
        QCOMPARE(draft("name"), QString("Qlpha"));

        m_window->close();
        settle();
        answerChoice(1);
        QTRY_COMPARE(finished.size(), 1);
        QVERIFY(!m_window->isVisible());
    }

    void closingTheWindowWithNothingUnsaved() {
        openVault();
        QSignalSpy finished(m_backend.get(), &Backend::finished);
        edit("alpha");
        m_window->close();
        QTRY_COMPARE(finished.size(), 1);
    }

    void resizeKeepsDraft() {
        openVault();
        edit("alpha");
        press(Qt::Key_Tab);
        type("wiNEW");
        auto *field = qobject_cast<VimField *>(item("formText"));
        QVERIFY(field);
        const int cursor = field->cursorStart();
        const auto check = [&](int width) {
            QCOMPARE(editor()->current(), QString("login.username"));
            QVERIFY(typesHere());
            QCOMPARE(item("formText"), static_cast<QQuickItem *>(field));
            QCOMPARE(field->mode(), QString("insert"));
            QCOMPARE(field->cursorStart(), cursor);
            QCOMPARE(draft("login.username"), QString("annNEW@example.com"));
            QVERIFY(shown("editForm"));
            if (width < 580)
                QCOMPARE(int(item("editForm")->width()), width);
            checkInside(QString("form at %1").arg(width));
        };
        for (const int width : {1420, 700, 460, 360, 460, 700, 1420}) {
            m_window->resize(width, 700);
            settle();
            check(width);
        }
        type("!");
        QCOMPARE(draft("login.username"), QString("annNEW!@example.com"));
    }

    void newItem() {
        openVault();
        browser()->clickPlace(browser()->places()->rowOf("folder:f-home")); // it is empty
        browser()->goTo(Items); // the click leaves the keyboard in the folders
        type("o");
        settle();
        QVERIFY(shown("choicePanel"));
        QCOMPARE(editor()->choices()->options(), (QStringList{"Login", "Secure note", "Card", "Identity"}));
        QVERIFY(!editor()->isOpen());
        type("jj");
        press(Qt::Key_Return);
        settle();
        QVERIFY(editor()->isOpen() && open()->isNew());
        QVERIFY(typesHere());
        QCOMPARE(browser()->pane(), int(Details));
        QCOMPARE(draft("folderId"), QString("f-home"));
        QCOMPARE(open()->toJson()["type"].toInt(), 3);
        QCOMPARE(drawn("folderId"), QString("Home"));
        browser()->vault()->load([](bool) {}); // as a sync does
        settle();
        QVERIFY(shown("editForm") && typesHere());
        m_window->resize(360, 700);
        settle();
        QVERIFY(shown("editForm"));
        type("iVisa");
        press(Qt::Key_Escape);
        takeSaves();
        command(":wq");
        QCOMPARE(m_sent["name"].toString(), QString("Visa"));
        takeIn();
        m_answer(true, "Saved.");
        settle();
        QVERIFY(!editor()->isOpen());
        QCOMPARE(browser()->pane(), int(Items));
        QCOMPARE(message(), QString("Saved."));

        type("o");
        press(Qt::Key_Escape);
        QVERIFY(!editor()->busy());

        browser()->clickPlace(browser()->places()->rowOf("type:4"));
        type("o"); // no question in an open type
        settle();
        QVERIFY(editor()->isOpen());
        QCOMPARE(open()->toJson()["type"].toInt(), 4);
        command(":q"); // nothing was typed, so nothing is asked
        QVERIFY(!editor()->busy());
    }

    void savingOnlyScrolls() {
        openVault();
        takeSaves();
        edit("alpha");
        type("xiZ");
        press(Qt::Key_S, Qt::ControlModifier);
        settle();
        QCOMPARE(m_saves, 1);
        QCOMPARE(m_sent["name"].toString(), QString("Zlpha"));
        QCOMPARE(m_sent["login"].toObject()["totp"].toString(), QString("SEEDALPHA"));
        QVERIFY(editor()->saving());
        QCOMPARE(text("formState"), QString("Saving…"));
        type("xdd:q!\r");
        press(Qt::Key_Tab);
        press(Qt::Key_S, Qt::ControlModifier);
        press(Qt::Key_V, Qt::ControlModifier | Qt::ShiftModifier);
        click("formText");
        click("item:diary");
        QCOMPARE(m_saves, 1);
        QVERIFY(editor()->isOpen() && editor()->saving());
        QCOMPARE(draft("name"), QString("Zlpha"));
        const qreal before = item("formList")->property("contentY").toReal();
        press(Qt::Key_D, Qt::ControlModifier);
        QVERIFY(item("formList")->property("contentY").toReal() > before);

        m_answer(false, "The server refused it.");
        settle();
        QVERIFY(editor()->isOpen() && !editor()->saving() && editor()->dirty());
        QCOMPARE(text("formProblem"), QString("The server refused it."));
        QCOMPARE(browser()->item()->id(), QString("alpha"));
        // Where it was, also the mode.
        QVERIFY(typesHere());
        type("Y");
        QCOMPARE(draft("name"), QString("ZYlpha"));
        press(Qt::Key_Escape);
        command(":w");
        QCOMPARE(m_saves, 2);
        const auto late = m_answer;
        takeIn();
        m_answer(true, {});
        settle();
        QVERIFY(editor()->isOpen() && !editor()->dirty() && !editor()->saving());
        QVERIFY(typesHere());
        late(true, "Twice."); // comes to nothing
        QCOMPARE(message(), QString("Saved."));
    }

    void problemsAreSaidBeforeSaving() {
        openVault();
        takeSaves();
        edit("bank");
        type("cc");
        press(Qt::Key_Escape);
        reach("card.expMonth");
        type("cc13");
        press(Qt::Key_Escape);
        command(":w");
        QCOMPARE(m_saves, 0);
        QVERIFY(text("formProblem").contains("needs a name"));
        QVERIFY(text("formProblem").contains("1 to 12"));
        command(":nonsense");
        QCOMPARE(text("barMessage"), QString("Not a command: nonsense"));
        reach("favorite");
        command(":nonsense");
        QCOMPARE(text("barMessage"), QString("Not a command: nonsense"));
        type(":w");
        QCOMPARE(mode(), QString("COMMAND"));
        QCOMPARE(text("barMessage"), QString(":w"));
        press(Qt::Key_Escape);
        QCOMPARE(mode(), QString("NORMAL"));
    }

    void rowsCanBeAddedAndRemoved() {
        openVault();
        edit("alpha");
        reach("add:login.uris");
        press(Qt::Key_Return);
        settle();
        QCOMPARE(editor()->current(), QString("login.uris.2.uri"));
        QVERIFY(typesHere());
        type("ihttps://third.example");
        press(Qt::Key_Tab);
        type("lll"); // default, base domain, host, starts with
        QCOMPARE(open()->value("login.uris.2.match").toInt(), 2);
        QCOMPARE(drawn("login.uris.2.match"), QString("Starts with"));
        type("hhhh");
        QVERIFY(!open()->value("login.uris.2.match").isValid());
        reach("login.uris.2.match");
        press(Qt::Key_Return);
        settle();
        QCOMPARE(editor()->choices()->options().size(), 7);
        type("G");
        press(Qt::Key_Return);
        QCOMPARE(open()->value("login.uris.2.match").toInt(), 5);

        press(Qt::Key_Backtab, Qt::ShiftModifier);
        press(Qt::Key_Backtab, Qt::ShiftModifier);
        QCOMPARE(editor()->current(), QString("login.uris.1.match"));
        type("dd");
        settle();
        QCOMPARE(open()->value("login.uris").toInt(), 2);
        QCOMPARE(draft("login.uris.1.uri"), QString("https://third.example"));
        QCOMPARE(editor()->current(), QString("login.uris.1.match"));
        type("dd");
        QCOMPARE(open()->value("login.uris").toInt(), 1);

        reach("add:fields");
        press(Qt::Key_Space);
        settle();
        QCOMPARE(editor()->current(), QString("fields.3.name"));
        type("iNumber");
        press(Qt::Key_Tab);
        type("ll"); // a checkbox
        settle();
        press(Qt::Key_Tab);
        QCOMPARE(drawn("fields.3.value"), QString("No"));
        press(Qt::Key_Space);
        QCOMPARE(draft("fields.3.value"), QString("true"));
        press(Qt::Key_Backtab, Qt::ShiftModifier);
        type("l"); // linked
        settle();
        QCOMPARE(open()->value("fields.3.linkedId").toInt(), 100);
        press(Qt::Key_Tab);
        QCOMPARE(editor()->current(), QString("fields.3.linkedId"));
        type("l");
        QCOMPARE(drawn("fields.3.linkedId"), QString("Password"));
        press(Qt::Key_Backtab, Qt::ShiftModifier);
        type("hl"); // away and back is no change
        QCOMPARE(open()->value("fields.3.linkedId").toInt(), 101);

        // The mouse.
        click("formRemove:fields.3.type");
        settle();
        QCOMPARE(open()->value("fields").toInt(), 3);
    }

    void switchesFoldersAndClicks() {
        openVault();
        edit("alpha");
        reach("favorite");
        press(Qt::Key_Space);
        QVERIFY(!open()->value("favorite").toBool());
        click("form:favorite");
        QVERIFY(open()->value("favorite").toBool());
        reach("favorite");
        type("k");
        QCOMPARE(editor()->current(), QString("folderId"));
        press(Qt::Key_Return);
        settle();
        QVERIFY(shown("picker"));
        QCOMPARE(browser()->picker()->rows()->keys(), (QStringList{"none", "f-home", "f-work", "f-servers"}));
        QCOMPARE(browser()->picker()->row(), 2);
        press(Qt::Key_Up);
        press(Qt::Key_Up);
        press(Qt::Key_Return);
        settle();
        QCOMPARE(draft("folderId"), QString());
        QCOMPARE(drawn("folderId"), QString("No folder"));
        QVERIFY(editor()->dirty());
        type("j"); // the form has the keyboard again
        QCOMPARE(editor()->current(), QString("favorite"));
    }

    void aFolderSearchHidesNoFolder() {
        openVault();
        browser()->startSearch(ListKeys::Sidebar, false);
        type("servers"); // opens it, and the item is there
        press(Qt::Key_Return);
        const QStringList before = browser()->places()->keys();
        edit("diary");
        reach("folderId");
        QCOMPARE(drawn("folderId"), QString("Work/Servers"));
        press(Qt::Key_Return);
        QCOMPARE(browser()->picker()->rows()->rowCount(), 4);
        QCOMPARE(browser()->places()->keys(), before);
        press(Qt::Key_Escape);
    }

    void jAndKGoThroughTheNoteAndOn() {
        openVault();
        edit("diary"); // two lines
        reach("name");
        type("j");
        QCOMPARE(editor()->current(), QString("notes"));
        type("j");
        QCOMPARE(editor()->current(), QString("notes"));
        type("j");
        QCOMPARE(editor()->current(), QString("folderId"));
        type("k"); // onto its last line
        QCOMPARE(editor()->current(), QString("notes"));
        type("k");
        QCOMPARE(editor()->current(), QString("notes"));
        type("k");
        QCOMPARE(editor()->current(), QString("name"));
        QVERIFY(!editor()->dirty());
    }

    void notesHaveLines() {
        openVault();
        edit("diary");
        press(Qt::Key_Tab);
        type("jonew line");
        press(Qt::Key_Return);
        type("x");
        press(Qt::Key_Escape);
        QCOMPARE(draft("notes"), QString("dear diary\r\nnothing happened\nnew line\nx"));
        type("kkk"); // within the text
        QCOMPARE(editor()->current(), QString("notes"));
        type("k");
        QCOMPARE(editor()->current(), QString("name"));
    }

    void generatorMakesPasswords() {
        const auto made = [](const QString &password) {
            return ApiReply{ApiReply::Ok, QJsonObject{{"object", "string"}, {"data", password}}, {}};
        };
        const QByteArray all = "/generate?length=20&uppercase=true&lowercase=true&number=true&special=true";
        api().reply("GET " + all, made("made-FIRST-1"));
        api().reply("GET /generate?length=21&uppercase=true&lowercase=true&number=true&special=true", made("made-SECOND-2"));
        api().reply("GET /generate?length=21&uppercase=true&lowercase=true&number=true", made("made-THIRD-3"));
        api().reply("GET /generate?length=5&uppercase=true&lowercase=true&number=true", {ApiReply::Refused, {}, "raw words of bw"});
        openVault();
        edit("alpha");
        reach("generate");
        press(Qt::Key_Return);
        settle();
        QVERIFY(shown("generatorPanel"));
        QCOMPARE(calls(all), 1);
        QCOMPARE(text("generated"), dots);
        QVERIFY(!anywhere("made-FIRST-1"));
        type("gr");
        QCOMPARE(text("generated"), QString("made-FIRST-1"));
        QCOMPARE(draft("login.password"), QString("pw-alpha-1234"));
        type("l"); // one longer
        settle();
        QCOMPARE(text("generated"), QString("made-SECOND-2"));
        type("jjjj");
        press(Qt::Key_Space);
        settle();
        QCOMPARE(text("generated"), QString("made-THIRD-3"));
        press(Qt::Key_Escape); // nothing was chosen
        settle();
        QVERIFY(!shown("generatorPanel"));
        QCOMPARE(draft("login.password"), QString("pw-alpha-1234"));
        QVERIFY(!editor()->dirty());
        QVERIFY(!anywhere("made-THIRD-3"));

        press(Qt::Key_Return);
        settle();
        type("G");
        press(Qt::Key_Return);
        settle();
        QVERIFY(!shown("generatorPanel"));
        QCOMPARE(draft("login.password"), QString("made-THIRD-3"));
        QCOMPARE(editor()->current(), QString("login.password"));
        QVERIFY(!anywhere("made-THIRD-3")); // dots, as before

        reach("generate");
        press(Qt::Key_Return);
        settle();
        type("99h"); // no shorter than five
        settle();
        QCOMPARE(editor()->generator()->length(), 5);
        QVERIFY(text("generatorMessage").contains("Try again"));
        QVERIFY(!anywhere("raw words"));
        type("G");
        press(Qt::Key_Return); // there is none to use
        QVERIFY(shown("generatorPanel"));
        QCOMPARE(draft("login.password"), QString("made-THIRD-3"));
        api().reply("GET /generate?length=128&uppercase=true&lowercase=true&number=true", made("x"));
        editor()->generator()->changeLength(1000);
        QCOMPARE(editor()->generator()->length(), 128);
        editor()->generator()->close();
        settle();
    }

    void oneKindOfCharacterStays() {
        for (const char *rest : {"&uppercase=true&lowercase=true&number=true&special=true", "&lowercase=true&number=true&special=true",
                                 "&number=true&special=true", "&special=true"})
            api().reply(QByteArray("GET /generate?length=20") + rest, {ApiReply::Ok, QJsonObject{{"data", "x"}}, {}});
        openVault();
        edit("alpha");
        reach("generate");
        press(Qt::Key_Return);
        for (int i = 0; i < 4; ++i) {
            type("j");
            press(Qt::Key_Space);
            settle();
        }
        QVERIFY(editor()->generator()->symbols() && !editor()->generator()->digits());
        QVERIFY(text("generatorMessage").contains("At least one"));
    }

    void repromptAsksBeforeTheForm() {
        openVault();
        select("guarded");
        type("i");
        settle();
        QVERIFY(browser()->asking() && !editor()->isOpen());
        press(Qt::Key_Escape);
        QVERIFY(!editor()->busy());
        type("i");
        type(Fake::masterPassword);
        press(Qt::Key_Return);
        settle();
        QVERIFY(editor()->isOpen() && typesHere());
        QCOMPARE(draft("name"), QString("Guarded"));
    }

    // Its notes and custom fields too, though asked for already.
    void repromptNotesAreSecret() {
        QJsonObject guarded = Fake::items()[3].toObject();
        guarded["notes"] = "guarded-notes";
        guarded["fields"] = QJsonArray{QJsonObject{{"name", "A"}, {"value", "guarded-value"}, {"type", 0}}};
        serve({guarded});
        openVault();
        select("guarded");
        type("i");
        type(Fake::masterPassword);
        press(Qt::Key_Return);
        settle();
        QCOMPARE(drawn("notes"), dots);
        QCOMPARE(drawn("fields.0.value"), dots);
        QVERIFY(!anywhere("guarded-notes") && !anywhere("guarded-value"));
    }

    void secretsAreHiddenUntilShown() {
        const QStringList secrets{"pw-alpha-1234", "SEEDALPHA", "hidden-value-9"};
        QAccessible::installUpdateHandler(hear);
        QAccessible::setActive(true);
        spoken.clear();
        const auto handler = qScopeGuard([] {
            QAccessible::installUpdateHandler(nullptr);
            QAccessible::setActive(false);
        });
        openVault();
        edit("alpha");
        const auto hidden = [&] {
            for (const QString &secret : secrets)
                if (anywhere(secret))
                    return false;
            return true;
        };
        const auto unspoken = [&] {
            // What a screen reader can walk through.
            QList<QAccessibleInterface *> faces{QAccessible::queryAccessibleInterface(m_window)};
            for (qsizetype i = 0; i < faces.size(); ++i) {
                for (int child = 0; child < faces[i]->childCount(); ++child)
                    if (auto *face = faces[i]->child(child))
                        faces << face;
                QStringList texts{faces[i]->text(QAccessible::Name), faces[i]->text(QAccessible::Description),
                                  faces[i]->text(QAccessible::Value)};
                if (auto *text = faces[i]->textInterface())
                    texts << text->text(0, text->characterCount());
                for (const QString &secret : secrets) {
                    if (texts.join(' ').contains(secret)) {
                        qWarning() << "in accessible text:" << faces[i]->object() << texts;
                        return false;
                    }
                }
            }
            if (faces.size() < 50)
                return false; // it did not walk
            for (const QString &secret : secrets) {
                if (spoken.join(' ').contains(secret)) {
                    qWarning() << "spoken:" << spoken;
                    return false;
                }
            }
            return true;
        };
        QVERIFY(hidden());
        for (const char *key : {"login.password", "login.totp", "fields.0.value"}) {
            reach(key);
            QVERIFY(hidden()); // passing by shows nothing
            QVERIFY(!editor()->typing());
            type("x"); // nor does it change what can't be seen
        }
        QVERIFY(!editor()->dirty());
        type("k");
        QCOMPARE(editor()->current(), QString("fields.0.type"));
        type("h"); // no longer a hidden one, but nobody asked to see it
        QCOMPARE(open()->value("fields.0.type").toInt(), 0);
        QVERIFY(hidden());
        type("l");
        while (editor()->current() != "login.password")
            press(Qt::Key_Backtab, Qt::ShiftModifier);
        press(Qt::Key_Return);
        settle();
        QVERIFY(typesHere());
        QCOMPARE(mode(), QString("NORMAL"));
        QCOMPARE(text("formText"), QString()); // it has no such property
        QVERIFY(anywhere("pw-alpha-1234") && unspoken());
        type("A5");
        QCOMPARE(draft("login.password"), QString("pw-alpha-12345"));
        press(Qt::Key_Tab);
        settle();
        QVERIFY(hidden());
        press(Qt::Key_Backtab, Qt::ShiftModifier);
        type("i"); // straight into it
        settle();
        QCOMPARE(mode(), QString("INSERT"));
        type("0");
        QCOMPARE(draft("login.password"), QString("0pw-alpha-12345"));
        press(Qt::Key_Tab);
        QCOMPARE(editor()->current(), QString("generate"));
        type("gr");
        settle();
        QVERIFY(anywhere("SEEDALPHA") && anywhere("hidden-value-9") && unspoken());
        type("gr");
        settle();
        QVERIFY(hidden() && unspoken());
        for (int i = 0; i < browser()->terminal()->rowCount(); ++i) {
            const QString line = browser()->terminal()->index(i).data(Qt::UserRole).toString()
                                 + browser()->terminal()->index(i).data(Qt::UserRole + 1).toString();
            for (const QString &secret : secrets)
                QVERIFY(!line.contains(secret));
        }
    }

    void hidingLeavesAnEmptySecretItsKeyboard() {
        openVault();
        type("o");
        press(Qt::Key_Return);
        settle();
        QVERIFY(!shown("formShow:login.password")); // nothing to show
        reach("login.password");
        type("ipw0");
        QVERIFY(shown("formShow:login.password"));
        click("formShow:login.password");
        press(Qt::Key_Escape);
        type("cc");
        press(Qt::Key_Escape);
        settle();
        QCOMPARE(draft("login.password"), QString());
        QVERIFY(!shown("formShow:login.password"));
        reach("login.totp");
        type("iSEED");
        press(Qt::Key_Escape);
        press(Qt::Key_Backtab, Qt::ShiftModifier); // the generator
        press(Qt::Key_Backtab, Qt::ShiftModifier); // the empty password
        settle();
        click("formShow:login.totp"); // hide
        settle();
        QVERIFY(typesHere());
        type("ipw1");
        QCOMPARE(draft("login.password"), QString("pw1"));
        press(Qt::Key_Escape);
        command(":q!");
        QVERIFY(!editor()->isOpen());

        edit("nopass"); // it has no one-time code either
        reach("login.password");
        type("ipw");
        press(Qt::Key_Escape);
        reach("login.totp");
        click("formShow:login.password");
        click("formShow:login.password");
        settle();
        type("iSEED");
        QCOMPARE(draft("login.totp"), QString("SEED"));
        press(Qt::Key_Tab);
        QCOMPARE(editor()->current(), QString("login.uris.0.uri"));
    }

    void hidingLeavesTheSecretThatIsTypedIn() {
        openVault();
        edit("alpha");
        reach("fields.0.value");
        type("i");
        settle();
        click("formShow:fields.0.value"); // show all
        QVERIFY(editor()->revealed());
        click("formShow:fields.0.value"); // and hide
        QVERIFY(!editor()->revealed());
        settle();
        type("add");
        QCOMPARE(open()->value("fields").toInt(), 3);
        QCOMPARE(draft("fields.0.value"), QString("addhidden-value-9"));
        QVERIFY(typesHere());
        QVERIFY(!anywhere("SEEDALPHA"));
        press(Qt::Key_Tab);
        settle();
        QVERIFY(!anywhere("hidden-value-9"));
    }

    void aRebaseStartsTheFormAnew_data() {
        QTest::addColumn<bool>("during"); // the save, or later
        QTest::newRow("during the save") << true;
        QTest::newRow("later") << false;
    }

    void aRebaseStartsTheFormAnew() {
        QFETCH(bool, during);
        QPointer<Draft> saving;
        openVault();
        editor()->setSaver([&](Draft *draft, std::function<void(bool, QString)> done) {
            saving = draft;
            m_answer = std::move(done);
        });
        edit("alpha");
        type("x");
        reach("fields.1.type");
        type("gr"); // all are shown
        press(Qt::Key_S, Qt::ControlModifier);
        const auto rebase = [&] {
            QJsonObject theirs = Fake::items()[0].toObject();
            theirs["revisionDate"] = "2026-12-31T00:00:00.000Z";
            theirs["fields"] = QJsonArray{QJsonObject{{"name", "New"}, {"value", "theirs-plain-1"}, {"type", 0}},
                                          QJsonObject{{"name", "Recovery"}, {"value", "was-hidden-2"}, {"type", 0}},
                                          QJsonObject{{"name", "Third"}, {"value", "theirs-plain-3"}, {"type", 0}}};
            const auto comparison = saving->compare(theirs);
            QVERIFY(comparison && saving->rebase(*comparison, {}));
        };
        if (during)
            rebase();
        m_answer(false, "Changed elsewhere.");
        settle();
        if (!during) {
            QCOMPARE(editor()->current(), QString("fields.1.type"));
            type("d"); // half a command
            rebase();
            editor()->rebased();
            settle();
        }
        QCOMPARE(editor()->pending(), QString());
        QCOMPARE(text("formProblem"), QString("Changed elsewhere."));
        QCOMPARE(editor()->current(), QString("name"));
        QVERIFY(typesHere());
        QCOMPARE(draft("name"), QString("lpha"));
        for (const char *value : {"theirs-plain-1", "was-hidden-2", "theirs-plain-3"})
            QVERIFY2(!anywhere(value), value);
        type("d"); // is for the name only
        press(Qt::Key_Escape);
        QCOMPARE(open()->value("fields").toInt(), 3);
        reach("fields.1.value");
        QCOMPARE(drawn("fields.1.value"), dots);
        press(Qt::Key_Return);
        settle();
        QVERIFY(anywhere("was-hidden-2"));
    }

    void aClickEndsAHalfTypedCommand() {
        openVault();
        edit("alpha");
        reach("login.uris.0.match");
        type("d");
        QCOMPARE(editor()->pending(), QString("d"));
        click("form:login.uris.1.uri");
        settle();
        QCOMPARE(editor()->pending(), QString());
        type("iX");
        press(Qt::Key_Escape);
        press(Qt::Key_Tab);
        QCOMPARE(editor()->current(), QString("login.uris.1.match"));
        type("d");
        QCOMPARE(open()->value("login.uris").toInt(), 2);
        press(Qt::Key_Escape);
        reach("login.totp"); // brings its button into view
        reach("login.uris.0.match");
        type("d");
        click("formShow:login.totp"); // a click that moves nothing
        QVERIFY(editor()->revealed());
        type("d");
        QCOMPARE(open()->value("login.uris").toInt(), 2);
        press(Qt::Key_Escape);
    }

    void compositionIsPartOfWhatIsTyped() {
        openVault();
        edit("alpha");
        type("i");
        compose("ni");
        click("form:login.username"); // another row
        settle();
        QCOMPARE(draft("name"), QString("niAlpha"));
        QCOMPARE(draft("login.username"), QString("ann@example.com"));
        press(Qt::Key_Escape);
        command(":q!");

        edit("alpha");
        type("i");
        compose("ni");
        click("item:diary"); // counts as unsaved
        settle();
        QVERIFY(shown("choicePanel"));
        QCOMPARE(draft("name"), QString("niAlpha"));
        press(Qt::Key_Escape);
        press(Qt::Key_Escape);
        command(":q!");

        edit("alpha");
        type("i");
        compose("ni");
        m_window->close();
        settle();
        QVERIFY(m_window->isVisible() && shown("choicePanel"));
        press(Qt::Key_Escape);
        press(Qt::Key_Escape);
        takeSaves();
        type("i");
        compose("ha");
        click("formSave");
        QCOMPARE(m_saves, 1);
        QVERIFY2(m_sent["name"].toString().contains("ha"), qPrintable(m_sent["name"].toString()));
    }

    void anEmptyWebsiteIsNotSaved() {
        QJsonObject mine = Fake::items()[5].toObject(); // has one website, and gets an empty one of its own
        QJsonObject login = mine["login"].toObject();
        login["uris"] = QJsonArray{Fake::site("https://nopass.example"), Fake::site("")};
        mine["login"] = login;
        serve({mine});
        openVault();
        takeSaves();
        edit("nopass");
        const auto addSite = [&] {
            reach("add:login.uris");
            press(Qt::Key_Return);
            settle();
        };
        addSite();
        command(":w"); // it was the only change
        QCOMPARE(m_saves, 0);
        QCOMPARE(message(), QString("Nothing was changed."));
        QCOMPARE(open()->value("login.uris").toInt(), 2);
        QVERIFY(!editor()->dirty());

        addSite(); // stays empty
        addSite();
        type("ihttps://x.example");
        press(Qt::Key_Escape);
        addSite();
        press(Qt::Key_Tab);
        type("l"); // only its match is set
        press(Qt::Key_Backtab, Qt::ShiftModifier);
        press(Qt::Key_Backtab, Qt::ShiftModifier);
        press(Qt::Key_Backtab, Qt::ShiftModifier);
        settle();
        QCOMPARE(draft(editor()->current()), QString("https://x.example"));
        command(":w");
        QCOMPARE(m_saves, 1);
        const QJsonArray sent = m_sent["login"].toObject()["uris"].toArray();
        QCOMPARE(sent.size(), 4);
        QCOMPARE(sent[1].toObject()["uri"].toString(), QString()); // was there before
        QCOMPARE(sent[2].toObject()["uri"].toString(), QString("https://x.example"));
        QCOMPARE(sent[3].toObject()["match"].toInt(-1), 0);
        m_answer(false, {});
        settle();
        QCOMPARE(draft(editor()->current()), QString("https://x.example"));
        QVERIFY(typesHere());
        type("x");
        QCOMPARE(draft("login.uris.3.uri"), QString("ttps://x.example"));
    }

    void nothingChangedMeansNothingUnsaved() {
        openVault();
        takeSaves();
        edit("alpha");
        reach("add:login.uris");
        press(Qt::Key_Return);
        reach("name");
        QCOMPARE(open()->value("login.uris").toInt(), 3);
        QVERIFY(anywhere("unsaved changes"));
        type("i");
        press(Qt::Key_S, Qt::ControlModifier);
        settle();
        QCOMPARE(m_saves, 0);
        QCOMPARE(message(), QString("Nothing was changed."));
        QVERIFY(!anywhere("unsaved changes"));
        QVERIFY(!exists("form:login.uris.2.uri"));
        QCOMPARE(mode(), QString("INSERT"));
        QVERIFY(typesHere());
    }

    void aFailedSaveLeavesTheFormAsItWas_data() {
        QTest::addColumn<bool>("saver");
        QTest::newRow("refused") << true;
        QTest::newRow("no saver") << false;
    }

    void aFailedSaveLeavesTheFormAsItWas() {
        QFETCH(bool, saver);
        openVault();
        if (saver)
            takeSaves();
        else
            editor()->setSaver({});
        edit("alpha");
        const auto addSite = [&](const QString &keys) {
            reach("add:login.uris");
            press(Qt::Key_Return);
            settle();
            type(keys);
        };
        addSite("");
        addSite("ihttps://y.example");
        press(Qt::Key_Escape);
        reach("login.uris.3.match");
        type("ll");
        addSite("");
        addSite("ihttps://x.example");
        press(Qt::Key_Left);
        const QJsonObject before = open()->toJson();
        press(Qt::Key_S, Qt::ControlModifier);
        settle();
        if (saver) {
            QCOMPARE(m_saves, 1);
            const QJsonArray sent = m_sent["login"].toObject()["uris"].toArray();
            QCOMPARE(sent.size(), 4);
            QCOMPARE(sent[2].toObject()["uri"].toString(), QString("https://y.example"));
            QCOMPARE(sent[3].toObject()["uri"].toString(), QString("https://x.example"));
            m_answer(false, "Refused.");
            settle();
        }
        QCOMPARE(text("formProblem"), QString(saver ? "Refused." : "Saving is not available yet."));
        QCOMPARE(open()->toJson(), before);
        QCOMPARE(editor()->current(), QString("login.uris.5.uri"));
        QVERIFY(exists("form:login.uris.4.uri"));
        QCOMPARE(mode(), QString("INSERT"));
        QVERIFY(typesHere());
        type("dd");
        QCOMPARE(draft("login.uris.5.uri"), QString("https://x.exampldde"));

        takeSaves(); // and they are still left out of the next
        press(Qt::Key_S, Qt::ControlModifier);
        QCOMPARE(m_sent["login"].toObject()["uris"].toArray().size(), 4);
        m_answer(true, {});
    }

    void aRebaseLeavesEmptyWebsitesAdded() {
        openVault();
        takeSaves();
        edit("alpha");
        reach("add:login.uris");
        press(Qt::Key_Return);
        settle();
        QJsonObject theirs = Fake::items()[0].toObject();
        theirs["revisionDate"] = "2026-12-31T00:00:00.000Z";
        QJsonObject login = theirs["login"].toObject();
        login["uris"] = QJsonArray{Fake::site("third.example"), Fake::site("github.com"), Fake::site("https://second.example/x")};
        theirs["login"] = login;
        auto *const mine = const_cast<Draft *>(editor()->draft());
        const auto comparison = mine->compare(theirs);
        QVERIFY(comparison && mine->rebase(*comparison, {}));
        editor()->rebased();
        settle();
        QCOMPARE(open()->value("login.uris").toInt(), 4);
        command(":w");
        QCOMPARE(message(), QString("Nothing was changed."));
        type("x"); // of the name
        press(Qt::Key_S, Qt::ControlModifier);
        QCOMPARE(m_saves, 1);
        QCOMPARE(m_sent["login"].toObject()["uris"].toArray(), login["uris"].toArray());
        m_answer(false, "Refused.");
    }

    void aRebaseShowsNoHiddenValueOnTheWay() {
        QPointer<Draft> saving;
        openVault();
        editor()->setSaver([&](Draft *draft, std::function<void(bool, QString)> done) {
            saving = draft;
            m_answer = std::move(done);
        });
        edit("alpha");
        reach("add:login.uris");
        press(Qt::Key_Return);
        reach("name");
        type("x");
        press(Qt::Key_S, Qt::ControlModifier);
        QJsonObject theirs = Fake::items()[0].toObject();
        theirs["revisionDate"] = "2026-12-31T00:00:00.000Z";
        theirs["fields"] = QJsonArray{QJsonObject{{"name", "Team"}, {"value", "Platform"}, {"type", 0}},
                                      QJsonObject{{"name", "Recovery"}, {"value", "was-hidden-2"}, {"type", 0}}};
        const auto comparison = saving->compare(theirs);
        QVERIFY(comparison && saving->rebase(*comparison, {}));
        auto *rows = editor()->rows();
        QStringList seen;
        const auto look = [&] {
            for (int i = 0; i < rows->rowCount(); ++i)
                seen << rows->index(i).data(rows->roleNames().key("value")).toString();
        };
        const QMetaObject::Connection all[] = {connect(rows, &QAbstractItemModel::dataChanged, this, look),
                                               connect(rows, &QAbstractItemModel::rowsInserted, this, look),
                                               connect(editor(), &Editor::changed, this, look)};
        m_answer(false, "Changed elsewhere.");
        settle();
        for (const auto &one : all)
            disconnect(one);
        QVERIFY(!seen.isEmpty());
        QVERIFY(!seen.contains("was-hidden-2"));
        QCOMPARE(open()->value("login.uris").toInt(), 3); // the empty one is still there
    }

    void anItemsOwnEmptyWebsiteStays() {
        QJsonObject mine = Fake::items()[5].toObject();
        QJsonObject login = mine["login"].toObject();
        login["uris"] = QJsonArray{Fake::site("")};
        mine["login"] = login;
        serve({mine});
        openVault();
        takeSaves();
        edit("nopass");
        reach("add:login.uris");
        press(Qt::Key_Return);
        settle();
        reach("login.uris.0.match");
        type("dd"); // the item's own
        QVERIFY(!editor()->dirty());
        reach("name");
        type("x");
        command(":w");
        QCOMPARE(m_saves, 1);
        QCOMPARE(m_sent["login"].toObject()["uris"].toArray(), login["uris"].toArray());
        m_answer(true, {});
    }

    void aLatePasswordComesToNothing() {
        const QByteArray path = "GET /generate?length=20&uppercase=true&lowercase=true&number=true&special=true";
        for (const char *made : {"made-LATE", "made-SECOND"})
            api().reply(path, {ApiReply::Ok, QJsonObject{{"data", made}}, {}});
        openVault();
        edit("alpha");
        reach("generate");
        api().hold = true;
        press(Qt::Key_Return);
        press(Qt::Key_Escape);
        press(Qt::Key_Return); // asks for another
        QTest::qWait(20);
        api().releaseOne();
        QVERIFY(!editor()->generator()->ready());
        type("G");
        press(Qt::Key_Return);
        QCOMPARE(draft("login.password"), QString("pw-alpha-1234"));
        api().release();
        QVERIFY(editor()->generator()->ready());
        press(Qt::Key_Return);
        QCOMPARE(draft("login.password"), QString("made-SECOND"));
    }

    void removingAFieldLeavesTheOthersHidden() {
        openVault();
        edit("alpha");
        reach("add:fields");
        press(Qt::Key_Return);
        settle();
        type("iLast");
        press(Qt::Key_Tab);
        press(Qt::Key_Tab);
        type("ionce-hidden");
        press(Qt::Key_Escape);
        reach("fields.3.type");
        type("lh"); // hidden, and a text again, which stays dots
        QCOMPARE(open()->value("fields.3.type").toInt(), 0);
        QCOMPARE(drawn("fields.3.value"), dots);
        reach("fields.1.type");
        type("dd"); // one before it
        QCOMPARE(draft("fields.2.value"), QString("once-hidden"));
        QCOMPARE(drawn("fields.2.value"), dots);
        QVERIFY(!anywhere("once-hidden"));
    }

    void anotherFormsAnswerComesToNothing() {
        openVault();
        takeSaves();
        edit("alpha");
        type("x");
        press(Qt::Key_S, Qt::ControlModifier);
        const auto first = m_answer;
        m_backend->lock();
        unlock();
        QTRY_VERIFY(editor()->isOpen()); // it was kept
        command(":q!");
        edit("diary");
        type("x");
        press(Qt::Key_S, Qt::ControlModifier);
        QCOMPARE(m_saves, 2);
        first(true, "The first.");
        settle();
        QVERIFY(editor()->isOpen() && editor()->saving());
        QCOMPARE(draft("name"), QString("iary"));
    }

    void copyingFromTheForm() {
        openVault();
        edit("alpha");
        const auto both = Qt::ControlModifier | Qt::ShiftModifier;
        clearClip();
        type("yyx");
        QCOMPARE(clip(), QString("before")); // stays in the app
        press(Qt::Key_C, both);
        QCOMPARE(clip(), QString("lpha"));
        QVERIFY(!clipIsSecret());
        reach("login.password");
        press(Qt::Key_Return);
        settle();
        press(Qt::Key_C, both);
        QCOMPARE(clip(), QString("pw-alpha-1234"));
        QVERIFY(clipIsSecret());
        QCOMPARE(browser()->secretCopied(), QString("Password"));
        reach("fields.1.value"); // by its own name, as in the details
        press(Qt::Key_C, both);
        QCOMPARE(clip(), QString("Platform"));
        QCOMPARE(message(), QString("Team copied"));
        QVERIFY(clipIsSecret());
        clearClip();
        reach("notes");
        press(Qt::Key_C, both);
        QVERIFY(clip() != "before" && clipIsSecret());
    }

    void pastesFromTheClipboard() {
        openVault();
        edit("alpha");
        const auto copied = [](const QString &text) { QGuiApplication::clipboard()->setText(text); };
        copied("XY");
        type("p");
        QCOMPARE(draft("name"), QString("AXYlpha"));
        type("u");
        press(Qt::Key_V, Qt::ControlModifier); // Super+V sends it
        QCOMPARE(draft("name"), QString("XYAlpha"));
        type("u");
        press(Qt::Key_Insert, Qt::ShiftModifier);
        QCOMPARE(draft("name"), QString("XYAlpha"));
        type("u");
        press(Qt::Key_V, Qt::ControlModifier | Qt::ShiftModifier);
        QCOMPARE(draft("name"), QString("XYAlpha"));
        type("u");
        type("A");
        press(Qt::Key_V, Qt::ControlModifier);
        type("p"); // a letter, while typing
        press(Qt::Key_Escape);
        QCOMPARE(draft("name"), QString("AlphaXYp"));
        type("u");
        QCOMPARE(draft("name"), QString("Alpha"));
        type("vp"); // in place of what is selected
        QCOMPARE(draft("name").count("XY"), 1);
        type("u");

        // Whichever is newer: what was cut here, or what was copied elsewhere.
        type("0xp");
        QCOMPARE(draft("name"), QString("lApha"));
        copied("new");
        type("0P");
        QCOMPARE(draft("name"), QString("newlApha"));
        type("0xp");
        QCOMPARE(draft("name"), QString("enwlApha"));
        QCOMPARE(clip(), QString("new")); // cutting leaves it alone
        // A break at the end, as a terminal gives it, is no part of a name.
        copied("end\n");
        type("$p");
        QCOMPARE(draft("name"), QString("enwlAphaend"));
        clearClip();
    }

    void pastesIntoAHiddenSecret_data() {
        QTest::addColumn<int>("key");
        QTest::addColumn<int>("held");
        QTest::addColumn<QString>("result");
        QTest::newRow("p") << int(Qt::Key_P) << 0 << "pNEWw-alpha-1234";
        QTest::newRow("Ctrl+V") << int(Qt::Key_V) << int(Qt::ControlModifier) << "NEWpw-alpha-1234";
    }

    void pastesIntoAHiddenSecret() {
        QFETCH(int, key);
        QFETCH(int, held);
        QFETCH(QString, result);
        openVault();
        edit("alpha");
        reach("login.password");
        QGuiApplication::clipboard()->setText("NEW");
        type("yp"); // means something else
        QCOMPARE(draft("login.password"), QString("pw-alpha-1234"));
        press(key, Qt::KeyboardModifiers(held));
        settle();
        QCOMPARE(draft("login.password"), result);
        QCOMPARE(text("barMode"), QString("NORMAL"));
        type("u");
        QCOMPARE(draft("login.password"), QString("pw-alpha-1234"));
        reach("login.uris.0.match"); // no text, so nothing to paste into
        press(key, Qt::KeyboardModifiers(held));
        press(Qt::Key_V, Qt::ControlModifier);
        QVERIFY(!editor()->dirty());
        clearClip();
    }

    void pastesLinesIntoANote() {
        openVault();
        edit("diary");
        reach("notes");
        QGuiApplication::clipboard()->setText("one\ntwo\n");
        type("p"); // whole lines go below
        QCOMPARE(draft("notes"), QString("dear diary\r\none\ntwo\nnothing happened").replace("diary\r\none", "diary\none").replace("two\nnothing", "two\r\nnothing"));
        clearClip();
    }

    void lockingClosesTheForm() {
        openVault();
        takeSaves();
        edit("alpha");
        type("cc");
        type("drafted-name");
        press(Qt::Key_Escape);
        reach("login.password");
        press(Qt::Key_Return);
        settle();
        type("cc");
        type("drafted-secret");
        QVERIFY(anywhere("drafted-secret"));
        QSignalSpy destroyed(editor()->draft(), &QObject::destroyed);
        m_backend->lock(); // no question
        QCOMPARE(destroyed.size(), 1);
        QVERIFY(!editor()->busy());
        settle();
        for (const char *text : {"drafted-secret", "drafted-name", "pw-alpha-1234", "SEEDALPHA"})
            QVERIFY(!anywhere(text));
        unlock();
        QTRY_VERIFY(editor()->isOpen()); // what comes back is in tst_locking
        QVERIFY(!anywhere("drafted-secret"));
        command(":q!");

        // During a save, whose answer then comes to nothing.
        edit("alpha");
        type("x");
        press(Qt::Key_S, Qt::ControlModifier);
        QCOMPARE(m_saves, 1);
        m_window->close(); // waits for the save
        m_backend->lock();
        m_answer(true, "Too late.");
        settle();
        QVERIFY(m_window->isVisible());
        QVERIFY(message() != "Too late.");
        unlock();
        QTRY_VERIFY(editor()->isOpen());
        QVERIFY(!editor()->saving() && message() != "Too late.");
        command(":q!");

        // And with a question open.
        edit("alpha");
        type("x");
        command(":q");
        m_backend->lock();
        QVERIFY(!editor()->busy());
    }

    void aSyncLeavesTheDraftAlone() {
        openVault();
        edit("alpha");
        type("iMy ");
        QJsonArray others = Fake::items();
        others[0] = Fake::login("alpha", "Theirs", {{"password", "their-pw"}});
        serve(others);
        browser()->vault()->load([](bool) {});
        settle();
        QCOMPARE(browser()->vault()->item("alpha")->name(), QString("Theirs"));
        QCOMPARE(draft("name"), QString("My Alpha"));
        QCOMPARE(draft("login.password"), QString("pw-alpha-1234"));
        QVERIFY(typesHere());
        QCOMPARE(mode(), QString("INSERT"));

        others.removeFirst(); // now another item is the open one
        serve(others);
        browser()->vault()->load([](bool) {});
        settle();
        QVERIFY(browser()->item()->id() != "alpha");
        QCOMPARE(draft("name"), QString("My Alpha"));
        QCOMPARE(open()->toJson()["id"].toString(), QString("alpha"));
        QVERIFY(typesHere());
        serve({}); // and none at all
        browser()->vault()->load([](bool) {});
        settle();
        QVERIFY(shown("editForm") && typesHere());
        type("new ");
        QCOMPARE(draft("name"), QString("My new Alpha"));
        press(Qt::Key_Escape);
        command(":q!");
        QCOMPARE(browser()->pane(), int(Items));
    }

    void heldKeysDoNothingTwice() {
        openVault();
        select("alpha");
        type("i");
        repeat(Qt::Key_I, "i");
        settle();
        repeat(Qt::Key_I, "i");
        QCOMPARE(mode(), QString("NORMAL"));
        reach("login.password");
        type("i");
        settle();
        repeat(Qt::Key_I, "i");
        QCOMPARE(draft("login.password"), QString("pw-alpha-1234"));
    }

    void formsFit() {
        openVault();
        for (const char *id : {"alpha", "diary", "bank", "me"}) {
            for (const int width : widths) {
                m_window->resize(width, 460);
                settle();
                edit(id);
                checkInside(QString("%1 at %2").arg(id).arg(width));
                command(":q");
            }
        }
    }
};

static const bool offscreen = qputenv("QT_QPA_PLATFORM", "offscreen");

QTEST_MAIN(FormTests)
#include "tst_form.moc"
