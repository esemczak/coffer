#include <QGuiApplication>

#include "bwengine.h"
#include "draft.h"
#include "elsewhere.h"
#include "session.h"
#include "vault.h"
#include "vaultchanges.h"

using Changes = VaultChanges;

// The session and the vault over the real `bw` and a server: what the app has
// saved is looked at on another device. Run by tests/live/run-local. All
// invented. The tests share one login, and each makes the items it needs.
class TestLive : public QObject {
    Q_OBJECT

    BwEngine m_bw{Elsewhere::dataFolder()};
    Session m_session{&m_bw};
    Vault m_vault{m_bw.api()};
    Changes *const m_changes = m_vault.changes();

    const QString first = Elsewhere::secret("invented-first-password"),
                  second = Elsewhere::secret("invented-second-password"),
                  hidden = Elsewhere::secret("invented hidden value"), notes = Elsewhere::secret("invented notes\n\tof two lines  \n"),
                  oneLine = Elsewhere::secret("invented notes in one line"), // JSON writes the others' line breaks as \n
                  seed = Elsewhere::secret("INVENTEDSEED2345"), passkeyKey = Elsewhere::secret("aW52ZW50ZWQta2V5"),
                  number = Elsewhere::secret("4111111111111111");
    const QString oddName = QString::fromUtf8("  Sklep ąę 🐿  ");

    bool sync() {
        std::optional<bool> worked;
        m_vault.sync([&](bool ok) { worked = ok; });
        return QTest::qWaitFor([&] { return worked.has_value(); }, 60000) && *worked;
    }

    // Does something to the vault and waits for what came of it.
    template <typename Do> Changes::Outcome result(Do &&start) {
        auto outcome = std::make_shared<std::optional<Changes::Outcome>>();
        start([outcome](const Changes::Outcome &got) { *outcome = got; });
        if (!QTest::qWaitFor([&] { return outcome->has_value(); }, 90000)) {
            QTest::qFail("no answer", __FILE__, __LINE__);
            return {};
        }
        if ((*outcome)->result != Changes::Saved)
            qInfo().noquote() << "said:" << (*outcome)->message.left(150);
        return **outcome;
    }
    Changes::Outcome save(Draft *draft) { return result([&](auto done) { m_changes->save(draft, done); }); }
    std::unique_ptr<Draft> edit(const QString &id) {
        std::unique_ptr<Draft> draft;
        bool done = false;
        m_changes->startEdit(id, [&](std::unique_ptr<Draft> got, const QString &message) {
            draft = std::move(got);
            done = true;
            if (!draft)
                qWarning().noquote() << "no draft:" << message;
        });
        (void)QTest::qWaitFor([&] { return done; }, 60000);
        // So a test fails instead of crashing.
        return draft ? std::move(draft) : std::unique_ptr<Draft>(Draft::create(Item::Login, {}));
    }
    QString newLogin(const QString &name, const QString &folder = {}) {
        const std::unique_ptr<Draft> draft(Draft::create(Item::Login, folder));
        const bool set = draft->set("name", name) && draft->set("login.username", "jo")
                         && draft->set("login.password", first) && draft->set("notes", notes)
                         && draft->addRow("login.uris") && draft->set("login.uris.0.uri", "https://shop.example")
                         && draft->addRow("fields") && draft->set("fields.0.name", "pin")
                         && draft->set("fields.0.value", hidden) && draft->set("fields.0.type", 1);
        return set ? save(draft.get()).id : QString();
    }
    QString newFolder(const QString &name) {
        return result([&](auto done) { m_changes->createFolder(name, done); }).id;
    }
    // Without what a save changes by itself, and these.
    static QJsonObject without(QJsonObject json, const QStringList &keys = {}) {
        for (const QString &key : keys + QStringList{"revisionDate"})
            json.remove(key);
        return json;
    }

private slots:
    void initTestCase() {
        connect(&m_session, &Session::aboutToLock, &m_vault, &Vault::clear);
        m_session.begin();
        QTRY_COMPARE_WITH_TIMEOUT(m_session.state(), Session::LoggedOut, 40000);
        m_session.logIn(Elsewhere::server, Elsewhere::email, Elsewhere::password, {});
        QTRY_VERIFY2_WITH_TIMEOUT(m_session.state() == Session::Unlocked, qPrintable(m_session.message()), 60000);
        QVERIFY(sync());
    }

