#include "browsefixture.h"

#include <QRegularExpression>

namespace {

const auto Folders = ListKeys::Sidebar, Items = ListKeys::Items, Details = ListKeys::Details;

} // namespace

// The terminal along the bottom, and that no effect outlasts its reason.
class TerminalTests : public BrowseFixture {
    Q_OBJECT

private:
    TerminalLog *log() { return browser()->terminal(); }
    QStringList lines() {
        QStringList all;
        for (int row = 0; row < log()->rowCount(); ++row)
            all << log()->index(row).data(log()->roleNames().key("line")).toString();
        return all;
    }
    bool says(const QString &part) { return lines().filter(part, Qt::CaseInsensitive).size() > 0; }
    // Every text on the strip, whether it shows or not.
    QStringList stripTexts() {
        QStringList all;
        QList<QQuickItem *> items{item("terminal")};
        while (!items.isEmpty()) {
            auto *next = items.takeFirst();
            items << next->childItems();
            for (const char *name : {"text", "value"})
                all << next->property(name).toString();
        }
        return all;
    }
    // What runs now, told by the animations and timers themselves.
    QStringList running() {
        QStringList all;
        QSet<QObject *> seen;
        QList<QObject *> objects = everything();
        objects << m_backend->findChildren<QObject *>() << log() << browser()->clipboard();
        for (qsizetype i = 0; i < objects.size(); ++i) {
            auto *one = objects[i];
            if (seen.contains(one))
                continue;
            seen << one;
            objects << one->children(); // an animation in another, or in a Behavior
            const auto *timer = qobject_cast<QTimer *>(one);
            const bool runs = timer ? timer->isActive()
                : (one->inherits("QQmlTimer") || one->inherits("QQuickAbstractAnimation")) && one->property("running").toBool();
            if (runs)
                all << one->metaObject()->className() + QString(" in ")
                           + (one->parent() ? one->parent()->metaObject()->className() : "nothing");
        }
        return all;
    }
    // Lets the fake answer all, without waiting for the window.
    void answers() {
        for (int i = 0; i < 5; ++i)
            QCoreApplication::processEvents();
    }
    int framesDuring(int ms) {
        QSignalSpy frames(m_window, &QQuickWindow::afterRendering);
        QTest::qWait(ms);
        return int(frames.size());
    }
    bool rests() { return running().isEmpty() && framesDuring(60) == 0; }

    void openWithEffects() {
        m_settings->setEffects(true);
        openWindow();
        item("gate")->setProperty("tick", 1);
        unlock();
        QTRY_COMPARE(item("gate")->property("scene").toString(), QString("open"));
    }
    qreal opacity(const QString &row) { return item(row)->opacity(); }

