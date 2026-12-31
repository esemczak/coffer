#include "browsefixture.h"

namespace {

const auto Folders = ListKeys::Sidebar, Items = ListKeys::Items, Details = ListKeys::Details;
const QString dots = QString::fromUtf8("••••••••••••");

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

// Showing, copying and forgetting what is in the vault, and opening websites.
class SecretsTests : public BrowseFixture {
    Q_OBJECT

private:
    void answer(const QString &password) {
        QVERIFY(browser()->asking());
        QVERIFY(item("askPasswordInput")->hasActiveFocus());
        type(password);
        press(Qt::Key_Return);
        settle();
    }
    bool dotted(const QString &key) { return value(key) == dots; }

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }
    void init() {
        start();
        serve(Fake::items());
    }
    void cleanup() {
        QCOMPARE(writes(), QStringList());
        stop();
    }

    void yyCopiesWhatIsUnderTheCursor() {
        openVault();
        browser()->item()->setClock([] { return qint64(1000); });
        for (const QJsonValue &one : Fake::items()) {
            const QString id = one["id"].toString();
            if (one["reprompt"].toInt())
                continue; // has its own test
            select(id);
            clearClip();
            type("yy");
            QCOMPARE(clip(), one["name"].toString());
            QVERIFY(!clipIsSecret());
            QCOMPARE(message(), QString("Name copied"));
            const auto fields = browser()->vault()->fields(id);
            QCOMPARE(browser()->item()->rows()->rowCount(), fields.size() + 1);
            type("l");
            clearClip();
            type("yy");
            QCOMPARE(clip(), one["name"].toString());
            for (const Item::Field &field : fields) {
                type("j");
                clearClip();
                type("yy");
                settle();
                const bool code = field.key == "login.totp";
                QCOMPARE(currentField(), field.key);
                QCOMPARE(clip(), code ? Fake::code : field.value);
                const bool free = field.key == "notes" || (field.key.startsWith("fields.") && field.label != "Signs in with");
                QCOMPARE(clipIsSecret(), field.secret || code || free);
                QCOMPARE(message(), field.label + " copied");
                if (field.secret || code) {
                    QVERIFY(dotted(field.key));
                    QVERIFY(!anywhere(code ? Fake::code : field.value));
                }
            }
        }
        type("gfgg");
        for (const char *name : {"All items", "Favourites", "Home", "Work", "Servers", "No folder"}) {
            type("yy");
            QCOMPARE(clip(), QString(name));
            QVERIFY(!clipIsSecret());
            type("j");
        }
        type("gg"); // back to all of them
        // Never an added line break.
        selectField("alpha", "notes");
        type("\rjyy");
        QCOMPARE(clip(), QString("second \"quoted words\" line"));
        selectField("diary", "notes");
        type("yy");
        QCOMPARE(clip(), QString("dear diary\r\nnothing happened"));
    }

    void ypCopiesThePasswordFromAnywhere() {
        openVault();
        const auto check = [&](const QString &expected) {
            clearClip();
            type("yp");
            QCOMPARE(clip(), expected);
            QVERIFY(clipIsSecret());
        };
        select("alpha");
        check("pw-alpha-1234");
        QCOMPARE(message(), QString("Password copied"));
        type("l");
        check("pw-alpha-1234");
        type("G\rw"); // inside the notes
        QCOMPARE(browser()->textKey(), QString("notes"));
        check("pw-alpha-1234");
        QCOMPARE(browser()->textKey(), QString("notes"));
        type("yiw");
        QCOMPARE(clip(), QString("line"));
        press(Qt::Key_Escape);
        type("gf");
        check("pw-alpha-1234");
        select("bank");
        check("5555444433332222");
        QCOMPARE(message(), QString("Card number copied"));
        for (const char *id : {"me", "ssh", "diary", "nopass"}) {
            select(id);
            clearClip();
            type("yp");
            QCOMPARE(clip(), QString("before"));
            QCOMPARE(message(), QString("This item has no password."));
            QVERIFY(browser()->refused());
        }
    }