    void editingIsOffAtFirst() {
        QCOMPARE(result([&](auto done) { m_changes->createFolder("No", done); }).result, Changes::Refused);
        m_changes->setEditingEnabled(true);
        QVERIFY(!Elsewhere::folders().contains("No"));
    }

    void noPortIsOpen() { Elsewhere::checkPorts(); }

    void aNewItemArrivesAsTyped() {
        const QString folder = newFolder(QString::fromUtf8("Zakupy/Żółte sklepy"));
        QVERIFY(!folder.isEmpty());
        const QString id = newLogin(oddName, folder);
        QVERIFY(!id.isEmpty());
        const QJsonObject there = Elsewhere::item(id);
        QCOMPARE(there["name"].toString(), oddName);
        QCOMPARE(there["notes"].toString(), notes);
        QCOMPARE(there["folderId"].toString(), folder);
        QCOMPARE(there["login"]["username"].toString(), "jo");
        QCOMPARE(there["login"]["password"].toString(), first);
        QCOMPARE(there["login"]["uris"][0]["uri"].toString(), "https://shop.example");
        QCOMPARE(there["fields"][0]["name"].toString(), "pin");
        QCOMPARE(there["fields"][0]["value"].toString(), hidden);
        QCOMPARE(there["fields"][0]["type"].toInt(), 1);
    }

    // One draft is saved twice at once: the second goes by the first one's answer.
    void savesInARow() {
        const QString id = newLogin("In a row");
        const auto draft = edit(id);
        QVERIFY(draft->set("login.password", second));
        QCOMPARE(save(draft.get()).result, Changes::Saved);
        QVERIFY(draft->set("notes", "changed"));
        QCOMPARE(save(draft.get()).result, Changes::Saved);
        QVERIFY(!draft->dirty());
        const QJsonObject there = Elsewhere::item(id);
        QCOMPARE(there["login"]["password"].toString(), second);
        QCOMPARE(there["notes"].toString(), "changed");
        QCOMPARE(there["passwordHistory"].toArray().size(), 1);
        QCOMPARE(there["passwordHistory"][0]["password"].toString(), first);
    }

    void everyType_data() {
        QTest::addColumn<int>("type");
        QTest::addColumn<QString>("path");
        QTest::addColumn<QString>("value");
        QTest::newRow("login") << 1 << "login.password" << first;
        QTest::newRow("secure note") << 2 << "notes" << oneLine;
        QTest::newRow("card") << 3 << "card.number" << number;
        QTest::newRow("identity") << 4 << "identity.lastName" << "Example";
        // Made elsewhere, as the app can't. Its contents can't be edited.
        QTest::newRow("SSH key") << 5 << "" << "";
    }
    // Create, edit, move, favourite, trash, restore, delete for ever.
    void everyType() {
        QFETCH(const int, type);
        QFETCH(const QString, path);
        QFETCH(const QString, value);
        const QString name = QString("Type %1").arg(type), folder = newFolder("Of " + name);
        const auto at = [&](const QJsonObject &item) {
            const QStringList keys = path.split('.');
            return (keys.size() == 1 ? item[keys[0]] : item[keys[0]][keys[1]]).toString();
        };
        QString id;
        if (type == Item::SshKey) {
            const QJsonObject key{{"privateKey", hidden}, {"publicKey", "public"}, {"keyFingerprint", "print"}};
            id = Elsewhere::make(type, name, {{"sshKey", key}})["id"].toString();
            QVERIFY(sync());
        } else {
            const std::unique_ptr<Draft> made(Draft::create(type, {}));
            QVERIFY(made->set("name", name) && made->set(path, value));
            id = save(made.get()).id;
            QCOMPARE(at(Elsewhere::item(id)), value);
            const auto draft = edit(id);
            QVERIFY(draft->set("name", name + " edited"));
            QCOMPARE(save(draft.get()).result, Changes::Saved);
        }
        QVERIFY(!id.isEmpty());
        const QJsonObject before = Elsewhere::item(id);
        QCOMPARE(before["type"].toInt(), type);
        QCOMPARE(before["name"].toString(), type == Item::SshKey ? name : name + " edited");

        QCOMPARE(result([&](auto done) { m_changes->moveToFolder(id, folder, done); }).result, Changes::Saved);
        QCOMPARE(result([&](auto done) { m_changes->setFavourite(id, true, done); }).result, Changes::Saved);
        QJsonObject there = Elsewhere::item(id);
        QCOMPARE(there["folderId"].toString(), folder);
        QCOMPARE(there["favorite"].toBool(), true);
        QCOMPARE(without(there, {"folderId", "favorite"}), without(before, {"folderId", "favorite"}));

        QCOMPARE(result([&](auto done) { m_changes->deleteForever(id, done); }).result, Changes::Refused);
        QCOMPARE(result([&](auto done) { m_changes->trash(id, done); }).result, Changes::Saved);
        QVERIFY(m_vault.item(id) && m_vault.item(id)->trashed());
        QVERIFY(!Elsewhere::item(id)["deletedDate"].toString().isEmpty());
        QCOMPARE(result([&](auto done) { m_changes->restore(id, done); }).result, Changes::Saved);
        // At once after it, which goes by the new revision.
        QCOMPARE(result([&](auto done) { m_changes->setFavourite(id, false, done); }).result, Changes::Saved);
        there["favorite"] = false;
        QCOMPARE(without(Elsewhere::item(id)), without(there));

        QCOMPARE(result([&](auto done) { m_changes->trash(id, done); }).result, Changes::Saved);
        QCOMPARE(result([&](auto done) { m_changes->deleteForever(id, done); }).result, Changes::Saved);
        QVERIFY(!m_vault.item(id));
        QVERIFY(Elsewhere::item(id).isEmpty());
    }

