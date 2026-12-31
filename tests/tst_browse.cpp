#include "browsefixture.h"

namespace {

constexpr int widths[] = {1420, 700, 460, 360};
const auto Folders = ListKeys::Sidebar, Items = ListKeys::Items, Details = ListKeys::Details;

} // namespace

// Getting around: layouts, keys, searches and the mouse.
class BrowseTests : public BrowseFixture {
    Q_OBJECT

private:
    QStringList placeKeys() { return browser()->places()->keys(); }
    QString place() { return placeKeys().value(browser()->placeRow()); }
    QStringList names(RowModel *model) {
        QStringList all;
        for (int row = 0; row < model->rowCount(); ++row)
            all << model->index(row).data(model->roleNames().key("name")).toString();
        return all;
    }
    QStringList folderNames() { return names(browser()->places()); }
    void wheel(const QString &over, int steps) {
        const QPointF at = middle(item(over));
        QWheelEvent event(at, m_window->mapToGlobal(at), {}, {0, steps * 120}, Qt::NoButton, Qt::NoModifier,
                          Qt::NoScrollPhase, false);
        event.setTimestamp(m_wheelTime += 1000); // without one, a list takes it for a repeat
        QCoreApplication::sendEvent(m_window, &event);
    }
    qreal scroll(const QString &list) { return item(list)->property("contentY").toReal(); }
    void serveMany() {
        QJsonArray items;
        for (int i = 0; i < 80; ++i)
            items << Fake::login(QString("n%1").arg(i, 2, 10, QChar('0')), QString("Number %1").arg(i, 2, 10, QChar('0')),
                                 {{"username", "user"}});
        serve(items);
    }

    void widthsAndVaults() {
        QTest::addColumn<int>("width");
        QTest::addColumn<bool>("filled");
        for (const int width : {1420, 700, 400})
            for (const bool filled : {false, true})
                QTest::addRow("%s vault at %d", filled ? "filled" : "empty", width) << width << filled;
    }
    void openAt(int width, bool filled, bool more = false) {
        if (filled && more)
            serveAll();
        else
            serve(filled ? Fake::items() : QJsonArray());
        openWindow();
        m_window->resize(width, 700);
        unlock();
    }

    // The row under the cursor is what is listed, all of it.
    void checkOpen(const QString &key, const QString &how) {
        QVERIFY2(place() == key, qPrintable(how + ": on " + place() + ", not " + key));
        const bool type = key.startsWith("type:");
        QVERIFY2(browser()->openPlace() == (type ? QString("all") : key), qPrintable(how + ": " + browser()->openPlace()));
        QCOMPARE(browser()->openType(), type ? key : QString());
        const auto *rows = browser()->places();
        QCOMPARE(browser()->items()->rowCount(),
                 rows->index(browser()->placeRow()).data(rows->roleNames().key("count")).toInt());
        QCOMPARE(browser()->pane(), int(Folders));
    }
    void goToPlace(const QString &key) {
        type("hgg");
        for (int i = 0; i < 20 && place() != key; ++i)
            type("j");
        QCOMPARE(place(), key);
    }
    void serveAll() {
        const QJsonObject gone{{"deletedDate", "2026-01-01"}}, away{{"archivedDate", "2026-01-01"}};
        serve(Fake::items(), Fake::folders(), {Fake::login("gone", "Gone", {}, gone), Fake::thing(2, "old", "Old", gone)},
              {Fake::login("away", "Away", {}, away)});
    }