    void otherCopyKeys() {
        openVault();
        select("alpha");
        type("yu");
        QCOMPARE(clip(), QString("ann@example.com"));
        type("yn");
        QCOMPARE(clip(), Fake::note);
        QVERIFY(clipIsSecret());
        type("yt");
        settle();
        QCOMPARE(clip(), Fake::code);
        QVERIFY(clipIsSecret());
        select("me");
        type("yu");
        QCOMPARE(clip(), QString("ann.e"));
        select("tiny");
        clearClip();
        type("yu");
        QCOMPARE(message(), QString("This item has no username."));
        type("yn");
        QCOMPARE(message(), QString("This item has no notes."));
        type("yt");
        QCOMPARE(message(), QString("This item has no one-time code."));
        QCOMPARE(clip(), QString("before"));
    }

    void copiesPartOfAField() {
        openVault();
        const auto keys = [&](const char *typed, const QString &expected) {
            clearClip();
            type(typed);
            QCOMPARE(clip(), expected);
            QVERIFY(clipIsSecret()); // anything may be in the notes
        };
        selectField("alpha", "notes");
        type("\r");
        QVERIFY(item("openText")->hasActiveFocus());
        QVERIFY(!shown("barHints"));
        QCOMPARE(text("barMode"), QString("NORMAL"));
        type("w");
        keys("yiw", "line");
        QCOMPARE(message(), QString("Part of Notes copied"));
        keys("vey", "line");
        keys("Vy", "first line here");
        keys("jyi\"", "quoted words");
        keys("y$", "quoted words\" line");
        type("x");
        QCOMPARE(text("barMessage"), QString("This text can't be changed."));
        type("ipdwcwrq");
        QCOMPARE(item("openText")->property("shownText").toString(), Fake::note);
        QCOMPARE(item("openText")->property("mode").toString(), QString("normal"));
        type("ggVG");
        keys("y", Fake::note);
        QCOMPARE(message(), QString("Notes copied"));
        press(Qt::Key_Escape);
        QCOMPARE(browser()->textKey(), QString());
        QVERIFY(!exists("openText"));
        QCOMPARE(currentField(), QString("notes"));
        QVERIFY(item("detailsPane")->hasActiveFocus());
        // v and V begin with a selection.
        type("v");
        QCOMPARE(text("barMode"), QString("VISUAL"));
        keys("ey", "first");
        press(Qt::Key_Escape);
        type("V");
        keys("jy", "first line here\nsecond \"quoted words\" line");
        press(Qt::Key_Escape);
        // j leaves a text of one line for the next field, Tab any.
        type("gg\rj");
        QCOMPARE(browser()->textKey(), QString());
        QCOMPARE(currentField(), QString("login.username"));
    }

    // What the owner wrote freely may be a recovery code or a PIN. It is shown,
    // and copied like a secret.
    void notesAndCustomFieldsGoFromTheClipboard() {
        m_settings->setTerminal(false); // so the bar has the countdown
        openVault();
        browser()->clipboard()->setDelay(150);
        const auto goes = [&](const QString &keys, const QString &expected, const QString &name) {
            clearClip();
            type(keys);
            QCOMPARE(clip(), expected);
            QVERIFY(clipIsSecret());
            QVERIFY(text("countdown").contains(name));
            QTRY_COMPARE(clip(), QString());
            QVERIFY(!shown("countdown"));
        };
        select("diary");
        goes("yn", "dear diary\r\nnothing happened", "Notes");
        selectField("alpha", "fields.1");
        QCOMPARE(value("fields.1"), QString("Platform")); // it is no secret to look at
        goes("yy", "Platform", "Team");
        goes("vey", "Platform", "Team");
        press(Qt::Key_Escape);
        goes("Vy", "Platform", "Team");
        press(Qt::Key_Escape);
        type("yy");
        QTest::keyClick(m_window, Qt::Key_L, Qt::ControlModifier);
        QVERIFY(!clip().contains("Platform"));
    }