    // `httpAuthenticationEnabled` is a field the app doesn't know at all.
    void whatIsNotShownSurvivesAnEdit() {
        const QJsonObject passkey{{"credentialId", "6d1c1f8e-2f1c-4a4e-9d2e-0a1b2c3d4e5f"}, {"keyType", "public-key"},
                                  {"keyAlgorithm", "ECDSA"}, {"keyCurve", "P-256"}, {"keyValue", passkeyKey},
                                  {"rpId", "shop.example"}, {"userHandle", "aW52ZW50ZWQ"}, {"userName", "jo"},
                                  {"counter", "0"}, {"rpName", "Shop"}, {"userDisplayName", "Jo"},
                                  {"discoverable", "true"}, {"creationDate", "2026-01-02T03:04:05.000Z"}};
        const QJsonObject login{{"username", "jo"}, {"password", first}, {"totp", seed},
                                {"httpAuthenticationEnabled", true}, {"fido2Credentials", QJsonArray{passkey}},
                                {"uris", QJsonArray{QJsonObject{{"uri", "https://shop.example"}, {"match", 3}}}}};
        const QString id = Elsewhere::make(Item::Login, "With a passkey", {{"login", login}})["id"].toString();
        QVERIFY(Elsewhere::changeLogin(id, "password", second)); // for a password history
        const QJsonObject before = Elsewhere::item(id);
        QCOMPARE(before["login"]["httpAuthenticationEnabled"].toBool(), true);
        QCOMPARE(before["login"]["fido2Credentials"][0]["keyValue"].toString(), passkeyKey);
        QCOMPARE(before["passwordHistory"].toArray().size(), 1);

        QVERIFY(sync());
        const auto draft = edit(id);
        QVERIFY(draft->set("notes", "edited"));
        QCOMPARE(save(draft.get()).result, Changes::Saved);
        const QJsonObject after = Elsewhere::item(id);
        QCOMPARE(after["notes"].toString(), "edited");
        QCOMPARE(without(after, {"notes"}), without(before, {"notes"}));
    }

    void aConflictInOtherFieldsNeedsNoQuestion() {
        const QString id = newLogin("Merged");
        const auto draft = edit(id);
        QVERIFY(Elsewhere::changeLogin(id, "username", "theirs"));
        QVERIFY(draft->set("notes", "mine"));
        const auto outcome = save(draft.get());
        QCOMPARE(outcome.result, Changes::Conflict);
        QVERIFY(outcome.comparison);
        QVERIFY(outcome.comparison->differences().isEmpty());
        QCOMPARE(Elsewhere::item(id)["notes"].toString(), notes); // nothing was written over
        QVERIFY(draft->rebase(*outcome.comparison, {}));
        QCOMPARE(save(draft.get()).result, Changes::Saved);
        const QJsonObject there = Elsewhere::item(id);
        QCOMPARE(there["login"]["username"].toString(), "theirs");
        QCOMPARE(there["notes"].toString(), "mine");
    }

