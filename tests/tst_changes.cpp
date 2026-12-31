#include "browsefixture.h"

namespace {

const auto Items = ListKeys::Items, Details = ListKeys::Details;
const QString dots = QString::fromUtf8("••••••••••••");
const QString gone = "The item is no longer here.";
const QString again = "The item was changed. Try again.";
const QString changed = "The item was changed, so its text was closed.";

QJsonObject custom(const QString &name, const QString &value, int type) {
    return {{"name", name}, {"value", value}, {"type", type}};
}
QJsonObject linked(const QString &name) { return {{"name", name}, {"type", 3}, {"linkedId", 100}}; }

// Two logins alike in everything but their contents.
QJsonObject one(const QJsonObject &more = {}) {
    return Fake::login("a", "Aaa", {{"username", "user-a"}, {"password", "pw-AAA"}, {"totp", "SEEDA"},
                                    {"uris", QJsonArray{Fake::site("https://a.example")}}},
                       Fake::with({{"notes", "note-A"}}, more));
}
QJsonObject other(const QJsonObject &more = {}) {
    return Fake::login("b", "Bbb", {{"username", "user-b"}, {"password", "pw-BBB"}, {"totp", "SEEDB"},
                                    {"uris", QJsonArray{Fake::site("https://b.example")}}},
                       Fake::with({{"notes", "note-B"}}, more));
}
const QJsonObject asks{{"reprompt", 1}};
// The start of a password. With letters that no hexadecimal number has, as some
// texts have an object's address in them.
const QString typed = "qwx";

} // namespace

// What a sync that changes the open item does to its text, its secrets and the
// question for the master password; and what counts as a secret there.
class ChangesTests : public BrowseFixture {
    Q_OBJECT

private:
    const ApiReply m_right{ApiReply::Ok, {}, {}};

