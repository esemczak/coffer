#include <QAbstractItemModel>
#include <QInputMethodEvent>
#include <QSemaphore>

#include "editfixture.h"
#include "sealeddraft.h"

namespace {

// Holds up the making of keys for as long as it lives.
class Holding {
public:
    explicit Holding(SealedDraft *sealed) : m_pool(sealed->pool()) {
        m_pool->waitForDone();
        m_pool->setMaxThreadCount(1);
        m_pool->start([this] { m_go.acquire(); });
    }
    ~Holding() { release(); }
    void release() {
        m_go.release();
        m_pool->waitForDone();
    }

private:
    QThreadPool *const m_pool;
    QSemaphore m_go;
};

void collect(const QVariant &value, QStringList *texts, QObjectList *objects) {
    if (auto *object = value.value<QObject *>()) {
        *objects << object;
    } else if (value.metaType() == QMetaType::fromType<QJSValue>()) {
        const auto js = value.value<QJSValue>();
        if (js.isQObject())
            *objects << js.toQObject();
        else if (js.isObject())
            collect(js.toVariant(), texts, objects);
        else
            *texts << js.toString();
    } else if (value.metaType() == QMetaType::fromType<QStringList>()) {
        *texts << value.toStringList();
    } else if (value.metaType() == QMetaType::fromType<QVariantList>()) {
        for (const QVariant &one : value.toList())
            collect(one, texts, objects);
    } else if (value.metaType() == QMetaType::fromType<QVariantMap>()) {
        for (const QVariant &one : value.toMap())
            collect(one, texts, objects);
    } else if (value.canConvert<QString>()) {
        *texts << value.toString();
    }
}

} // namespace

// An unsaved draft over a lock, in the real window with real keys: it comes
// back whole, and until then nobody can read it.
class LockingTests : public EditFixture {
    Q_OBJECT

private:
    QHash<QString, QString> m_owners;
    QString m_owner; // of what readable() found
    VimField *field() {
        auto *found = qobject_cast<VimField *>(find(m_window->contentItem(), "formText"));
        static VimField none; // so a test fails, and goes on
        return found ? found : &none;
    }
    QString drawn(const QString &key) {
        const auto *rows = editor()->rows();
        return rows->index(rows->rowOf(key)).data(rows->roleNames().key("value")).toString();
    }
    void lock() {
        press(Qt::Key_L, Qt::ControlModifier);
        QCOMPARE(m_backend->session()->state(), Session::Locked);
        QVERIFY(!shown("vault") && !editor()->isOpen());
    }
    void enter(const QString &password) {
        QTRY_VERIFY(shown("masterPassword") && m_backend->session()->state() == Session::Locked);
        type(password);
        press(Qt::Key_Return);
        QTRY_VERIFY(m_backend->session()->state() != Session::Unlocking);
    }
    void unlockByKeys(const QString &password = "invented") {
        enter(password);
        QCOMPARE(m_backend->session()->state(), Session::Unlocked);
        QTRY_VERIFY(browser()->items()->rowCount() > 0 && !browser()->syncing());
        QTRY_VERIFY(browser()->sealed()->ready() && !browser()->sealed()->waiting());
        done();
    }
    bool isBack() { return editor()->isOpen() && editor()->dirty() && message().contains("unsaved changes are back"); }
    void newLogin(const QString &name) {
        select(vpn);
        type("o");
        answer("Login");
        put("name", name);
    }
    // The rows a list removed are deleted when the event loop is next reached.
    // After a key it has been; after a signal sent by a test it has not.
    void turn() {
        QCoreApplication::processEvents();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }
    // Everything that can be reached from the window and from what QML is given.
    QStringList everythingReadable() {
        QStringList texts;
        QObjectList all = everything();
        all << m_backend.get() << m_translator.get() << m_theme.get();
        QSet<QObject *> seen(all.begin(), all.end());
        for (qsizetype i = 0; i < all.size(); ++i) {
            QObjectList next = all[i]->children();
            if (auto *item = qobject_cast<QQuickItem *>(all[i]))
                for (auto *child : item->childItems())
                    next << child;
            const auto *meta = all[i]->metaObject();
            for (int p = 0; p < meta->propertyCount(); ++p) {
                const qsizetype before = texts.size();
                collect(meta->property(p).read(all[i]), &texts, &next);
                for (qsizetype t = before; t < texts.size(); ++t) // so a test that fails can say who has it
                    m_owners[texts[t]] = QString("%1 %2.%3").arg(meta->className(), all[i]->objectName(), meta->property(p).name());
            }
            for (const QByteArray &name : all[i]->dynamicPropertyNames())
                collect(all[i]->property(name), &texts, &next);
            if (auto *model = qobject_cast<QAbstractItemModel *>(all[i]))
                for (int row = 0; row < model->rowCount(); ++row)
                    for (const int role : model->roleNames().keys())
                        collect(model->index(row, 0).data(role), &texts, &next);
            for (auto *one : std::as_const(next)) {
                if (one && !seen.contains(one)) {
                    seen << one;
                    all << one;
                }
            }
        }
        return texts;
    }
    bool readable(const QString &text) {
        const QStringList all = everythingReadable();
        const auto found = std::find_if(all.begin(), all.end(), [&](const QString &one) { return one.contains(text, Qt::CaseInsensitive); });
        m_owner = found == all.end() ? QString() : m_owners.value(*found);
        return found != all.end();
    }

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

