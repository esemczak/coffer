#include <QJsonArray>
#include <QPointer>
#include <QtTest>

#include <memory>

#include <sys/prctl.h>

#include "backend.h"
#include "demoengine.h"
#include "fakeapi.h"
#include "fakeengine.h"
#include "locksignals.h"
#include "vault.h"
#include "vaultchanges.h"

namespace {

using Changes = VaultChanges;
using Outcome = Changes::Outcome;

const QList<QByteArray> lists{"/list/object/items", "/list/object/items?archived", "/list/object/items?trash",
                              "/list/object/items?trash&archived", "/list/object/folders"};
const QString first = "2026-05-01T10:00:00.000Z", second = "2026-05-02T10:00:00.000Z", third = "2026-05-03T10:00:00.000Z";
const char *const outOfDate = "The client copy of this cipher is out of date. Resync the client and try again.";

// All invented.
QJsonObject with(QJsonObject json, const QJsonObject &more) {
    for (auto it = more.begin(); it != more.end(); ++it)
        json[it.key()] = it.value();
    return json;
}

QJsonObject login(const QString &id, const QString &name, const QJsonObject &more = {}) {
    return with({{"object", "item"}, {"id", id}, {"type", 1}, {"name", name}, {"revisionDate", first}, {"folderId", {}},
                 {"favorite", false}, {"notes", {}}, {"unheardOf", QJsonObject{{"kept", 1}}},
                 {"login", QJsonObject{{"username", "me"}, {"password", "invented"}, {"somethingNew", 7}}}},
                more);
}

QJsonObject folder(const QString &id, const QString &name) {
    return {{"object", "folder"}, {"id", id}, {"name", name}};
}

ApiReply ok(const QJsonValue &data = {}) { return {ApiReply::Ok, data, {}}; }
ApiReply unknown() { return {ApiReply::Unknown, {}, "No usable answer came back."}; }
ApiReply refused(const QString &message) { return {ApiReply::Refused, {}, message}; }
ApiReply conflict() { return {ApiReply::Conflict, {}, outOfDate}; }
ApiReply listOf(const QJsonArray &array) { return ok(QJsonObject{{"object", "list"}, {"data", array}}); }

// A vault over a fake `bw`, with editing on.
struct Desk {
    explicit Desk(const QJsonArray &items, const QJsonArray &folders = {}, const QJsonArray &trash = {}) {
        vault = std::make_unique<Vault>(&api);
        vault->setSettleTime(0);
        changes()->setEditingEnabled(true);
        holds(items, folders, trash);
        api.reply("POST /sync", ok());
        std::optional<bool> loaded;
        vault->load([&](bool result) { loaded = result; });
        if (!QTest::qWaitFor([&] { return loaded.has_value(); }) || !*loaded)
            qFatal("The fake vault did not load.");
        api.calls.clear();
    }
    // What the next load finds.
    void holds(const QJsonArray &items, const QJsonArray &folders = {}, const QJsonArray &trash = {}) {
        const QList<QJsonArray> arrays{items, {}, trash, {}, folders};
        for (qsizetype i = 0; i < lists.size(); ++i)
            api.reply("GET " + lists[i], listOf(arrays[i]));
    }
    Changes *changes() { return vault->changes(); }

    // "PUT /object/item/a" and so on, with a load as "load".
    QStringList calls() const {
        QStringList all;
        for (const auto &call : api.calls) {
            const qsizetype list = call.method == "GET" ? lists.indexOf(call.path) : -1;
            if (call.path == "/status")
                continue; // asked after anything that failed, and changes nothing
            if (list < 0)
                all << call.method + ' ' + call.path;
            else if (list == 0)
                all << "load";
        }
        return all;
    }
    QJsonObject lastBody() const {
        for (qsizetype i = api.calls.size() - 1; i >= 0; --i)
            if (api.calls[i].body)
                return *api.calls[i].body;
        return {};
    }
    Outcome wait(const std::function<void(Changes::Report)> &what) {
        std::optional<Outcome> outcome;
        int times = 0;
        what([&](const Outcome &result) { outcome = result; ++times; });
        if (!QTest::qWaitFor([&] { return outcome.has_value(); }))
            QTest::qFail("No outcome came.", __FILE__, __LINE__);
        QTest::qWait(1); // whatever might follow
        if (times > 1)
            QTest::qFail("More than one outcome came.", __FILE__, __LINE__);
        return outcome.value_or(Outcome());
    }
    Outcome save(Draft *draft) {
        return wait([&](auto report) { changes()->save(draft, report); });
    }
    std::unique_ptr<Draft> edit(const QString &id, const QString &path, const QVariant &value) {
        std::unique_ptr<Draft> draft(Draft::edit(*vault->item(id)));
        if (!draft->set(path, value))
            QTest::qFail("The draft can't be set.", __FILE__, __LINE__);
        return draft;
    }
    QString nameOf(const QString &id) const {
        const Item *const item = vault->item(id);
        return item ? item->name() : "no such item";
    }
    QStringList folderNames() const {
        QStringList all;
        for (const QString &key : vault->sidebar()->keys())
            if (key.startsWith("folder:"))
                all << vault->sidebar()->index(vault->sidebar()->rowOf(key)).data(vault->sidebar()->roleNames().key("name")).toString();
        return all;
    }

    FakeApi api;
    std::unique_ptr<Vault> vault;
};

QStringList words(const QList<Changes::Rename> &renames) {
    QStringList all;
    for (const auto &one : renames)
        all << one.from + " > " + one.to;
    return all;
}

const QStringList none;

} // namespace

// `outcome` may be a call: it is made once.
#define RESULT(outcome, expected) \
    do { \
        const Outcome got = (outcome); \
        QVERIFY2(got.result == Changes::expected, qPrintable(QString::number(got.result) + ' ' + got.message)); \
    } while (false)

class SavingTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        prctl(PR_SET_DUMPABLE, 0);
        QLocale::setDefault(QLocale("en_US"));
    }

    // Saving

    void saveUsesTheReply() {
        Desk d({login("a", "Acme"), login("b", "Beta")});
        const auto draft = d.edit("a", "login.password", "newly invented");
        const QJsonObject changed{{"login", QJsonObject{{"username", "me"}, {"password", "newly invented"}, {"somethingNew", 7}}}};
        d.api.reply("PUT /object/item/a", ok(with(login("a", "Acme, as the server has it", {{"revisionDate", second}}), changed)));
        const Outcome outcome = d.save(draft.get());
        RESULT(outcome, Saved);
        QCOMPARE(outcome.id, QString("a"));
        QCOMPARE(d.calls(), QStringList{"PUT /object/item/a"});
        // All of it was sent, what is unknown here too.
        QCOMPARE(d.lastBody(), login("a", "Acme", changed));
        QCOMPARE(d.nameOf("a"), QString("Acme, as the server has it"));
        QCOMPARE(d.nameOf("b"), QString("Beta"));
        // The draft goes on from there.
        QVERIFY(!draft->dirty());
        QCOMPARE(draft->toJson(), d.vault->item("a")->json());
        QVERIFY(!d.changes()->busy());
    }

    void createUsesTheReply() {
        Desk d({login("a", "Acme")}, {folder("f", "Work")});
        const std::unique_ptr<Draft> draft(Draft::create(Item::Login, "f"));
        QVERIFY(draft->set("name", "New"));
        d.api.reply("POST /object/item", ok(login("n", "New", {{"folderId", "f"}})));
        const Outcome outcome = d.save(draft.get());
        RESULT(outcome, Saved);
        QCOMPARE(outcome.id, QString("n"));
        QCOMPARE(d.calls(), QStringList{"POST /object/item"});
        QCOMPARE(d.nameOf("n"), QString("New"));
        QVERIFY(!draft->isNew() && !draft->dirty());
        // Saving on changes that one, and makes no second.
        QVERIFY(draft->set("name", "Newer"));
        d.api.reply("PUT /object/item/n", ok(login("n", "Newer", {{"revisionDate", second}})));
        RESULT(d.save(draft.get()), Saved);
        QCOMPARE(d.calls(), QStringList({"POST /object/item", "PUT /object/item/n"}));
    }

    void nothingToSaveSendsNothing() {
        Desk d({login("a", "Acme", {{"favorite", true}})});
        const std::unique_ptr<Draft> draft(Draft::edit(*d.vault->item("a")));
        RESULT(d.save(draft.get()), Saved);
        RESULT(d.wait([&](auto report) { d.changes()->setFavourite("a", true, report); }), Saved);
        QCOMPARE(d.calls(), none);
    }

    void problemsAreNotSent() {
        Desk d({login("a", "Acme")});
        const auto draft = d.edit("a", "name", " ");
        const Outcome outcome = d.save(draft.get());
        RESULT(outcome, Refused);
        QCOMPARE(outcome.message, QString("The item needs a name."));
        QCOMPARE(d.calls(), none);
    }

    void twoQuickSaves() {
        Desk d({login("a", "Acme")});
        const auto draft = d.edit("a", "name", "Mine");
        d.api.reply("PUT /object/item/a", ok(login("a", "Mine", {{"revisionDate", second}})));
        std::optional<Outcome> one, two, other;
        d.changes()->save(draft.get(), [&](const Outcome &outcome) { one = outcome; });
        QVERIFY(d.changes()->busy("a") && d.changes()->busy() && !d.changes()->busy("b"));
        d.changes()->save(draft.get(), [&](const Outcome &outcome) { two = outcome; });
        d.changes()->trash("a", [&](const Outcome &outcome) { other = outcome; });
        QVERIFY(two && other);
        RESULT(*two, Refused);
        RESULT(*other, Refused);
        QVERIFY(!two->message.isEmpty());
        QTRY_VERIFY(one);
        RESULT(*one, Saved);
        QCOMPARE(d.calls(), QStringList{"PUT /object/item/a"});
        // Then the next goes against the new revision.
        QVERIFY(draft->set("name", "Mine again"));
        RESULT(d.save(draft.get()), Saved);
        QCOMPARE(d.lastBody()["revisionDate"].toString(), second);
    }

    void twoQuickCreates() {
        Desk d({});
        const std::unique_ptr<Draft> draft(Draft::create(Item::Login, {}));
        QVERIFY(draft->set("name", "New"));
        d.api.reply("POST /object/item", ok(login("n", "New")));
        std::optional<Outcome> one, two;
        d.changes()->save(draft.get(), [&](const Outcome &outcome) { one = outcome; });
        d.changes()->save(draft.get(), [&](const Outcome &outcome) { two = outcome; });
        QVERIFY(two);
        RESULT(*two, Refused);
        QTRY_VERIFY(one);
        RESULT(*one, Saved);
        QCOMPARE(d.calls(), QStringList{"POST /object/item"});
    }

    // Or what is typed could be lost, or put in twice.
    void draftIsHeldDuringASave() {
        const auto refuses = [](Draft *draft, const Draft::Comparison &comparison) {
            const QJsonObject before = draft->toJson();
            return !draft->set("name", "Acme") && !draft->addRow("login.uris") && !draft->removeRow("login.uris", 0)
                   && !draft->rebase(comparison, {}) && draft->toJson() == before;
        };
        const auto takes = [](Draft *draft) {
            return draft->set("notes", "later") && draft->addRow("fields") && draft->removeRow("fields", 0);
        };
        const QJsonObject site{{"login", QJsonObject{{"uris", QJsonArray{QJsonObject{{"uri", "u"}}}}}}};
        const QJsonObject mine = login("a", "Mine", with(site, {{"revisionDate", second}}));
        const QJsonObject theirs = login("a", "Theirs", with(site, {{"revisionDate", second}}));
        struct Case { ApiReply reply, read; Changes::Result result; };
        for (const Case &one : {Case{ok(mine), {}, Changes::Saved}, Case{conflict(), ok(theirs), Changes::Conflict},
                                Case{refused("status code 400"), {}, Changes::Refused}, Case{unknown(), unknown(), Changes::Unknown}}) {
            Desk d({login("a", "Acme", site)});
            const auto draft = d.edit("a", "name", "Mine");
            const auto comparison = draft->compare(theirs);
            QVERIFY(comparison);
            d.api.reply("PUT /object/item/a", one.reply);
            d.api.reply("GET /object/item/a", one.read);
            // Told of anything on the way, it is still held.
            connect(d.vault.get(), &Vault::changed, this, [&] { QVERIFY(refuses(draft.get(), *comparison)); });
            std::optional<Outcome> outcome;
            d.changes()->save(draft.get(), [&](const Outcome &got) {
                outcome = got;
                QVERIFY(takes(draft.get()));
            });
            QVERIFY(refuses(draft.get(), *comparison));
            QTRY_VERIFY(outcome);
            QCOMPARE(outcome->result, one.result);
            QVERIFY(takes(draft.get()));
        }

        // A lock ends the save, and lets go of it; so does the vault's end.
        for (const bool lock : {true, false}) {
            Desk d({login("a", "Acme", site)});
            const auto draft = d.edit("a", "name", "Mine");
            const auto comparison = draft->compare(theirs);
            d.api.reply("PUT /object/item/a", ok(mine));
            bool told = false;
            d.changes()->save(draft.get(), [&](const Outcome &) { told = takes(draft.get()); });
            QVERIFY(refuses(draft.get(), *comparison));
            if (lock)
                d.vault->clear();
            else
                d.vault.reset();
            QCOMPARE(told, lock);
            QVERIFY(takes(draft.get()));
            QCOMPARE(draft->value("name").toString(), QString("Mine"));
        }
    }

    void listenersFindTheDraftHeld() {
        Desk d({login("a", "Acme")});
        const auto draft = d.edit("a", "name", "Mine");
        d.api.reply("PUT /object/item/a", ok(login("a", "Mine", {{"revisionDate", second}})));
        QList<bool> taken;
        const auto connection = connect(d.changes(), &Changes::busyChanged, this, [&] {
            taken << draft->set("name", d.changes()->busy() ? "Lost" : "Next");
        });
        RESULT(d.save(draft.get()), Saved);
        QCOMPARE(taken, (QList<bool>{false, true}));
        QCOMPARE(d.lastBody()["name"].toString(), QString("Mine"));
        QCOMPARE(draft->value("name").toString(), QString("Next"));
        disconnect(connection);

        // A save begun as the last one ends keeps its own hold.
        d.api.reply("PUT /object/item/a", ok(login("a", "Next", {{"revisionDate", third}})));
        std::optional<Outcome> next;
        bool begun = false;
        connect(d.changes(), &Changes::busyChanged, this, [&] {
            if (d.changes()->busy() || begun)
                return;
            begun = true;
            QVERIFY(draft->set("name", "Last"));
            d.changes()->save(draft.get(), [&](const Outcome &outcome) { next = outcome; });
        });
        std::optional<Outcome> outcome;
        d.changes()->save(draft.get(), [&](const Outcome &got) { outcome = got; });
        QTRY_VERIFY(outcome);
        QVERIFY(begun && !next && !draft->set("name", "Lost"));
        QTRY_VERIFY(next);
        QVERIFY(draft->set("name", "Free"));
    }

    // Locked by a listener as it begins: then nothing goes out.
    void lockAsAChangeBegins() {
        for (int kind = 0; kind < 5; ++kind) {
            Desk d({login("a", "Acme")}, {folder("f", "Work"), folder("s", "Work/Servers")});
            const auto draft = d.edit("a", "name", "Mine");
            const std::unique_ptr<Draft> made(Draft::create(Item::Login, {}));
            QVERIFY(made->set("name", "New"));
            const auto connection = connect(d.changes(), &Changes::busyChanged, this, [&] { if (d.changes()->busy()) d.vault->clear(); });
            const Changes::Attempt attempt{{"old"}, "New", Item::Login};
            const Outcome outcome = d.wait([&](auto r) {
                Changes *const c = d.changes();
                switch (kind) {
                case 0: return c->save(draft.get(), r);
                case 1: return c->save(made.get(), r);
                case 2: return c->trash("a", r);
                case 3: return c->finishRename({{"f", "Work", "Job"}}, r);
                case 4: return c->recheck(made.get(), attempt, r);
                }
            });
            QCOMPARE(outcome.result, kind == 4 ? Changes::Unknown : Changes::Refused);
            QCOMPARE(outcome.left.size(), kind == 3 ? 1 : 0); // still to be done
            QCOMPARE(outcome.attempt.name, kind == 4 ? QString("New") : QString());
            QCOMPARE(d.calls(), none);
            QVERIFY(draft->set("name", "Free") && made->set("name", "Free"));
            disconnect(connection);
        }
    }

    // Freed memory only shows for certain with -fsanitize=address.
    void draftMayGoAsARecheckBegins() {
        for (const bool isNew : {true, false}) {
            Desk d({login("a", "Acme")});
            std::unique_ptr<Draft> draft(isNew ? Draft::create(Item::Login, {}) : Draft::edit(*d.vault->item("a")));
            QVERIFY(draft->set("name", "Mine"));
            d.api.reply("GET /object/item/a", ok(login("a", "Theirs", {{"revisionDate", second}})));
            connect(d.changes(), &Changes::busyChanged, this, [&] { draft.reset(); });
            const Outcome outcome = d.wait([&](auto r) { d.changes()->recheck(draft.get(), {{"a"}, "Mine", Item::Login}, r); });
            QVERIFY(!draft);
            QCOMPARE(outcome.result, isNew ? Changes::Unknown : Changes::Conflict);
            QCOMPARE(d.calls(), QStringList({"POST /sync", isNew ? "load" : "GET /object/item/a"}));
        }
    }

    void noReportOnceTheVaultIsGone() {
        Desk d({login("a", "Acme")});
        d.api.reply("DELETE /object/item/a", ok());
        int reports = 0;
        connect(d.changes(), &Changes::busyChanged, this, [&] {
            if (!d.changes()->busy())
                d.vault.reset();
        });
        d.changes()->trash("a", [&](const Outcome &) { ++reports; });
        QTRY_VERIFY(!d.vault);
        QTest::qWait(1);
        QCOMPARE(reports, 0);

        // Nor of the rest, if the first report of a lock ends it.
        Desk e({login("a", "Acme"), login("b", "Beta")});
        e.api.hold = true;
        e.api.reply("DELETE /object/item/a", ok());
        e.api.reply("DELETE /object/item/b", ok());
        for (const char *id : {"a", "b"})
            e.changes()->trash(id, [&](const Outcome &) { ++reports; e.vault.reset(); });
        e.vault->clear();
        QCOMPARE(reports, 1);
        QTest::qWait(1);
        e.api.release();
        QCOMPARE(reports, 1);
    }

    void lockAsStartEditEnds() {
        Desk d({login("a", "Acme")});
        connect(d.changes(), &Changes::busyChanged, this, [&] {
            if (!d.changes()->busy())
                d.vault->clear();
        });
        QStringList messages;
        d.changes()->startEdit("a", [&](std::unique_ptr<Draft> draft, const QString &why) { messages << (draft ? "made" : why); });
        QTRY_COMPARE(messages.size(), 1);
        QVERIFY2(messages[0].contains("locked"), qPrintable(messages[0]));
    }

    // One can be made where a deleted one was, and is not that one.
    void newDraftsAreToldApart() {
        Desk d({});
        d.api.hold = true;
        d.api.reply("POST /object/item", ok(login("n", "New")));
        int refusals = 0;
        for (int i = 0; i < 200; ++i) {
            std::unique_ptr<Draft> draft(Draft::create(Item::Login, {}));
            QVERIFY(draft->set("name", "New"));
            d.changes()->save(draft.get(), [&](const Outcome &outcome) { refusals += outcome.result == Changes::Refused; });
        }
        QCOMPARE(refusals, 0);
        QTest::qWait(1);
        d.api.release();
    }

    // A new item, and looking for one.
    void newDraftIsHeldToo() {
        Desk d({});
        const std::unique_ptr<Draft> draft(Draft::create(Item::Login, {}));
        QVERIFY(draft->set("name", "New"));
        d.api.reply("POST /object/item", unknown());
        Outcome outcome = d.wait([&](auto r) { d.changes()->save(draft.get(), r); QVERIFY(!draft->set("name", "Other")); });
        RESULT(outcome, Unknown);
        const auto attempt = outcome.attempt;
        outcome = d.wait([&](auto r) { d.changes()->recheck(draft.get(), attempt, r); QVERIFY(!draft->set("name", "Other")); });
        QVERIFY(draft->set("name", "Other"));
    }

    // The server took only a part: the rest is not taken for saved.
    void whatTheReplyLacksStaysInTheDraft() {
        Desk d({login("a", "Acme")});
        const auto draft = d.edit("a", "name", "Mine");
        QVERIFY(draft->set("notes", "more"));
        d.api.reply("PUT /object/item/a", ok(login("a", "Mine", {{"revisionDate", second}})));
        RESULT(d.save(draft.get()), Saved);
        QVERIFY(draft->dirty());
        QCOMPARE(draft->value("notes").toString(), QString("more"));
    }

    void draftMayGoDuringASave() {
        Desk d({login("a", "Acme")});
        auto draft = d.edit("a", "name", "Mine");
        d.api.reply("PUT /object/item/a", ok(login("a", "Mine", {{"revisionDate", second}})));
        d.api.reply("PUT /object/item/a", conflict());
        d.api.reply("GET /object/item/a", ok(login("a", "Theirs", {{"revisionDate", third}})));
        const auto saveAndDrop = [&](auto report) {
            d.changes()->save(draft.get(), report);
            draft.reset();
        };
        RESULT(d.wait(saveAndDrop), Saved);
        QCOMPARE(d.nameOf("a"), QString("Mine"));
        draft = d.edit("a", "name", "Mine 2");
        const Outcome outcome = d.wait(saveAndDrop);
        RESULT(outcome, Conflict);
        QVERIFY(!outcome.comparison);
    }

    // Conflicts

    void conflictFetchesTheirs() {
        Desk d({login("a", "Acme")});
        const auto draft = d.edit("a", "name", "Mine");
        d.api.reply("PUT /object/item/a", conflict());
        d.api.reply("PUT /object/item/a", conflict());
        d.api.reply("PUT /object/item/a", ok(login("a", "Mine", {{"revisionDate", "2026-05-04T10:00:00.000Z"}})));
        d.api.reply("GET /object/item/a", ok(login("a", "Theirs", {{"revisionDate", second}})));
        d.api.reply("GET /object/item/a", ok(login("a", "Theirs again", {{"revisionDate", third}})));
        Outcome outcome = d.save(draft.get());
        RESULT(outcome, Conflict);
        QCOMPARE(d.calls(), QStringList({"PUT /object/item/a", "POST /sync", "GET /object/item/a"}));
        QVERIFY(draft->dirty());
        QCOMPARE(draft->value("name").toString(), QString("Mine"));
        QVERIFY(outcome.comparison && !outcome.message.isEmpty() && !outcome.message.contains("cipher"));
        QCOMPARE(outcome.comparison->differences().size(), 1);
        QCOMPARE(outcome.comparison->differences()[0].theirs, QString("Theirs"));
        QCOMPARE(d.nameOf("a"), QString("Theirs")); // what the vault really holds

        // The person keeps theirs or mine; the save goes against the new
        // revision, and may conflict again.
        QVERIFY(draft->rebase(*outcome.comparison, {"name"}));
        outcome = d.save(draft.get());
        RESULT(outcome, Conflict);
        QCOMPARE(d.lastBody()["revisionDate"].toString(), second);
        QVERIFY(outcome.comparison && draft->rebase(*outcome.comparison, {"name"}));
        RESULT(d.save(draft.get()), Saved);
        QCOMPARE(d.lastBody()["revisionDate"].toString(), third);
        QCOMPARE(d.nameOf("a"), QString("Mine"));
    }

    // Servers take a save up to a second out of date.
    void knownConflictIsNotSent() {
        Desk d({login("a", "Acme")});
        const auto draft = d.edit("a", "name", "Mine");
        const QJsonObject theirs = login("a", "Theirs", {{"revisionDate", "2026-05-01T10:00:00.400Z"}});
        d.holds({theirs});
        d.api.reply("GET /object/item/a", ok(theirs));
        std::optional<bool> synced;
        d.vault->sync([&](bool result) { synced = result; });
        QTRY_VERIFY(synced);
        d.api.calls.clear();
        const Outcome outcome = d.save(draft.get());
        RESULT(outcome, Conflict);
        QVERIFY(outcome.comparison);
        QCOMPARE(d.calls(), QStringList({"POST /sync", "GET /object/item/a"}));
    }

    void withoutARevisionNothingIsSent() {
        QJsonObject json = login("a", "Acme");
        json.remove("revisionDate");
        Desk d({json});
        const auto draft = d.edit("a", "name", "Mine");
        RESULT(d.save(draft.get()), Refused);
        RESULT(d.wait([&](auto report) { d.changes()->setFavourite("a", true, report); }), Refused);
        QCOMPARE(d.calls(), none);
    }

    void conflictThatCannotBeCompared() {
        Desk d({login("a", "Acme")});
        const auto draft = d.edit("a", "name", "Mine");
        d.api.reply("PUT /object/item/a", conflict());
        d.api.reply("GET /object/item/a", ok(login("a", "Theirs", {{"revisionDate", second}, {"notes", QJsonArray{1}}})));
        const Outcome outcome = d.save(draft.get());
        RESULT(outcome, Conflict);
        QVERIFY(!outcome.comparison && !outcome.message.isEmpty() && draft->dirty());
        // Nor can it be saved over them.
        d.api.calls.clear();
        RESULT(d.save(draft.get()), Conflict);
        QVERIFY(!d.calls().contains("PUT /object/item/a"));
    }

    // Shared or trashed elsewhere meanwhile.
    void rebasedOnWhatMayNotBeEdited() {
        for (const QJsonObject &more : {QJsonObject{{"organizationId", "o"}}, QJsonObject{{"deletedDate", second}}}) {
            Desk d({login("a", "Acme")});
            const auto draft = d.edit("a", "name", "Mine");
            d.api.reply("PUT /object/item/a", conflict());
            d.api.reply("GET /object/item/a", ok(with(login("a", "Theirs", {{"revisionDate", second}}), more)));
            const Outcome outcome = d.save(draft.get());
            RESULT(outcome, Conflict);
            QVERIFY(outcome.comparison && draft->rebase(*outcome.comparison, {"name"}));
            d.api.calls.clear();
            RESULT(d.save(draft.get()), Refused);
            QCOMPARE(d.calls(), none);
        }
    }

    // Unknown

    void unknownEditThatArrived() {
        Desk d({login("a", "Acme")});
        const auto draft = d.edit("a", "name", "Mine");
        d.api.reply("PUT /object/item/a", unknown());
        // Somebody changed something else since.
        d.api.reply("GET /object/item/a", ok(login("a", "Mine", {{"revisionDate", second}, {"notes", "theirs"}})));
        RESULT(d.save(draft.get()), Saved);
        QCOMPARE(d.calls(), QStringList({"PUT /object/item/a", "POST /sync", "GET /object/item/a"}));
        QVERIFY(!draft->dirty());
        QCOMPARE(draft->value("notes").toString(), QString("theirs"));
        QCOMPARE(d.nameOf("a"), QString("Mine"));
    }

    void unknownEditThatDidNot() {
        Desk d({login("a", "Acme")});
        const auto draft = d.edit("a", "name", "Mine");
        d.api.reply("PUT /object/item/a", unknown());
        d.api.reply("GET /object/item/a", ok(login("a", "Acme")));
        const Outcome outcome = d.save(draft.get());
        RESULT(outcome, Refused);
        QCOMPARE(d.calls().count("PUT /object/item/a"), 1);
        QVERIFY(draft->dirty() && !outcome.message.isEmpty());
    }

    void unknownEditAndTheirs() {
        Desk d({login("a", "Acme")});
        const auto draft = d.edit("a", "name", "Mine");
        d.api.reply("PUT /object/item/a", unknown());
        d.api.reply("GET /object/item/a", ok(login("a", "Theirs", {{"revisionDate", second}})));
        const Outcome outcome = d.save(draft.get());
        RESULT(outcome, Conflict);
        QVERIFY(outcome.comparison && outcome.comparison->differences().size() == 1 && draft->dirty());
        QCOMPARE(d.calls().count("PUT /object/item/a"), 1);
    }

    // As when the connection goes: the vault is locked, and unlocked again.
    void unknownIsNotRetried() {
        Desk d({login("a", "Acme"), login("old", "New")});
        const auto draft = d.edit("a", "name", "Mine");
        const std::unique_ptr<Draft> made(Draft::create(Item::Login, {}));
        QVERIFY(made->set("name", "New"));
        d.api.hold = true;
        d.api.reply("PUT /object/item/a", unknown());
        d.api.reply("POST /object/item", unknown());
        std::optional<Outcome> edited, created;
        d.changes()->save(draft.get(), [&](const Outcome &outcome) { edited = outcome; });
        d.changes()->save(made.get(), [&](const Outcome &outcome) { created = outcome; });
        d.vault->clear();
        QVERIFY(edited && created);
        RESULT(*edited, Unknown);
        RESULT(*created, Unknown);
        QVERIFY(!created->looked && !edited->message.isEmpty());
        QVERIFY(draft->dirty() && made->dirty() && made->isNew());
        QTest::qWait(1);
        d.api.release();
        QTest::qWait(1);
        QCOMPARE(d.calls(), QStringList({"PUT /object/item/a", "POST /object/item"}));

        const QJsonObject arrived = login("a", "Mine", {{"revisionDate", second}});
        d.holds({arrived, login("old", "New"), login("n", "New"), login("x", "Other")});
        d.api.reply("GET /object/item/a", ok(arrived));
        std::optional<bool> loaded;
        d.vault->load([&](bool result) { loaded = result; });
        QTRY_VERIFY(loaded);
        d.api.calls.clear();
        RESULT(d.wait([&](auto report) { d.changes()->recheck(draft.get(), edited->attempt, report); }), Saved);
        QCOMPARE(d.calls(), QStringList({"POST /sync", "GET /object/item/a"}));
        d.api.calls.clear();
        const Outcome looked = d.wait([&](auto report) { d.changes()->recheck(made.get(), created->attempt, report); });
        RESULT(looked, Unknown);
        QVERIFY(looked.looked);
        QCOMPARE(looked.candidates, QStringList{"n"});
        QCOMPARE(d.calls(), QStringList({"POST /sync", "load"}));
        QVERIFY(made->isNew());
        // The person says it is that one.
        const auto comparison = made->compare(d.vault->item("n")->json());
        QVERIFY(comparison && made->rebase(*comparison, {}) && !made->isNew());
    }

    // The person went on typing before it could be looked for.
    void recheckFindsTheNameThatWasSent() {
        Desk d({login("old", "New")});
        const std::unique_ptr<Draft> draft(Draft::create(Item::Login, {}));
        QVERIFY(draft->set("name", "New"));
        d.api.reply("POST /object/item", unknown());
        d.api.hold = true;
        std::optional<Outcome> lost;
        d.changes()->save(draft.get(), [&](const Outcome &outcome) { lost = outcome; });
        d.vault->clear();
        QVERIFY(lost);
        QCOMPARE(lost->attempt.name, QString("New"));
        QCOMPARE(lost->attempt.type, int(Item::Login));
        QTest::qWait(1);
        d.api.release();
        QVERIFY(draft->set("name", "New one"));
        d.holds({login("old", "New"), login("n", "New"), login("m", "New one"), login("note", "New", {{"type", 2}}), login("x", "Other")});
        bool loaded = false;
        d.vault->load([&](bool) { loaded = true; });
        QTRY_VERIFY(loaded);
        // Twice: what is known of the first try stays.
        Changes::Attempt attempt = lost->attempt;
        for (int i = 0; i < 2; ++i) {
            const Outcome looked = d.wait([&](auto r) { d.changes()->recheck(draft.get(), attempt, r); });
            RESULT(looked, Unknown);
            QStringList candidates = looked.candidates;
            candidates.sort();
            QCOMPARE(candidates, QStringList({"m", "n"}));
            QCOMPARE(looked.attempt.name, QString("New"));
            attempt = looked.attempt;
        }
    }

    // Without the draft there is still what was sent to tell by.
    void unknownEditThatArrivedWithoutADraft() {
        for (const bool arrived : {true, false}) {
            Desk d({login("a", "Acme")});
            auto draft = d.edit("a", "name", "Mine");
            d.api.reply("PUT /object/item/a", unknown());
            // Changed by others too since.
            d.api.reply("GET /object/item/a", ok(login("a", arrived ? "Mine" : "Theirs", {{"revisionDate", second}, {"notes", "theirs"}})));
            const Outcome outcome = d.wait([&](auto r) { d.changes()->save(draft.get(), r); draft.reset(); });
            QCOMPARE(outcome.result, arrived ? Changes::Saved : Changes::Conflict);
        }
    }

    void unknownCreateLooksAtOnce() {
        Desk d({login("old", "New")});
        const std::unique_ptr<Draft> draft(Draft::create(Item::Login, {}));
        QVERIFY(draft->set("name", "New"));
        d.api.reply("POST /object/item", unknown());
        d.holds({login("old", "New"), login("n", "New"), login("note", "New", {{"type", 2}})});
        const Outcome outcome = d.save(draft.get());
        RESULT(outcome, Unknown);
        QVERIFY(outcome.looked && draft->isNew());
        QCOMPARE(outcome.candidates, QStringList{"n"});
        QCOMPARE(outcome.attempt.known, QStringList{"old"});
        QCOMPARE(d.calls(), QStringList({"POST /object/item", "POST /sync", "load"}));
    }

    void unknownAndOffline() {
        Desk d({login("a", "Acme")});
        FakeApi api;
        const auto draft = d.edit("a", "name", "Mine");
        Vault vault(&api);
        for (qsizetype i = 0; i < lists.size(); ++i)
            api.reply("GET " + lists[i], listOf(i ? QJsonArray() : QJsonArray{login("a", "Acme")}));
        api.reply("PUT /object/item/a", unknown());
        api.reply("POST /sync", refused("Failed to fetch"));
        std::optional<bool> loaded;
        vault.load([&](bool result) { loaded = result; });
        QTRY_VERIFY(loaded);
        vault.changes()->setEditingEnabled(true);
        const Outcome outcome = d.wait([&](auto report) { vault.changes()->save(draft.get(), report); });
        RESULT(outcome, Unknown);
        QVERIFY(draft->dirty() && vault.offline());
        QVERIFY(!vault.changes()->refusal().isEmpty());
    }

    void replyForAnotherItem() {
        Desk d({login("a", "Acme"), login("b", "Beta")});
        const auto draft = d.edit("a", "name", "Mine");
        for (const QJsonValue &data : {QJsonValue(login("b", "Mine", {{"revisionDate", second}})), QJsonValue(), QJsonValue("x"),
                                       QJsonValue(login("a", "Mine", {{"revisionDate", {}}})),
                                       QJsonValue(login("a", "Mine", {{"type", 2}, {"revisionDate", second}}))})
            d.api.reply("PUT /object/item/a", ok(data));
        d.api.reply("GET /object/item/a", ok(login("b", "Beta", {{"revisionDate", second}})));
        for (int i = 0; i < 5; ++i) {
            RESULT(d.save(draft.get()), Unknown);
            QVERIFY(draft->dirty());
            QCOMPARE(d.nameOf("a"), QString("Acme"));
            QCOMPARE(d.nameOf("b"), QString("Beta"));
        }
        QCOMPARE(d.calls().count("PUT /object/item/a"), 5); // one for each save
        // A new item can't be one that was here already.
        const std::unique_ptr<Draft> made(Draft::create(Item::Login, {}));
        QVERIFY(made->set("name", "Beta"));
        d.api.reply("POST /object/item", ok(login("b", "Beta")));
        RESULT(d.save(made.get()), Unknown);
        QVERIFY(made->isNew());
    }

    // Nor when there is no draft to tell by.
    void replyForAnotherItemWithoutADraft() {
        Desk d({login("a", "Acme"), login("b", "Beta")});
        auto draft = d.edit("a", "name", "Mine");
        const ApiReply wrong = ok(login("b", "Wrong", {{"revisionDate", second}}));
        d.api.reply("PUT /object/item/a", wrong);
        d.api.reply("GET /object/item/a", wrong);
        RESULT(d.wait([&](auto r) { d.changes()->setFavourite("a", true, r); }), Unknown);
        RESULT(d.wait([&](auto r) { d.changes()->save(draft.get(), r); draft.reset(); }), Unknown);
        QCOMPARE(d.nameOf("a"), QString("Acme"));
        QCOMPARE(d.nameOf("b"), QString("Beta"));
    }

    // The server's words

    void refusalsAreInPlainWords() {
        Desk d({login("a", "Acme")});
        const auto draft = d.edit("a", "notes", "too long");
        const QString secret = "raw text with invented";
        d.api.reply("PUT /object/item/a", refused("The field Notes exceeds the maximum encrypted value length of 10000 characters. status code 400"));
        d.api.reply("PUT /object/item/a", refused("The field Login.Username exceeds the maximum encrypted value length of 1000 characters. " + secret));
        d.api.reply("PUT /object/item/a", refused("\"The field Blob must be a string with a maximum length of 9.\" " + secret));
        d.api.reply("PUT /object/item/a", refused("status code 429 " + secret));
        d.api.reply("PUT /object/item/a", refused("status code 400 " + secret));
        d.api.reply("PUT /object/item/a", ApiReply{ApiReply::Locked, {}, "Vault is locked."});
        const QStringList expected{"Notes", "Username", "too long", "wait", "refused", "locked"};
        for (const QString &word : expected) {
            const Outcome outcome = d.save(draft.get());
            RESULT(outcome, Refused);
            QVERIFY2(outcome.message.contains(word), qPrintable(outcome.message));
            QVERIFY(!outcome.message.contains("invented") && !outcome.message.contains("status"));
            QVERIFY(draft->dirty());
        }
        QCOMPARE(d.calls().size(), expected.size());
    }

    // Before editing

    void editingSyncsFirst() {
        Desk d({login("a", "Acme")});
        d.holds({login("a", "Newer", {{"revisionDate", second}})});
        std::unique_ptr<Draft> draft;
        QString message = "none came";
        d.changes()->startEdit("a", [&](std::unique_ptr<Draft> made, const QString &why) {
            draft = std::move(made);
            message = why;
        });
        QTRY_COMPARE(message, QString());
        QVERIFY(draft);
        QCOMPARE(d.calls(), QStringList({"POST /sync", "load"}));
        QCOMPARE(draft->value("name").toString(), QString("Newer"));

        // It has become one that can't be edited.
        for (const QJsonArray &items : {QJsonArray{login("a", "Newer", {{"organizationId", "o"}})}, QJsonArray{}}) {
            d.holds(items);
            message.clear();
            d.changes()->startEdit("a", [&](std::unique_ptr<Draft> made, const QString &why) {
                draft = std::move(made);
                message = why;
            });
            QTRY_VERIFY(!message.isEmpty());
            QVERIFY(!draft);
        }
    }

    void offlineBlocksEditing() {
        Desk d({login("a", "Acme")}, {folder("f", "Work")});
        const auto draft = d.edit("a", "name", "Mine");
        d.vault->setOffline(true);
        QVERIFY(d.changes()->refusal(Changes::Organise, "a").contains("offline"));
        QVERIFY(d.changes()->refusal().contains("offline"));
        const Outcome outcome = d.save(draft.get());
        RESULT(outcome, Refused);
        QVERIFY(outcome.message.contains("offline") && draft->dirty());
        RESULT(d.wait([&](auto report) { d.changes()->trash("a", report); }), Refused);
        RESULT(d.wait([&](auto report) { d.changes()->createFolder("New", report); }), Refused);
        QCOMPARE(d.calls(), none);

        // Editing tries again, and that ends it.
        bool made = false;
        d.changes()->startEdit("a", [&](std::unique_ptr<Draft> draft, const QString &) { made = bool(draft); });
        QTRY_VERIFY(made);
        QVERIFY(!d.vault->offline() && d.changes()->refusal().isEmpty());

        FakeApi api;
        Vault vault(&api);
        for (const QByteArray &path : lists)
            api.reply("GET " + path, listOf(path == lists[0] ? QJsonArray{login("a", "Acme")} : QJsonArray()));
        api.reply("POST /sync", refused("Failed to fetch"));
        bool loaded = false;
        vault.load([&](bool) { loaded = true; });
        QTRY_VERIFY(loaded);
        vault.changes()->setEditingEnabled(true);
        QString message;
        vault.changes()->startEdit("a", [&](std::unique_ptr<Draft> draft, const QString &why) { message = draft ? "made" : why; });
        QTRY_VERIFY(message.contains("offline"));
    }

    // Guards

    // Every change to `id`, each with its outcome.
    static QList<Outcome> everything(Desk &d, const QString &id, bool trashed = false) {
        Changes *const c = d.changes();
        QList<Outcome> all{d.wait([&](auto r) { c->moveToFolder(id, "f", r); }), d.wait([&](auto r) { c->moveToFolder(id, "", r); }),
                           d.wait([&](auto r) { c->setFavourite(id, true, r); }), d.wait([&](auto r) { c->trash(id, r); })};
        if (!trashed)
            all << d.wait([&](auto r) { c->restore(id, r); }) << d.wait([&](auto r) { c->deleteForever(id, r); });
        const std::unique_ptr<Draft> draft(Draft::edit(*d.vault->item(id)));
        if (draft->set("name", "Mine"))
            all << d.save(draft.get());
        std::optional<bool> made;
        c->startEdit(id, [&](std::unique_ptr<Draft> draft, const QString &why) { made = draft || why.isEmpty(); });
        if (made != false)
            QTest::qFail("It could be edited, or a sync was begun.", __FILE__, __LINE__);
        return all;
    }

    void guards() {
        const QJsonObject key{{"type", 5}, {"login", {}}, {"sshKey", QJsonObject{{"privateKey", "invented"}}}};
        Desk d({login("shared", "Shared", {{"organizationId", "o"}}), login("key", "Key", key), login("a", "Acme"),
                login("odd", "Odd", {{"type", 77}}), login("filed", "Filed", {{"archivedDate", first}})},
               {folder("f", "Work")},
               {login("t", "Trashed", {{"deletedDate", first}}), login("st", "Both", {{"deletedDate", first}, {"organizationId", "o"}})});
        for (const char *id : {"shared", "odd", "filed", "st"}) {
            const auto all = everything(d, id);
            QCOMPARE(all.size(), 7);
            for (const Outcome &outcome : all) {
                RESULT(outcome, Refused);
                QVERIFY(!outcome.message.isEmpty());
            }
        }
        const auto trashed = everything(d, "t", true);
        QCOMPARE(trashed.size(), 5);
        for (const Outcome &outcome : trashed)
            RESULT(outcome, Refused);
        // An SSH key's contents, its name among them.
        const auto draft = d.edit("key", "name", "Mine");
        const Outcome outcome = d.save(draft.get());
        RESULT(outcome, Refused);
        QVERIFY(outcome.message.contains("SSH"));
        QVERIFY(!d.changes()->refusal(Changes::Edit, "key").isEmpty());
        QVERIFY(d.changes()->refusal(Changes::Organise, "key").isEmpty());
        // Only what is in the trash.
        RESULT(d.wait([&](auto r) { d.changes()->restore("a", r); }), Refused);
        RESULT(d.wait([&](auto r) { d.changes()->deleteForever("a", r); }), Refused);
        RESULT(d.wait([&](auto r) { d.changes()->trash("nothing", r); }), Refused);
        QCOMPARE(d.calls(), none);

        // But a key can be moved.
        d.api.reply("PUT /object/item/key", ok(login("key", "Key", with(key, {{"favorite", true}, {"revisionDate", second}}))));
        RESULT(d.wait([&](auto r) { d.changes()->setFavourite("key", true, r); }), Saved);
    }

    void readOnlyUntilEnabled() {
        Desk d({login("a", "Acme")}, {folder("f", "Work")}, {login("t", "Trashed", {{"deletedDate", first}})});
        d.changes()->setEditingEnabled(false);
        QList<Outcome> all = everything(d, "a");
        Changes *const c = d.changes();
        const std::unique_ptr<Draft> draft(Draft::create(Item::Login, {}));
        QVERIFY(draft->set("name", "New"));
        all << d.save(draft.get()) << d.wait([&](auto r) { c->restore("t", r); })
            << d.wait([&](auto r) { c->deleteForever("t", r); }) << d.wait([&](auto r) { c->createFolder("New", r); })
            << d.wait([&](auto r) { c->renameFolder("f", "New", r); }) << d.wait([&](auto r) { c->deleteFolder("f", r); })
            << d.wait([&](auto r) { c->finishRename({{"f", "Work", "Job"}}, r); });
        QCOMPARE(all.size(), 14);
        for (const Outcome &outcome : std::as_const(all)) {
            RESULT(outcome, Refused);
            QCOMPARE(outcome.message, QString("Editing is off."));
        }
        QCOMPARE(d.calls(), none);
        FakeApi api;
        QVERIFY(!Vault(&api).changes()->editingEnabled()); // to begin with
    }

    void settingTurnsEditingOn() {
        QTemporaryDir folder;
        Settings settings(folder.filePath("settings.ini"));
        FakeEngine engine;
        LockSignals none{LockSignals::Sources()};
        Backend backend(&engine, &none, &settings);
        Changes *const changes = backend.browser()->vault()->changes();
        QVERIFY(!changes->editingEnabled());
        settings.setEditingEnabled(true);
        QVERIFY(changes->editingEnabled());
        settings.setEditingEnabled(false);
        QVERIFY(!changes->editingEnabled());

        // Session's own sync tells whether there is a connection.
        engine.vault.replies["POST /sync"] = refused("Failed to fetch");
        backend.begin();
        backend.session()->unlock("invented");
        QTRY_VERIFY(backend.session()->offline());
        QVERIFY(backend.browser()->vault()->offline());
    }

    // Moving, favourites and the trash

    void movingSavesTheWholeItem() {
        Desk d({login("a", "Acme")}, {folder("f", "Zażółć/Praca zdalna")});
        d.api.reply("PUT /object/item/a", ok(login("a", "Acme", {{"folderId", "f"}, {"revisionDate", second}})));
        d.api.reply("PUT /object/item/a", ok(login("a", "Acme", {{"favorite", true}, {"folderId", "f"}, {"revisionDate", third}})));
        RESULT(d.wait([&](auto r) { d.changes()->moveToFolder("a", "f", r); }), Saved);
        QCOMPARE(d.lastBody(), login("a", "Acme", {{"folderId", "f"}}));
        QCOMPARE(d.vault->count({Filter::Folder, "f"}), 1);
        RESULT(d.wait([&](auto r) { d.changes()->setFavourite("a", true, r); }), Saved);
        QCOMPARE(d.lastBody(), login("a", "Acme", {{"folderId", "f"}, {"favorite", true}, {"revisionDate", second}}));
        QVERIFY(d.vault->item("a")->favourite());
        QCOMPARE(d.calls(), QStringList({"PUT /object/item/a", "PUT /object/item/a"}));
        RESULT(d.wait([&](auto r) { d.changes()->moveToFolder("a", "gone", r); }), Refused);
    }

    void moveThatTheReplyDoesNotShow() {
        Desk d({login("a", "Acme")}, {folder("f", "Work")});
        const QJsonObject ignored = login("a", "Acme", {{"revisionDate", second}});
        d.api.reply("PUT /object/item/a", ok(ignored));
        d.api.reply("GET /object/item/a", ok(ignored));
        RESULT(d.wait([&](auto r) { d.changes()->moveToFolder("a", "f", r); }), Refused);
        RESULT(d.wait([&](auto r) { d.changes()->setFavourite("a", true, r); }), Refused);
        QCOMPARE(d.vault->item("a")->folderId(), QString());
        QCOMPARE(d.calls().count("PUT /object/item/a"), 2);
    }

    void movingOverANewerItem() {
        Desk d({login("a", "Acme")}, {folder("f", "Work")});
        d.api.reply("PUT /object/item/a", conflict());
        d.api.reply("PUT /object/item/a", unknown());
        d.api.reply("PUT /object/item/a", unknown());
        d.api.reply("GET /object/item/a", ok(login("a", "Theirs", {{"revisionDate", second}})));
        d.api.reply("GET /object/item/a", ok(login("a", "Theirs", {{"revisionDate", second}})));
        d.api.reply("GET /object/item/a", ok(login("a", "Theirs", {{"revisionDate", third}, {"folderId", "f"}})));
        const auto move = [&](auto r) { d.changes()->moveToFolder("a", "f", r); };
        const Outcome outcome = d.wait(move);
        RESULT(outcome, Conflict);
        QVERIFY(!outcome.message.isEmpty());
        QCOMPARE(d.nameOf("a"), QString("Theirs"));
        QCOMPARE(d.calls().count("PUT /object/item/a"), 1);
        RESULT(d.wait(move), Refused); // it did not arrive
        RESULT(d.wait(move), Saved);   // it did
        QCOMPARE(d.calls().count("PUT /object/item/a"), 3);
    }

    void undoTrash() {
        Desk d({login("a", "Acme")});
        d.api.reply("DELETE /object/item/a", ok());
        d.api.reply("POST /restore/item/a", ok());
        RESULT(d.wait([&](auto r) { d.changes()->trash("a", r); }), Saved);
        QVERIFY(d.vault->item("a")->trashed());
        QCOMPARE(d.vault->count({}), 0);
        RESULT(d.wait([&](auto r) { d.changes()->restore("a", r); }), Saved);
        QVERIFY(!d.vault->item("a")->trashed());
        QCOMPARE(d.vault->count({}), 1);
        QCOMPARE(d.calls(), QStringList({"DELETE /object/item/a", "POST /restore/item/a"}));

        // Both changed its revision, so that is read before the next save.
        d.api.calls.clear();
        d.api.reply("GET /object/item/a", ok(login("a", "Acme", {{"revisionDate", second}})));
        d.api.reply("PUT /object/item/a", ok(login("a", "Acme", {{"revisionDate", third}, {"favorite", true}})));
        RESULT(d.wait([&](auto r) { d.changes()->setFavourite("a", true, r); }), Saved);
        QCOMPARE(d.calls(), QStringList({"POST /sync", "GET /object/item/a", "PUT /object/item/a"}));
        QCOMPARE(d.lastBody()["revisionDate"].toString(), second);
    }

    void unknownTrash() {
        Desk d({login("a", "Acme")});
        d.api.reply("DELETE /object/item/a", unknown());
        d.api.reply("POST /restore/item/a", unknown());
        d.api.reply("GET /object/item/a", ok(login("a", "Acme")));
        d.api.reply("GET /object/item/a", ok(login("a", "Acme", {{"deletedDate", second}})));
        d.api.reply("GET /object/item/a", ok(login("a", "Acme", {{"revisionDate", second}})));
        RESULT(d.wait([&](auto r) { d.changes()->trash("a", r); }), Refused);
        RESULT(d.wait([&](auto r) { d.changes()->trash("a", r); }), Saved);
        QVERIFY(d.vault->item("a")->trashed());
        RESULT(d.wait([&](auto r) { d.changes()->restore("a", r); }), Saved);
        QVERIFY(!d.vault->item("a")->trashed());
        QCOMPARE(d.calls().count("DELETE /object/item/a"), 2);
    }

    void deleteForeverLooksFirst() {
        const QJsonObject trashed = login("t", "Trashed", {{"deletedDate", first}});
        Desk d({}, {}, {trashed});
        const auto erase = [&](auto r) { d.changes()->deleteForever("t", r); };
        d.api.reply("GET /object/item/t", ok(login("t", "Rescued", {{"revisionDate", second}})));
        // Restored elsewhere: it is wanted.
        const Outcome outcome = d.wait(erase);
        RESULT(outcome, Refused);
        QCOMPARE(d.calls(), QStringList({"POST /sync", "GET /object/item/t"}));
        QVERIFY(!d.vault->item("t")->trashed());

        Desk e({}, {}, {trashed});
        e.api.reply("GET /object/item/t", ok(trashed));
        e.api.reply("DELETE /object/item/t?permanent=true", ok());
        RESULT(e.wait([&](auto r) { e.changes()->deleteForever("t", r); }), Saved);
        QCOMPARE(e.calls(), QStringList({"POST /sync", "GET /object/item/t", "DELETE /object/item/t?permanent=true"}));
        QVERIFY(!e.vault->item("t"));
    }

    // Beside a sync, and locking

    void saveWhileASyncRuns() {
        Desk d({login("a", "Acme"), login("b", "Beta")});
        const QJsonObject mine = login("a", "Mine", {{"revisionDate", second}});
        // The sync's lists were read before the save, those after it once more.
        d.holds({login("a", "Acme"), login("b", "Newer")});
        d.holds({mine, login("b", "Newer")});
        d.api.reply("PUT /object/item/a", ok(mine));
        const auto draft = d.edit("a", "name", "Mine");
        QStringList seen;
        connect(d.vault.get(), &Vault::changed, this, [&] { seen << d.nameOf("a"); });
        std::optional<bool> synced;
        std::optional<Outcome> outcome;
        d.vault->sync([&](bool result) { synced = result; });
        d.changes()->save(draft.get(), [&](const Outcome &result) { outcome = result; });
        QTRY_VERIFY(synced && outcome);
        RESULT(*outcome, Saved);
        QVERIFY(*synced);
        QCOMPARE(d.calls(), QStringList({"POST /sync", "PUT /object/item/a", "load", "load"}));
        // Once saved, never the old one again.
        QCOMPARE(seen, QStringList(seen.size(), "Mine"));
        QCOMPARE(d.nameOf("b"), QString("Newer"));
    }

    // `bw` may still give the old item for a moment.
    void loadAfterASaveWaits() {
        Desk d({login("a", "Acme")});
        const QJsonObject mine = login("a", "Mine", {{"revisionDate", second}});
        d.holds({mine});
        d.api.reply("PUT /object/item/a", ok(mine));
        const auto draft = d.edit("a", "name", "Mine");
        RESULT(d.save(draft.get()), Saved);
        d.vault->setSettleTime(600);
        bool loaded = false;
        d.vault->load([&](bool) { loaded = true; });
        QTest::qWait(1);
        QCOMPARE(d.calls(), QStringList{"PUT /object/item/a"});
        QTRY_VERIFY(loaded);
        QCOMPARE(d.calls(), QStringList({"PUT /object/item/a", "load"}));
    }

    void readingOneItemAfterAChangeWaits() {
        Desk d({login("a", "Acme")});
        d.api.reply("DELETE /object/item/a", ok());
        d.api.reply("GET /object/item/a", ok(login("a", "Acme", {{"deletedDate", second}, {"revisionDate", second}})));
        d.api.reply("DELETE /object/item/a?permanent=true", ok());
        RESULT(d.wait([&](auto r) { d.changes()->trash("a", r); }), Saved);
        d.vault->setSettleTime(600);
        std::optional<Outcome> outcome;
        d.changes()->deleteForever("a", [&](const Outcome &got) { outcome = got; });
        QTest::qWait(20);
        QCOMPARE(d.calls(), QStringList({"DELETE /object/item/a", "POST /sync"}));
        QTRY_VERIFY(outcome);
        RESULT(*outcome, Saved);
    }

    void syncRemovesTheItem() {
        Desk d({login("a", "Acme"), login("b", "Beta")});
        const auto draft = d.edit("a", "name", "Mine");
        d.holds({login("b", "Beta")});
        std::optional<bool> synced;
        d.vault->sync([&](bool result) { synced = result; });
        QTRY_VERIFY(synced);
        d.api.calls.clear();
        const Outcome outcome = d.save(draft.get());
        RESULT(outcome, Refused);
        QVERIFY(!outcome.message.isEmpty() && draft->dirty());
        QCOMPARE(d.calls(), none);
    }

    void itemGoneDuringASave() {
        Desk d({login("a", "Acme")});
        const auto draft = d.edit("a", "name", "Mine");
        d.api.reply("PUT /object/item/a", refused("Not found."));
        d.api.reply("GET /object/item/a", refused("Not found."));
        const Outcome outcome = d.save(draft.get());
        RESULT(outcome, Refused);
        QVERIFY(draft->dirty() && !d.vault->item("a"));
        QCOMPARE(d.calls(), QStringList({"PUT /object/item/a", "POST /sync", "GET /object/item/a"}));
    }

    void lockDuringASave() {
        Desk d({login("a", "Acme")});
        const auto draft = d.edit("a", "login.password", "newly invented");
        d.api.reply("PUT /object/item/a", ok(login("a", "Mine", {{"revisionDate", second}})));
        d.api.hold = true;
        const auto kept = std::make_shared<int>(0);
        d.changes()->save(draft.get(), [kept](const Outcome &outcome) {
            ++*kept;
            RESULT(outcome, Unknown);
            QVERIFY(!outcome.comparison && !outcome.message.isEmpty());
        });
        QTest::qWait(1);
        d.vault->clear();
        QCOMPARE(*kept, 1);
        QCOMPARE(kept.use_count(), 1); // nothing of the save is left
        QVERIFY(!d.changes()->busy());
        d.api.release();
        QTest::qWait(1);
        QCOMPARE(*kept, 1);
        QVERIFY(!d.vault->item("a") && d.vault->visibleIds().isEmpty());
        QVERIFY(draft->dirty());
    }

    // Folders

    void createsAFolder() {
        Desk d({}, {folder("f", "Work")});
        const auto create = [&](const QString &name) {
            return d.wait([&](auto r) { d.changes()->createFolder(name, r); });
        };
        for (const char *name : {"", "  ", "/", "a//b", "/a", "a/", "Work", " Work "}) {
            const Outcome outcome = create(name);
            RESULT(outcome, Refused);
            QVERIFY(!outcome.message.isEmpty());
        }
        QCOMPARE(d.calls(), none);
        const QString name = "Praca zdalna/Żółć & 東京";
        d.api.reply("POST /object/folder", ok(folder("n", name)));
        const Outcome outcome = create(' ' + name + ' ');
        RESULT(outcome, Saved);
        QCOMPARE(outcome.id, QString("n"));
        QCOMPARE(d.lastBody(), (QJsonObject{{"name", name}}));
        QCOMPARE(d.calls(), QStringList{"POST /object/folder"});
        QCOMPARE(d.folderNames(), QStringList({name, "Work"}));
    }

    void unknownFolder() {
        Desk d({}, {folder("f", "Work")});
        d.api.reply("POST /object/folder", unknown());
        d.holds({}, {folder("f", "Work")});
        d.holds({}, {folder("f", "Work"), folder("n", "New")});
        const auto create = [&](auto r) { d.changes()->createFolder("New", r); };
        // Not there yet, but it may still come: no word that it wasn't made.
        const Outcome doubt = d.wait(create);
        RESULT(doubt, Unknown);
        QVERIFY(doubt.message.contains("New"));
        const Outcome outcome = d.wait(create);
        RESULT(outcome, Saved);
        QCOMPARE(outcome.id, QString("n"));
        QCOMPARE(d.calls().count("POST /object/folder"), 2);
    }

    // `bw` passes on what the server says of a folder without its status, so
    // BwClient can't tell that it was refused.
    void folderRefusalKeepsItsReason() {
        const ApiReply reply{ApiReply::Unknown, {}, "No usable answer came back.",
                             "The field Name exceeds the maximum encrypted value length of 1000 characters. invented"};
        Desk d({login("a", "Acme")}, {folder("f", "Work")});
        d.api.reply("POST /object/folder", reply);
        d.api.reply("PUT /object/folder/f", reply);
        d.api.reply("PUT /object/item/a", reply);
        d.api.reply("GET /object/item/a", ok(login("a", "Acme")));
        const auto draft = d.edit("a", "name", "Mine");
        for (const Outcome &outcome : {d.wait([&](auto r) { d.changes()->createFolder("New", r); }),
                                       d.wait([&](auto r) { d.changes()->renameFolder("f", "Job", r); }), d.save(draft.get())}) {
            RESULT(outcome, Refused);
            QVERIFY2(outcome.message.contains("too long") && !outcome.message.contains("invented"), qPrintable(outcome.message));
        }
        // Unless it was made all the same.
        d.holds({}, {folder("f", "Work"), folder("n", "New")});
        RESULT(d.wait([&](auto r) { d.changes()->createFolder("New", r); }), Saved);
    }

    void aTimeoutIsNoReason() {
        for (const char *said : {"status code 504: the upstream server took too long to respond",
                                 "bw took too long and was stopped.", "status code 502: status code 429"}) {
            const ApiReply reply{ApiReply::Unknown, {}, "No usable answer came back.", said};
            Desk d({login("a", "Acme")}, {folder("f", "Work")});
            for (const char *call : {"POST /object/folder", "PUT /object/folder/f", "POST /object/item", "PUT /object/item/a"})
                d.api.reply(call, reply);
            d.api.reply("GET /object/item/a", ok(login("a", "Acme")));
            const std::unique_ptr<Draft> made(Draft::create(Item::Login, {}));
            QVERIFY(made->set("name", "New"));
            // Either may still come, so there is no word that it wasn't made.
            RESULT(d.wait([&](auto r) { d.changes()->createFolder("New", r); }), Unknown);
            RESULT(d.save(made.get()), Unknown);
            const auto draft = d.edit("a", "name", "Mine");
            for (const Outcome &outcome : {d.wait([&](auto r) { d.changes()->renameFolder("f", "Job", r); }),
                                           d.wait([&](auto r) { d.changes()->moveToFolder("a", "f", r); }), d.save(draft.get())}) {
                RESULT(outcome, Refused);
                QVERIFY2(!outcome.message.contains("too long") && !outcome.message.contains("wait"), qPrintable(outcome.message));
            }
        }
    }

    void unsentIsNotTheServersDoing() {
        Desk d({login("a", "Acme")}, {folder("f", "Work")});
        const ApiReply reply{ApiReply::Refused, {}, "The connection to bw is closed.", {}, false};
        d.api.reply("PUT /object/item/a", reply);
        d.api.reply("POST /object/folder", reply);
        const auto draft = d.edit("a", "name", "Mine");
        for (const Outcome &outcome : {d.save(draft.get()), d.wait([&](auto r) { d.changes()->createFolder("New", r); })}) {
            RESULT(outcome, Refused);
            QVERIFY2(outcome.message.contains("not be sent") && !outcome.message.contains("server"), qPrintable(outcome.message));
        }
    }

    void stoppedInDoubt() {
        Desk d({}, {folder("w", "Work"), folder("s", "Work/Servers"), folder("t", "Work/Tools")});
        d.api.reply("PUT /object/folder/w", ok(folder("w", "Job")));
        d.api.reply("PUT /object/folder/s", unknown());
        // The sync before the rename works, the one after doesn't.
        d.api.reply("POST /sync", refused("Failed to fetch"));
        Outcome outcome = d.wait([&](auto r) { d.changes()->renameFolder("w", "Job", r); });
        RESULT(outcome, Unknown);
        QCOMPARE(outcome.left.size(), 2);
        QCOMPARE(outcome.message.split('\n').last(), QString("Not renamed: Work/Tools."));
        QVERIFY(outcome.message.contains("Work/Servers may or may not"));

        // Nothing after the one in doubt.
        Desk e({}, {folder("w", "Work"), folder("s", "Work/Servers")});
        e.api.reply("PUT /object/folder/w", ok(folder("w", "Job")));
        e.api.reply("PUT /object/folder/s", unknown());
        e.api.reply("POST /sync", refused("Failed to fetch"));
        outcome = e.wait([&](auto r) { e.changes()->renameFolder("w", "Job", r); });
        RESULT(outcome, Unknown);
        QVERIFY2(!outcome.message.contains("Not renamed"), qPrintable(outcome.message));
    }

    void renameTakesSubfoldersAlong() {
        const QJsonArray folders{folder("w", "Work"), folder("s", "Work/Servers"), folder("d", "Work/Servers/東京 lab"),
                                 folder("x", "Workshop"), folder("y", "Home/Work")};
        const auto prepare = [](Desk &d) {
            d.api.reply("PUT /object/folder/w", ok(folder("w", "Job")));
            d.api.reply("PUT /object/folder/d", ok(folder("d", "Job/Servers/東京 lab")));
        };
        Desk d(QJsonArray{login("a", "Acme", {{"folderId", "s"}})}, folders);
        prepare(d);
        d.api.reply("PUT /object/folder/s", ok(folder("s", "Job/Servers")));
        Outcome outcome = d.wait([&](auto r) { d.changes()->renameFolder("w", "Job", r); });
        RESULT(outcome, Saved);
        QCOMPARE(words(outcome.renamed), QStringList({"Work > Job", "Work/Servers > Job/Servers", "Work/Servers/東京 lab > Job/Servers/東京 lab"}));
        QVERIFY(outcome.left.isEmpty());
        QCOMPARE(d.calls(), QStringList({"POST /sync", "load", "PUT /object/folder/w", "PUT /object/folder/s", "PUT /object/folder/d"}));
        QCOMPARE(d.folderNames(), QStringList({"Home/Work", "Job", "Servers", "東京 lab", "Workshop"}));
        QCOMPARE(d.vault->count({Filter::Folder, "s"}), 1);

        // The second fails: it stops, and says what was done.
        Desk e({}, folders);
        prepare(e);
        e.api.reply("PUT /object/folder/s", refused("status code 400"));
        e.api.reply("PUT /object/folder/s", ok(folder("s", "Job/Servers")));
        outcome = e.wait([&](auto r) { e.changes()->renameFolder("w", "Job", r); });
        RESULT(outcome, Refused);
        QCOMPARE(words(outcome.renamed), QStringList{"Work > Job"});
        QCOMPARE(words(outcome.left), QStringList({"Work/Servers > Job/Servers", "Work/Servers/東京 lab > Job/Servers/東京 lab"}));
        QVERIFY(outcome.message.contains("Work/Servers") && outcome.message.contains("Job"));
        QVERIFY(!e.calls().contains("PUT /object/folder/d"));
        // And goes on when told to.
        e.holds({}, {folder("w", "Job"), folder("s", "Work/Servers"), folder("d", "Work/Servers/東京 lab"), folder("x", "Workshop"), folder("y", "Home/Work")});
        e.api.calls.clear();
        const auto left = outcome.left;
        outcome = e.wait([&](auto r) { e.changes()->finishRename(left, r); });
        RESULT(outcome, Saved);
        QCOMPARE(e.calls(), QStringList({"POST /sync", "load", "PUT /object/folder/s", "PUT /object/folder/d"}));
        QCOMPARE(e.folderNames(), QStringList({"Home/Work", "Job", "Servers", "東京 lab", "Workshop"}));
    }

    void lockDuringARename() {
        Desk d({}, {folder("w", "Work"), folder("s", "Work/Servers")});
        d.api.reply("PUT /object/folder/w", ok(folder("w", "Job")));
        d.api.reply("PUT /object/folder/s", ok(folder("s", "Job/Servers")));
        // Locked by a listener, with the second not sent yet.
        connect(d.vault.get(), &Vault::changed, this, [&] {
            if (d.folderNames().contains("Job"))
                d.vault->clear();
        });
        Outcome outcome = d.wait([&](auto r) { d.changes()->renameFolder("w", "Job", r); });
        RESULT(outcome, Unknown);
        QCOMPARE(words(outcome.left), QStringList({"Work > Job", "Work/Servers > Job/Servers"}));
        QCOMPARE(d.calls().count("PUT /object/folder/s"), 0);

        // Unlocked again: finishing finds that the first was done.
        d.holds({}, {folder("w", "Job"), folder("s", "Work/Servers")});
        std::optional<bool> loaded;
        d.vault->load([&](bool result) { loaded = result; });
        disconnect(d.vault.get(), nullptr, this, nullptr);
        QTRY_VERIFY(loaded);
        const auto left = outcome.left;
        outcome = d.wait([&](auto r) { d.changes()->finishRename(left, r); });
        RESULT(outcome, Saved);
        QCOMPARE(d.calls().count("PUT /object/folder/w"), 1);
        QCOMPARE(d.calls().count("PUT /object/folder/s"), 1);
    }

    void renameRefusals() {
        const QJsonArray folders{folder("w", "Work"), folder("s", "Work/Servers"), folder("j", "Job/Servers"), folder("h", "Home")};
        Desk d({}, folders);
        // Taken, taken by a subfolder, into itself, no name.
        for (const char *name : {"Home", "Job", "Work/Inner", "", "a//b"}) {
            const Outcome outcome = d.wait([&](auto r) { d.changes()->renameFolder("w", name, r); });
            RESULT(outcome, Refused);
            QVERIFY(!outcome.message.isEmpty() && outcome.renamed.isEmpty());
        }
        RESULT(d.wait([&](auto r) { d.changes()->renameFolder("w", "Work", r); }), Saved);
        // Renamed elsewhere, or deleted.
        d.holds({}, {folder("w", "Office"), folder("h", "Home")});
        RESULT(d.wait([&](auto r) { d.changes()->renameFolder("w", "Desk", r); }), Refused);
        d.holds({}, {folder("h", "Home")});
        RESULT(d.wait([&](auto r) { d.changes()->renameFolder("w", "Desk", r); }), Refused);
        for (const QString &call : d.calls())
            QVERIFY2(!call.startsWith("PUT"), qPrintable(call));
    }

    void renameOfOneOfTwoAlike() {
        Desk d({}, {folder("w", "Work"), folder("v", "Work"), folder("s", "Work/Servers")});
        d.api.reply("PUT /object/folder/w", ok(folder("w", "Job")));
        RESULT(d.wait([&](auto r) { d.changes()->renameFolder("w", "Job", r); }), Saved);
        QCOMPARE(d.calls(), QStringList({"POST /sync", "load", "PUT /object/folder/w"}));
    }

    void folderDeleteKeepsItems() {
        Desk d({login("a", "Acme", {{"folderId", "f"}}), login("b", "Beta")}, {folder("f", "Work"), folder("s", "Work/Servers")});
        d.api.reply("DELETE /object/folder/f", ok());
        RESULT(d.wait([&](auto r) { d.changes()->deleteFolder("f", r); }), Saved);
        QCOMPARE(d.calls(), QStringList{"DELETE /object/folder/f"});
        QCOMPARE(d.vault->count({Filter::NoFolder}), 2);
        QCOMPARE(d.nameOf("a"), QString("Acme"));
        QCOMPARE(d.folderNames(), QStringList{"Work/Servers"});
    }

    // Some servers count that as a change to the items.
    void itemsOfADeletedFolderAreReadAgain() {
        Desk d({login("a", "Acme", {{"folderId", "f"}}), login("b", "Beta")}, {folder("f", "Work")});
        d.api.reply("DELETE /object/folder/f", ok());
        RESULT(d.wait([&](auto r) { d.changes()->deleteFolder("f", r); }), Saved);
        d.api.calls.clear();
        d.api.reply("GET /object/item/a", ok(login("a", "Acme", {{"revisionDate", second}})));
        d.api.reply("PUT /object/item/a", ok(login("a", "Acme", {{"revisionDate", third}, {"favorite", true}})));
        d.api.reply("PUT /object/item/b", ok(login("b", "Beta", {{"revisionDate", third}, {"favorite", true}})));
        RESULT(d.wait([&](auto r) { d.changes()->setFavourite("a", true, r); }), Saved);
        QCOMPARE(d.calls(), QStringList({"POST /sync", "GET /object/item/a", "PUT /object/item/a"}));
        QCOMPARE(d.lastBody()["revisionDate"].toString(), second);
        d.api.calls.clear();
        RESULT(d.wait([&](auto r) { d.changes()->setFavourite("b", true, r); }), Saved);
        QCOMPARE(d.calls(), QStringList{"PUT /object/item/b"});
    }

    void folderDeletedElsewhere() {
        Desk d({login("a", "Acme", {{"folderId", "f"}})}, {folder("f", "Work"), folder("g", "Home")});
        const auto draft = d.edit("a", "name", "Mine");
        const std::unique_ptr<Draft> made(Draft::create(Item::Login, "f"));
        QVERIFY(made->set("name", "New"));
        d.holds({login("a", "Acme")}, {folder("g", "Home")});
        std::optional<bool> synced;
        d.vault->sync([&](bool result) { synced = result; });
        QTRY_VERIFY(synced);
        d.api.calls.clear();
        for (Draft *one : {draft.get(), made.get()}) {
            const Outcome outcome = d.save(one);
            RESULT(outcome, Refused);
            QVERIFY(outcome.message.contains("folder") && one->dirty());
        }
        RESULT(d.wait([&](auto r) { d.changes()->moveToFolder("a", "f", r); }), Refused);
        RESULT(d.wait([&](auto r) { d.changes()->deleteFolder("f", r); }), Refused);
        QCOMPARE(d.calls(), none);
        QVERIFY(draft->set("folderId", ""));
        d.api.reply("PUT /object/item/a", ok(login("a", "Mine", {{"revisionDate", second}})));
        RESULT(d.save(draft.get()), Saved);
    }

    // The demo's vault, all the way

    void demoDoesItAll() {
        DemoEngine engine;
        engine.setDelay(0);
        DemoVault *const server = engine.vault();
        Vault vault(server);
        vault.setSettleTime(0);
        Changes *const c = vault.changes();
        c->setEditingEnabled(true);
        Desk d({}); // for its wait()
        std::optional<bool> done;
        server->call("POST", "/unlock", QJsonObject{{"password", "anything"}}, [](const ApiReply &) {});
        vault.sync([&](bool result) { done = result; });
        QTRY_VERIFY(done);
        QVERIFY(*done);

        const auto draftOf = [&](const QString &id) {
            std::unique_ptr<Draft> draft;
            bool ended = false;
            c->startEdit(id, [&](std::unique_ptr<Draft> made, const QString &) { draft = std::move(made); ended = true; });
            if (!QTest::qWaitFor([&] { return ended; }))
                QTest::qFail("No answer came.", __FILE__, __LINE__);
            return draft;
        };
        const auto save = [&](Draft *draft) { return d.wait([&](auto r) { c->save(draft, r); }); };

        Outcome outcome = d.wait([&](auto r) { c->createFolder("Tests/One", r); });
        RESULT(outcome, Saved);
        const QString folder = outcome.id;
        const std::unique_ptr<Draft> made(Draft::create(Item::Card, folder));
        QVERIFY(made->set("name", "Test card"));
        outcome = save(made.get());
        RESULT(outcome, Saved);
        const QString id = outcome.id;
        QCOMPARE(vault.count({Filter::Folder, folder}), 1);

        auto draft = draftOf(id);
        QVERIFY(draft && draft->set("notes", "mine"));
        server->changeElsewhere(id, {{"notes", "theirs"}, {"favorite", true}});
        outcome = save(draft.get());
        RESULT(outcome, Conflict);
        QVERIFY(outcome.comparison && outcome.comparison->differences().size() == 1);
        QVERIFY(draft->rebase(*outcome.comparison, {"notes"}));
        RESULT(save(draft.get()), Saved);
        QCOMPARE(vault.item(id)->json()["notes"].toString(), QString("mine"));
        QVERIFY(vault.item(id)->favourite());

        QVERIFY(draft->set("notes", "again"));
        server->loseNextAnswer();
        RESULT(save(draft.get()), Saved);
        QVERIFY(draft->set("notes", QString(10001, 'x')));
        outcome = save(draft.get());
        RESULT(outcome, Refused);
        QVERIFY(outcome.message.contains("Notes"));

        const std::unique_ptr<Draft> lost(Draft::create(Item::Login, {}));
        QVERIFY(lost->set("name", "Lost"));
        server->loseNextAnswer();
        outcome = save(lost.get());
        RESULT(outcome, Unknown);
        QCOMPARE(outcome.candidates.size(), 1);

        RESULT(d.wait([&](auto r) { c->trash(id, r); }), Saved);
        RESULT(d.wait([&](auto r) { c->restore(id, r); }), Saved);
        RESULT(d.wait([&](auto r) { c->setFavourite(id, false, r); }), Saved);
        RESULT(d.wait([&](auto r) { c->renameFolder(folder, "Tests", r); }), Saved);
        RESULT(d.wait([&](auto r) { c->deleteFolder(folder, r); }), Saved);
        QCOMPARE(vault.item(id)->folderId(), QString());
        RESULT(d.wait([&](auto r) { c->trash(id, r); }), Saved);
        RESULT(d.wait([&](auto r) { c->deleteForever(id, r); }), Saved);
        QVERIFY(!vault.item(id));

        draft = draftOf(outcome.candidates[0]);
        QVERIFY(draft && draft->set("notes", "x"));
        server->changeElsewhere(outcome.candidates[0], {});
        RESULT(save(draft.get()), Refused);
        QVERIFY(!vault.item(outcome.candidates[0]));

        // What was done is still there after a sync.
        done.reset();
        const QStringList before = vault.visibleIds();
        vault.sync([&](bool result) { done = result; });
        QTRY_VERIFY(done);
        QCOMPARE(vault.visibleIds(), before);
    }

    void demoGenerates() {
        DemoEngine engine;
        engine.setDelay(0);
        const auto ask = [&](const QByteArray &path) {
            std::optional<ApiReply> reply;
            engine.api()->call("GET", path, std::nullopt, [&](const ApiReply &given) { reply = given; });
            if (!QTest::qWaitFor([&] { return reply.has_value(); }))
                QTest::qFail("No answer came.", __FILE__, __LINE__);
            return reply->data["data"].toString();
        };
        engine.api()->call("POST", "/unlock", QJsonObject{{"password", "anything"}}, [](const ApiReply &) {});
        const QString all = ask("/generate?length=20&uppercase=true&lowercase=true&number=true&special=true");
        QCOMPARE(all.size(), 20);
        for (const char *kind : {"[A-Z]", "[a-z]", "[0-9]", "[^A-Za-z0-9]"})
            QVERIFY2(all.contains(QRegularExpression(kind)), kind);
        QVERIFY(QRegularExpression("\\A[0-9]{5}\\z").match(ask("/generate?length=5&number=true&special=false")).hasMatch());
        QVERIFY(ask("/generate?length=128&uppercase=true") != ask("/generate?length=128&uppercase=true"));
    }
};

// Also when run by hand: never on the desktop of whoever is working here.
static const bool offscreen = qputenv("QT_QPA_PLATFORM", "offscreen");

QTEST_MAIN(SavingTests)
#include "tst_saving.moc"