    void open(const QJsonArray &items) {
        serve(items);
        for (const char *id : {"a", "b"})
            api().reply(QByteArray("GET /object/totp/") + id,
                        {ApiReply::Ok, QJsonObject{{"data", QString(id) == "a" ? "111222" : "333444"}}, {}});
        openVault();
    }
    // As if changed elsewhere, whatever has the keyboard here. Keeps every value
    // the details were given on the way, though a later one took its place.
    QStringList m_drawn;
    void syncTo(const QJsonArray &items) {
        serve(items);
        m_drawn.clear();
        auto *rows = browser()->item()->rows();
        const auto look = [this, rows] {
            for (int row = 0; row < rows->rowCount(); ++row)
                m_drawn << rows->index(row).data(rows->roleNames().key("value")).toString();
        };
        QObject here;
        connect(rows, &QAbstractItemModel::dataChanged, &here, look);
        connect(rows, &QAbstractItemModel::rowsInserted, &here, look);
        connect(rows, &QAbstractItemModel::modelReset, &here, look);
        browser()->vault()->sync([](bool) {});
        settle();
    }
    void answer() {
        QVERIFY(browser()->asking());
        type("invented");
        press(Qt::Key_Return);
        settle();
    }
    // The panel says why the question ended, and takes every key, so the rest of
    // a password being typed is no command. Then `key` closes it.
    void endedSaying(const QString &why, int key = Qt::Key_Escape) {
        const auto over = [&] {
            QVERIFY(shown("askPanel"));
            QVERIFY(!shown("askPassword"));
            QCOMPARE(text("askMessage"), why);
            QCOMPARE(text("askPassword"), QString());
            QVERIFY(!item("askPasswordInput")->property("canUndo").toBool());
            QVERIFY(item("askPanel")->hasActiveFocus());
        };
        over();
        const QString id = browser()->item()->id();
        const int unlocks = calls("/unlock");
        clearClip();
        type("yp/secretrest?Qj gfgX");
        press(Qt::Key_Tab);
        press(Qt::Key_Down);
        press(Qt::Key_Backspace);
        press(Qt::Key_Z, Qt::ControlModifier);
        repeat(Qt::Key_Return, "\r"); // still down from before
        settle();
        over();
        QVERIFY(!anywhere("secretrest") && !anywhere(typed));
        QCOMPARE(clip(), QString("before"));
        QCOMPARE(browser()->search(), QString());
        QCOMPARE(browser()->item()->id(), id);
        QCOMPARE(calls("/unlock"), unlocks);
        QVERIFY(m_window->isVisible() && !browser()->helping());
        press(key);
        QVERIFY(!shown("askPanel"));
        QVERIFY(!browser()->asking());
        QVERIFY(browser()->idle());
        QCOMPARE(calls("/unlock"), unlocks);
    }
    // Nothing of the one item's or the other's was given away.
    void nothingOut() {
        for (const char *secret : {"pw-AAA", "pw-BBB", "111222", "333444"}) {
            QVERIFY2(!anywhere(secret), secret);
            QVERIFY2(!clip().contains(secret), secret);
        }
        QCOMPARE(m_opened, QList<QUrl>());
    }

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }
    void init() { start(); }
    void cleanup() {
        QCOMPARE(writes(), QStringList());
        stop();
    }

    void textEndsWithItsItem_data() {
        QTest::addColumn<QString>("field");
        QTest::addColumn<QJsonArray>("after");
        QTest::newRow("removed") << "login.password" << QJsonArray{other(asks)};
        QTest::newRow("removed, the next has no question") << "login.password" << QJsonArray{other()};
        QTest::newRow("replaced") << "login.password"
                                  << QJsonArray{Fake::with(one(), {{"id", "a2"}, {"login", QJsonObject{{"password", "pw-BBB"}}}, {"reprompt", 1}})};
        QTest::newRow("the last one") << "login.password" << QJsonArray{};
        QTest::newRow("to the trash") << "login.password"
                                      << QJsonArray{other(asks), one({{"deletedDate", "2026-01-01"}})};
        QTest::newRow("a code") << "login.totp" << QJsonArray{other(asks)};
        QTest::newRow("no secret") << "notes" << QJsonArray{other(asks)};
    }

    void textEndsWithItsItem() {
        QFETCH(QString, field);
        QFETCH(QJsonArray, after);
        open({one(), other(asks)});
        selectField("a", field);
        press(Qt::Key_Return);
        settle();
        QCOMPARE(browser()->textKey(), field);
        syncTo(after);
        QCOMPARE(browser()->textKey(), QString());
        QVERIFY(!exists("openText"));
        QCOMPARE(message(), gone);
        QVERIFY(browser()->item()->id() != "a");
        QVERIFY(!m_drawn.contains("pw-BBB"));
        clearClip();
        type("yy");
        nothingOut();
        QVERIFY(item(after.isEmpty() ? "itemsPane" : "detailsPane")->hasActiveFocus());
    }

    // The list may show others, or the same in another order.
    void textOutlastsOtherChanges() {
        open({one(asks), other()});
        selectField("a", "login.password");
        press(Qt::Key_Return);
        answer();
        syncTo({other(), Fake::with(one(asks), {{"name", "Zzz"}, {"notes", "new note"}})});
        QCOMPARE(browser()->item()->id(), QString("a"));
        QCOMPARE(browser()->itemRow(), 1);
        QCOMPARE(browser()->textKey(), QString("login.password"));
        QCOMPARE(item("openText")->property("shownText").toString(), QString("pw-AAA"));
        // Its own new value is shown and copied.
        auto newer = one(asks);
        newer["login"] = QJsonObject{{"password", "pw-NEW"}};
        syncTo({newer, other()});
        QCOMPARE(item("openText")->property("shownText").toString(), QString("pw-NEW"));
        type("yy");
        QCOMPARE(clip(), QString("pw-NEW"));
        QVERIFY(clipIsSecret());
    }

    void questionEndsWithItsItem_data() {
        QTest::addColumn<QString>("keys");
        QTest::addColumn<bool>("sent"); // the password, before the item goes
        for (const bool sent : {false, true})
            for (const char *keys : {"gX", "gr", "yp", "yt", "yn"})
                QTest::addRow("%s%s", keys, sent ? ", answered" : "") << QString(keys) << sent;
    }

    void questionEndsWithItsItem() {
        QFETCH(QString, keys);
        QFETCH(bool, sent);
        open({one(asks), other(asks)});
        select("a");
        if (sent) {
            // The lists are answered first, and the password after them.
            serve({other(asks)});
            api().hold = true;
            browser()->vault()->load([](bool) {});
            type(keys);
            type("invented");
            press(Qt::Key_Return);
            QVERIFY(browser()->checking());
            api().release();
            settle();
        } else {
            type(keys);
            QVERIFY(browser()->asking());
            type(typed);
            syncTo({other(asks)});
        }
        endedSaying(gone, sent ? Qt::Key_Return : Qt::Key_Escape);
        QCOMPARE(browser()->item()->id(), QString("b"));
        QVERIFY(browser()->item()->needsPassword());
        nothingOut();
        QVERIFY(!anywhere("note-B"));
        QVERIFY(item("itemsPane")->hasActiveFocus());
        // The next question is a new one.
        type("yp");
        QVERIFY(shown("askPassword"));
        QCOMPARE(text("askMessage"), QString());
        answer();
        QCOMPARE(clip(), QString("pw-BBB"));
    }

    void lockClosesWhatIsLeftOfAQuestion() {
        open({one(asks), other(asks)});
        select("a");
        type("yp");
        type(typed);
        syncTo({other(asks)});
        QVERIFY(shown("askPanel"));
        press(Qt::Key_L, Qt::ControlModifier);
        QCOMPARE(m_backend->session()->state(), Session::Locked);
        QVERIFY(!shown("askPanel"));
        QVERIFY(!browser()->asking());
        QVERIFY(!anywhere("no longer here"));
    }

    // All websites have the same label, so only the address tells them apart.
    void questionEndsWithItsWebsite_data() {
        QTest::addColumn<QStringList>("after");
        QTest::addColumn<bool>("ends");
        const QString first = "https://a.example", second = "https://second.example";
        QTest::newRow("swapped") << QStringList{second, first} << true;
        QTest::newRow("changed") << QStringList{first, "https://new.example"} << true;
        QTest::newRow("removed") << QStringList{first} << true;
        QTest::newRow("another one changed") << QStringList{"https://new.example", second} << false;
    }

    void questionEndsWithItsWebsite() {
        QFETCH(QStringList, after);
        QFETCH(bool, ends);
        const auto with = [](const QStringList &sites) {
            QJsonArray uris;
            for (const QString &site : sites)
                uris << Fake::site(site);
            auto item = one(asks);
            item["login"] = QJsonObject{{"password", "pw-AAA"}, {"uris", uris}};
            return item;
        };
        open({with({"https://a.example", "https://second.example"}), other()});
        selectField("a", "login.uris.1");
        type("gX");
        QVERIFY(browser()->asking());
        syncTo({with(after), other()});
        if (ends) {
            endedSaying(again);
            nothingOut();
            QVERIFY(browser()->item()->needsPassword());
        } else {
            answer();
            QCOMPARE(m_opened, QList<QUrl>{QUrl("https://second.example")});
        }
    }

    // Whatever opened another item: permission is for the one asked about.
    void answerIsOnlyForItsItem() {
        open({one(asks), other(asks)});
        select("a");
        type("gr");
        browser()->item()->open("b");
        answer();
        QVERIFY(!browser()->asking());
        QVERIFY(browser()->item()->needsPassword());
        nothingOut();
    }

    void answerToAnOlderQuestion() {
        open({one(asks), other(asks)});
        select("a");
        type("yp");
        type("invented");
        api().hold = true;
        press(Qt::Key_Return);
        press(Qt::Key_Escape); // given up
        select("b");
        type("yp");
        QVERIFY(browser()->asking());
        api().release();
        settle();
        QVERIFY(browser()->asking());
        QVERIFY(!browser()->checking());
        QVERIFY(browser()->item()->needsPassword());
        nothingOut();
        answer();
        QCOMPARE(clip(), QString("pw-BBB"));
    }

    void questionEndsWithItsField() {
        const QJsonObject pin = custom("PIN", "hidden-1", 1), key = custom("Door", "hidden-2", 1);
        open({one({{"reprompt", 1}, {"fields", QJsonArray{pin, key}}}), other()});
        selectField("a", "fields.0");
        type("yy");
        QVERIFY(browser()->asking());
        syncTo({one({{"reprompt", 1}, {"fields", QJsonArray{key}}}), other()});
        endedSaying(again);
        QVERIFY(browser()->item()->needsPassword());
    }

    void questionTurnedOnElsewhere_data() {
        QTest::addColumn<QString>("field");
        QTest::addColumn<QString>("secret");
        QTest::newRow("password") << "login.password" << "pw-AAA";
        QTest::newRow("code") << "login.totp" << "111222";
        QTest::newRow("notes") << "notes" << "note-A";
        QTest::newRow("hidden field") << "fields.0" << "hidden-1";
        QTest::newRow("plain field") << "fields.1" << "Platform";
    }

    void questionTurnedOnElsewhere() {
        QFETCH(QString, field);
        QFETCH(QString, secret);
        const QJsonObject fields{{"fields", QJsonArray{custom("PIN", "hidden-1", 1), custom("Team", "Platform", 0)}}};
        const QJsonArray after{one(Fake::with(fields, asks)), other()};
        open({one(fields), other()});
        selectField("a", field);
        press(Qt::Key_Return);
        settle();
        QCOMPARE(item("openText")->property("shownText").toString(), secret);
        syncTo(after);
        QCOMPARE(browser()->textKey(), QString());
        QCOMPARE(message(), changed);
        QCOMPARE(currentField(), field);
        QCOMPARE(value(field), dots);
        QVERIFY(!anywhere(secret));
        clearClip();
        type("yy");
        QVERIFY(browser()->asking());
        QCOMPARE(clip(), QString("before"));
    }

    // Even if nobody had told the text yet.
    void askedElsewhereAndNotToldYet() {
        open({one(), other()});
        selectField("a", "login.password");
        press(Qt::Key_Return);
        {
            const QSignalBlocker quiet(browser()->vault());
            syncTo({one(asks), other()});
        }
        QCOMPARE(browser()->textKey(), QString("login.password"));
        QVERIFY(browser()->item()->needsPassword());
        type("yy");
        QCOMPARE(clip(), QString("before"));
        browser()->item()->reveal(true); // reads it again
        QCOMPARE(value("login.password"), dots);
    }

    void revealedHidesWhenAskedElsewhere() {
        open({one(), other()});
        select("a");
        type("gr");
        settle();
        QCOMPARE(value("login.password"), QString("pw-AAA"));
        QCOMPARE(value("login.totp"), QString("111222"));
        syncTo({one(asks), other()});
        QCOMPARE(value("login.password"), dots);
        QCOMPARE(value("login.totp"), dots);
        nothingOut();
        type("gr");
        QVERIFY(browser()->asking());
    }

    void anotherFieldTakesThePlace_data() {
        QTest::addColumn<QJsonObject>("more");
        QTest::addColumn<QJsonArray>("fields");
        const QJsonObject team = custom("Team", "Platform", 0), pin = custom("PIN", "hidden-9", 1);
        for (const bool asked : {false, true}) {
            const QJsonObject more = asked ? asks : QJsonObject();
            const char *const with = asked ? ", with a question" : "";
            QTest::addRow("removed%s", with) << more << QJsonArray{pin};
            QTest::addRow("reordered%s", with) << more << QJsonArray{pin, team};
            if (!asked) // it was as secret before, and the question answered
                QTest::addRow("hidden now%s", with) << more << QJsonArray{custom("Team", "hidden-9", 1), pin};
            QTest::addRow("another name%s", with) << more << QJsonArray{custom("Crew", "hidden-9", 0), pin};
            QTest::addRow("none left%s", with) << more << QJsonArray{};
        }
    }

    void anotherFieldTakesThePlace() {
        QFETCH(QJsonObject, more);
        QFETCH(QJsonArray, fields);
        const QJsonArray before{custom("Team", "Platform", 0), custom("PIN", "hidden-9", 1)};
        open({one(Fake::with(more, {{"fields", before}})), other()});
        selectField("a", "fields.0");
        press(Qt::Key_Return);
        if (more == asks)
            answer(); // and it stays permitted, but the text still ends
        QCOMPARE(item("openText")->property("shownText").toString(), QString("Platform"));
        syncTo({one(Fake::with(more, {{"fields", fields}})), other()});
        QCOMPARE(browser()->textKey(), QString());
        QCOMPARE(message(), changed);
        if (!fields.isEmpty() && fields.at(0)["type"].toInt() == 1)
            QCOMPARE(value("fields.0"), dots);
        if (more == asks || (!fields.isEmpty() && fields.at(0)["type"].toInt() == 1))
            QVERIFY(!anywhere("hidden-9") && !m_drawn.contains("hidden-9"));
        QCOMPARE(clip(), QString("before"));
    }

    // What is copied after the question is what the item holds by then.
    void answerGivesTheNewestValue() {
        open({one(asks), other()});
        auto newer = one(asks);
        newer["login"] = QJsonObject{{"password", "pw-NEW"}, {"uris", QJsonArray{Fake::site("https://new.example")}}};
        select("a");
        type("gX");
        syncTo({newer, other()});
        answer();
        QCOMPARE(clip(), QString("pw-NEW"));
        QCOMPARE(m_opened, QList<QUrl>{QUrl("https://new.example")});
    }

    // A code asked for before the item changed.
    void codeOnItsWay_data() {
        QTest::addColumn<QJsonArray>("after");
        QTest::newRow("removed") << QJsonArray{other()};
        QTest::newRow("asks now") << QJsonArray{one(asks), other()};
    }

    void codeOnItsWay() {
        QFETCH(QJsonArray, after);
        open({one(), other()});
        for (const bool enter : {false, true}) {
            syncTo({one(), other()});
            selectField("a", "login.totp");
            clearClip();
            serve(after);
            api().hold = true;
            browser()->vault()->load([](bool) {});
            enter ? press(Qt::Key_Return) : type("yy");
            api().release();
            settle();
            nothingOut();
            QCOMPARE(browser()->textKey(), QString());
            QVERIFY(browser()->refused());
        }
    }

    void nextCodeThatCannotBeHad() {
        open({one(), other()});
        qint64 now = 1000;
        browser()->item()->setClock([&] { return now; });
        selectField("a", "login.totp");
        press(Qt::Key_Return);
        settle();
        QCOMPARE(item("openText")->property("shownText").toString(), QString("111222"));
        // The next period, whose code is a while in coming.
        api().reply("GET /object/totp/a", {ApiReply::Refused, {}, "raw"});
        now = 31'000;
        api().hold = true;
        browser()->item()->refreshCode();
        clearClip();
        type("yy");
        QCOMPARE(clip(), QString("before"));
        QVERIFY(browser()->refused());
        api().release();
        settle();
        QCOMPARE(browser()->textKey(), QString());
        QCOMPARE(message(), QString("bw gave no one-time code for this item."));
        QVERIFY(!anywhere("111222"));
        QCOMPARE(clip(), QString("before"));
    }

    // With the question, notes and custom fields are as secret as a password.
    void moreIsSecretWithTheQuestion() {
        const QJsonObject fields{{"fields", QJsonArray{custom("PIN", "hidden-1", 1), custom("Team", "Platform", 0),
                                                       custom("Uses it", "true", 2), linked("Signs in with")}}};
        open({one(Fake::with(fields, asks)), Fake::thing(2, "n", "Only a note", {{"notes", "very\nprivate"}, {"reprompt", 1}}),
              other(fields)});
        select("a");
        for (const char *key : {"login.password", "login.totp", "notes", "fields.0", "fields.1", "fields.2"})
            QCOMPARE(value(key), dots);
        QCOMPARE(value("fields.3"), QString("Username"));
        QCOMPARE(value("login.username"), QString("user-a"));
        QCOMPARE(value("login.uris.0"), QString("https://a.example"));
        QVERIFY(!anywhere("Platform"));
        QVERIFY(!anywhere("note-A"));
        for (const char *field : {"notes", "fields.1", "fields.2"}) {
            for (const char *keys : {"yy", "v", "V", "\r"}) {
                selectField("a", field);
                type(keys);
                QVERIFY2(browser()->asking(), keys);
                press(Qt::Key_Escape);
                QCOMPARE(browser()->textKey(), QString());
                QCOMPARE(clip(), QString("before"));
            }
            browser()->copyRow(browser()->fieldRow()); // the mouse
            QVERIFY(browser()->asking());
            press(Qt::Key_Escape);
        }
        select("a");
        type("yn");
        answer();
        QCOMPARE(clip(), QString("note-A"));
        QVERIFY(clipIsSecret());
        QVERIFY(browser()->clipboard()->secondsLeft() > 0);
        QCOMPARE(value("notes"), dots);
        type("gr");
        QCOMPARE(value("notes"), QString("note-A"));
        QCOMPARE(value("fields.1"), QString("Platform"));
        select("n");
        QCOMPARE(value("notes"), dots);
        type("gr");
        answer();
        QCOMPARE(value("notes"), QString("very\nprivate"));
        select("b"); // which asks nothing
        QCOMPARE(value("notes"), QString("note-B"));
        QCOMPARE(value("fields.1"), QString("Platform"));
        type("yn");
        QCOMPARE(clip(), QString("note-B"));
        QVERIFY(clipIsSecret()); // as notes always are
    }

    void noAnswerIsNotAWrongPassword() {
        open({one(asks), other()});
        select("a");
        type("yp");
        api().reply("POST /unlock", {ApiReply::Unknown, {}, "raw"});
        answer();
        QVERIFY(browser()->asking());
        QCOMPARE(text("askMessage"), QString("bw did not answer. Try again."));
        api().reply("POST /unlock", {ApiReply::Refused, {}, "Invalid master password."});
        answer();
        QCOMPARE(text("askMessage"), QString("Wrong master password."));
        api().reply("POST /unlock", m_right);
        answer();
        QCOMPARE(clip(), QString("pw-AAA"));
    }

    void copiedThoughNoBrowserStarts() {
        open({one(), Fake::login("none", "None", {{"uris", QJsonArray{Fake::site("https://n.example")}}})});
        browser()->setOpener([](const QUrl &) { return false; });
        select("a");
        type("gX");
        QCOMPARE(clip(), QString("pw-AAA"));
        QVERIFY(browser()->refused());
        QCOMPARE(message(), QString("Password copied, but the browser could not be started."));
        select("none");
        type("gX");
        QCOMPARE(message(), QString("The browser could not be started."));
    }

    // A key held down does what it does once: no more in what it opened.
    void heldKeyOpensOnce() {
        open({one(asks), other()});
        type("?");
        repeat(Qt::Key_Question, "?");
        repeat(Qt::Key_Question, "?");
        QVERIFY(browser()->helping());
        press(Qt::Key_Escape);
        select("a");
        type("yp");
        repeat(Qt::Key_P, "p");
        QCOMPARE(text("askPassword"), QString());
        type("p");
        repeat(Qt::Key_P, "p"); // pressed here
        QCOMPARE(text("askPassword"), QString("pp"));
        press(Qt::Key_Escape);
        type("/");
        repeat(Qt::Key_Slash, "/");
        QCOMPARE(browser()->search(), QString());
        type("b");
        repeat(Qt::Key_B, "b");
        QCOMPARE(browser()->search(), QString("bb"));
        press(Qt::Key_Escape);
        press(Qt::Key_Escape);
        QCOMPARE(browser()->search(), QString());
        selectField("b", "login.username");
        type("v");
        repeat(Qt::Key_V, "v");
        QCOMPARE(item("openText")->property("mode").toString(), QString("visual"));
    }
};

// Also when run by hand: never on the desktop of whoever is working here.
static const bool offscreen = qputenv("QT_QPA_PLATFORM", "offscreen");

QTEST_MAIN(ChangesTests)
#include "tst_changes.moc"