    void aConflictInOneFieldAsks() {
        const QString id = newLogin("Asked about");
        const auto draft = edit(id);
        QVERIFY(Elsewhere::changeLogin(id, "username", "theirs"));
        QVERIFY(draft->set("login.username", "mine"));
        const auto outcome = save(draft.get());
        QCOMPARE(outcome.result, Changes::Conflict);
        QVERIFY(outcome.comparison);
        QCOMPARE(outcome.comparison->differences().size(), 1);
        QCOMPARE(outcome.comparison->differences().constFirst().theirs, "theirs");
        QCOMPARE(Elsewhere::login(id)["username"].toString(), "theirs");
        QVERIFY(draft->rebase(*outcome.comparison, {"login.username"}));
        QCOMPARE(save(draft.get()).result, Changes::Saved);
        QCOMPARE(Elsewhere::login(id)["username"].toString(), "mine");
    }

    // `bw` knows the newer version already, and only the vault's list is behind.
    // Then nothing but the `revisionDate` that is sent shows that the edit is of
    // the older one: without it `bw` takes its own.
    void theRevisionThatIsSentDecides() {
        const QString id = newLogin("Behind");
        const auto draft = edit(id);
        QVERIFY(Elsewhere::changeLogin(id, "username", "theirs"));
        std::optional<ApiReply::Kind> synced;
        m_bw.api()->call("POST", "/sync", std::nullopt, [&](const ApiReply &reply) { synced = reply.kind; });
        QTRY_VERIFY_WITH_TIMEOUT(synced.has_value(), 60000);
        QCOMPARE(*synced, ApiReply::Ok);
        QCOMPARE(m_vault.item(id)->json()["login"]["username"].toString(), "jo");
        QVERIFY(draft->set("notes", "mine"));
        QCOMPARE(save(draft.get()).result, Changes::Conflict);
        const QJsonObject there = Elsewhere::item(id);
        QCOMPARE(there["login"]["username"].toString(), "theirs");
        QCOMPARE(there["notes"].toString(), notes);
    }

    void tooLongIsRefused() {
        const QString id = newLogin("Too long");
        const auto draft = edit(id);
        QVERIFY(draft->set("notes", QString(12000, 'x')));
        QCOMPARE(save(draft.get()).result, Changes::Refused);
        QVERIFY(draft->dirty());
        QCOMPARE(Elsewhere::item(id)["notes"].toString(), notes);
        // For a folder's name the server decides, but the answer is clear.
        const auto made = result([&](auto done) { m_changes->createFolder(QString(3000, 'x'), done); });
        QVERIFY(made.result == Changes::Refused || made.result == Changes::Saved);
        const QString folder = newFolder("Short");
        QCOMPARE(result([&](auto done) { m_changes->renameFolder(folder, QString(3000, 'x'), done); }).result,
                 Changes::Refused);
        QVERIFY(Elsewhere::folders().contains("Short"));
    }

    void aFolderTakesItsSubfoldersAlong() {
        const QString work = newFolder("Work"), inside = newFolder(QString::fromUtf8("Work/Żółte serwery"));
        const QString id = newLogin("In a folder", work);
        QVERIFY(Elsewhere::folders().contains(QString::fromUtf8("Work/Żółte serwery")));
        QCOMPARE(result([&](auto done) { m_changes->renameFolder(work, "Job", done); }).result, Changes::Saved);
        QStringList there = Elsewhere::folders();
        QVERIFY(there.contains("Job"));
        QVERIFY(there.contains(QString::fromUtf8("Job/Żółte serwery")));
        QCOMPARE(there.filter("Work"), QStringList());

        QCOMPARE(result([&](auto done) { m_changes->deleteFolder(work, done); }).result, Changes::Saved);
        there = Elsewhere::folders();
        QVERIFY(!there.contains("Job"));
        QVERIFY(there.contains(QString::fromUtf8("Job/Żółte serwery")));
        const QJsonObject item = Elsewhere::item(id);
        QCOMPARE(item["id"].toString(), id);
        QVERIFY(item["folderId"].isNull() || item["folderId"].isUndefined());
        QVERIFY(m_vault.item(id)->folderId().isEmpty());
    }

