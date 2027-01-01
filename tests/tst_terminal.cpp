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
        objects << m_backend->findChildren<QObject *>() << log() << browser()->clipboard() << browser()->item();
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
    // Another window gets the keyboard, and this one may be out of sight too.
    std::unique_ptr<QWindow> m_other;
    void leave(bool hidden) {
        if (hidden)
            m_window->hide();
        m_other = std::make_unique<QWindow>();
        m_other->show();
        m_other->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(m_other.get()));
        QVERIFY(!m_window->isActive());
    }
    void comeBack() {
        m_window->show();
        m_window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(m_window));
    }
    VimField *openText() {
        for (auto *one : everything())
            if (auto *field = qobject_cast<VimField *>(one); field && !field->text().isEmpty())
                return field;
        return nullptr;
    }
    qint64 m_now = 30'000'000; // for one-time codes, at the start of a period
    bool rests() { return running().isEmpty() && framesDuring(60) == 0; }

    // As in the fixture, but nothing here takes longer than it has to.
    static constexpr int moment = 25;
    void openWindow() {
        BrowseFixture::openWindow();
        log()->setMoment(moment);
        item("gate")->setProperty("tick", 1);
        item("gate")->setProperty("slowness", 0.05);
    }
    void openVault() {
        openWindow();
        unlock();
    }
    void openWithEffects() {
        m_settings->setEffects(true);
        openWindow();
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
        m_now = 30'000'000;
        start();
        serve(Fake::items());
    }
    void cleanup() {
        stop();
        m_other.reset();
    }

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
        told("ghyy", "ALL ITEMS");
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

    // What a command can still become, once its next key is long in coming.
    void offersTheKeysThatMayFollow() {
        openVault();
        browser()->setHintWait(moment);
        const auto offers = [&](const QString &keys) {
            log()->clear();
            type(keys);
            QTest::qWait(4 * moment);
            return lines();
        };
        QStringList all = offers("y");
        QCOMPARE(all.value(0), QString("y…"));
        for (const char *one : {"yy  copy this name", "yp  copy the password", "yu  copy the username",
                                "yt  copy the code", "yn  copy the notes"})
            QVERIFY2(all.filter(one).size() == 1, qPrintable(all.join('|')));
        QVERIFY(all.size() < 6); // side by side, as ls does
        QCOMPARE(text("barPending"), QString("y…"));
        QTest::qWait(4 * moment);
        QCOMPARE(lines(), all); // once is enough
        type("y"); // and it still waits for the rest
        QVERIFY(says("copied the name of ALPHA"));

        all = offers("g");
        for (const char *one : {"gg", "g/", "gr", "gh", "gx", "gX", "gs", "g,"})
            QVERIFY2(all.filter(one + QString("  ")).size() == 1, one);
        press(Qt::Key_Escape);
        QCOMPARE(offers("5d").value(0), QString("5d…"));
        QVERIFY(says("dd  move to the trash"));
        press(Qt::Key_Escape);

        // Each pane has its own.
        browser()->goTo(Details);
        offers("y");
        QVERIFY(says("yy  copy this field"));
        press(Qt::Key_Escape);
        browser()->goTo(Folders);
        offers("g");
        QVERIFY(says("gh  back to the items"));
        QVERIFY(!says("gx"));
        press(Qt::Key_Escape);
        offers("c");
        QVERIFY(says("cw  rename the folder"));
        press(Qt::Key_Escape);
        offers("d");
        QVERIFY(says("dd  delete the folder"));
        press(Qt::Key_Escape);
    }

    void offersNothingWithoutNeed() {
        openVault();
        browser()->setHintWait(4 * moment);
        log()->clear();
        const auto quiet = [&](const char *why) {
            QTest::qWait(8 * moment);
            QVERIFY2(!says("…") && !says("copy the"), qPrintable(why + lines().join('|')));
        };
        type("yy");
        quiet("finished");
        type("5"); // anything may follow a count
        quiet("count");
        press(Qt::Key_Escape);
        type("y");
        press(Qt::Key_Escape);
        quiet("given up");
        type("y");
        browser()->clicked();
        browser()->interrupt();
        quiet("interrupted");
        type("y");
        QTest::keyClick(m_window, Qt::Key_L, Qt::ControlModifier);
        QTest::qWait(8 * moment);
        QCOMPARE(log()->rowCount(), 0);
    }

    // All of them are in sight, in every window with a terminal. Without one
    // the bottom bar has them.
    void offersFitTheWindow() {
        openVault();
        browser()->setHintWait(moment);
        for (const int width : {1420, 980, 700, 580, 460, 360}) {
            m_window->resize(width, 700);
            settle();
            log()->clear();
            type("g");
            QTest::qWait(4 * moment);
            settle();
            const QString where = QString::number(width) + ": " + lines().join('|');
            checkInside(where);
            const bool strip = width >= 580;
            QCOMPARE(shown("terminal"), strip);
            QString seen = strip ? QString() : text("barPending").replace(QChar(QChar::Nbsp), u' ');
            auto *list = item("terminalLines");
            for (auto *line : list->property("contentItem").value<QQuickItem *>()->childItems()) {
                if (!strip || !line->inherits("QQuickText"))
                    continue;
                const qreal top = line->mapToItem(list, {0, 0}).y();
                if (top >= 0 && top + line->height() <= list->height())
                    seen += line->property("text").toString() + '\n';
                QVERIFY2(!line->property("truncated").toBool(), qPrintable(where));
            }
            for (const char *one : {"gg  to the top", "g/  search all", "gr  show or hide", "gh  to the folders",
                                    "gx  open website", "gX  site + password", "gs  sync", "g,  settings"})
                QVERIFY2(seen.contains(one), qPrintable(where + " lacks " + one + " in " + seen));
            if (!strip)
                QVERIFY(!item("barPending")->property("truncated").toBool());
            press(Qt::Key_Escape);
        }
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
        QTest::qWait(3 * moment);
        QCOMPARE(lines().filter("GUARDED").size(), 1);
    }

    void tellsOnlyWhereTheFolderCursorStays() {
        openVault();
        log()->clear();
        type("hjjj");
        QTRY_VERIFY(says("scanning sector: WORK"));
        QCOMPARE(lines().size(), 1);
        type("jk"); // back before anything was told
        QTest::qWait(3 * moment);
        QCOMPARE(lines().size(), 1);
        type("jjj");
        QTRY_VERIFY(says("LOGINS"));
        QCOMPARE(lines().size(), 2);
        type("\r"); // opens nothing
        QTest::qWait(3 * moment);
        QCOMPARE(lines().size(), 2);
        // Copied before the place was told of: that goes first.
        type("hjyy");
        QCOMPARE(lines().size(), 4);
        QVERIFY(lines()[2].contains("scanning sector"));
        QVERIFY(lines()[3].contains("copied"));
        QTest::qWait(3 * moment);
        QCOMPARE(lines().size(), 4);
        type("j");
        m_backend->lock();
        QTest::qWait(3 * moment);
        QVERIFY(!says("scanning"));
    }

    void tellsOfNoItemOfAnotherFolder() {
        openVault();
        log()->clear();
        type("jhj");
        QTRY_VERIFY(says("scanning sector: FAVOURITES"));
        QTest::qWait(3 * moment);
        QCOMPARE(lines().size(), 1);
        type("klj"); // that item after all
        QTRY_VERIFY(says("target acquired: BANK CARD"));
        QVERIFY(lines()[1].contains("ALL ITEMS"));
        QCOMPARE(lines().size(), 3);
        // A click on a folder is no different.
        type("j");
        browser()->clickPlace(browser()->places()->rowOf("favourites"));
        QTest::qWait(3 * moment);
        QCOMPARE(lines().size(), 4);
        QVERIFY(lines()[3].contains("FAVOURITES"));
    }

    // Copied right after moving there, before the item's own line was due.
    void tellsOfTheItemFirst() {
        openVault();
        log()->clear();
        type("jyp");
        QCOMPARE(lines().size(), 3);
        QVERIFY(lines()[0].contains("BANK CARD"));
        QVERIFY(lines()[1].contains("exfiltrated"));
        QTest::qWait(3 * moment);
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
                QTest::qWait(3 * moment);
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
        type("gh/ser");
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
            QTest::qWait(2 * moment); // for the item's own line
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
        QTest::qWait(3 * moment);
        QVERIFY(!says("wxyz") && !says("0123456789"));
    }

    // People write secrets into the names of their own fields.
    void ownFieldNamesStayOut() {
        serve({Fake::login("own", "Own", {{"password", "pw"}},
                           {{"fields", QJsonArray{QJsonObject{{"name", "my pin is 4711"}, {"value", "0000"}, {"type", 1}}}}})});
        openVault();
        selectField("own", "fields.0");
        for (const char *keys : {"yy", "\ryiw"}) {
            log()->clear();
            type(keys);
            settle();
            QVERIFY(says("CUSTOM FIELD exfiltrated"));
            QVERIFY(!says("4711"));
            press(Qt::Key_Escape);
            browser()->goTo(Details);
        }
        // What is on the clipboard is said plainly, until the lock.
        type("yy");
        settle();
        QVERIFY(text("barMessage").contains("my pin is 4711"));
        QVERIFY(stripTexts().filter("my pin is 4711").size() > 0); // the countdown
        m_window->resize(460, 700);
        settle();
        QVERIFY(text("countdown").contains("my pin is"));
        m_backend->lock();
        settle();
        QVERIFY(!anywhere("4711"));
        QVERIFY(!anywhere("my pin"));
    }

    // No line for what was only asked for.
    void tellsOnlyWhatHappened() {
        openVault();
        const auto claims = [&] {
            QStringList all;
            for (const char *claim : {"exfiltrated", "self-destruct", "jacking in", "CRACKED"})
                all << lines().filter(claim);
            return all.join('|');
        };
        // A question that is cancelled.
        select("guarded");
        log()->clear();
        for (const char *keys : {"yp", "yt", "gr", "gX"}) {
            type(keys);
            QVERIFY(browser()->asking());
            QCOMPARE(claims(), QString());
            press(Qt::Key_Escape);
            QVERIFY(!browser()->asking());
            settle();
            QCOMPARE(claims(), QString());
        }
        // A browser that does not start.
        browser()->setOpener([](const QUrl &) { return false; });
        select("alpha");
        type("gx");
        QVERIFY(browser()->refused());
        QCOMPARE(claims(), QString());
        type("gX"); // the password was copied, though
        QVERIFY(browser()->refused());
        QVERIFY(says("PASSWORD exfiltrated"));
        QVERIFY(!says("jacking in"));
        // A code that bw refuses.
        log()->clear();
        api().reply("GET /object/totp/alpha", {ApiReply::Refused, {}, "raw"});
        type("yt"); // the one from the start
        settle();
        QVERIFY(says("ONE-TIME CODE exfiltrated"));
        log()->clear();
        type("yt");
        settle();
        QVERIFY(browser()->refused());
        QCOMPARE(claims(), QString());
    }

    void tellsNothingAfterASyncEndedIt_data() {
        QTest::addColumn<QString>("id");
        QTest::addColumn<QString>("keys");
        QTest::newRow("question") << "guarded" << "yp";
        QTest::newRow("question for the website") << "guarded" << "gX";
        QTest::newRow("code") << "alpha" << "yt";
        QTest::newRow("code of an item that asks for the password now") << "alpha" << "yt";
    }

    void tellsNothingAfterASyncEndedIt() {
        QFETCH(QString, id);
        QFETCH(QString, keys);
        openVault();
        select(id);
        const bool stays = QByteArray(QTest::currentDataTag()).endsWith("now");
        const QString left = stays ? id : QString("other");
        serve({Fake::login(left, "Other", {{"password", "pw"}, {"totp", "SEEDALPHA"}}, {{"reprompt", stays ? 1 : 0}})});
        // The sync's answers come first, and the code's last.
        api().hold = true;
        type("gs");
        for (int i = 0; i < 5 && keys == "yt"; ++i) { // up to the last list
            api().releaseOne();
            answers();
        }
        QCOMPARE(browser()->item()->id(), id);
        type(keys);
        QCOMPARE(browser()->asking(), keys != "yt");
        answers();
        api().release();
        settle();
        QCOMPARE(browser()->item()->id(), left);
        if (browser()->asking())
            type(Fake::masterPassword + "\r");
        settle();
        for (const char *claim : {"exfiltrated", "self-destruct", "jacking in", "CRACKED"})
            QVERIFY2(!says(claim), claim);
        QCOMPARE(clip(), QString("before"));
        QVERIFY(m_opened.isEmpty());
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
        QVERIFY(says("CUSTOM FIELD exfiltrated"));
        QCOMPARE(lines().filter("XXXX").size(), 3); // the item twice and the folder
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
        QTest::qWait(3 * moment);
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

    // A low window needs its rows for the lists.
    void stripByHeight() {
        openVault();
        type("yp");
        for (const int width : {1420, 580}) {
            for (const int height : {420, 419, 360}) {
                m_window->resize(width, height);
                settle();
                QCOMPARE(m_window->height(), height);
                QCOMPARE(shown("terminal"), height >= 420);
                QCOMPARE(shown("countdown"), height < 420);
                QVERIFY(item("itemsList")->height() > 180);
            }
        }
        QVERIFY(text("countdown").contains("30"));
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
        type("grgrt"); // shown and hidden, as a code that shows counts its seconds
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
        item("terminalGlobe")->setProperty("frame", 1); // much quicker than it is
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
        type("grgrypgs"); // no code shows at the end
        QVERIFY(!running().isEmpty());
        leave(hidden);
        browser()->clipboard()->clearNow(); // its countdown is no effect
        QVERIFY2(running().isEmpty(), qPrintable(running().join('|')));
        settle(); // the sync ends
        QVERIFY2(running().isEmpty(), qPrintable(running().join('|')));
        // What happens now is told, and moves nothing.
        const int before = log()->rowCount();
        log()->secretsTurned(true);
        browser()->clickItem(3);
        QCOMPARE(log()->rowCount(), before + 1);
        QTest::qWait(3 * moment); // the item's line
        QVERIFY2(running().isEmpty(), qPrintable(running().join('|')));
        comeBack();
        QVERIFY2(running().isEmpty(), qPrintable(running().join('|')));
    }

    // Read here and typed into the window beside it: it stays, and stays right.
    void codeStaysBesideAnotherWindow_data() {
        QTest::addColumn<bool>("inText");
        QTest::newRow("in the row") << false;
        QTest::newRow("in its text") << true;
    }

    void codeStaysBesideAnotherWindow() {
        QFETCH(bool, inText);
        openVault();
        m_now += 30'000 - 1030; // so the next second is near
        browser()->item()->setClock([this] { return m_now; });
        selectField("alpha", "login.totp");
        type(inText ? "\r" : "gr");
        settle();
        QTest::qWait(2 * moment); // for the item's own line
        const auto seen = [&] {
            if (!inText)
                return value("login.totp");
            const auto *text = openText();
            return text ? text->text() : QString();
        };
        QCOMPARE(seen(), Fake::code);
        QCOMPARE(browser()->item()->codeLeft(), 2);
        leave(false);
        QCOMPARE(seen(), Fake::code);
        QCOMPARE(browser()->item()->codeLeft(), 2);
        QVERIFY2(running() == QStringList{"QTimer in OpenItem"}, qPrintable(running().join('|')));
        m_settings->setEffects(true); // which are for the active window only
        m_now += 1000;
        QTRY_COMPARE(browser()->item()->codeLeft(), 1);
        QCOMPARE(seen(), Fake::code);
        QCOMPARE(calls("/object/totp/alpha"), 1);
        api().reply("GET /object/totp/alpha", {ApiReply::Ok, QJsonObject{{"data", "777888"}}, {}});
        m_now += 30;
        QTRY_COMPARE(seen(), QString("777888"));
        QCOMPARE(browser()->item()->codeLeft(), 30);
        QCOMPARE(calls("/object/totp/alpha"), 2);
        QVERIFY2(running() == QStringList{"QTimer in OpenItem"}, qPrintable(running().join('|')));
        comeBack();
        settle();
        QCOMPARE(seen(), QString("777888"));
        QCOMPARE(calls("/object/totp/alpha"), 2); // it was right already
    }

    // The next code may take its time, and the last one must not pass for it.
    void codeThatIsOverGoesAtOnce_data() {
        QTest::addColumn<bool>("active");
        QTest::newRow("active") << true;
        QTest::newRow("inactive") << false;
    }

    void codeThatIsOverGoesAtOnce() {
        QFETCH(bool, active);
        openVault();
        m_now += 30'000 - 1030;
        browser()->item()->setClock([this] { return m_now; });
        selectField("alpha", "login.totp");
        type("\rlll");
        settle();
        auto *text = openText();
        QVERIFY(text);
        QCOMPARE(text->text(), Fake::code);
        QCOMPARE(text->cursorStart(), 3);
        if (!active)
            leave(false);
        api().reply("GET /object/totp/alpha", {ApiReply::Ok, QJsonObject{{"data", "777888"}}, {}});
        api().hold = true;
        m_now += 1030;
        QTRY_COMPARE(calls("/object/totp/alpha"), 2);
        QCOMPARE(openText(), text); // the same one, with nothing to read in it
        QCOMPARE(text->text(), QString("…"));
        QVERIFY(!anywhere(Fake::code));
        for (const char *keys : {"yy", "vy", "Vy"}) {
            if (!active)
                break; // keys go to the other window
            type(keys);
            QCOMPARE(clip(), QString("before"));
            QVERIFY(browser()->refused());
            VimText other(true); // p would put it there
            other.press(Qt::Key_P, {}, "p");
            QCOMPARE(other.text(), QString());
        }
        api().release();
        settle();
        QCOMPARE(text->text(), QString("777888"));
        QCOMPARE(text->cursorStart(), 3); // where it was
        QCOMPARE(text->mode(), QString("normal"));
        QCOMPARE(m_window->isActive(), active);
        comeBack();
        type("yl");
        QCOMPARE(clip(), QString("8"));
    }

    // One more try for whoever comes back, and no more than that.
    void failedCodeIsAskedForOnReturn_data() {
        QTest::addColumn<bool>("hidden");
        QTest::newRow("hidden") << true;
        QTest::newRow("inactive") << false;
    }

    void failedCodeIsAskedForOnReturn() {
        QFETCH(bool, hidden);
        openVault();
        m_now += 30'000 - 1030;
        browser()->item()->setClock([this] { return m_now; });
        const ApiReply fails{ApiReply::Refused, {}, "raw"};
        select("alpha");
        if (hidden) {
            api().hold = true;
            type("gr"); // answered when nobody looks
            leave(true);
            api().release();
            settle();
            QCOMPARE(calls("/object/totp/alpha"), 1);
            QVERIFY(!anywhere(Fake::code));
            // Again, and this time it fails.
            comeBack();
            settle();
            QCOMPARE(value("login.totp"), Fake::code);
            type("gr");
            api().reply("GET /object/totp/alpha", fails);
            api().hold = true;
            type("gr");
            leave(true);
            api().release();
        } else {
            type("gr");
            settle();
            leave(false);
            api().reply("GET /object/totp/alpha", fails);
            m_now += 1030;
            QTRY_COMPARE(value("login.totp"), QString("bw gave no code."));
        }
        settle();
        const int before = calls("/object/totp/alpha");
        QTest::qWait(50);
        QCOMPARE(calls("/object/totp/alpha"), before);
        // It fails once more, and stays at that.
        api().hold = true;
        comeBack();
        QTRY_COMPARE(calls("/object/totp/alpha"), before + 1);
        api().release();
        settle();
        QTest::qWait(50);
        QCOMPARE(calls("/object/totp/alpha"), before + 1);
        QCOMPARE(value("login.totp"), QString("bw gave no code."));
        // And the next time it works.
        api().reply("GET /object/totp/alpha", {ApiReply::Ok, QJsonObject{{"data", "777888"}}, {}});
        leave(hidden);
        api().hold = true;
        comeBack();
        api().release();
        settle();
        QCOMPARE(value("login.totp"), QString("777888"));
        QCOMPARE(calls("/object/totp/alpha"), before + 2);
    }

    // In sight again beside the window that keeps the keyboard. Here told to the
    // Browser alone, as a window that is shown offscreen gets the keyboard too.
    void failedCodeIsAskedForWhenShown() {
        openVault();
        select("alpha");
        type("yt"); // takes the reply from the start
        settle();
        api().reply("GET /object/totp/alpha", {ApiReply::Refused, {}, "raw"});
        type("gr");
        settle();
        QCOMPARE(value("login.totp"), QString("bw gave no code."));
        for (int tries = 3; tries < 5; ++tries) {
            browser()->setInSight(false);
            QTest::qWait(20);
            QCOMPARE(calls("/object/totp/alpha"), tries - 1);
            browser()->setInSight(true);
            settle();
            QTest::qWait(20);
            QCOMPARE(calls("/object/totp/alpha"), tries);
        }
    }

    // Out of sight nobody reads it, so it goes until the window is back.
    void codeRestsOutOfSight_data() {
        QTest::addColumn<bool>("minimised");
        QTest::newRow("hidden") << false;
        QTest::newRow("minimised") << true;
    }

    void codeRestsOutOfSight() {
        QFETCH(bool, minimised);
        const auto leave = [&] {
            if (minimised)
                m_window->showMinimized();
            this->leave(!minimised);
        };
        const auto comeBack = [&] {
            m_window->showNormal();
            this->comeBack();
        };
        openVault();
        browser()->item()->setClock([this] { return m_now; });
        selectField("alpha", "login.totp");
        type("gr");
        settle();
        QCOMPARE(value("login.totp"), Fake::code);
        QCOMPARE(browser()->item()->codeLeft(), 30);
        QCOMPARE(running().size(), 1); // its clock, which this test must be able to see
        leave();
        QVERIFY2(running().isEmpty(), qPrintable(running().join('|')));
        QCOMPARE(browser()->item()->codeLeft(), 0);
        QVERIFY(!anywhere(Fake::code));
        api().reply("GET /object/totp/alpha", {ApiReply::Ok, QJsonObject{{"data", "777888"}}, {}});
        m_now += 45'000;
        type("j"); // whatever makes it look again
        QTest::qWait(50);
        QCOMPARE(calls("/object/totp/alpha"), 1);
        QVERIFY2(running().isEmpty(), qPrintable(running().join('|')));
        api().hold = true;
        comeBack();
        QCOMPARE(calls("/object/totp/alpha"), 2);
        QCOMPARE(value("login.totp"), QString("…"));
        api().release();
        settle();
        QCOMPARE(value("login.totp"), QString("777888"));
        QCOMPARE(browser()->item()->codeLeft(), 15);
        // One that was on its way comes to nobody.
        api().hold = true;
        type("grgr");
        leave();
        api().release();
        settle();
        QVERIFY(!anywhere("777888"));
        QVERIFY2(running().isEmpty(), qPrintable(running().join('|')));
        comeBack();
        settle();
        QCOMPARE(value("login.totp"), QString("777888"));
    }

    // The same with the keyboard in its text.
    void codeTextRestsOutOfSight() {
        openVault();
        browser()->item()->setClock([this] { return m_now; });
        selectField("alpha", "login.totp");
        press(Qt::Key_Return);
        settle();
        QVERIFY(anywhere(Fake::code));
        leave(true);
        QVERIFY(!anywhere(Fake::code));
        QVERIFY2(running().filter("OpenItem").isEmpty(), qPrintable(running().join('|')));
        api().reply("GET /object/totp/alpha", {ApiReply::Ok, QJsonObject{{"data", "777888"}}, {}});
        m_now += 45'000;
        api().hold = true;
        comeBack();
        QCOMPARE(browser()->textKey(), QString("login.totp"));
        type("yy");
        QCOMPARE(clip(), QString("before"));
        QVERIFY(browser()->refused());
        api().release();
        settle();
        type("yy");
        QCOMPARE(clip(), QString("777888"));
    }

    // The lists after an unlock

    void rowsAssembleOneByOne() {
        m_settings->setEffects(true);
        openWindow();
        auto *vault = item("vault");
        vault->setProperty("pace", 100000); // so the test has the steps in hand
        unlock();
        QTRY_VERIFY(vault->property("assembling").toBool());
        const QStringList rows = browser()->items()->keys();
        QCOMPARE(rows.size(), 10);
        int before = 0;
        for (int step = 1; step <= 48; ++step) {
            vault->setProperty("step", step);
            int there = 0;
            while (there < rows.size() && opacity("item:" + rows[there]) == 1)
                ++there;
            for (int i = there; i < rows.size(); ++i)
                QCOMPARE(opacity("item:" + rows[i]), 0.0); // from the top, and none before its turn
            QVERIFY(there == before || there == before + 1);
            before = there;
            if (step == 3)
                QCOMPARE(opacity("place:trash"), 0.0);
        }
        QCOMPARE(before, 10);
        // The steps come by themselves, and end.
        vault->setProperty("step", 0);
        vault->setProperty("pace", 1);
        QTRY_VERIFY(!vault->property("assembling").toBool());
        for (const QString &row : {QString("item:vast"), QString("place:trash"), QString("field:notes")})
            QCOMPARE(opacity(row), 1.0);
        QTRY_COMPARE(part("item:vast", "name")->property("text").toString(), QString("Vast"));
        // Once for each unlock.
        type("gsj");
        settle();
        QVERIFY(!vault->property("assembling").toBool());
    }

    void keyEndsAssemblingAndDoesItsJob() {
        m_settings->setEffects(true);
        openWindow();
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

    // Held down, j moves too; Enter, held since the password, does nothing.
    void heldKeyEndsAssembling() {
        m_settings->setEffects(true);
        openWindow();
        item("vault")->setProperty("pace", 100000);
        unlock();
        QTRY_VERIFY(item("vault")->property("assembling").toBool());
        repeat(Qt::Key_Return, "\r");
        QVERIFY(item("vault")->property("assembling").toBool());
        repeat(Qt::Key_J, "j");
        QCOMPARE(browser()->itemRow(), 1);
        QVERIFY(!item("vault")->property("assembling").toBool());
        QCOMPARE(opacity("item:vast"), 1.0);
    }

    void clickEndsAssembling() {
        m_settings->setEffects(true);
        openWindow();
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