    void partOfASecretIsASecret() {
        m_settings->setTerminal(false); // so the bar has the countdown
        openVault();
        browser()->clipboard()->setDelay(150);
        selectField("alpha", "login.password");
        QVERIFY(dotted("login.password"));
        type("\r");
        QCOMPARE(item("openText")->property("shownText").toString(), QString("pw-alpha-1234")); // entering shows it
        type("yiw");
        QCOMPARE(clip(), QString("pw"));
        QVERIFY(clipIsSecret());
        QCOMPARE(message(), QString("Part of Password copied"));
        QCOMPARE(browser()->clipboard()->secondsLeft(), 1);
        QVERIFY(shown("countdown"));
        QVERIFY(text("countdown").contains("Password"));
        QTRY_COMPARE(clip(), QString());
        QVERIFY(!shown("countdown"));
        press(Qt::Key_Escape); // and leaving hides it
        QVERIFY(dotted("login.password"));
        QVERIFY(!anywhere("pw-alpha"));
        selectField("alpha", "login.username");
        type("\ryiw");
        QVERIFY(!clipIsSecret());
        QTest::qWait(250);
        QCOMPARE(clip(), QString("ann"));
    }

    void dotsHideLength() {
        QAccessible::setActive(true);
        openVault();
        for (const char *id : {"tiny", "vast", "alpha"}) {
            select(id);
            QCOMPARE(value("login.password"), dots);
            QCOMPARE(QAccessible::queryAccessibleInterface(item("field:login.password"))->text(QAccessible::Name),
                     "Password: " + dots);
        }
        QCOMPARE(value("fields.0"), dots);
        QCOMPARE(value("login.totp"), dots);
        select("tiny");
        type("gr");
        QCOMPARE(value("login.password"), QString("wxyz"));
        QAccessible::setActive(false);
    }

    void secretsHideAgain() {
        openVault();
        select("alpha");
        QVERIFY(!anywhere("pw-alpha-1234"));
        type("gr");
        QCOMPARE(value("login.password"), QString("pw-alpha-1234"));
        QCOMPARE(value("fields.0"), QString("hidden-value-9"));
        type("gr");
        QVERIFY(dotted("login.password"));
        type("gr");
        type("jk"); // away and back
        QCOMPARE(browser()->item()->id(), QString("alpha"));
        QVERIFY(dotted("login.password"));
        QVERIFY(!anywhere("pw-alpha-1234"));
        QVERIFY(!anywhere("hidden-value-9"));
        // The same with the mouse, a search and another folder.
        type("gr");
        click("item:tiny");
        select("alpha");
        QVERIFY(dotted("login.password"));
        type("gr/tiny\r");
        press(Qt::Key_Escape);
        select("alpha");
        QVERIFY(dotted("login.password"));
        // Shown by gr, it stays shown when its text is left.
        selectField("alpha", "login.password");
        type("gr\r");
        press(Qt::Key_Escape);
        QCOMPARE(value("login.password"), QString("pw-alpha-1234"));
        select("diary");
        type("gr");
        QCOMPARE(message(), QString("Nothing is hidden here."));
    }

    void repromptAsks_data() {
        QTest::addColumn<QString>("field");
        QTest::addColumn<QString>("keys");
        QTest::addColumn<QString>("copied"); // or empty, if it shows something
        QTest::newRow("gr") << "name" << "gr" << "";
        QTest::newRow("yp") << "name" << "yp" << "pw-guarded-77";
        QTest::newRow("yt") << "name" << "yt" << Fake::code;
        QTest::newRow("yy") << "login.password" << "yy" << "pw-guarded-77";
        QTest::newRow("yy on the code") << "login.totp" << "yy" << Fake::code;
        QTest::newRow("Enter") << "login.password" << "\r" << "";
        QTest::newRow("v") << "login.password" << "v" << "";
        QTest::newRow("Enter on the code") << "login.totp" << "\r" << "";
        QTest::newRow("gX") << "name" << "gX" << "pw-guarded-77";
    }