    // What `bw` lists for an archived item, and that the app shows it under
    // Archive only, then in the trash.
    void anArchivedItem() {
        const QString id = newLogin("Archived");
        const auto listed = [&](const QString &query) {
            for (const QJsonValue &item : Elsewhere::bw("GET", "/list/object/items" + query)["data"]["data"].toArray())
                if (item["id"] == id)
                    return true;
            return false;
        };
        const auto lists = [&] { // in the order in which the vault asks for them
            return QList<bool>{listed(""), listed("?archived"), listed("?trash"), listed("?trash&archived")};
        };
        const auto shown = [&](Filter::Place place) {
            m_vault.setFilter({place});
            return m_vault.items()->keys().contains(id);
        };
        const auto places = [&] { return QList<bool>{shown(Filter::All), shown(Filter::Archive), shown(Filter::Trash)}; };

        QVERIFY(Elsewhere::sync());
        QCOMPARE(lists(), QList<bool>({true, false, false, false}));
        QVERIFY(!m_vault.sidebar()->keys().contains("archive"));
        QCOMPARE(places(), QList<bool>({true, false, false}));

        QVERIFY(Elsewhere::bw("POST", "/archive/item/" + id)["ok"].toBool());
        QCOMPARE(lists(), QList<bool>({false, true, false, false}));
        QVERIFY(sync());
        QVERIFY(m_vault.item(id) && m_vault.item(id)->archived());
        QVERIFY(m_vault.sidebar()->keys().contains("archive"));
        QCOMPARE(places(), QList<bool>({false, true, false}));
        QVERIFY(!m_changes->refusal(Changes::Edit, id).isEmpty());

        QVERIFY(Elsewhere::bw("DELETE", "/object/item/" + id)["ok"].toBool());
        QCOMPARE(lists(), QList<bool>({false, false, false, true}));
        QVERIFY(sync());
        QVERIFY(!m_vault.sidebar()->keys().contains("archive"));
        QCOMPARE(places(), QList<bool>({false, false, true}));
        m_vault.setFilter({});
    }

    void theServerIsAway() {
        const QString id = newLogin("Kept");
        const auto draft = edit(id);
        QVERIFY(draft->set("notes", "written while away"));
        Elsewhere::stopServer();
        const auto outcome = save(draft.get());
        Elsewhere::startServer();
        QVERIFY(outcome.result != Changes::Saved);
        QVERIFY(!outcome.message.isEmpty());
        QVERIFY(draft->dirty());
        QVERIFY(sync());
        QCOMPARE(save(draft.get()).result, Changes::Saved);
        QCOMPARE(Elsewhere::item(id)["notes"].toString(), "written while away");
    }

    void onlyTheMasterPasswordOpens() {
        const auto check = [&](const QString &password) {
            std::optional<Session::Check> answer;
            m_session.checkPassword(password, [&](Session::Check got) { answer = got; });
            (void)QTest::qWaitFor([&] { return answer.has_value(); }, 30000);
            return answer.value_or(Session::NoAnswer);
        };
        QCOMPARE(check("not the password"), Session::Wrong);
        QCOMPARE(check(Elsewhere::password), Session::Right);
        QCOMPARE(m_session.state(), Session::Unlocked);

        const qsizetype items = m_vault.items()->rowCount();
        QVERIFY(items > 0);
        m_session.lock();
        QCOMPARE(m_session.state(), Session::Locked);
        QCOMPARE(m_vault.items()->rowCount(), 0);
        QTRY_VERIFY_WITH_TIMEOUT(!m_session.exposed(), 10000);
        m_session.unlock("not the password");
        QTRY_COMPARE_WITH_TIMEOUT(m_session.state(), Session::Locked, 30000);
        QVERIFY(!m_session.message().isEmpty());
        m_session.unlock(Elsewhere::password);
        QTRY_COMPARE_WITH_TIMEOUT(m_session.state(), Session::Unlocked, 30000);
        QVERIFY(sync());
        QCOMPARE(m_vault.items()->rowCount(), items);
    }