    static QStringList secrets(Browser *browser) {
        QStringList all{Fake::code, Fake::masterPassword, "SEEDALPHA", "SEEDGUARDED"};
        for (const QJsonValue &one : Fake::items()) {
            const auto fields = browser->vault()->fields(one["id"].toString());
            for (const Item::Field &field : fields) {
                if (field.key == "folder" || field.value == "Username" || field.value.isEmpty())
                    continue; // a folder's and a field's name
                all << field.value;
                for (const QString &line : field.value.split(QRegularExpression("[\r\n]+"), Qt::SkipEmptyParts))
                    all << line;
            }
        }
        all.removeDuplicates();
        all.removeIf([](const QString &text) { return text.size() < 3; }); // a month may be in any number
        return all;
    }

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }
    void init() {
        start();
        serve(Fake::items());
    }
    void cleanup() { stop(); }

    // The log

    void tellsWhatHappens() {
        openVault();
        QVERIFY(says("ACCESS GRANTED"));
        QVERIFY(says("10 records decrypted"));
        QVERIFY(says("syncing with HQ"));
        QVERIFY(says("sync complete"));
        const auto told = [&](const QString &keys, const QString &expected) {
            log()->clear();
            type(keys);
            settle();
            QTRY_VERIFY2_WITH_TIMEOUT(says(expected), qPrintable(keys + ": " + lines().join('|')), 1000);
        };
        told("j", "BANK CARD");
        told("yy", "BANK CARD");
        told("ggyp", "PASSWORD exfiltrated");
        QVERIFY(says("30 s"));
        told("yu", "USERNAME exfiltrated");
        QVERIFY(!says("30 s"));
        QVERIFY(says("payload destroyed")); // the password it took the place of
        told("yt", "ONE-TIME CODE exfiltrated");
        told("gr", "CRACKED");
        told("gr", "covering tracks");
        told("gx", "jacking in: ALPHA");
        told("gX", "PASSWORD exfiltrated");
        QVERIFY(says("jacking in: ALPHA"));
        told("gs", "sync complete");
        told("T", "theatrics: ENGAGED");
        told("T", "theatrics: off");
        told("gfyy", "ALL ITEMS");
        browser()->clickPlace(browser()->places()->rowOf("folder:f-work"));
        QVERIFY(says("scanning sector: WORK"));
        api().reply("POST /sync", {ApiReply::Refused, {}, "raw"});
        told("gs", "uplink lost");
        QVERIFY(!says("sync complete"));
        QVERIFY(!says("raw"));
    }

    void tellsOfPartsOfAField() {
        openVault();
        selectField("alpha", "login.password");
        type("\ryiw");
        settle();
        QVERIFY(says("part of PASSWORD exfiltrated"));
        QVERIFY(says("30 s"));
    }

    // Holding j passes many items; only where it ends is worth a line.
    void tellsOnlyWhereTheCursorStays() {
        openVault();
        log()->clear();
        type("jjj");
        QTRY_VERIFY(says("GUARDED"));
        QCOMPARE(lines().size(), 1);
        type("l"); // it is that one still
        type("gs");
        settle();
        QTest::qWait(300);
        QCOMPARE(lines().filter("GUARDED").size(), 1);
    }

    // Copied right after moving there, before the item's own line was due.
    void tellsOfTheItemFirst() {
        openVault();
        log()->clear();
        type("jyp");
        QCOMPARE(lines().size(), 3);
        QVERIFY(lines()[0].contains("BANK CARD"));
        QVERIFY(lines()[1].contains("exfiltrated"));
        QTest::qWait(300);
        QCOMPARE(lines().size(), 3);
    }

    void tellsOfWrongPasswords() {
        openVault();
        m_backend->lock();
        settle();
        api().reply("POST /unlock", {ApiReply::Refused, {}, "Invalid master password."});
        m_backend->session()->unlock("a wrong one");
        QTRY_VERIFY(says("ACCESS DENIED"));
        QCOMPARE(lines().size(), 1);
        QVERIFY(!says("wrong one"));
    }

    void tellsOfAWrongPasswordForAnItem() {
        openVault();
        api().reply("POST /unlock", {ApiReply::Refused, {}, "Invalid master password."});
        select("guarded");
        type("gr");
        type("nonsense\r");
        settle();
        QTRY_VERIFY(says("ACCESS DENIED"));
        QVERIFY(!says("nonsense"));
        QVERIFY(!says("CRACKED"));
    }

    void searchTellsOnlyHowMany() {
        openVault();
        for (const QString &text : {QString("alpha"), QString("pw-alpha-1234")}) {
            for (const int leave : {int(Qt::Key_Return), int(Qt::Key_Escape)}) {
                log()->clear();
                press(Qt::Key_Slash);
                for (const QChar c : text)
                    QTest::keyClick(m_window, c.toLatin1());
                QCOMPARE(log()->rowCount(), 0);
                press(leave);
                settle();
                QTest::qWait(300);
                QCOMPARE(lines().size(), 1);
                QVERIFY(says(text == "alpha" ? "1 HIT" : "0 HITS"));
                QVERIFY(!says("alpha"));
                press(Qt::Key_Escape); // clears it
            }
        }
        // Left by a click, it was a search too.
        log()->clear();
        type("/ann");
        browser()->goTo(Details);
        QVERIFY(says("HIT"));
        type("gf/ser");
        press(Qt::Key_Return);
        QVERIFY(says("1 HIT"));
        QVERIFY(!says("ser"));
    }

    void terminalNeverHoldsSecrets() {
        openVault();
        const QStringList all = secrets(browser());
        QVERIFY(all.contains("pw-alpha-1234") && all.contains("5555444433332222") && all.contains("987")
                && all.contains("hidden-value-9") && all.contains("wxyz") && all.contains("dear diary"));
        const auto check = [&](const QString &where) {
            const QStringList texts = lines() + stripTexts();
            for (const QString &text : texts)
                for (const QString &secret : all)
                    QVERIFY2(!text.contains(secret, Qt::CaseInsensitive), qPrintable(where + ": " + text));
        };
        int told = 0;
        for (const QJsonValue &one : Fake::items()) {
            const QString id = one["id"].toString();
            select(id);
            type("gr");
            if (browser()->asking()) {
                type(Fake::masterPassword + "\r");
                settle();
            }
            for (const char *keys : {"yy", "yp", "yu", "yt", "yn", "gx", "gX"}) {
                type(keys);
                answers();
                check(id + " " + keys);
            }
            const QStringList fields = browser()->item()->rows()->keys();
            for (const QString &field : fields) {
                browser()->clickField(browser()->item()->rows()->rowOf(field));
                for (const char *keys : {"yy", "gx", "gX", "\ryiw", "Vy"}) {
                    type(keys);
                    answers();
                }
                press(Qt::Key_Escape);
                browser()->goTo(Details);
                check(id + " " + field);
            }
            QTest::qWait(280); // for the item's own line
            check(id);
            told += log()->rowCount();
            log()->clear();
            browser()->goTo(Items);
        }
        QVERIFY(told > 60); // there was something to look at
        for (const QString &secret : all) {
            for (const int pane : {Items, Folders}) {
                browser()->startSearch(pane, true);
                browser()->setSearch(pane, secret);
                answers();
                check("searching");
                browser()->endSearch();
                check("searched");
            }
        }
        QVERIFY(log()->rowCount() > 0);
        m_backend->session()->lock();
        QCOMPARE(log()->rowCount(), 0);
    }

    // Whoever calls it with a value by mistake.
    void takesNothingButNames() {
        openVault();
        log()->clear();
        for (const QString &secret : secrets(browser())) {
            log()->rowCopied(secret);
            log()->fieldCopied(secret, secret, true, 30);
            log()->fieldCopied("alpha", secret, true, 30);
            log()->fieldCopied("alpha", secret, false, 0);
            log()->siteOpened(secret);
            log()->reached(secret);
            QTest::qWait(1);
            for (const QString &line : lines())
                QVERIFY2(!line.contains(secret, Qt::CaseInsensitive), qPrintable(line));
        }
        QTest::qWait(300);
        QVERIFY(!says("wxyz") && !says("0123456789"));
    }

    void holdsNoMoreThan200Lines() {
        openVault();
        for (int i = 0; i < 1000; ++i)
            log()->searched(i);
        QCOMPARE(log()->rowCount(), 200);
        QVERIFY(lines().last().contains("999"));
        settle();
        QTRY_VERIFY(stripTexts().filter("999").size() > 0); // and the last is in sight
    }

    void oddNamesStayOnOneLine() {
        const QString odd = QString::fromUtf8("a\nb\r\nc\td\x07" "e\u202ef\u2028g\0h", 20) + QString(500, 'x');
        serve({Fake::login("odd", odd, {{"password", "secret"}},
                           {{"fields", QJsonArray{QJsonObject{{"name", odd}, {"value", "own"}, {"type", 0}}}},
                            {"folderId", "f"}}),
               Fake::login("markup", "<b>bold</b>", {}), Fake::login("none", "", {})},
              {Fake::folder("f", odd)});
        openVault();
        for (const char *id : {"markup", "none", "odd"}) {
            log()->rowCopied(id);
            log()->siteOpened(id);
        }
        log()->rowCopied("folder:f");
        log()->fieldCopied("odd", "fields.0", true, 0);
        QVERIFY(says("<B>BOLD</B>"));
        QVERIFY(says("NO NAME"));
        QCOMPARE(lines().filter("XXXX").size(), 4);
        for (const QString &line : lines()) {
            QVERIFY(line.size() < 300);
            for (const QChar c : line)
                QVERIFY2(c.isPrint() && c.category() != QChar::Other_Format, qPrintable(line));
        }
        for (const int width : {1420, 700, 580}) {
            m_window->resize(width, 700);
            checkInside(QString::number(width));
            auto *list = item("terminalLines");
            for (auto *line : list->property("contentItem").value<QQuickItem *>()->childItems()) {
                if (!line->inherits("QQuickText"))
                    continue;
                QCOMPARE(line->property("textFormat").toInt(), int(Qt::PlainText));
                QCOMPARE(line->property("lineCount").toInt(), 1);
                QVERIFY(line->width() <= list->width());
            }
        }
    }

    void lockEmptiesItAtOnce_data() {
        QTest::addColumn<bool>("closing");
        QTest::newRow("lock") << false;
        QTest::newRow("close") << true;
    }

    void lockEmptiesItAtOnce() {
        QFETCH(bool, closing);
        openVault();
        type("jkypgr");
        settle();
        QVERIFY(log()->rowCount() > 0);
        QTRY_VERIFY(stripTexts().filter("PASSWORD").size() > 0);
        type("j"); // about to be told
        if (closing)
            m_window->close();
        else
            QTest::keyClick(m_window, Qt::Key_L, Qt::ControlModifier);
        QCOMPARE(log()->rowCount(), 0);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        const QStringList left = stripTexts();
        for (const char *name : {"PASSWORD", "BANK", "GRANTED", "exfiltrated"})
            QVERIFY2(left.filter(name).isEmpty(), name);
        QTest::qWait(300);
        QCOMPARE(log()->rowCount(), 0);
    }

    // The strip

    void stripByWidth_data() {
        QTest::addColumn<int>("width");
        QTest::addColumn<bool>("strip");
        for (const int width : {1420, 980, 700, 580})
            QTest::addRow("%d", width) << width << true;
        for (const int width : {579, 460, 360})
            QTest::addRow("%d", width) << width << false;
    }

    void stripByWidth() {
        QFETCH(int, width);
        QFETCH(bool, strip);
        openVault();
        m_window->resize(width, 700);
        type("yp");
        settle();
        QCOMPARE(shown("terminal"), strip);
        QCOMPARE(shown("terminalCountdown"), strip);
        QCOMPARE(shown("countdown"), !strip); // in the bottom bar
        QVERIFY(text(strip ? "terminalSeconds" : "countdown").contains("30"));
        checkInside(QString::number(width));
        if (strip) {
            const QRectF at = item("terminal")->mapRectToScene(QRectF(0, 0, item("terminal")->width(), item("terminal")->height()));
            QCOMPARE(at.width(), qreal(width));
            QVERIFY(at.height() > 80);
            QCOMPARE(at.bottom(), item("bar")->mapToScene({0, 0}).y());
            type("t"); // without it, the bar has the countdown again
            settle();
            QVERIFY(shown("countdown"));
        }
    }

    void terminalKeyIsRemembered() {
        openVault();
        QVERIFY(shown("terminal"));
        const qreal before = item("itemsList")->height();
        type("t");
        settle();
        QVERIFY(!shown("terminal"));
        QVERIFY(item("itemsList")->height() > before + 80);
        QVERIFY(!m_settings->terminal());
        QCOMPARE(message(), QString("The terminal is off."));
        QVERIFY(!Settings(m_dir->filePath("settings.ini")).terminal());
        type("t");
        settle();
        QVERIFY(shown("terminal"));
        QVERIFY(m_settings->terminal());
    }

    void syncingKeepsClearOfTheHints() {
        openVault();
        m_window->resize(580, 700);
        api().hold = true;
        type("gs");
        type("gg"); // empties the message
        QTest::qWait(30);
        QVERIFY(shown("syncing") && shown("barHints"));
        const auto right = [&](const char *name) { return item(name)->mapToScene({item(name)->width(), 0}).x(); };
        QVERIFY(right("barHints") <= item("syncing")->mapToScene({0, 0}).x());
        api().release();
        settle();
    }

    void clickGivesTheKeyboardBack() {
        openVault();
        const auto clickStrip = [&] { click("terminalLines"); };
        clickStrip();
        QVERIFY(item("itemsPane")->hasActiveFocus());
        press(Qt::Key_Slash);
        QVERIFY(browser()->searching());
        clickStrip();
        QVERIFY(!browser()->searching());
        QVERIFY(item("itemsPane")->hasActiveFocus());
        type("j");
        QCOMPARE(browser()->itemRow(), 1);
        // An open text is where the keyboard was, and stays open.
        selectField("alpha", "notes");
        type("\r");
        clickStrip();
        QCOMPARE(browser()->textKey(), QString("notes"));
        QVERIFY(item("openText")->hasActiveFocus());
        QVERIFY(!item("terminal")->activeFocusOnTab());
    }

    void pizzaDuringASync() {
        openWithEffects();
        item("terminal")->setProperty("settle", 700);
        item("pizza")->setProperty("bite", 30);
        QTRY_VERIFY(!shown("pizza"));
        QVERIFY(shown("terminalGlobe"));
        api().hold = true;
        type("gs");
        QVERIFY(shown("pizza"));
        QVERIFY(!shown("terminalGlobe"));
        const QString whole = text("pizza");
        QCOMPARE(item("pizza")->property("slices").toInt(), 8);
        // One slice is kept for the end, however long that takes.
        QTRY_COMPARE(item("pizza")->property("slices").toInt(), 1);
        QVERIFY(text("pizza") != whole);
        QTRY_VERIFY(rests());
        QVERIFY(shown("pizza"));
        while (browser()->syncing()) {
            api().release();
            QTest::qWait(5);
        }
        QTRY_VERIFY(!shown("pizza"));
        QVERIFY(shown("terminalGlobe"));
    }

    void withoutEffectsItLogsAndNothingMoves() {
        openVault();
        QTRY_VERIFY(rests());
        api().hold = true;
        const qreal angle = item("terminalGlobe")->property("angle").toReal();
        type("gs");
        QVERIFY(shown("pizza"));
        QVERIFY2(running().isEmpty(), qPrintable(running().join('|')));
        QTest::qWait(60);
        QCOMPARE(item("pizza")->property("slices").toInt(), 8);
        while (browser()->syncing()) {
            api().release();
            QTest::qWait(5);
        }
        QVERIFY(!shown("pizza"));
        type("grt");
        QVERIFY2(running().isEmpty(), qPrintable(running().join('|')));
        type("t");
        QVERIFY2(running().isEmpty(), qPrintable(running().join('|')));
        QVERIFY(says("CRACKED"));
        QTRY_VERIFY(!stripTexts().filter("CRACKED").isEmpty());
        QCOMPARE(item("terminalGlobe")->property("angle").toReal(), angle);
    }

    // Nothing runs at rest

    void restsWhenIdle() {
        openWithEffects();
        const int normally = item("terminal")->property("settle").toInt();
        QVERIFY(normally > 0 && normally < 10000);
        item("terminal")->setProperty("settle", 100);
        browser()->clipboard()->setDelay(100);
        // Hidden again, as a code that shows has a clock of its own.
        for (const char *keys : {"ggjkgrypgr", "gsgx", "/a\r", "t", "t", "T", "T"}) {
            type(keys);
            for (int i = 0; i < 40 && !rests(); ++i)
                QTest::qWait(20);
            QVERIFY2(rests(), qPrintable(keys + (": " + running().join("|"))));
        }
        // It is no use if it can't tell.
        type("ggyu");
        QTRY_VERIFY(!running().filter("Timer").isEmpty());
        QVERIFY(framesDuring(80) > 0);
        QTRY_VERIFY(rests());
    }

    // By itself the globe is still well before it is stopped.
    void globeComesToRest() {
        openWithEffects();
        item("terminalGlobe")->setProperty("frame", 5); // six times as quick as it is
        const qreal before = item("terminalGlobe")->property("angle").toReal();
        log()->secretsTurned(true);
        QTRY_VERIFY(item("terminalGlobe")->property("angle").toReal() > before);
        QTRY_VERIFY_WITH_TIMEOUT(!item("terminalGlobe")->property("turning").toBool(), 2500);
        const qreal after = item("terminalGlobe")->property("angle").toReal();
        QTest::qWait(80);
        QCOMPARE(item("terminalGlobe")->property("angle").toReal(), after);
    }

    void restsWhenNobodyLooks_data() {
        QTest::addColumn<bool>("hidden");
        QTest::newRow("inactive") << false;
        QTest::newRow("hidden") << true;
    }

    void restsWhenNobodyLooks() {
        QFETCH(bool, hidden);
        openWithEffects();
        item("vault")->setProperty("pace", 1000); // still at it, if it were asked
        type("grypgs");
        QVERIFY(!running().isEmpty());
        QWindow other;
        if (hidden)
            m_window->hide();
        other.show();
        other.requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(&other));
        browser()->clipboard()->clearNow(); // its countdown is no effect
        QVERIFY2(running().isEmpty(), qPrintable(running().join('|')));
        settle(); // the sync ends
        QVERIFY2(running().isEmpty(), qPrintable(running().join('|')));
        // What happens now is told, and moves nothing.
        const int before = log()->rowCount();
        log()->secretsTurned(true);
        browser()->clickItem(3);
        QCOMPARE(log()->rowCount(), before + 1);
        QTest::qWait(300); // the item's line
        QVERIFY2(running().isEmpty(), qPrintable(running().join('|')));
        m_window->show();
        m_window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(m_window));
        QVERIFY2(running().isEmpty(), qPrintable(running().join('|')));
    }

    // The lists after an unlock

    void rowsAssembleOneByOne() {
        openWithEffects();
        auto *vault = item("vault");
        QTRY_COMPARE(opacity("item:alpha"), 1.0);
        QCOMPARE(opacity("item:vast"), 0.0);
        QCOMPARE(opacity("place:trash"), 0.0);
        QVERIFY(vault->property("assembling").toBool());
        QTRY_COMPARE(opacity("item:guarded"), 1.0);
        QCOMPARE(opacity("item:vast"), 0.0);
        QTRY_VERIFY(!vault->property("assembling").toBool());
        for (const QString &row : {QString("item:vast"), QString("place:trash"), QString("field:notes")})
            QCOMPARE(opacity(row), 1.0);
        QCOMPARE(part("item:vast", "name")->property("text").toString(), QString("Vast"));
        // Once for each unlock.
        type("gsj");
        settle();
        QVERIFY(!vault->property("assembling").toBool());
    }

    void keyEndsAssemblingAndDoesItsJob() {
        m_settings->setEffects(true);
        openWindow();
        item("gate")->setProperty("tick", 1);
        item("vault")->setProperty("pace", 100000);
        unlock();
        QTRY_VERIFY(item("vault")->property("assembling").toBool());
        QCOMPARE(opacity("item:vast"), 0.0);
        type("j");
        QCOMPARE(browser()->itemRow(), 1);
        QVERIFY(!item("vault")->property("assembling").toBool());
        for (const char *row : {"item:alpha", "item:vast", "place:trash"})
            QCOMPARE(opacity(row), 1.0);
        QCOMPARE(part("item:vast", "name")->property("text").toString(), QString("Vast"));
    }

    void clickEndsAssembling() {
        m_settings->setEffects(true);
        openWindow();
        item("gate")->setProperty("tick", 1);
        item("vault")->setProperty("pace", 100000);
        unlock();
        QTRY_VERIFY(item("vault")->property("assembling").toBool());
        click("item:diary");
        QCOMPARE(browser()->itemRow(), 2);
        QCOMPARE(opacity("item:vast"), 1.0);
    }

    // Straight there without effects.
    void nothingAssemblesWithoutEffects() {
        openVault();
        QVERIFY(!item("vault")->property("assembling").toBool());
        QCOMPARE(opacity("item:vast"), 1.0);
    }
};

static const bool offscreen = qputenv("QT_QPA_PLATFORM", "offscreen");

QTEST_MAIN(TerminalTests)
#include "tst_terminal.moc"