    void repromptAsks() {
        QFETCH(QString, field);
        QFETCH(QString, keys);
        QFETCH(QString, copied);
        openVault();
        // What is no secret needs no password.
        selectField("guarded", "login.username");
        type("yy");
        QCOMPARE(clip(), QString("gus"));
        QVERIFY(!browser()->asking());
        clearClip();
        selectField("guarded", field);

        const auto nothingHappened = [&] {
            QCOMPARE(clip(), QString("before"));
            QVERIFY(dotted("login.password"));
            QVERIFY(!anywhere("pw-guarded-77"));
            QVERIFY(!anywhere(Fake::code));
            QCOMPARE(m_opened, QList<QUrl>());
            QCOMPARE(calls("/object/totp/guarded"), 0);
            QCOMPARE(browser()->textKey(), QString());
        };
        type(keys);
        QVERIFY(shown("askPanel"));
        nothingHappened();
        press(Qt::Key_Escape);
        QVERIFY(!shown("askPanel"));
        QVERIFY(item("detailsPane")->hasActiveFocus());
        nothingHappened();

        type(keys);
        press(Qt::Key_Return); // empty: not even sent
        QCOMPARE(calls("/unlock"), 1);
        api().reply("POST /unlock", {ApiReply::Refused, {}, "Invalid master password."});
        answer("wrong");
        QVERIFY(browser()->asking());
        QCOMPARE(text("askMessage"), QString("Wrong master password."));
        QCOMPARE(text("askPassword"), QString());
        nothingHappened();
        QCOMPARE(m_backend->session()->state(), Session::Unlocked);

        api().reply("POST /unlock", {ApiReply::Ok, {}, {}});
        api().reply("POST /unlock", {ApiReply::Ok, {}, {}});
        answer(Fake::masterPassword);
        QStringList given;
        for (const auto &call : api().calls)
            if (call.path == "/unlock")
                given << call.body.value()["password"].toString();
        QCOMPARE(given, (QStringList{Fake::masterPassword, "wrong", Fake::masterPassword}));
        QVERIFY(!browser()->asking());
        if (!copied.isEmpty()) {
            QCOMPARE(clip(), copied);
            QVERIFY(clipIsSecret());
        } else if (keys == "gr") {
            QCOMPARE(value("login.password"), QString("pw-guarded-77"));
            QCOMPARE(value("login.totp"), Fake::code);
        } else {
            QCOMPARE(item("openText")->property("shownText").toString(),
                     field == "login.totp" ? Fake::code : QString("pw-guarded-77"));
            press(Qt::Key_Escape);
            press(Qt::Key_Escape);
        }
        QCOMPARE(m_opened.size(), keys == "gX" ? 1 : 0);

        // Once is enough while the item stays open, and no longer.
        type("yp");
        QCOMPARE(clip(), QString("pw-guarded-77"));
        select("guarded");
        type("jk");
        type("yp");
        QVERIFY(browser()->asking());
    }

    // Part of a secret is one too, and nobody was asked for the password yet.
    void repromptCardKeepsItsDigits() {
        QJsonArray items = Fake::items();
        items << Fake::thing(3, "vaultcard", "Guarded card",
                             {{"reprompt", 1}, {"card", QJsonObject{{"brand", "Visa"}, {"number", "4000123412347766"}, {"code", "654"}}}});
        serve(items);
        openVault();
        QVERIFY(anywhere("*2222")); // of the one that asks for none
        select("vaultcard");
        settle();
        QVERIFY(anywhere("Visa"));
        QVERIFY(!anywhere("7766"));
        type("gr");
        answer(Fake::masterPassword);
        QCOMPARE(value("card.number"), QString("4000123412347766"));
        type("gr");
        QVERIFY(!anywhere("7766"));
    }