    ulong m_wheelTime = 1000000; // later than any click

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }
    void init() { start(); }
    void cleanup() { stop(); }

    void readsBeforeTheSyncAndAfter() {
        serve(Fake::items());
        openVault();
        QByteArrayList paths;
        for (const auto &call : api().calls)
            paths << call.path;
        const QByteArrayList reading{"/list/object/items", "/list/object/items?archived", "/list/object/items?trash",
                                     "/list/object/items?trash&archived", "/list/object/folders"};
        QCOMPARE(paths, (QByteArrayList{"/unlock"} + reading + QByteArrayList{"/status", "/sync"} + reading));
        QCOMPARE(browser()->items()->rowCount(), 10);
        QCOMPARE(browser()->itemRow(), 0);
        QCOMPARE(browser()->pane(), int(Items));
        QVERIFY(shown("item:alpha"));
        QVERIFY(!browser()->syncing());
    }

    void syncKeepsThePlace() {
        serveMany();
        openVault();
        m_window->resize(1420, 600);
        press(Qt::Key_Slash);
        type("number\r");
        type("40Gkk");
        press(Qt::Key_L);
        type("j");
        const auto before = std::make_tuple(browser()->item()->id(), currentField(), browser()->pane(), browser()->search());
        QCOMPARE(std::get<0>(before), QString("n37"));
        const qreal at = item("item:n37")->mapToScene({0, 0}).y();
        QVERIFY(scroll("itemsList") > 0);

        QJsonArray items;
        for (int i = 0; i < 5; ++i)
            items << Fake::login(QString("a%1").arg(i), QString("A number %1").arg(i), {{"username", "new"}});
        for (int i = 0; i < 80; ++i)
            if (i != 20)
                items << Fake::login(QString("n%1").arg(i, 2, 10, QChar('0')),
                                     QString("Number %1").arg(i, 2, 10, QChar('0')), {{"username", "newer"}});
        serve(items);
        type("gs");
        settle();
        QCOMPARE(calls("/sync"), 2);
        QVERIFY(!browser()->syncing());
        QCOMPARE(browser()->items()->rowCount(), 84);
        QCOMPARE(std::make_tuple(browser()->item()->id(), currentField(), browser()->pane(), browser()->search()), before);
        QCOMPARE(browser()->itemRow(), 41);
        QCOMPARE(value("login.username"), QString("newer"));
        QCOMPARE(item("item:n37")->mapToScene({0, 0}).y(), at);
    }

    void failureSaysSoAndTriesAgain() {
        const ApiReply no{ApiReply::Refused, {}, "raw text of bw"};
        for (const char *path : {"items", "items?archived", "items?trash", "items?trash&archived", "folders"}) {
            api().reply(QByteArray("GET /list/object/") + path, no); // the first reading and the second
            api().reply(QByteArray("GET /list/object/") + path, no);
        }
        serve(Fake::items());
        openVault();
        QVERIFY(browser()->problem().contains("could not be read"));
        QVERIFY(browser()->problem().contains("gs"));
        QVERIFY(shown("problem"));
        QCOMPARE(text("problem"), browser()->problem());
        QVERIFY(shown("itemsNote"));
        QVERIFY(!anywhere("raw text"));
        type("j"); // not that nothing is there: nobody knows
        QCOMPARE(message(), browser()->problem());
        QVERIFY(browser()->refused());
        type("gs");
        settle();
        QCOMPARE(browser()->items()->rowCount(), 10);
        QCOMPARE(browser()->problem(), QString());
        QVERIFY(!shown("problem"));
        QVERIFY(!shown("itemsNote"));
    }

    void failedSyncKeepsWhatThereIs() {
        serve(Fake::items());
        openWindow();
        api().reply("POST /sync", {ApiReply::Refused, {}, "raw"}); // after the unlock's own
        unlock();
        QCOMPARE(browser()->problem(), QString());
        type("gs");
        settle();
        QVERIFY(browser()->problem().contains("out of date"));
        QCOMPARE(browser()->items()->rowCount(), 10);
        QCOMPARE(browser()->item()->id(), QString("alpha"));
        // Only what `bw` has here can be read, but that must work without the network.
        QCOMPARE(calls("/list/object/items"), 3);
    }

    // The login was revoked or has expired. Then bw refuses the sync, forgets
    // the account, and gives nothing usable any more but its status.
    void endedLoginIsSaid_data() {
        QTest::addColumn<bool>("first"); // the unlock's own sync, or a later one
        QTest::newRow("first sync") << true;
        QTest::newRow("later sync") << false;
    }

    void endedLoginIsSaid() {
        QFETCH(bool, first);
        serve(Fake::items());
        openVault();
        settle();
        if (first)
            api().reply("GET /status", statusReply()); // for whose vault it is
        api().reply("POST /sync", {ApiReply::Refused, {}, "Syncing failed: {\"statusCode\":401}"});
        api().reply("GET /status", {ApiReply::Ok, QJsonObject{{"object", "template"}, {"template", QJsonObject{
            {"lastSync", QJsonValue::Null}, {"serverUrl", QJsonValue::Null}, {"status", "unauthenticated"}}}}, {}});
        if (first) {
            QTest::keyClick(m_window, Qt::Key_L, Qt::ControlModifier);
            unlock();
        } else {
            type("gs");
        }
        settle();
        for (const char *path : {"GET /list/object/items", "GET /list/object/folders"})
            api().reply(path, {ApiReply::Unknown, {}, {}});
        QVERIFY2(browser()->problem().contains("login has ended"), qPrintable(browser()->problem()));
        QVERIFY(browser()->problem().contains("Log out and in again"));
        QVERIFY(!browser()->problem().contains("401"));
        QCOMPARE(browser()->items()->rowCount(), 10); // to read and copy
        // Now bw takes a sync for done, though it does nothing.
        api().reply("POST /sync", {ApiReply::Ok, {}, {}});
        type("gs");
        settle();
        QVERIFY(browser()->problem().contains("login has ended"));
        m_settings->setEditingEnabled(true);
        type("i");
        settle();
        QVERIFY(browser()->refused() && message().contains("login has ended"));
        // That ends with the lock.
        QTest::keyClick(m_window, Qt::Key_L, Qt::ControlModifier);
        QVERIFY(!browser()->problem().contains("login has ended"));
    }

    void failingAgainMentionsTheLogin() {
        serve(Fake::items());
        openVault();
        api().reply("POST /sync", {ApiReply::Refused, {}, "raw"});
        type("gs");
        settle();
        QVERIFY(browser()->problem().contains("out of date") && !browser()->problem().contains("login"));
        type("gs");
        settle();
        QVERIFY(browser()->problem().contains("out of date") && browser()->problem().contains("your login may have ended"));
        api().reply("POST /sync", {ApiReply::Ok, {}, {}});
        type("gs");
        settle();
        QCOMPARE(browser()->problem(), QString());
        api().reply("POST /sync", {ApiReply::Refused, {}, "raw"});
        type("gs");
        settle();
        QVERIFY(!browser()->problem().contains("login")); // counted anew
    }

    void threeLayouts_data() {
        QTest::addColumn<int>("width");
        for (const int width : widths)
            QTest::addRow("%d", width) << width;
    }

    void threeLayouts() {
        QFETCH(int, width);
        serve(Fake::items());
        openVault();
        m_window->resize(width, 700);
        const auto visible = [&] {
            settle();
            return QList<bool>{shown("placesPane"), shown("itemsPane"), shown("detailsPane")};
        };
        const auto reach = [&](const char *name) {
            return item(name)->mapRectToScene(QRectF(0, 0, item(name)->width(), item(name)->height()));
        };
        const bool wide = width >= 980, narrow = width < 580;
        for (const int pane : {Folders, Items, Details}) {
            browser()->goTo(pane);
            const QList<bool> now = visible();
            if (wide)
                QCOMPARE(now, (QList<bool>{true, true, true}));
            else if (narrow)
                QCOMPARE(now, (QList<bool>{pane == Folders, pane == Items, pane == Details}));
            else
                QCOMPARE(now, (QList<bool>{pane == Folders, true, true}));
            const char *names[] = {"placesPane", "itemsPane", "detailsPane"};
            for (int i = 0; i < 3; ++i) {
                if (!now[i])
                    continue;
                const QRectF at = reach(names[i]);
                QVERIFY2(at.left() >= 0 && at.right() <= width && at.top() >= 0 && at.bottom() <= 700, names[i]);
                QVERIFY2(at.width() >= 200 && at.height() > 500, names[i]);
            }
            if (narrow)
                QCOMPARE(reach(names[pane]).width(), qreal(width));
            checkInside(QString("%1, pane %2").arg(width).arg(pane));
        }
        if (!narrow)
            QCOMPARE(reach("itemsPane").right(), reach("detailsPane").left());
        if (wide)
            QCOMPARE(reach("placesPane").right(), reach("itemsPane").left());
    }

    void resizeKeepsSelection() {
        serveMany();
        openVault();
        m_window->resize(1420, 600);
        goToPlace("type:1");
        const QString logins = place();
        type("l");
        type("50Glj");
        const qreal at = scroll("itemsList");
        for (const int width : {700, 460, 360, 460, 700, 1420}) {
            m_window->resize(width, 600);
            settle();
            QCOMPARE(browser()->item()->id(), QString("n49"));
            QCOMPARE(currentField(), QString("login.username"));
            QCOMPARE(browser()->pane(), int(Details));
            QCOMPARE(place(), logins);
            QCOMPARE(scroll("itemsList"), at);
            QVERIFY(shown("field:login.username"));
            type("l"); // the keyboard is still there, and works
            QCOMPARE(currentField(), QString("login.username"));
        }
        // An open text stays open too, with its cursor.
        type("\rll");
        for (const int width : {360, 700, 1420}) {
            m_window->resize(width, 600);
            settle();
            QCOMPARE(browser()->textKey(), QString("login.username"));
            QCOMPARE(item("openText")->property("cursorStart").toInt(), 2);
            QVERIFY(item("openText")->hasActiveFocus());
        }
    }

    void movesAndCounts() {
        serveMany();
        openVault();
        m_window->resize(1420, 600);
        type("5j");
        QCOMPARE(browser()->itemRow(), 5);
        type("12G");
        QCOMPARE(browser()->itemRow(), 11);
        type("G");
        QCOMPARE(browser()->itemRow(), 79);
        QTRY_VERIFY(shown("item:n79"));
        const QRectF last = item("item:n79")->mapRectToItem(item("itemsList"), {0, 0, 10, item("item:n79")->height()});
        QVERIFY(last.top() >= 0 && last.bottom() <= item("itemsList")->height());
        type("jk200k");
        QCOMPARE(browser()->itemRow(), 0);
        press(Qt::Key_D, Qt::ControlModifier);
        const int half = browser()->itemRow();
        QVERIFY(half >= 3 && half < 10);
        press(Qt::Key_PageDown);
        QCOMPARE(browser()->itemRow(), 2 * half);
        press(Qt::Key_U, Qt::ControlModifier);
        QCOMPARE(browser()->itemRow(), half);
        type("gg");
        QCOMPARE(browser()->itemRow(), 0);
        type("h");
        QCOMPARE(browser()->pane(), int(Folders));
        type("h2j");
        QCOMPARE(browser()->placeRow(), 2);
        type("gg2l");
        QCOMPARE(browser()->pane(), int(Details));
        type("lG");
        QCOMPARE(currentField(), QString("login.username"));
        press(Qt::Key_Escape);
        QCOMPARE(browser()->pane(), int(Items));
    }

    void longNotesScroll() {
        QStringList lines;
        for (int i = 0; i < 200; ++i)
            lines << QString("line %1").arg(i);
        serve({Fake::login("one", "One", {{"username", "u"}}, {{"notes", lines.join('\n')}})});
        openVault();
        m_window->resize(700, 500);
        type("lG");
        QCOMPARE(currentField(), QString("notes"));
        settle();
        const qreal top = scroll("fieldsList");
        press(Qt::Key_D, Qt::ControlModifier);
        const qreal half = scroll("fieldsList") - top;
        QVERIFY2(half > 100 && half < 500, qPrintable(QString::number(half)));
        type("2");
        press(Qt::Key_D, Qt::ControlModifier);
        QCOMPARE(scroll("fieldsList"), top + 3 * half);
        QCOMPARE(currentField(), QString("notes"));
        for (int i = 0; i < 40; ++i)
            press(Qt::Key_D, Qt::ControlModifier);
        const qreal end = item("fieldsList")->property("contentHeight").toReal() - item("fieldsList")->height();
        QCOMPARE(scroll("fieldsList"), end);
        for (int i = 0; i < 60; ++i)
            press(Qt::Key_U, Qt::ControlModifier);
        QCOMPARE(scroll("fieldsList"), 0.0);
        QCOMPARE(currentField(), QString("name"));
        // Inside the text the view follows the cursor.
        type("G\r");
        type("G");
        settle();
        QCOMPARE(scroll("fieldsList"), end);
        type("gg");
        settle();
        QVERIFY(scroll("fieldsList") < 200);
    }

    void searchEnterAndEscLeaveField_data() {
        QTest::addColumn<int>("key");
        QTest::newRow("Enter") << int(Qt::Key_Return);
        QTest::newRow("Esc") << int(Qt::Key_Escape);
    }

    void searchEnterAndEscLeaveField() {
        QFETCH(int, key);
        serve(Fake::items());
        openVault();
        type("jj");
        press(Qt::Key_Slash);
        QVERIFY(browser()->searching());
        QVERIFY(item("itemSearch")->hasActiveFocus());
        type("e"); // filters while typing, and is no key of the lists
        const int some = browser()->items()->rowCount();
        QVERIFY(some < 10 && some > 1);
        type("xamp");
        QCOMPARE(browser()->items()->rowCount(), 4);
        QCOMPARE(browser()->itemRow(), 0);
        press(key);
        QVERIFY(!browser()->searching());
        QCOMPARE(browser()->pane(), int(Items));
        QCOMPARE(browser()->items()->rowCount(), 4);
        QCOMPARE(text("itemSearch"), QString("examp"));
        type("n");
        QCOMPARE(browser()->itemRow(), 1);
        type("NN"); // round the end
        QCOMPARE(browser()->itemRow(), 3);
        const QString id = browser()->item()->id();
        // Again, over what was typed before.
        press(Qt::Key_Slash);
        type("zzz");
        QCOMPARE(browser()->items()->rowCount(), 0);
        QVERIFY(shown("itemsNote"));
        QCOMPARE(text("itemsNote"), QString("Nothing found."));
        QCOMPARE(browser()->item()->id(), QString());
        press(key);
        press(Qt::Key_Slash);
        type("examp");
        press(key);
        type("N");
        QCOMPARE(browser()->item()->id(), id);
        press(Qt::Key_Escape);
        QCOMPARE(browser()->search(), QString());
        QCOMPARE(text("itemSearch"), QString());
        QCOMPARE(browser()->items()->rowCount(), 10);
        QCOMPARE(browser()->item()->id(), id);
        type("n");
        QCOMPARE(browser()->item()->id(), id);
        QVERIFY(browser()->refused());
    }

    void searchHereAndEverywhere() {
        serve(Fake::items());
        openVault();
        type("gf");
        for (int i = 0; i < 20 && place() != "folder:f-work"; ++i)
            type("j");
        type("\r");
        QCOMPARE(browser()->pane(), int(Items));
        QCOMPARE(browser()->openPlace(), QString("folder:f-work"));
        QCOMPARE(browser()->items()->keys(), (QStringList{"alpha", "guarded"}));
        press(Qt::Key_Slash);
        type("example\r");
        QCOMPARE(browser()->items()->keys(), (QStringList{"alpha", "guarded"}));
        QVERIFY(!browser()->wholeVault());
        type("lg/");
        QVERIFY(browser()->wholeVault());
        QVERIFY(item("itemSearch")->hasActiveFocus());
        QCOMPARE(browser()->items()->rowCount(), 4);
        type("me\r");
        QVERIFY(browser()->items()->keys().contains("me"));
        press(Qt::Key_Escape);
        QVERIFY(!browser()->wholeVault());
        QCOMPARE(browser()->items()->keys(), (QStringList{"alpha", "guarded"}));
    }

    void folderSearch() {
        serve(Fake::items());
        openVault();
        type("gf");
        press(Qt::Key_Slash);
        QVERIFY(item("folderSearch")->hasActiveFocus());
        type("serv");
        QCOMPARE(folderNames(), (QStringList{"Work", "Servers"}));
        QCOMPARE(place(), QString("folder:f-servers")); // and not its parent
        QCOMPARE(browser()->openPlace(), QString("all")); // nothing is opened yet
        press(Qt::Key_Escape);
        QCOMPARE(browser()->pane(), int(Folders));
        QCOMPARE(folderNames(), (QStringList{"Work", "Servers"}));
        QCOMPARE(browser()->openPlace(), QString("folder:f-servers"));
        QCOMPARE(browser()->items()->keys(), QStringList{"diary"});
        type("h");
        press(Qt::Key_Escape);
        QVERIFY(folderNames().size() > 5);
        QCOMPARE(place(), QString("folder:f-servers"));
        QCOMPARE(browser()->pane(), int(Folders));
        press(Qt::Key_Slash);
        type("nothing like it\r");
        QCOMPARE(browser()->placeRow(), -1);
        QVERIFY(shown("placesNote"));
        type("jGyy"); // with nothing there
        QCOMPARE(browser()->openPlace(), QString("folder:f-servers"));
        QCOMPARE(clip(), QString("before"));
        press(Qt::Key_Slash);
        type("OR\r"); // Work, and Servers under it by its full name
        type("n");
        QCOMPARE(place(), QString("folder:f-servers"));
        type("n");
        QCOMPARE(place(), QString("folder:f-work"));
    }

    void folderAndTypeTogether() {
        serve(Fake::items(), Fake::folders(), {Fake::thing(2, "old", "Old note", {{"deletedDate", "2026-01-01"}}),
                                              Fake::login("gone", "Gone", {}, {{"deletedDate", "2026-01-01"}})});
        openVault();
        const auto open = [&](const QString &key) {
            browser()->goTo(Folders);
            browser()->clickPlace(browser()->places()->rowOf(key));
        };
        open("folder:f-servers");
        QCOMPARE(browser()->heading(), QString("Servers"));
        open("type:1");
        QCOMPARE(browser()->openPlace(), QString("folder:f-servers"));
        QCOMPARE(browser()->openType(), QString("type:1"));
        QCOMPARE(browser()->heading(), QString("Servers · Logins"));
        QVERIFY(browser()->items()->keys().isEmpty());
        QCOMPARE(browser()->item()->id(), QString());
        open("type:2");
        QCOMPARE(browser()->items()->keys(), QStringList{"diary"});
        open("type:2"); // once more lets it go
        QCOMPARE(browser()->openType(), QString());
        open("type:3");
        open("trash");
        QCOMPARE(browser()->openType(), QString());
        QCOMPARE(browser()->items()->keys(), (QStringList{"gone", "old"}));
        open("type:2");
        QCOMPARE(browser()->items()->keys(), QStringList{"old"});
        open("all");
        QCOMPARE(browser()->items()->rowCount(), 10);
        QCOMPARE(browser()->heading(), QString("All items"));
    }

    void emptyPlacesSaySo() {
        serve({});
        openVault();
        QVERIFY(text("itemsNote").startsWith("The vault is empty. "));
        QVERIFY(shown("detailsNote"));
        type("lyyypgxgr\r"); // nothing to do any of it to
        QCOMPARE(browser()->pane(), int(Items));
        QCOMPARE(clip(), QString("before"));
        browser()->goTo(Folders);
        browser()->clickPlace(browser()->places()->rowOf("folder:f-home"));
        QVERIFY(text("itemsNote").startsWith("This folder is empty. "));
        browser()->clickPlace(browser()->places()->rowOf("trash"));
        QCOMPARE(text("itemsNote"), QString("The trash is empty."));
        browser()->clickPlace(browser()->places()->rowOf("favourites"));
        QCOMPARE(text("itemsNote"), QString("No items here."));
    }

    void clickStaysInTheFolderList_data() { widthsAndVaults(); }
    void clickStaysInTheFolderList() {
        QFETCH(int, width);
        QFETCH(bool, filled);
        openAt(width, filled);
        for (const QString key : {"favourites", "none", "folder:f-work", "all", "type:1", "all"}) {
            if (width < 980 && browser()->pane() != Folders)
                click("openFoldersBack");
            click("place:" + key);
            settle();
            QCOMPARE(place(), key);
            if (width < 980) { // they covered the items
                QCOMPARE(browser()->pane(), int(Items));
                QVERIFY(item("itemsPane")->hasActiveFocus());
                continue;
            }
            QCOMPARE(browser()->pane(), int(Folders));
            QVERIFY(item("placesPane")->hasActiveFocus());
            const int row = browser()->placeRow();
            type("j");
            QCOMPARE(browser()->placeRow(), row + 1);
            type("k");
            QCOMPARE(browser()->placeRow(), row);
        }
        QCOMPARE(browser()->openPlace(), QString("all"));
        QCOMPARE(browser()->openType(), QString());
        if (width >= 980)
            type("l");
        type("j");
        QCOMPARE(browser()->itemRow(), filled ? 1 : -1);
    }

    void enterStaysIfThereIsNothing_data() { widthsAndVaults(); }
    void enterStaysIfThereIsNothing() {
        QFETCH(int, width);
        QFETCH(bool, filled);
        openAt(width, filled);
        for (const QString key : {"folder:f-home", "folder:f-work"}) {
            type("hgg");
            for (int i = 0; i < 20 && place() != key; ++i)
                type("j");
            press(Qt::Key_Return);
            settle();
            QCOMPARE(browser()->openPlace(), key);
            const bool any = filled && key == "folder:f-work";
            QCOMPARE(browser()->items()->rowCount(), any ? 2 : 0);
            const bool stays = width >= 980 && !any;
            QCOMPARE(browser()->pane(), int(stays ? Folders : Items));
            QVERIFY(item(stays ? "placesPane" : "itemsPane")->hasActiveFocus());
        }
    }

    void startsWhereThereIsSomething_data() {
        QTest::addColumn<int>("width");
        QTest::addColumn<bool>("filled");
        QTest::addColumn<bool>("arrives");
        QTest::addColumn<QString>("meanwhile");
        for (const int width : {1420, 700, 400}) {
            QTest::addRow("filled at %d", width) << width << true << true << "";
            QTest::addRow("empty at %d", width) << width << false << false << "";
            for (const char *meanwhile : {"", "key", "click", "resize"})
                QTest::addRow("arrives at %d %s", width, meanwhile) << width << false << true << meanwhile;
        }
    }
    void startsWhereThereIsSomething() {
        QFETCH(int, width);
        QFETCH(bool, filled);
        QFETCH(bool, arrives);
        QFETCH(QString, meanwhile);
        serve(filled ? Fake::items() : QJsonArray()); // the first reading
        serve(arrives ? Fake::items() : QJsonArray()); // and the one after the sync
        openWindow();
        m_window->resize(width, 700);
        api().hold = true;
        m_backend->session()->unlock(Fake::masterPassword);
        for (int i = 0; i < 50 && !(filled ? browser()->items()->rowCount() : browser()->itemsNote().startsWith("The vault is empty.")); ++i) {
            QTest::qWait(1);
            api().releaseOne();
        }
        settle();
        QVERIFY(browser()->syncing());
        const auto check = [&](int pane) {
            settle();
            QCOMPARE(browser()->pane(), pane);
            QVERIFY(item(pane == Folders ? "placesPane" : "itemsPane")->hasActiveFocus());
        };
        const int first = width >= 980 && !filled ? Folders : Items;
        check(first);
        if (meanwhile == "key") {
            type("j");
            QCOMPARE(message().isEmpty(), first == Folders);
        } else if (meanwhile == "click") {
            click("itemsNote"); // does nothing
        } else if (meanwhile == "resize") {
            m_window->resize(width == 1420 ? 700 : 1420, 700);
            check(width == 1420 ? Items : Folders);
        }
        api().release();
        settle();
        QVERIFY(!browser()->syncing());
        const bool moved = meanwhile == "key" && first == Folders; // to the favourites
        QCOMPARE(browser()->openPlace(), QString(moved ? "favourites" : "all"));
        QCOMPARE(browser()->items()->rowCount(), !arrives ? 0 : moved ? 1 : 10);
        const bool left = meanwhile == "key" || meanwhile == "click";
        check(arrives && !left ? int(Items) : first);
        QCOMPARE(message(), QString()); // what it said of the empty list is over
    }

    void emptyListIsNotDead_data() { widthsAndVaults(); }
    void emptyListIsNotDead() {
        QFETCH(int, width);
        QFETCH(bool, filled);
        openAt(width, filled);
        if (filled) {
            press(Qt::Key_Slash);
            type("zzz\r");
        } else if (width >= 980) {
            type("l");
        }
        const auto check = [&](const QString &keys) {
            QVERIFY2(message() == "Nothing here. Press h to go to the folders.", qPrintable(keys + ": " + message()));
            QVERIFY(shown("barMessage"));
            QCOMPARE(text("barMessage"), message());
            QCOMPARE(browser()->pane(), int(Items));
            type("t"); // says something else
            QVERIFY(message().startsWith("The terminal"));
        };
        for (const QString keys : {"j", "k", "3j", "gg", "G", "l", "\r"}) {
            type(keys);
            check(keys);
        }
        for (const int key : {Qt::Key_Down, Qt::Key_Up, Qt::Key_Right, Qt::Key_Home, Qt::Key_End, Qt::Key_PageDown,
                              Qt::Key_PageUp}) {
            press(key);
            check(QKeySequence(key).toString());
        }
        for (const int key : {Qt::Key_D, Qt::Key_U}) {
            press(key, Qt::ControlModifier);
            check(QKeySequence(key).toString());
        }
        if (filled) {
            type("n");
            check("n");
        }
        type("j");
        checkInside("the message");
        type("h");
        QCOMPARE(browser()->pane(), int(Folders));
        QCOMPARE(message(), QString());
        if (!filled)
            return;
        type("l");
        press(Qt::Key_Escape); // ends the search
        type("j");
        QCOMPARE(browser()->itemRow(), 1);
        QCOMPARE(message(), QString());
    }

    void emptyMessageEndsWithTheEmptyList() {
        openAt(1420, true);
        const auto searchForNothing = [&] {
            press(Qt::Key_Slash);
            type("zzz\rj");
            QVERIFY(message().startsWith("Nothing here."));
        };
        searchForNothing();
        click("itemSearch");
        QVERIFY(browser()->searching());
        QCOMPARE(message(), QString());
        for (int i = 0; i < 3; ++i)
            press(Qt::Key_Backspace);
        QCOMPARE(browser()->items()->rowCount(), 10);
        QCOMPARE(message(), QString());
        press(Qt::Key_Return);
        // Also if the items come back in some other way.
        searchForNothing();
        browser()->setSearch(Items, {});
        QCOMPARE(browser()->items()->rowCount(), 10);
        QCOMPARE(message(), QString());
    }

    void narrowingShowsTheItems_data() {
        QTest::addColumn<int>("width");
        QTest::addColumn<bool>("filled");
        QTest::addColumn<QString>("place"); // clicked, if any
        QTest::addColumn<QString>("keys");
        QTest::addColumn<bool>("stays");
        for (const int width : {700, 400}) {
            const auto row = [&](const char *how, bool filled, const char *place, const char *keys, bool stays) {
                QTest::addRow("%s, to %d", how, width) << width << filled << place << keys << stays;
            };
            row("clicked", true, "folder:f-work", "", false);
            row("clicked an empty one", true, "folder:f-home", "", false);
            row("Enter on an empty one", true, "", "h/home\r\r", false);
            row("started empty", false, "", "", false);
            row("started empty, other key", false, "", "t", false);
            row("h", true, "", "h", true);
            row("gf", true, "", "gf", true);
            row("clicked, then h", true, "folder:f-work", "h", true);
            row("clicked, then moved", true, "folder:f-work", "j", true);
            row("started empty, then moved", false, "", "j", true);
            row("clicked, then searched", true, "folder:f-work", "/w\r", true);
        }
    }
    void narrowingShowsTheItems() {
        QFETCH(int, width);
        QFETCH(bool, filled);
        QFETCH(QString, place);
        QFETCH(QString, keys);
        QFETCH(bool, stays);
        openAt(1420, filled);
        if (!place.isEmpty())
            click("place:" + place);
        type(keys);
        settle();
        QCOMPARE(browser()->pane(), int(Folders));
        m_window->resize(width, 700);
        settle();
        QCOMPARE(browser()->pane(), int(stays ? Folders : Items));
        QCOMPARE(shown("placesPane"), stays);
        QVERIFY(item(stays ? "placesPane" : "itemsPane")->hasActiveFocus());
    }

    void readingIsNoRefusal() {
        serve(Fake::items());
        openWindow();
        api().hold = true;
        m_backend->session()->unlock(Fake::masterPassword);
        QTest::qWait(1);
        api().releaseOne();
        settle();
        QVERIFY(shown("vault"));
        type("j");
        QCOMPARE(message(), QString("Reading the vault…"));
        QVERIFY(shown("barMessage"));
        QCOMPARE(item("barMessage")->property("color"), m_theme->property("foreground"));
        api().release();
        settle();
        QCOMPARE(message(), QString());
        QCOMPARE(browser()->items()->rowCount(), 10);
    }

    void movingOpensEachPlace_data() { widthsAndVaults(); }
    void movingOpensEachPlace() {
        QFETCH(int, width);
        QFETCH(bool, filled);
        openAt(width, filled, true);
        type("h");
        const QStringList keys = placeKeys();
        QCOMPARE(keys.contains("archive"), filled);
        const int last = int(keys.size()) - 1;
        checkOpen("all", "h");
        for (int row = 1; row <= last; ++row) {
            type("j");
            checkOpen(keys[row], "j");
            settle();
            QVERIFY(shown("placesPane"));
            QVERIFY(item("placesPane")->hasActiveFocus());
        }
        for (int row = last - 1; row >= 0; --row) {
            press(Qt::Key_Up);
            checkOpen(keys[row], "Up");
        }
        type("G");
        checkOpen("trash", "G");
        type("gg");
        checkOpen("all", "gg");
        type("4j");
        checkOpen(keys[4], "4j");
        type("2k");
        checkOpen(keys[2], "2k");
        type("7G");
        checkOpen(keys[6], "7G");
        press(Qt::Key_Home);
        checkOpen("all", "Home");
        press(Qt::Key_Down);
        checkOpen("favourites", "Down");
        press(Qt::Key_End);
        checkOpen("trash", "End");
        for (const bool page : {false, true}) {
            type("gg");
            page ? press(Qt::Key_PageDown) : press(Qt::Key_D, Qt::ControlModifier);
            QVERIFY(browser()->placeRow() > 1);
            checkOpen(place(), "half a page down");
            const int at = browser()->placeRow();
            page ? press(Qt::Key_PageUp) : press(Qt::Key_U, Qt::ControlModifier);
            QVERIFY(browser()->placeRow() < at);
            checkOpen(place(), "half a page up");
        }
    }

    // Moving back to where one was keeps the item; another place starts at its first.
    void movingKeepsTheItemOfTheOpenPlace() {
        serve(Fake::items());
        openVault();
        type("jjhk");
        QCOMPARE(browser()->itemRow(), 2);
        type("j");
        QCOMPARE(browser()->item()->id(), QString("alpha"));
    }

    void typesNarrowOnlyByClick_data() { widthsAndVaults(); }
    void typesNarrowOnlyByClick() {
        QFETCH(int, width);
        QFETCH(bool, filled);
        openAt(width, filled);
        const auto clickType = [&] {
            if (browser()->pane() != Folders)
                type("h");
            click("place:type:1");
            settle();
        };
        goToPlace("folder:f-work");
        clickType();
        QCOMPARE(browser()->heading(), QString("Work · Logins"));
        QCOMPARE(browser()->items()->rowCount(), filled ? 2 : 0);
        QCOMPARE(place(), QString("type:1"));
        // Back from the items, on the folder.
        type(browser()->pane() == Folders ? "lh" : "h");
        QCOMPARE(place(), QString("folder:f-work"));
        QCOMPARE(browser()->heading(), QString("Work · Logins"));
        clickType(); // lets it go: the folder is what is open now
        QCOMPARE(browser()->heading(), QString("Work"));
        QCOMPARE(place(), QString("folder:f-work"));
        // And by keys the type is that of the whole vault.
        clickType();
        if (browser()->pane() != Folders)
            type("h");
        goToPlace("type:2");
        checkOpen("type:2", "j");
        type("k");
        checkOpen("type:1", "k");
        type("lh");
        checkOpen("type:1", "back from the items");
    }

    void enterNeverChangesTheList_data() { widthsAndVaults(); }
    void enterNeverChangesTheList() {
        QFETCH(int, width);
        QFETCH(bool, filled);
        openAt(width, filled);
        for (const QString key : {"all", "folder:f-home", "folder:f-work", "none", "type:1", "type:3", "trash"}) {
            goToPlace(key);
            const QString heading = browser()->heading();
            const QStringList ids = browser()->items()->keys();
            for (int i = 0; i < 2; ++i) {
                press(Qt::Key_Return);
                settle();
                QCOMPARE(browser()->heading(), heading);
                QCOMPARE(browser()->items()->keys(), ids);
                const bool stays = width >= 980 && ids.isEmpty();
                QCOMPARE(browser()->pane(), int(stays ? Folders : Items));
                if (stays) // and says why
                    QCOMPARE(message(), browser()->itemsNote());
                type("h");
                checkOpen(key, "h");
            }
            type("l");
            QCOMPARE(browser()->pane(), int(Items));
            QCOMPARE(browser()->items()->keys(), ids);
        }
        if (width < 980)
            return;
        goToPlace("folder:f-work");
        click("place:type:1");
        press(Qt::Key_Return);
        QCOMPARE(browser()->heading(), QString("Work · Logins"));
    }

    void heldKeysPassManyFoldersQuickly() {
        QJsonArray items, folders;
        for (int i = 0; i < 300; ++i)
            folders << Fake::folder(QString("f%1").arg(i), QString("Folder %1").arg(i, 3, 10, QChar('0')));
        for (int i = 0; i < 3000; ++i)
            items << Fake::login(QString("n%1").arg(i), QString("Number %1").arg(i, 4, 10, QChar('0')),
                                 {{"username", "user"}, {"password", QString("pw-%1").arg(i)}}, {{"folderId", QString("f%1").arg(i % 300)}});
        serve(items, folders);
        openVault();
        type("h");
        QElapsedTimer time;
        qint64 longest = 0;
        time.start();
        for (int i = 1; i <= 300; ++i) {
            QElapsedTimer step;
            step.start();
            repeat(Qt::Key_J, "j");
            QCOMPARE(browser()->placeRow(), i);
            QCoreApplication::processEvents(); // and draws it
            longest = qMax(longest, step.elapsed());
        }
        qInfo("300 rows in %lld ms, the longest %lld ms", time.elapsed(), longest);
        QVERIFY(time.elapsed() < 300 * 30); // the pace of a held key
        checkOpen(place(), "held j");
        // What comes right after a move is about the row under the cursor.
        type("ggjjyp");
        QCOMPARE(clip(), QString("pw-0"));
        type("jyy");
        QCOMPARE(clip(), QString("Folder 001"));
        type("jl");
        QCOMPARE(browser()->item()->id(), QString("n2"));
        type("hj\r");
        QCOMPARE(browser()->item()->id(), QString("n3"));
    }

    void syncKeepsCursorAndListTogether() {
        serve(Fake::items());
        openVault();
        const auto sync = [&](const QJsonArray &folders) {
            serve(Fake::items(), folders);
            type("gs");
            settle();
        };
        goToPlace("folder:f-work");
        sync({Fake::folder("f-work", "Zoo"), Fake::folder("f-servers", "Work/Servers"), Fake::folder("f-home", "Home")});
        checkOpen("folder:f-work", "renamed");
        QCOMPARE(browser()->heading(), QString("Zoo"));
        QCOMPARE(browser()->placeRow(), 4);
        sync({Fake::folder("f-servers", "Work/Servers"), Fake::folder("f-home", "Home")});
        QCOMPARE(browser()->placeRow(), 0);
        QCOMPARE(browser()->openPlace(), QString("all"));
        QCOMPARE(browser()->items()->rowCount(), 10);
        // Narrowed by a click, with the cursor back on the folder.
        goToPlace("folder:f-servers");
        click("place:type:2");
        type("lh");
        QCOMPARE(place(), QString("folder:f-servers"));
        sync({Fake::folder("f-home", "Home")});
        checkOpen("type:2", "removed");
        // While its name is searched for.
        serve(Fake::items());
        type("gs");
        settle();
        type("/or"); // Work, and Servers in it
        QCOMPARE(place(), QString("folder:f-work"));
        serve(Fake::items(), {Fake::folder("f-servers", "Work/Servers"), Fake::folder("f-home", "Home")});
        browser()->vault()->load({});
        settle();
        QCOMPARE(place(), QString("folder:f-servers"));
        type("\r");
        checkOpen("folder:f-servers", "found");
    }

    void folderSearchOpensWhenLeft_data() { widthsAndVaults(); }
    void folderSearchOpensWhenLeft() {
        QFETCH(int, width);
        QFETCH(bool, filled);
        openAt(width, filled);
        for (const int key : {Qt::Key_Return, Qt::Key_Escape}) {
            goToPlace("favourites");
            press(Qt::Key_Slash);
            for (const char c : QByteArray("or")) {
                type(QString(QChar(c)));
                QCOMPARE(browser()->openPlace(), QString("favourites"));
            }
            QCOMPARE(place(), QString("folder:f-work"));
            press(key);
            checkOpen("folder:f-work", "left");
            type("n");
            checkOpen("folder:f-servers", "n");
            type("N");
            checkOpen("folder:f-work", "N");
            press(Qt::Key_Escape); // clears it
            checkOpen("folder:f-work", "cleared");
        }
        // Emptied again, or left for elsewhere, it opened nothing.
        goToPlace("favourites");
        type("/home");
        for (int i = 0; i < 4; ++i)
            press(Qt::Key_Backspace);
        QCOMPARE(place(), QString("favourites"));
        type("home");
        if (width < 980 || !filled)
            return;
        click("item:alpha");
        QCOMPARE(browser()->pane(), int(Items));
        QCOMPARE(browser()->openPlace(), QString("favourites"));
        type("h");
        QCOMPARE(browser()->placeRow(), -1); // not among those found
        press(Qt::Key_Escape);
        checkOpen("favourites", "cleared");
    }

    void folderGoneFromTheFoundOnesAndBack() {
        serve(Fake::items());
        openVault();
        type("h/or\r");
        checkOpen("folder:f-work", "found");
        const auto read = [&](const QJsonArray &folders) {
            serve(Fake::items(), folders);
            browser()->vault()->load({});
            settle();
        };
        read({Fake::folder("f-servers", "Work/Servers")});
        QCOMPARE(browser()->openPlace(), QString("all"));
        QCOMPARE(browser()->placeRow(), -1);
        read(Fake::folders());
        QCOMPARE(browser()->openPlace(), QString("all"));
        QCOMPARE(browser()->placeRow(), -1); // not on Work, which is not open
    }

    void clickOnTheTerminalOpensNoFolder() {
        serve(Fake::items());
        openVault();
        type("h/or");
        QVERIFY(shown("terminal"));
        click("terminal");
        QVERIFY(!browser()->searching());
        QVERIFY(item("placesPane")->hasActiveFocus());
        QCOMPARE(browser()->openPlace(), QString("all"));
        QCOMPARE(browser()->placeRow(), -1);
        type("n"); // it can still be reached
        checkOpen("folder:f-work", "n");
    }

    void enterOnNoRowGoesToTheItems_data() { widthsAndVaults(); }
    void enterOnNoRowGoesToTheItems() {
        QFETCH(int, width);
        QFETCH(bool, filled);
        openAt(width, filled);
        type("h/nothing like it\r");
        QCOMPARE(browser()->placeRow(), -1);
        QCOMPARE(browser()->pane(), int(Folders));
        press(Qt::Key_Return);
        QCOMPARE(browser()->openPlace(), QString("all"));
        const bool stays = width >= 980 && !filled;
        QCOMPARE(browser()->pane(), int(stays ? Folders : Items));
        QCOMPARE(message(), stays ? browser()->itemsNote() : QString());
    }

    // It goes on in each place, and one of the whole vault finds the same everywhere.
    void movingKeepsTheItemSearch() {
        serve(Fake::items());
        openVault();
        type("/ann\r");
        QCOMPARE(browser()->items()->keys(), (QStringList{"alpha", "me"}));
        goToPlace("folder:f-work");
        QCOMPARE(browser()->search(), QString("ann"));
        QCOMPARE(browser()->items()->keys(), QStringList{"alpha"});
        type("g/");
        type("example\r");
        const QStringList everywhere = browser()->items()->keys();
        QCOMPARE(everywhere.size(), 4);
        goToPlace("folder:f-home");
        QCOMPARE(browser()->items()->keys(), everywhere);
        type("l");
        press(Qt::Key_Escape);
        QCOMPARE(browser()->items()->rowCount(), 0);
        QCOMPARE(browser()->openPlace(), QString("folder:f-home"));
    }

    void folderDrawer() {
        serve(Fake::items());
        openVault();
        m_window->resize(700, 600);
        settle();
        QVERIFY(!shown("placesPane"));
        type("gf");
        settle();
        QVERIFY(shown("placesPane"));
        QVERIFY(item("placesPane")->hasActiveFocus());
        // Outside it.
        QTest::mouseClick(m_window, Qt::LeftButton, {}, {600, 300});
        settle();
        QVERIFY(!shown("placesPane"));
        QCOMPARE(browser()->pane(), int(Items));
        QCOMPARE(browser()->item()->id(), QString("alpha"));
        type("gfgf");
        QCOMPARE(browser()->pane(), int(Items));
        type("gf");
        press(Qt::Key_Escape);
        QCOMPARE(browser()->pane(), int(Items));
        click("openFoldersBack");
        QCOMPARE(browser()->pane(), int(Folders));
        click("place:trash");
        QCOMPARE(browser()->pane(), int(Items));
        QCOMPARE(browser()->openPlace(), QString("trash"));
    }

    void helpFitsSmallWindows() {
        serve(Fake::items());
        openVault();
        m_window->resize(360, 420);
        type("?");
        settle();
        QVERIFY(shown("help"));
        const auto *box = item("helpBox");
        QVERIFY(box->y() >= 0);
        QVERIFY(box->y() + box->height() <= 420);
        QCOMPARE(scroll("helpList"), 0.0);
        type("jjj");
        QVERIFY(scroll("helpList") > 0);
        QCOMPARE(browser()->itemRow(), 0); // the list behind it waits
        press(Qt::Key_Escape);
        QVERIFY(!shown("help"));
        QVERIFY(browser()->idle());
    }

    void mouseWorks() {
        serveMany();
        openVault();
        m_window->resize(1420, 600);
        click("item:n03");
        QCOMPARE(browser()->item()->id(), QString("n03"));
        QCOMPARE(browser()->pane(), int(Items));
        type("j"); // and the keyboard goes on from there
        QCOMPARE(browser()->item()->id(), QString("n04"));
        wheel("itemsList", -3);
        QTRY_VERIFY(scroll("itemsList") > 0);
        QCOMPARE(browser()->item()->id(), QString("n04"));
        wheel("itemsList", 9);
        QTRY_COMPARE(scroll("itemsList"), 0.0);
        settle();
        QTest::mouseDClick(m_window, Qt::LeftButton, {}, middle(item("item:n05")));
        QCOMPARE(browser()->item()->id(), QString("n05"));
        QCOMPARE(browser()->pane(), int(Details));
        click("field:login.username");
        QCOMPARE(currentField(), QString("login.username"));
        settle();
        QTest::mouseDClick(m_window, Qt::LeftButton, {}, middle(item("field:login.username")));
        QCOMPARE(browser()->textKey(), QString("login.username"));
        // Dragging over the text selects.
        settle();
        auto *open = item("openText");
        const QPoint from = open->mapToScene({1, open->height() / 2}).toPoint();
        QTest::mousePress(m_window, Qt::LeftButton, {}, from);
        QTest::mouseMove(m_window, from + QPoint(12, 0));
        QTest::mouseMove(m_window, from + QPoint(20, 0));
        QTest::mouseRelease(m_window, Qt::LeftButton, {}, from + QPoint(20, 0));
        QCOMPARE(open->property("mode").toString(), QString("visual"));
        QCOMPARE(open->property("selectionStart").toInt(), 0);
        QVERIFY(open->property("selectionEnd").toInt() >= 2);
        click("item:n06"); // closes it
        QCOMPARE(browser()->textKey(), QString());
        QCOMPARE(browser()->item()->id(), QString("n06"));
        click("itemSearch");
        QVERIFY(browser()->searching());
        type("77");
        QCOMPARE(browser()->items()->keys(), QStringList{"n77"});
        click("item:n77");
        QVERIFY(!browser()->searching());
        type("k");
        QCOMPARE(browser()->search(), QString("77"));
        click("folderSearch");
        QVERIFY(browser()->searching());
        QCOMPARE(browser()->pane(), int(Folders));
        click("place:type:1");
        QCOMPARE(browser()->openType(), QString("type:1"));
    }

    // An unfinished command must not go on somewhere else.
    void commandsEndWhenInterrupted() {
        serve(Fake::items());
        openVault();
        const auto check = [&](const char *how) {
            QCOMPARE(browser()->pending(), QString());
            type("y");
            QVERIFY2(clip() == "before", how);
            press(Qt::Key_Escape);
        };
        type("y");
        QCOMPARE(browser()->pending(), QString("y"));
        click("itemsPane");
        check("click");
        type("y");
        click("field:name");
        check("click in another pane");
        type("y");
        QWindow other;
        other.show();
        other.requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(&other));
        m_window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(m_window));
        check("another window");
        type("y");
        m_backend->lock();
        settle();
        unlock();
        check("lock");
    }

    void heldKeysOnlyMove() {
        serve(Fake::items());
        openVault();
        type("j");
        repeat(Qt::Key_J, "j");
        repeat(Qt::Key_Down, {});
        QCOMPARE(browser()->itemRow(), 3);
        type("y");
        repeat(Qt::Key_Y, "y");
        QCOMPARE(clip(), QString("before"));
        press(Qt::Key_Escape);
        type("g");
        repeat(Qt::Key_G, "g");
        QCOMPARE(browser()->itemRow(), 3);
        press(Qt::Key_Escape);
        repeat(Qt::Key_Return, "\r");
        repeat(Qt::Key_Slash, "/");
        QCOMPARE(browser()->pane(), int(Items));
        QVERIFY(!browser()->searching());
    }

    void helpListsTheKeys() {
        serve(Fake::items());
        openVault();
        for (const int width : widths) {
            m_window->resize(width, 460);
            type("?");
            settle();
            QVERIFY(shown("help"));
            checkInside(QString("help at %1").arg(width));
            type("jyy"); // not for the panes behind it
            QCOMPARE(clip(), QString("before"));
            QCOMPARE(browser()->itemRow(), 0);
            QVERIFY(m_window->isVisible());
            press(Qt::Key_Escape);
            QVERIFY(!shown("help"));
            type("j");
            QCOMPARE(browser()->itemRow(), 1);
            type("k");
        }
    }

    void effectsKeyAndQuit() {
        serve(Fake::items());
        openVault();
        type("T");
        QVERIFY(m_settings->effects());
        type("T");
        QVERIFY(!m_settings->effects());
        type("yq"); // a slip, no wish to quit
        QVERIFY(m_window->isVisible());
        press(Qt::Key_Slash);
        type("q");
        QVERIFY(m_window->isVisible());
        QCOMPARE(browser()->search(), QString("q"));
        press(Qt::Key_Return);
        type("q");
        QVERIFY(!m_window->isVisible());
    }

    // Names may hold anything.
    void oddNamesStayOnTheirLine() {
        const QString hebrew = QString::fromUtf8("שלום עולם");
        const QString longName = QString("long name ").repeated(1000);
        serve({Fake::login("breaks", "\nfirst\r\nsecond\nthird", {{"username", "a\nb"}, {"password", "p\nq"}}),
               Fake::login("hebrew", hebrew, {{"username", hebrew}}), Fake::login("long", longName, {{"username", longName}}),
               Fake::login("markup", "<b>bold</b><img src='http://example.invalid/x'>", {{"username", "<i>x</i>"}}),
               Fake::login("none", "", {})},
              {Fake::folder("f1", longName), Fake::folder("f2", "a\nb"), Fake::folder("f3", hebrew)});
        openVault();
        for (const int width : widths) {
            m_window->resize(width, 700);
            for (const QString &id : browser()->items()->keys()) {
                select(id);
                if (width == 1420 || width == 700)
                    checkInside(id + " " + QString::number(width));
                auto *name = part("item:" + id, "name");
                QCOMPARE(name->property("lineCount").toInt(), 1);
                QVERIFY(name->height() < 30);
                QVERIFY(!name->property("text").toString().contains('\n'));
                QCOMPARE(item("item:" + id)->height(), item("item:hebrew")->height());
                browser()->goTo(Details);
                checkInside(id + " details " + QString::number(width));
                type("yy");
                checkInside(id + " copied " + QString::number(width));
            }
            browser()->goTo(Folders);
            checkInside("folders");
        }
        m_window->resize(1420, 700);
        QCOMPARE(part("item:breaks", "name")->property("text").toString(), QString("first second third"));
        QCOMPARE(part("item:none", "name")->property("text").toString(), QString("No name"));
        for (auto *object : everything())
            if (object->inherits("QQuickText"))
                QCOMPARE(object->property("textFormat").toInt(), int(Qt::PlainText));
    }

    void rowsAreSpokenOf() {
        QAccessible::setActive(true);
        serve(Fake::items());
        openVault();
        const auto name = [&](const QString &row) {
            auto *found = QAccessible::queryAccessibleInterface(item(row));
            return found ? found->text(QAccessible::Name) : QString("nothing");
        };
        QCOMPARE(name("item:alpha"), QString("Alpha, ann@example.com"));
        QCOMPARE(name("place:folder:f-work"), QString("Work, 2"));
        QCOMPARE(name("field:login.username"), QString("Username: ann@example.com"));
        QAccessible::setActive(false);
    }
};

static const bool offscreen = qputenv("QT_QPA_PLATFORM", "offscreen");

QTEST_MAIN(BrowseTests)
#include "tst_browse.moc"