    // A draft kept over a lock is bound to what `bw` says here.
    void saysWhoseVaultWasUnlocked() {
        m_session.lock();
        QTRY_VERIFY_WITH_TIMEOUT(!m_session.exposed(), 10000);
        std::optional<ApiReply> reply;
        const auto ask = connect(&m_session, &Session::stateChanged, this, [&] {
            if (m_session.state() == Session::Unlocked)
                m_bw.api()->call("GET", "/status", std::nullopt, [&](const ApiReply &got) { reply = got; });
        });
        m_session.unlock(Elsewhere::password);
        QTRY_VERIFY_WITH_TIMEOUT(reply.has_value(), 30000);
        disconnect(ask);
        const char *lost = "`bw` answers GET /status differently now, so unsaved changes no longer come back after a lock: "
                           "see Session::accountIn(). Wrong is: ";
        const auto wrong = [lost](const char *what) { return QByteArray(lost) + what; };
        QVERIFY2(reply->kind == ApiReply::Ok, wrong("the answer as a whole"));
        const QJsonObject about = reply->data["template"].toObject();
        QVERIFY2(!about.isEmpty(), wrong("data.template"));
        QVERIFY2(!about["userId"].toString().isEmpty(), wrong("userId"));
        QVERIFY2(about.contains("serverUrl") && (about["serverUrl"].isString() || about["serverUrl"].isNull()), wrong("serverUrl"));
        QVERIFY2(about["status"] == "unlocked", wrong("status"));
        QVERIFY2(!Session::accountIn(*reply).isEmpty(), wrong("something else that Coffer looks at"));
        QTRY_COMPARE(m_session.account(), Session::accountIn(*reply));
        QVERIFY(sync());
    }

    void noSecretIsInAFile() { Elsewhere::checkLeaks(); }

    // What `bw` does once the server refuses its login: Coffer goes by its
    // status, and by what POST /unlock and `bw serve` do without an account.
    void aRevokedLoginIsNoticed() {
        const auto draft = edit(newLogin("Before the end"));
        QVERIFY(draft->set("notes", "written after it"));
        QVERIFY(!m_vault.loginEnded());
        Elsewhere::revokeLogin();
        const auto outcome = save(draft.get());
        QCOMPARE(outcome.result, Changes::Refused);
        QVERIFY(m_vault.loginEnded());
        QCOMPARE(outcome.message, m_vault.loginNote());
        QVERIFY(draft->dirty());
        QVERIFY(!sync());
        QVERIFY(m_vault.loginEnded());
        std::optional<ApiReply> reply;
        m_bw.api()->call("POST", "/unlock", QJsonObject{{"password", Elsewhere::password}},
                         [&](const ApiReply &got) { reply = got; });
        QTRY_VERIFY_WITH_TIMEOUT(reply.has_value(), 30000);
        QCOMPARE(reply->message, "No active account found");

        m_session.lock();
        QTRY_COMPARE_WITH_TIMEOUT(m_session.state(), Session::LoggedOut, 30000);
        QVERIFY2(m_session.message().contains("login has ended"), qPrintable(m_session.message()));
        m_session.logIn(Elsewhere::server, Elsewhere::email, Elsewhere::password, {});
        QTRY_VERIFY2_WITH_TIMEOUT(m_session.state() == Session::Unlocked, qPrintable(m_session.message()), 60000);
        QVERIFY(sync());
        QVERIFY(!m_vault.loginEnded());
    }

    void loggingOutDeletesTheData() {
        m_session.lock();
        QTRY_VERIFY_WITH_TIMEOUT(!m_session.exposed(), 10000);
        Elsewhere::checkLeaks();
        const auto ours = [] { return Elsewhere::filesWith(Elsewhere::email).filter("/coffer-data/"); };
        QVERIFY(!ours().isEmpty());
        m_session.logOut();
        QTRY_COMPARE_WITH_TIMEOUT(m_session.state(), Session::LoggedOut, 30000);
        QCOMPARE(ours(), QStringList());
    }

    void quitEndsBw() {
        bool ended = false;
        m_session.quit([&] { ended = true; });
        QTRY_VERIFY_WITH_TIMEOUT(ended, 10000);
        QCOMPARE(Elsewhere::programs(), 1);
    }
};

QTEST_MAIN(TestLive)
#include "tst_live.moc"