    void repromptPasswordLeavesNoTrace() {
        QAccessible::setActive(true);
        const auto old = QAccessible::installUpdateHandler(hear);
        spoken.clear();
        openVault();
        select("guarded");
        type("gr");
        type("invented");
        QCOMPARE(text("askPassword"), QString("invented"));
        auto *field = QAccessible::queryAccessibleInterface(item("askPasswordInput"));
        QVERIFY(field && field->state().passwordEdit);
        for (int kind = QAccessible::Name; kind <= QAccessible::Accelerator; ++kind)
            QVERIFY(!field->text(QAccessible::Text(kind)).contains("invented"));
        QVERIFY(!spoken.join(QString()).contains("invented"));
        press(Qt::Key_Escape);
        QVERIFY(!item("askPasswordInput")->property("canUndo").toBool());
        QVERIFY(!anywhere("invented"));
        type("gr");
        QCOMPARE(text("askPassword"), QString());
        type("invented");
        api().hold = true;
        press(Qt::Key_Return);
        QCOMPARE(text("askPassword"), QString()); // before any answer
        press(Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(text("askPassword"), QString());
        QVERIFY(!item("askPasswordInput")->property("canUndo").toBool());
        QVERIFY(browser()->checking());
        QCOMPARE(text("askMessage"), QString("Checking…"));
        api().release();
        settle();
        QVERIFY(!anywhere("invented"));
        QAccessible::installUpdateHandler(old);
        QAccessible::setActive(false);
    }

    // The answer to a question given up, or asked before a lock, does nothing.
    void lateAnswersDoNothing() {
        openVault();
        select("guarded");
        type("yp");
        type("invented");
        api().hold = true;
        press(Qt::Key_Return);
        press(Qt::Key_Escape);
        api().release();
        settle();
        QCOMPARE(clip(), QString("before"));
        type("yp"); // and gives no permission
        QVERIFY(browser()->asking());
        type("invented");
        api().hold = true;
        press(Qt::Key_Return);
        m_backend->lock();
        api().release();
        settle();
        QCOMPARE(clip(), QString("before"));
        QVERIFY(!browser()->asking());
        unlock();
        select("alpha");
        api().hold = true;
        type("yt");
        type("yu"); // newer than the code, which is still on its way
        api().release();
        settle();
        QCOMPARE(clip(), QString("ann@example.com"));
        api().hold = true;
        type("yt");
        m_backend->lock();
        api().release();
        settle();
        QVERIFY(clip() != Fake::code);
    }

    void buttonsForTheMouse() {
        openVault();
        select("alpha");
        settle();
        const auto on = [&](const QString &field, const QString &button) {
            QTest::mouseMove(m_window, middle(part("field:" + field, "value")));
            settle();
            auto *found = part("field:" + field, button);
            [&] { QVERIFY(found->isVisible()); }();
            return middle(found);
        };
        QVERIFY(!part("field:login.password", "copy")->isVisible());
        QTest::mouseClick(m_window, Qt::LeftButton, {}, on("login.password", "toggle"));
        QCOMPARE(value("login.password"), QString("pw-alpha-1234"));
        QTest::mouseClick(m_window, Qt::LeftButton, {}, on("login.password", "toggle"));
        QVERIFY(dotted("login.password"));
        // Two quick clicks are for the button, not for the row under it.
        QTest::mouseDClick(m_window, Qt::LeftButton, {}, on("login.password", "copy"));
        QCOMPARE(clip(), QString("pw-alpha-1234"));
        QVERIFY(clipIsSecret());
        QCOMPARE(browser()->textKey(), QString());
        QVERIFY(dotted("login.password"));
        QVERIFY(!part("field:login.password", "open")->isVisible());
        const QString site = browser()->item()->rows()->keys().filter("login.uris.").value(0);
        QTest::mouseClick(m_window, Qt::LeftButton, {}, on(site, "open"));
        QCOMPARE(m_opened.size(), 1);
    }

    // The permission ends with the item, also for a text that was on its way.
    void lateCodeOpensNothingAgain() {
        openVault();
        selectField("guarded", "login.totp");
        press(Qt::Key_Return);
        answer("invented");
        QCOMPARE(browser()->textKey(), QString("login.totp"));
        QCOMPARE(calls("/object/totp/guarded"), 1); // once is enough
        press(Qt::Key_Escape);
        api().hold = true;
        press(Qt::Key_Return);
        select("alpha");
        selectField("guarded", "login.totp");
        api().release();
        settle();
        QCOMPARE(browser()->textKey(), QString());
        QVERIFY(browser()->item()->needsPassword());
        QVERIFY(!anywhere(Fake::code));
    }

    void codeOnlyWhenWanted() {
        openVault();
        select("alpha");
        type("ljjj");
        settle();
        QCOMPARE(calls("/object/totp/alpha"), 0);
        QVERIFY(!anywhere("SEEDALPHA"));
        // Near the end of a period.
        const qint64 began = QDateTime::currentMSecsSinceEpoch();
        browser()->item()->setClock([=] { return 30'000'000 - 1300 + QDateTime::currentMSecsSinceEpoch() - began; });
        api().hold = true;
        type("gr");
        QCOMPARE(value("login.totp"), QString("…"));
        api().release();
        settle();
        QCOMPARE(value("login.totp"), Fake::code);
        QCOMPARE(browser()->item()->codeLeft(), 2);
        QCOMPARE(calls("/object/totp/alpha"), 1);
        QVERIFY(!anywhere("SEEDALPHA"));
        api().reply("GET /object/totp/alpha", {ApiReply::Ok, QJsonObject{{"data", "777888"}}, {}});
        QTRY_COMPARE(browser()->item()->codeLeft(), 1);
        QTRY_COMPARE(value("login.totp"), QString("777888")); // asked for again by itself
        QCOMPARE(browser()->item()->codeLeft(), 30);
        QCOMPARE(calls("/object/totp/alpha"), 2);
        type("gr");
        QVERIFY(dotted("login.totp"));
        QCOMPARE(browser()->item()->codeLeft(), 0);
        QVERIFY(!anywhere("777888"));
    }

    void codeHasItsOwnPeriod() {
        openVault();
        QJsonArray items{Fake::login("alpha", "Alpha", {{"totp", "otpauth://totp/x?secret=SEEDALPHA&period=60"}})};
        serve(items);
        browser()->item()->setClock([] { return qint64(60'000 * 10 + 20'000); });
        type("gs");
        settle();
        select("alpha");
        type("gr");
        settle();
        QCOMPARE(browser()->item()->codeLeft(), 40);
        QCOMPARE(browser()->item()->codePeriod(), 60);
        QVERIFY(!anywhere("SEEDALPHA"));
    }

    void codeThatCannotBeHad() {
        openVault();
        api().reply("GET /object/totp/alpha", {ApiReply::Refused, {}, "raw"});
        api().reply("GET /object/totp/alpha", {ApiReply::Refused, {}, "raw"});
        select("alpha");
        // The reply set at the start comes first.
        type("yt");
        settle();
        clearClip();
        type("yt");
        settle();
        QCOMPARE(clip(), QString("before"));
        QCOMPARE(message(), QString("bw gave no one-time code for this item."));
        type("gr");
        settle();
        QCOMPARE(value("login.totp"), QString("bw gave no code."));
        QVERIFY(!anywhere("SEEDALPHA"));
        QVERIFY(!anywhere("raw"));
        const int before = calls("/object/totp/alpha");
        QTest::qWait(50);
        QCOMPARE(calls("/object/totp/alpha"), before); // not over and over
    }

    void openUrlFromListAndDetails() {
        openVault();
        select("alpha");
        type("gx");
        QCOMPARE(m_opened, QList<QUrl>{QUrl("https://github.com")});
        selectField("alpha", "login.uris.1");
        type("gx");
        QCOMPARE(m_opened.takeLast(), QUrl("https://second.example/x"));
        selectField("alpha", "login.username");
        type("gx");
        QCOMPARE(m_opened.takeLast(), QUrl("https://github.com"));
        // From the list the field with the cursor in the other pane doesn't count.
        selectField("alpha", "login.uris.1");
        type("hgx");
        QCOMPARE(m_opened.takeLast(), QUrl("https://github.com"));
        QCOMPARE(clip(), QString("before"));
        m_opened.clear();
        select("diary");
        type("gx");
        QCOMPARE(message(), QString("This item has no website."));
        type("gX");
        QCOMPARE(message(), QString("This item has no website."));
        QCOMPARE(m_opened, QList<QUrl>());
        browser()->setOpener({});
        select("alpha");
        type("gx");
        QCOMPARE(message(), QString("The browser could not be started."));
    }

    void openUrlOnlyHttp() {
        openVault();
        for (const char *key : {"login.uris.0", "login.uris.1", "login.uris.2"}) {
            selectField("rules", key);
            for (const char *keys : {"gx", "gX"}) {
                type(keys);
                QVERIFY(browser()->refused());
                QCOMPARE(message(), QString(key).endsWith('0')
                                        ? QString("This is a rule that matches addresses, not an address to open.")
                                        : QString("Only http and https addresses can be opened."));
                QCOMPARE(m_opened, QList<QUrl>());
                QCOMPARE(clip(), QString("before")); // gX copies nothing then
            }
        }
        // Elsewhere the first that can be opened.
        select("rules");
        type("gx");
        QCOMPARE(m_opened, QList<QUrl>{QUrl("http://ok.example")});
        m_opened.clear();
        select("tiny");
        type("gX");
        QCOMPARE(message(), QString("Only http and https addresses can be opened."));
        QCOMPARE(clip(), QString("before"));
        QCOMPARE(m_opened, QList<QUrl>());
    }

    void openAndCopy() {
        openVault();
        QString atOpening;
        browser()->setOpener([&](const QUrl &url) {
            atOpening = clip(); // the copy comes first
            m_opened << url;
            return true;
        });
        select("alpha");
        type("gX");
        QCOMPARE(atOpening, QString("pw-alpha-1234"));
        QVERIFY(clipIsSecret());
        QCOMPARE(m_opened, QList<QUrl>{QUrl("https://github.com")});
        QCOMPARE(message(), QString("Password copied, opening the website"));
        clearClip();
        select("nopass");
        type("gX");
        QCOMPARE(m_opened.last(), QUrl("https://nopass.example"));
        QCOMPARE(clip(), QString("before"));
        QCOMPARE(message(), QString("This item has no password. Opening the website."));
    }

    void copyingFlashes() {
        openVault();
        QVERIFY(!anywhere("flashing"));
        const auto flashing = [&](const QString &row) {
            return part(row, "flash")->property("running").toBool();
        };
        select("alpha");
        type("yy");
        QVERIFY(!flashing("item:alpha")); // effects are off
        m_settings->setEffects(true);
        type("yy");
        QVERIFY(flashing("item:alpha"));
        type("yp");
        QVERIFY(flashing("field:login.password"));
        QVERIFY(!flashing("field:login.username"));
        QTRY_VERIFY(!flashing("field:login.password"));
        QTRY_VERIFY(!flashing("item:alpha"));
    }

    // Letters that settle must not give away a secret that is hidden, nor
    // keep the keys waiting.
    void settlingTextHidesSecrets() {
        openVault();
        m_settings->setEffects(true);
        select("vast");
        type("gr");
        QVERIFY(value("login.password") != QString("0123456789").repeated(4));
        QCOMPARE(value("login.password").size(), 40);
        type("yp");
        QCOMPARE(clip(), QString("0123456789").repeated(4));
        type("gr");
        QCOMPARE(value("login.password"), dots); // at once
        QTest::qWait(60);
        QCOMPARE(value("login.password"), dots);
        type("gr");
        QTRY_COMPARE(value("login.password"), QString("0123456789").repeated(4));
        type("k");
        QCOMPARE(value("login.password"), dots);
    }

    void messagesNeverHoldTheContent() {
        openVault();
        for (const char *key : {"login.username", "login.password", "fields.0", "notes"}) {
            selectField("alpha", key);
            type("yy");
            for (const char *content : {"ann@", "pw-alpha", "hidden-value", "first line"}) {
                QVERIFY(!message().contains(content));
                QVERIFY(!text("barMessage").contains(content));
                QVERIFY(!text("countdown").contains(content));
            }
        }
    }

    void lockForgetsEverything_data() {
        QTest::addColumn<QString>("keys");
        QTest::addColumn<bool>("effects");
        QTest::newRow("in the list") << "" << false;
        QTest::newRow("revealed") << "gr" << false;
        QTest::newRow("revealed, with effects") << "gr" << true;
        QTest::newRow("in a search") << "/example" << false;
        QTest::newRow("in a folder search") << "gf/work" << false;
        QTest::newRow("in a secret's text") << "ljj\rlvl" << false;
        QTest::newRow("in a long text") << "lG\rjyy" << true;
        QTest::newRow("in the code's text") << "ljjj\r" << false;
        QTest::newRow("in the help") << "?" << false;
        QTest::newRow("asked for the password") << "/guarded\rgrxyz" << false;
    }

    void lockForgetsEverything() {
        QFETCH(QString, keys);
        QFETCH(bool, effects);
        m_settings->setEffects(effects);
        openWindow();
        item("gate")->setProperty("tick", 1);
        unlock();
        QTRY_COMPARE(item("gate")->property("scene").toString(), QString("open"));
        for (const QChar key : keys) {
            type(QString(key));
            settle();
        }
        type(keys.contains('/') && !keys.contains('\r') ? "" : "yp");
        settle();

        QStringList texts;
        for (const QJsonValue &one : Fake::items()) {
            const QString id = one["id"].toString();
            texts << one["name"].toString();
            for (const auto &field : browser()->vault()->fields(id))
                if (field.value.size() > 3) // "7" may be anywhere
                    texts << field.value;
        }
        texts << Fake::code << "SEEDALPHA" << "SEEDGUARDED" << "Servers" << "example" << "xyz" << "first line here";
        // Labels of the form "Me" are too short to look for as a part.
        const auto left = [&] {
            QStringList found;
            const QStringList now = everyText();
            for (const QString &text : std::as_const(texts))
                for (const QString &one : now)
                    if (text.size() > 3 ? one.contains(text) : one == text)
                        found << text + " in " + one.left(60);
            return found;
        };
        QVERIFY(left().size() > 5); // it can find them

        QTest::keyClick(m_window, Qt::Key_L, Qt::ControlModifier);
        QCOMPARE(m_backend->session()->state(), Session::Locked);
        QVERIFY(!shown("vault"));
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        // At once: a window out of sight draws nothing, so nothing may wait for that.
        QVERIFY2(left().isEmpty(), qPrintable(left().join('|')));
        settle();
        QVERIFY2(left().isEmpty(), qPrintable(left().join('|')));
        QCOMPARE(browser()->items()->rowCount(), 0);
        QCOMPARE(browser()->places()->rowCount(), 0);
        QCOMPARE(browser()->item()->rows()->rowCount(), 0);
        QCOMPARE(browser()->vault()->item("alpha"), nullptr);
        QVERIFY(!clip().contains("pw-"));
        QVERIFY(!clipIsSecret());
        QCOMPARE(browser()->secretCopied(), QString());
        QCOMPARE(browser()->message(), QString());
        // The register, which every text shares.
        VimText other(true);
        other.press(Qt::Key_P, {}, "p");
        QCOMPARE(other.text(), QString());
        // The keyboard is in the password's field, and the next vault starts anew.
        QVERIFY(item("masterPasswordInput")->hasActiveFocus());
        unlock();
        QCOMPARE(browser()->pane(), int(Items));
        QCOMPARE(browser()->items()->rowCount(), 10);
        QCOMPARE(browser()->itemRow(), 0);
        QCOMPARE(browser()->search(), QString());
        QVERIFY(!browser()->item()->revealed());
    }

    void quittingClearsTheClipboard() {
        openVault();
        select("alpha");
        type("yp");
        QVERIFY(clipIsSecret());
        m_window->close();
        QVERIFY(!clip().contains("pw-"));
        QVERIFY(!anywhere("pw-alpha"));
        QCOMPARE(browser()->items()->rowCount(), 0);
        settle();
    }

    // Anything not ours stays when the vault is locked.
    void lockLeavesOtherCopies() {
        openVault();
        select("alpha");
        type("yp");
        clearClip();
        m_backend->lock();
        QCOMPARE(clip(), QString("before"));
        settle();
    }
};

static const bool offscreen = qputenv("QT_QPA_PLATFORM", "offscreen");

QTEST_MAIN(SecretsTests)
#include "tst_secrets.moc"