    // Or what is kept could be opened without the password.
    void noKeyWhileLocked() {
        openDemo();
        const auto hasKey = [this] {
            QByteArray text = "invented";
            return browser()->sealed()->seal(text);
        };
        QVERIFY(hasKey());
        browser()->sealed()->drop();
        lock();
        QVERIFY(!hasKey());
        enter("wrong");
        QTRY_VERIFY(browser()->sealed()->pool()->waitForDone(0));
        QVERIFY(!hasKey());
        unlockByKeys();
        edit(github);
        put("name", "Typed name");
        lock();
        QVERIFY(browser()->sealed()->waiting() && !hasKey());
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

    void lockDuringASave_data() {
        QTest::addColumn<bool>("isNew");
        QTest::addColumn<bool>("arrives");
        QTest::newRow("edit, arrived") << false << true;
        QTest::newRow("edit, not arrived") << false << false;
        QTest::newRow("new, arrived") << true << true;
        QTest::newRow("new, not arrived") << true << false;
    }

    void lockDuringASave() {
        QFETCH(bool, isNew);
        QFETCH(bool, arrives);
        openDemo();
        const auto items = namesOnServer("items").size();
        if (isNew) {
            newLogin("Brand new");
        } else {
            edit(github);
            put("name", "Brand new");
        }
        m_demo->setDelay(15);
        if (!arrives)
            server()->loseNextChange();
        type(":w");
        press(Qt::Key_Return);
        QVERIFY(editor()->saving());
        lock(); // at once: it waits for nothing
        QCOMPARE(text("keptNote"), QString("Unsaved changes are kept."));
        QTest::qWait(60);
        QVERIFY(!readable("Brand new"));
        m_demo->setDelay(1);
        unlockByKeys();
        QVERIFY2(isBack(), qPrintable(message()));
        QVERIFY(!editor()->saving());
        QVERIFY2(text("formProblem").contains("may or may not"), qPrintable(text("formProblem")));
        QCOMPARE(draft("name"), QString("Brand new"));
        const auto there = [&] { return namesOnServer("items").filter("Brand new").size(); };
        QTest::qWait(30);
        QCOMPARE(there(), arrives ? 1 : 0); // nothing was sent again by itself
        const QString revision = isNew ? QString() : onServer(github)["revisionDate"].toString();

        command(":w");
        if (isNew) {
            QVERIFY(shown("questionPanel"));
            QCOMPARE(there(), arrives ? 1 : 0); // it only looked
            answer(arrives ? "It is this one" : "Save it again");
        }
        QVERIFY2(!editor()->dirty() && !editor()->draft()->isNew(), qPrintable(text("formProblem")));
        QCOMPARE(there(), 1);
        QCOMPARE(namesOnServer("items").size(), items + (isNew ? 1 : 0));
        if (!isNew)
            QCOMPARE(onServer(github)["revisionDate"].toString() == revision, arrives);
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

    void lockClears() {
        openDemo();
        type("/");
        type("git");
        press(Qt::Key_Return);
        QCOMPARE(browser()->search(), QString("git"));
        const QString shownSecret = loginOnServer(github, "password");
        select(github);
        type("yp");
        QCOMPARE(clip(), shownSecret);
        QVERIFY(clipIsSecret());
        browser()->goTo(ListKeys::Details);
        type("gr");
        QVERIFY(readable(shownSecret));
        edit(github);
        reach("favorite");
        type("gr");
        put("name", "Marked-name");
        put("notes", "marked-notes");
        type("Gdgg"); // one line, whatever there was
        type("ccmarked-notes");
        press(Qt::Key_Return);
        type("marked-second");
        press(Qt::Key_Escape);
        put("login.password", "marked-pass");
        put("login.username", "marked-register");
        type("dd"); // into the register, and the history
        put("fields.0.value", "marked-hidden");
        put("fields.1.name", "marked-label");
        for (const char *text : {"marked-pass", "marked-name", "marked-notes", "GitHub", "git"})
            QVERIFY2(readable(text), text);
        type(":marked-command");
        lock();
        const QStringList marks{"marked", shownSecret, "GitHub", "Personal", "Recovery"};
        const auto nothing = [&](const char *when) {
            for (const QString &mark : marks)
                QVERIFY2(!readable(mark), qPrintable(when + (": " + mark) + " in " + m_owner));
            QVERIFY(!everythingReadable().contains("git"));
        };
        nothing("at once");
        QCOMPARE(clip(), QString()); // at once
        QCOMPARE(browser()->items()->rowCount() + browser()->places()->rowCount() + editor()->rows()->rowCount(), 0);
        QCOMPARE(browser()->search() + browser()->secretCopied() + log(), QString());
        QTest::qWait(40);
        nothing("later");
        QCOMPARE(text("keptNote"), QString("Unsaved changes are kept.")); // no name, no type
        QAccessible::setActive(true);
        QVERIFY(!inAccessibleText("marked"));
        QAccessible::setActive(false);
        QVERIFY(!browser()->sealed()->sealed().contains("marked"));

        unlockByKeys();
        QVERIFY(isBack());
        QCOMPARE(browser()->search(), QString());
        QCOMPARE(draft("notes"), QString("marked-notes\nmarked-second"));
        reach("login.username");
        type("p"); // the register is empty, and so is the history
        type("u");
        QCOMPARE(draft("login.username"), QString());
    }

    void sealedDraftIsUnreadable() {
        SealedDraft sealed;
        sealed.setWork(1024);
        const QByteArray plain = R"({"name":"marked-name","password":"marked-pass"})";
        QByteArray text = plain;
        text.detach();
        QVERIFY(!sealed.seal(text)); // no key
        QVERIFY(text.isEmpty() && !sealed.waiting());

        const auto unlock = [&](const QString &password) {
            sealed.makeKeys(password);
            QTRY_VERIFY(sealed.ready());
        };
        const auto seal = [&] {
            text = plain;
            QVERIFY(sealed.seal(text));
            QVERIFY(text.isEmpty() && sealed.waiting());
        };
        unlock("invented");
        seal();
        const QByteArray first = sealed.sealed();
        QVERIFY(!first.contains("marked") && !first.contains("name"));
        QVERIFY(!first.contains("invented"));
        QVERIFY(first.size() >= plain.size() + 16 + 12 + 16);
        seal(); // never the same twice: another nonce
        QVERIFY(sealed.sealed() != first);
        QCOMPARE(sealed.sealed().first(16), first.first(16));
        QVERIFY(sealed.sealed().sliced(16, 12) != first.sliced(16, 12));

        sealed.dropKeys();
        text = plain;
        QVERIFY(!sealed.seal(text)); // the key is gone
        QVERIFY(text.isEmpty());
        sealed.setSealed(first);
        QVERIFY(!sealed.open()); // nor can it be opened without one
        QVERIFY(!sealed.waiting());

        sealed.setSealed(first);
        unlock("invented");
        QCOMPARE(sealed.open(), plain);
        QVERIFY(!sealed.waiting() && !sealed.open());
        seal(); // each unlock has its own salt
        QVERIFY(sealed.sealed().first(16) != first.first(16));

        for (const char *wrong : {"Invented", "invented ", "x"}) {
            sealed.setSealed(first);
            unlock(wrong);
            QVERIFY2(!sealed.open(), wrong);
        }
        for (qsizetype at = 0; at < first.size(); at += at < 48 ? 1 : 7) {
            QByteArray changed = first;
            changed[at] = char(changed[at] ^ 1);
            sealed.setSealed(changed);
            unlock("invented");
            QVERIFY2(!sealed.open(), qPrintable(QString::number(at)));
        }
        for (const QByteArray &cut : {first.first(first.size() - 1), first.first(44), first.first(10), first + 'x'}) {
            sealed.setSealed(cut);
            unlock("invented");
            QVERIFY(!sealed.open());
        }
    }

    // Against what others make of the same password, salt and nonce.
    void encryptionIsTheStandardOne() {
        SealedDraft sealed;
        sealed.setWork(1024);
        // Node: scryptSync with N 1024, r 8, p 1, and createCipheriv("aes-256-gcm").
        sealed.setSealed(QByteArray::fromHex("07070707070707070707070707070707090909090909090909090909dae139ef58e7f809af492293d7d4d9bf4a4c93c8787691e415e623f56d"));
        sealed.makeKeys(QString::fromUtf8("zażółć"));
        QTRY_VERIFY(sealed.ready());
        QCOMPARE(sealed.open(), QByteArray("invented text"));
    }

    void wrongPasswordKeepsIt() {
        openDemo();
        edit(github);
        put("name", "Typed name");
        lock();
        for (int i = 0; i < 2; ++i) {
            enter("wrong");
            QCOMPARE(m_backend->session()->state(), Session::Locked);
            QCOMPARE(text("unlockMessage"), QString("Wrong master password."));
            QCOMPARE(text("keptNote"), QString("Unsaved changes are kept."));
            QTRY_VERIFY(browser()->sealed()->ready());
            QTest::qWait(20);
            QVERIFY(!editor()->isOpen() && !readable("Typed name"));
        }
        unlockByKeys();
        QVERIFY(isBack());
        QCOMPARE(draft("name"), QString("Typed name"));
    }

    // The account's master password was changed.
    void anotherPasswordCannotOpenIt() {
        openDemo();
        edit(github);
        put("name", "Typed name");
        lock();
        unlockByKeys("changed since");
        QVERIFY(!editor()->isOpen() && !browser()->sealed()->waiting());
        QVERIFY2(message().contains("could not be brought back"), qPrintable(message()));
        QVERIFY(browser()->refused());
        QVERIFY(browser()->problem().contains("could not be brought back")); // also after the next key
        QVERIFY(browser()->idle());
        lock();
        QVERIFY(!shown("keptNote"));
    }

    void anotherAccountGetsNothing() {
        openDemo();
        edit(github);
        put("name", "Typed name");
        lock();
        click("logOut");
        QVERIFY(shown("logOutLoses"));
        click("reallyLogOut");
        QTRY_COMPARE(m_backend->session()->state(), Session::LoggedOut);
        QVERIFY(!browser()->sealed()->waiting());
        m_backend->session()->logIn({}, "b@example.com", "invented", {});
        QTRY_VERIFY(!m_backend->session()->codeAsked().isEmpty());
        m_backend->session()->sendCode("123456");
        QTRY_COMPARE(m_backend->session()->state(), Session::Unlocked);
        QTRY_VERIFY(browser()->items()->rowCount() > 0 && !browser()->syncing() && browser()->sealed()->ready());
        done();
        QVERIFY(!editor()->isOpen() && !readable("Typed name"));
        QVERIFY(!message().contains("unsaved") && browser()->problem().isEmpty());

        // The unlock right after a login makes a key too.
        edit(github);
        put("name", "Typed later");
        lock();
        QCOMPARE(text("keptNote"), QString("Unsaved changes are kept."));
        unlockByKeys();
        QVERIFY(isBack());
        QCOMPARE(draft("name"), QString("Typed later"));
    }

    void lockBeforeTheKeyIsReady() {
        openDemo();
        lock();
        {
            Holding holding(browser()->sealed());
            enter("invented");
            QTRY_VERIFY(browser()->items()->rowCount() > 0 && !browser()->syncing());
            edit(github);
            put("name", "Typed name");
            lock();
            QVERIFY(!browser()->sealed()->waiting());
            QVERIFY(shown("keptNote"));
            QCOMPARE(text("keptNote"), QString("Unsaved changes were lost."));
            QVERIFY(!readable("Typed name"));
        }
        QTest::qWait(20);
        QVERIFY(!browser()->sealed()->waiting());
        unlockByKeys();
        QVERIFY(!editor()->isOpen());
        lock(); // it was said
        QVERIFY(!shown("keptNote"));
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

    void closingWhileLockedAsks() {
        openDemo();
        for (const int width : {1420, 360}) {
            m_window->resize(width, 460);
            edit(github);
            put("name", "Typed name");
            m_window->close(); // open, it asks as ever
            QTRY_VERIFY(shown("choicePanel"));
            press(Qt::Key_Escape);
            lock();
            m_window->close();
            QVERIFY(m_window->isVisible());
            QTRY_VERIFY(shown("gateQuestion"));
            QVERIFY(item("gateQuestion")->hasActiveFocus());
            const QString asked = browser()->questions()->text();
            QVERIFY2(asked.contains("lost"), qPrintable(asked));
            for (const char *telling : {"GitHub", "Typed", "login"})
                QVERIFY(!(asked + browser()->questions()->options().join(' ')).contains(telling, Qt::CaseInsensitive));
            checkInside(QString("the question at %1").arg(width));
            press(Qt::Key_Return); // where the cursor starts is harmless
            QVERIFY(m_window->isVisible() && !shown("gateQuestion"));
            unlockByKeys(); // the keyboard is back in the field
            QVERIFY(isBack());
            command(":q!");
        }
        edit(github);
        put("name", "Typed name");
        lock();
        m_window->close();
        QTRY_VERIFY(shown("gateQuestion"));
        QSignalSpy finished(m_backend.get(), &Backend::finished);
        type("k");
        press(Qt::Key_Return);
        QVERIFY(!m_window->isVisible());
        QVERIFY(!browser()->sealed()->waiting());
        QTRY_COMPARE(finished.size(), 1);
    }

    // Before the form is back there is something to lose too.
    void closingWhileItComesBackAsks() {
        openDemo();
        edit(github);
        put("name", "Typed name");
        lock();
        Holding holding(browser()->sealed());
        enter("invented");
        QTRY_VERIFY(browser()->items()->rowCount() > 0 && !browser()->syncing());
        m_window->close();
        QVERIFY(m_window->isVisible() && shown("questionPanel"));
        holding.release();
        QTRY_VERIFY(isBack());
        QVERIFY(!shown("questionPanel")); // that is no longer so
        m_window->close();
        QTRY_VERIFY(shown("choicePanel"));
    }

    void closingWithNothingKept() {
        openDemo();
        lock();
        m_window->close();
        QVERIFY(!m_window->isVisible());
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

    void failedLogOutKeepsIt() {
        serve(Fake::items());
        openVault();
        select("alpha");
        type("i");
        settle();
        put("name", "Typed name");
        lock();
        settle();
        click("logOut");
        click("reallyLogOut");
        m_engine->endLogin(false, "no");
        QTRY_COMPARE(m_backend->session()->state(), Session::Locked);
        QCOMPARE(text("keptNote"), QString("Unsaved changes are kept."));
        unlock();
        QTRY_VERIFY(editor()->isOpen());
        QCOMPARE(draft("name"), QString("Typed name"));
    }

    // `bw` ended, and with it what was kept: that is said.
    void brokenBwDropsIt() {
        openDemo();
        edit(github);
        put("name", "Typed name");
        emit m_demo->died();
        QCOMPARE(m_backend->session()->state(), Session::Broken);
        QVERIFY(!browser()->sealed()->waiting());
        turn();
        QVERIFY2(!readable("Typed name"), qPrintable(m_owner));
        click("tryAgain");
        QTRY_COMPARE(m_backend->session()->state(), Session::Locked);
        QTRY_COMPARE(text("keptNote"), QString("Unsaved changes were lost."));
        unlockByKeys();
        QVERIFY(!editor()->isOpen());
    }

    // It never was another's business, on screens of any width.
    void theNoteFits() {
        openDemo();
        edit(github);
        put("name", "Typed name");
        lock();
        for (const int width : widths) {
            m_window->resize(width, 460);
            checkInside(QString("locked at %1").arg(width));
            QVERIFY(shown("keptNote"));
        }
    }
};

static const bool offscreen = qputenv("QT_QPA_PLATFORM", "offscreen");

QTEST_MAIN(LockingTests)
#include "tst_locking.moc"
