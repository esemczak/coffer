#include <QAbstractItemModelTester>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QRandomGenerator>
#include <QSignalSpy>
#include <QtTest>

#include "fakeapi.h"
#include "vault.h"

namespace {

const QList<QByteArray> lists{"/list/object/items", "/list/object/items?archived", "/list/object/items?trash",
                              "/list/object/items?trash&archived", "/list/object/folders"};

// All invented. `more` adds to the item, or replaces.
QJsonObject thing(int type, const QString &id, const QString &name, const QJsonObject &more = {}) {
    QJsonObject json{{"object", "item"}, {"id", id}, {"type", type}, {"name", name}};
    for (auto it = more.begin(); it != more.end(); ++it)
        json[it.key()] = it.value();
    return json;
}

QJsonObject login(const QString &id, const QString &name, const QJsonObject &more = {}) {
    return thing(Item::Login, id, name, more);
}

QJsonObject folder(const QJsonValue &id, const QString &name) {
    return {{"object", "folder"}, {"id", id}, {"name", name}};
}

ApiReply listOf(const QJsonArray &array) {
    return {ApiReply::Ok, QJsonObject{{"object", "list"}, {"data", array}}, {}};
}

struct Contents {
    QJsonArray items = {}, folders = {}, trash = {}, archived = {}, trashedArchived = {};
};

void answer(FakeApi &api, const Contents &contents) {
    const QList<QJsonArray> arrays{contents.items, contents.archived, contents.trash, contents.trashedArchived,
                                   contents.folders};
    for (qsizetype i = 0; i < lists.size(); ++i)
        api.reply("GET " + lists[i], listOf(arrays[i]));
}

struct Loaded {
    explicit Loaded(const Contents &contents) {
        answer(api, contents);
        load();
    }
    bool load() {
        std::optional<bool> ok;
        vault.load([&](bool result) { ok = result; });
        return QTest::qWaitFor([&] { return ok.has_value(); }) && *ok;
    }

    // The ids shown for a search, in alphabetical order.
    QStringList found(const QString &text, bool wholeVault = false) {
        vault.setSearch(text, wholeVault);
        QStringList ids = vault.visibleIds();
        ids.sort();
        return ids;
    }
    QVariant shown(RowModel *model, const QString &key, const QByteArray &role) {
        return model->index(model->rowOf(key)).data(model->roleNames().key(role));
    }
    // "depth label" for every folder in the sidebar.
    QStringList folders() {
        QStringList all;
        for (const QString &key : vault.sidebar()->keys())
            if (key.startsWith("folder:"))
                all << shown(vault.sidebar(), key, "depth").toString() + ' '
                           + shown(vault.sidebar(), key, "name").toString();
        return all;
    }

    FakeApi api;
    Vault vault{&api};
};

// Keeps the calls for the test to answer when and in what order it likes.
class HeldApi : public VaultApi {
public:
    void call(const QByteArray &, const QByteArray &, const std::optional<QJsonObject> &, Done done) override {
        held << done;
    }
    // Answers the load whose first call is number `from`.
    void answerLoad(qsizetype from, const QString &itemId) {
        QVERIFY(held.size() >= from + lists.size());
        for (qsizetype i = 0; i < lists.size(); ++i)
            held[from + i](listOf(i == 0 ? QJsonArray{login(itemId, itemId)} : QJsonArray{}));
    }
    QList<Done> held;
};

// "key=value" of every field, for comparing; secrets as "key*=value", websites as "key@=value".
QStringList summary(const QList<Item::Field> &fields) {
    QStringList all;
    for (const auto &field : fields)
        all << field.key + (field.secret ? "*" : "") + (field.url ? "@" : "") + '=' + field.value;
    return all;
}

QString labelOf(const QList<Item::Field> &fields, const QString &key) {
    for (const auto &field : fields)
        if (field.key == key)
            return field.label;
    return "no such field";
}

const QStringList none;

} // namespace

class VaultTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QLocale::setDefault(QLocale("en_US")); }

    // Loading

    void loadsEverythingOnce() {
        Loaded v({{login("a", "Acme")}, {folder("f", "Work"), folder(QJsonValue::Null, "No Folder")},
                  {login("t", "Old", {{"deletedDate", "2026-01-01"}})}});
        QList<QByteArray> paths;
        for (const auto &call : std::as_const(v.api.calls)) {
            QCOMPARE(call.method, QByteArray("GET"));
            QVERIFY(!call.body);
            paths << call.path;
        }
        std::sort(paths.begin(), paths.end());
        QList<QByteArray> wanted = lists;
        std::sort(wanted.begin(), wanted.end());
        QCOMPARE(paths, wanted);
        QCOMPARE(v.vault.visibleIds(), QStringList{"a"});
        QCOMPARE(v.folders(), QStringList{"0 Work"});
        QVERIFY(v.vault.item("t"));
        QVERIFY(!v.vault.item("nowhere"));
    }

    void failedLoadKeepsContents_data() {
        QTest::addColumn<ApiReply::Kind>("kind");
        QTest::addColumn<QJsonValue>("data");
        QTest::newRow("locked") << ApiReply::Locked << QJsonValue();
        QTest::newRow("refused") << ApiReply::Refused << QJsonValue();
        QTest::newRow("unknown") << ApiReply::Unknown << QJsonValue();
        QTest::newRow("not a list") << ApiReply::Ok << QJsonValue(QJsonObject{{"object", "list"}});
    }

    void failedLoadKeepsContents() {
        QFETCH(ApiReply::Kind, kind);
        QFETCH(QJsonValue, data);
        for (const QByteArray &failing : lists) {
            Loaded v({{login("a", "Acme")}, {folder("f", "Work")}});
            for (const QByteArray &path : lists)
                v.api.reply("GET " + path, path == failing ? ApiReply{kind, data, "no"} : listOf({}));
            QSignalSpy changed(&v.vault, &Vault::changed);
            QVERIFY(!v.load());
            QCOMPARE(changed.count(), 0);
            QCOMPARE(v.vault.visibleIds(), QStringList{"a"});
            QCOMPARE(v.folders(), QStringList{"0 Work"});
        }
    }

    void loadsAtOnceDontMix() {
        HeldApi api;
        Vault vault(&api);
        QStringList order;
        vault.load([&](bool ok) { order << QString("first %1").arg(ok); });
        vault.load([&](bool ok) { order << QString("second %1").arg(ok); });
        QCOMPARE(api.held.size(), 2 * lists.size());
        // The older answer comes last, and must not replace the newer one.
        api.held[0](listOf({login("old", "Old")}));
        api.answerLoad(lists.size(), "new");
        QCOMPARE(vault.visibleIds(), QStringList{"new"});
        for (qsizetype i = 1; i < lists.size(); ++i)
            api.held[i](listOf({}));
        QCOMPARE(vault.visibleIds(), QStringList{"new"});
        QCOMPARE(order, QStringList({"second 1", "first 1"}));
    }

    void clearStopsALoad() {
        HeldApi api;
        Vault vault(&api);
        std::optional<bool> ok;
        vault.load([&](bool result) { ok = result; });
        vault.clear();
        api.answerLoad(0, "a");
        QCOMPARE(ok, std::optional<bool>(false));
        QVERIFY(vault.visibleIds().isEmpty());
        QVERIFY(!vault.item("a"));
    }

    void canGoDuringALoad() {
        HeldApi api;
        auto *vault = new Vault(&api);
        bool told = false;
        vault->load([&](bool) { told = true; });
        delete vault;
        api.answerLoad(0, "a");
        QVERIFY(!told);

        // Also from within `done`.
        vault = new Vault(&api);
        api.held.clear();
        vault->load([&](bool) { delete vault; });
        api.answerLoad(0, "a");
    }

    void syncsThenLoads() {
        Loaded v({{login("a", "Acme")}});
        v.api.calls.clear();
        v.api.reply("POST /sync", {ApiReply::Ok, {}, {}});
        answer(v.api, {{login("b", "Bolt")}});
        std::optional<bool> ok;
        v.vault.sync([&](bool result) { ok = result; });
        QTRY_COMPARE(ok, std::optional<bool>(true));
        QCOMPARE(v.api.calls.size(), 1 + lists.size());
        QCOMPARE(v.api.calls.first().method + ' ' + v.api.calls.first().path, QByteArray("POST /sync"));
        QCOMPARE(v.vault.visibleIds(), QStringList{"b"});

        v.api.calls.clear();
        v.api.reply("POST /sync", {ApiReply::Refused, {}, "offline"});
        ok.reset();
        v.vault.sync([&](bool result) { ok = result; });
        QTRY_COMPARE(ok, std::optional<bool>(false));
        QCOMPARE(v.api.calls.size(), 2); // and whether the login has ended
        QCOMPARE(v.api.calls.last().path, QByteArray("/status"));
        QCOMPARE(v.vault.visibleIds(), QStringList{"b"});
        QVERIFY(v.vault.offline() && !v.vault.loginEnded());
    }

    void clearStopsASync() {
        HeldApi api;
        Vault vault(&api);
        std::optional<bool> ok;
        vault.sync([&](bool result) { ok = result; });
        vault.clear();
        QCOMPARE(api.held.size(), 1);
        api.held.takeFirst()({ApiReply::Ok, {}, {}});
        QCOMPARE(ok, std::optional<bool>(false));
        QVERIFY(api.held.isEmpty());
    }

    void clearDropsEverything() {
        Loaded v({{login("a", "Acme", {{"folderId", "f"}}), login("b", "Bolt")}, {folder("f", "Work"), folder("g", "Home")}});
        v.vault.setFilter({Filter::Folder, "f"});
        v.vault.setSearch("acme", true);
        v.vault.setFolderSearch("work");
        QSignalSpy changed(&v.vault, &Vault::changed);
        v.vault.clear();
        QCOMPARE(changed.count(), 1);
        QVERIFY(v.vault.visibleIds().isEmpty());
        QCOMPARE(v.vault.items()->rowCount(), 0);
        QCOMPARE(v.vault.sidebar()->rowCount(), 0);
        QVERIFY(!v.vault.item("a"));
        QVERIFY(v.vault.fields("a").isEmpty());
        QCOMPARE(v.vault.count({}), 0);
        // Neither search nor filter is left for the next unlock.
        QVERIFY(v.load());
        QCOMPARE(v.vault.visibleIds(), QStringList({"a", "b"}));
        QCOMPARE(v.folders(), QStringList({"0 Home", "0 Work"}));
    }

    // Filters

    void folderAndTypeCombine() {
        Loaded v({{login("a", "A", {{"folderId", "f"}}), thing(Item::Card, "b", "B", {{"folderId", "f"}}),
                   login("c", "C", {{"folderId", "g"}}), login("d", "D", {{"favorite", true}})},
                  {folder("f", "Work"), folder("g", "Home")}});
        v.vault.setFilter({Filter::Folder, "f"});
        QCOMPARE(v.vault.visibleIds(), QStringList({"a", "b"}));
        v.vault.setFilter({Filter::Folder, "f", Item::Login});
        QCOMPARE(v.vault.visibleIds(), QStringList{"a"});
        v.vault.setFilter({Filter::All, {}, Item::Login});
        QCOMPARE(v.vault.visibleIds(), QStringList({"a", "c", "d"}));
        v.vault.setFilter({Filter::Favourites});
        QCOMPARE(v.vault.visibleIds(), QStringList{"d"});
        QCOMPARE(v.vault.count({Filter::Folder, "f", Item::Card}), 1);
    }

    void noFolderTreatsMissingAndNullAlike() {
        Loaded v({{login("a", "A"), login("b", "B", {{"folderId", QJsonValue::Null}}),
                   login("c", "C", {{"folderId", "f"}})}, {folder("f", "Work")}});
        v.vault.setFilter({Filter::NoFolder});
        QCOMPARE(v.vault.visibleIds(), QStringList({"a", "b"}));
        QCOMPARE(v.vault.count({Filter::NoFolder}), 2);
    }

    void trashAndArchiveStayOutOfAll() {
        const QJsonObject archived{{"archivedDate", "2026-01-01"}, {"folderId", "f"}, {"favorite", true}};
        QJsonObject trashed{{"deletedDate", "2026-01-01"}, {"folderId", "f"}, {"favorite", true}};
        QJsonObject both = trashed;
        both["archivedDate"] = "2026-01-01";
        Loaded v({{login("a", "A", {{"deletedDate", QJsonValue::Null}, {"archivedDate", QJsonValue::Null}})},
                  {folder("f", "Work")}, {login("t", "T", trashed)}, {login("r", "R", archived)},
                  {login("u", "U", both)}});
        QCOMPARE(v.vault.visibleIds(), QStringList{"a"});
        for (const Filter &filter : {Filter{Filter::Folder, "f"}, Filter{Filter::Favourites}})
            QCOMPARE(v.vault.count(filter), 0);
        v.vault.setFilter({Filter::Archive});
        QCOMPARE(v.vault.visibleIds(), QStringList{"r"});
        v.vault.setFilter({Filter::Trash});
        QCOMPARE(v.vault.visibleIds(), QStringList({"t", "u"}));
    }

    void anItemInTwoListsIsShownOnce() {
        // Moved to the trash between the two requests.
        Loaded v({{login("a", "A")}, {}, {login("a", "A", {{"deletedDate", "2026-01-01"}})}});
        QVERIFY(v.vault.visibleIds().isEmpty());
        QCOMPARE(v.vault.count({Filter::Trash}), 1);
    }

    void aLostFolderLeavesItsFilter() {
        Loaded v({{login("a", "A", {{"folderId", "f"}})}, {folder("f", "Work")}});
        v.vault.setFilter({Filter::Folder, "f"});
        answer(v.api, {{login("a", "A")}});
        QVERIFY(v.load());
        QVERIFY(v.vault.filter() == Filter());
        QCOMPARE(v.vault.visibleIds(), QStringList{"a"});
    }

    void anEmptiedArchiveLeavesItsFilter() {
        const QJsonObject archived{{"archivedDate", "2026-01-01"}};
        Loaded v({{login("a", "A"), thing(Item::Card, "b", "B")}, {}, {},
                  {login("r", "R", archived), login("s", "S", archived)}});
        v.vault.setFilter({Filter::Archive, {}, Item::Login});
        answer(v.api, {{login("a", "A"), thing(Item::Card, "b", "B")}, {}, {}, {thing(Item::Card, "s", "S", archived)}});
        QVERIFY(v.load());
        // One is left, if not of this type, so the sidebar still has the entry.
        QVERIFY(v.vault.filter() == Filter({Filter::Archive, {}, Item::Login}));
        answer(v.api, {{login("a", "A"), thing(Item::Card, "b", "B")}});
        QVERIFY(v.load());
        QVERIFY(v.vault.filter() == Filter({Filter::All, {}, Item::Login}));
        QCOMPARE(v.vault.visibleIds(), QStringList{"a"});
    }

    // Search

    void searchMatchesNameUserUrlNotes() {
        Loaded v({{login("name", "Żółć Bank"), login("user", "U", {{"login", QJsonObject{{"username", "Jørgen"}}}}),
                   login("url", "W", {{"login", QJsonObject{{"uris", QJsonArray{QJsonObject{{"uri", "https://one.test"}},
                                                                             QJsonObject{{"uri", "https://Second.test"}}}}}}}),
                   login("notes", "N", {{"notes", "Die Straße\nund Đorđe, Crème"}})}});
        QCOMPARE(v.found("zolc"), QStringList{"name"});
        QCOMPARE(v.found("ŻÓŁĆ"), QStringList{"name"});
        QCOMPARE(v.found("jorgen"), QStringList{"user"});
        QCOMPARE(v.found("second"), QStringList{"url"});
        QCOMPARE(v.found("strasse"), QStringList{"notes"});
        QCOMPARE(v.found("djordje"), none);
        QCOMPARE(v.found("dorde"), QStringList{"notes"});
        // A decomposed query, as some keyboards give.
        QCOMPARE(v.found(QString("Crème").normalized(QString::NormalizationForm_D)), QStringList{"notes"});
        QCOMPARE(v.found("  "), QStringList({"name", "notes", "url", "user"}));
    }

    // Or a secret could be guessed piece by piece without its password.
    void searchSkipsWhatIsSecret() {
        const QJsonObject more{{"notes", "door 4711"}, {"fields", QJsonArray{QJsonObject{{"name", "PIN"}, {"value", "0815"}, {"type", 1}}}}};
        QJsonObject open = login("open", "Same", more), asks = login("asks", "Same", more);
        asks["reprompt"] = 1;
        for (QJsonObject *item : {&open, &asks})
            (*item)["login"] = QJsonObject{{"username", "jo"}, {"password", "pw-99"},
                                           {"uris", QJsonArray{QJsonObject{{"uri", "https://site.example"}}}}};
        Loaded v({{open, asks}});
        QCOMPARE(v.found("4711"), QStringList{"open"});
        for (const char *seen : {"same", "jo", "site.example"})
            QCOMPARE(v.found(seen).size(), 2);
        for (const char *secret : {"pw-99", "0815"})
            QCOMPARE(v.found(secret), QStringList());
    }

    void everyWordMustMatch() {
        Loaded v({{login("a", "Acme Mail", {{"login", QJsonObject{{"username", "sam"}}}}), login("b", "Acme Shop")}});
        QCOMPARE(v.found("sam acme"), QStringList{"a"});
        QCOMPARE(v.found("mail  acme "), QStringList{"a"});
        QCOMPARE(v.found("acme nothing"), none);
        // A word never matches across two fields.
        QCOMPARE(v.found("mailsam"), none);
    }

    void searchNeverMatchesPasswordOrHiddenField() {
        const QString secret = "hunter";
        Loaded v({{login("a", "A", {{"login", QJsonObject{{"password", secret}, {"totp", secret}}},
                                    {"fields", QJsonArray{QJsonObject{{"name", secret}, {"value", secret}, {"type", 1}},
                                                          QJsonObject{{"name", secret}, {"value", secret}, {"type", 0}}}},
                                    {"passwordHistory", QJsonArray{QJsonObject{{"password", secret}}}}}),
                   thing(Item::Card, "b", "B", {{"card", QJsonObject{{"number", secret}, {"code", secret}}}}),
                   thing(Item::Identity, "c", "C", {{"identity", QJsonObject{{"ssn", secret}, {"passportNumber", secret}}}}),
                   thing(Item::SshKey, "d", "D", {{"sshKey", QJsonObject{{"privateKey", secret}}}})}});
        QCOMPARE(v.found(""), QStringList({"a", "b", "c", "d"}));
        QCOMPARE(v.found("b"), QStringList{"b"});
        QCOMPARE(v.found(secret), none);
        QCOMPARE(v.found(secret, true), none);
    }

    void wholeVaultIgnoresFilter() {
        Loaded v({{login("a", "Acme one", {{"folderId", "f"}}), login("b", "Acme two")}, {folder("f", "Work")},
                  {login("t", "Acme old", {{"deletedDate", "2026-01-01"}}),
                   thing(Item::Card, "u", "Acme card", {{"deletedDate", "2026-01-01"}})},
                  {login("r", "Acme kept", {{"archivedDate", "2026-01-01"}})}});
        v.vault.setFilter({Filter::Folder, "f"});
        QCOMPARE(v.found("acme"), QStringList{"a"});
        QCOMPARE(v.found("acme", true), QStringList({"a", "b", "r"}));
        QCOMPARE(v.shown(v.vault.items(), "r", "archived"), QVariant(true));
        // With nothing to look for, the filter counts again.
        QCOMPARE(v.found("", true), QStringList{"a"});
        // The trash is apart: searched only from within, and then alone.
        v.vault.setFilter({Filter::Trash, {}, Item::Login});
        QCOMPARE(v.found("acme"), QStringList{"t"});
        QCOMPARE(v.found("acme", true), QStringList({"t", "u"}));
        QCOMPARE(v.shown(v.vault.items(), "t", "trashed"), QVariant(true));
    }

    void searchIsFast() {
        QJsonArray items;
        for (int i = 0; i < 3000; ++i) {
            const QString host = i % 3 ? QString("site%1.test").arg(i) : QString("shop%1.example.test").arg(i);
            items << login(QString::number(i), QString("Account %1").arg(i * 7919 % 3000),
                           {{"login", QJsonObject{{"username", QString("person%1@%2").arg(i).arg(host)},
                                                  {"uris", QJsonArray{QJsonObject{{"uri", "https://" + host + "/login"}}}}}},
                            {"notes", i % 5 ? QString() : QString("A longer invented note. ").repeated(40)}});
        }
        FakeApi api;
        answer(api, {items});
        Vault vault(&api);
        bool ok = false;
        vault.load([&](bool result) { ok = result; });
        QTRY_VERIFY(ok);

        double worst = 0;
        const QString text = "example";
        QList<int> lengths;
        for (int n = 1; n <= text.size(); ++n)
            lengths << n;
        for (int n = text.size() - 1; n >= 0; --n)
            lengths << n;
        for (const int n : std::as_const(lengths)) {
            QElapsedTimer timer;
            timer.start();
            vault.setSearch(text.left(n));
            const double ms = timer.nsecsElapsed() / 1e6;
            worst = qMax(worst, ms);
            QVERIFY2(ms < 16, qPrintable(QString("\"%1\" took %2 ms").arg(text.left(n)).arg(ms)));
            if (n == text.size())
                QCOMPARE(vault.visibleIds().size(), 1000);
        }
        QCOMPARE(vault.visibleIds().size(), 3000);
        qInfo("slowest keystroke: %.2f ms", worst);
    }

    // Order and models

    void sortsByNameInLocaleOrder() {
        const QLocale before;
        QLocale::setDefault(QLocale("pl_PL"));
        Loaded v({{login("1", "Zebra"), login("2", "łąka"), login("3", "Lis"), login("4", "Mama"), login("5", "lato"),
                   login("7", "Same"), login("6", "Same")}});
        QLocale::setDefault(before);
        QCOMPARE(v.vault.visibleIds(), QStringList({"5", "3", "2", "4", "6", "7", "1"}));
    }

    void modelsChangeInPlace() {
        Loaded v({{login("a", "A", {{"folderId", "f"}}), login("b", "B"), login("c", "C", {{"folderId", "f"}})},
                  {folder("f", "Work"), folder("g", "Home")}});
        RowModel *items = v.vault.items(), *sidebar = v.vault.sidebar();
        QAbstractItemModelTester testItems(items), testSidebar(sidebar);
        QSignalSpy itemReset(items, &QAbstractItemModel::modelReset), sideReset(sidebar, &QAbstractItemModel::modelReset);
        QSignalSpy sideRemoved(sidebar, &QAbstractItemModel::rowsRemoved);
        QSignalSpy sideInserted(sidebar, &QAbstractItemModel::rowsInserted);
        const int key = items->roleNames().key("key"), name = items->roleNames().key("name");
        const QPersistentModelIndex c = items->index(items->rowOf("c"));

        v.vault.setFilter({Filter::Folder, "f"});
        QCOMPARE(c.row(), 1);
        v.vault.setSearch("c");
        QCOMPARE(c.row(), 0);
        v.vault.setSearch("");
        v.vault.setFilter({});
        QCOMPARE(c.row(), 2);
        QCOMPARE(sideRemoved.count() + sideInserted.count(), 0);

        // Renamed elsewhere: the same row, moved and with a new name.
        answer(v.api, {{login("a", "A"), login("b", "B"), login("c", "0 first")}, {folder("f", "Work")}});
        QVERIFY(v.load());
        QCOMPARE(c.row(), 0);
        QCOMPARE(c.data(key).toString(), QString("c"));
        QCOMPARE(c.data(name).toString(), QString("0 first"));
        QCOMPARE(v.vault.visibleIds(), QStringList({"c", "a", "b"}));
        QCOMPARE(itemReset.count() + sideReset.count(), 0);
    }

    void rowsFollowAnyChange() {
        // A copy kept only from what the model signals must match it.
        RowModel model({"value"});
        QAbstractItemModelTester tester(&model);
        const int value = model.roleNames().key("value");
        QStringList copy;
        const auto text = [&](int row) {
            return model.index(row).data(Qt::UserRole).toString() + model.index(row).data(value).toString();
        };
        connect(&model, &RowModel::rowsInserted, this, [&](const QModelIndex &, int first, int last) {
            for (int row = first; row <= last; ++row)
                copy.insert(row, text(row));
        });
        connect(&model, &RowModel::rowsRemoved, this, [&](const QModelIndex &, int first, int last) {
            copy.remove(first, last - first + 1);
        });
        connect(&model, &RowModel::rowsMoved, this,
                [&](const QModelIndex &, int from, int, const QModelIndex &, int to) {
                    copy.move(from, to > from ? to - 1 : to);
                });
        connect(&model, &RowModel::dataChanged, this, [&](const QModelIndex &first, const QModelIndex &last) {
            for (int row = first.row(); row <= last.row(); ++row)
                copy[row] = text(row);
        });
        QRandomGenerator random(7);
        for (int round = 0; round < 300; ++round) {
            QList<RowModel::Row> rows;
            QStringList wanted, wantedKeys, actual;
            for (int i = 0; i < 12; ++i)
                if (random.bounded(3))
                    rows.insert(random.bounded(rows.size() + 1), {QString(QChar('a' + i)), {random.bounded(2)}});
            for (const auto &row : std::as_const(rows)) {
                wanted << row.key + row.values.first().toString();
                wantedKeys << row.key;
            }
            model.update(rows);
            QCOMPARE(copy, wanted);
            for (int row = 0; row < model.rowCount(); ++row)
                actual << text(row);
            QCOMPARE(actual, wanted);
            QCOMPARE(model.keys(), wantedKeys);
        }
    }

    void oneRenameIsOneMove() {
        RowModel model({"value"});
        const auto rows = [](const QString &keys) {
            QList<RowModel::Row> all;
            for (const QChar c : keys)
                all.append({QString(c), {0}});
            return all;
        };
        model.update(rows("abcdef"));
        QSignalSpy moved(&model, &RowModel::rowsMoved);
        model.update(rows("bcdefa"));
        QCOMPARE(moved.count(), 1);
        model.update(rows("abcdef"));
        QCOMPARE(moved.count(), 2);
    }

    // Sidebar

    void sidebarListsPlacesWithCounts() {
        Loaded v({{login("a", "A", {{"folderId", "f"}, {"favorite", true}}), thing(Item::SecureNote, "b", "B")},
                  {folder("f", "Work")}, {login("t", "T", {{"deletedDate", "2026-01-01"}})}});
        const auto rows = [&] {
            QStringList all;
            for (const QString &key : v.vault.sidebar()->keys())
                all << QString("%1: %2 %3").arg(key, v.shown(v.vault.sidebar(), key, "name").toString(),
                                                v.shown(v.vault.sidebar(), key, "count").toString());
            return all;
        };
        const QStringList wanted{"all: All items 2", "favourites: Favourites 1", "folder:f: Work 1",
                                 "none: No folder 1", "type:1: Logins 1", "type:2: Secure notes 1",
                                 "type:3: Cards 0", "type:4: Identities 0", "type:5: SSH keys 0", "trash: Trash 1"};
        QCOMPARE(rows(), wanted);
        v.vault.setSearch("nothing at all");
        QCOMPARE(rows(), wanted);
        // Each row's filter gives as many items as it counts.
        v.vault.setSearch("");
        for (const QString &key : v.vault.sidebar()->keys()) {
            v.vault.setFilter(v.shown(v.vault.sidebar(), key, "filter").value<Filter>());
            QCOMPARE(v.vault.visibleIds().size(), v.shown(v.vault.sidebar(), key, "count").toInt());
        }

        answer(v.api, {{}, {}, {}, {login("r", "R", {{"archivedDate", "2026-01-01"}})}});
        QVERIFY(v.load());
        QCOMPARE(rows().mid(rows().size() - 2), QStringList({"archive: Archive 1", "trash: Trash 0"}));
    }

    void nestedFolderDepth_data() {
        QTest::addColumn<QStringList>("names");
        QTest::addColumn<QStringList>("wanted");
        QTest::newRow("nested") << QStringList{"Work/Servers", "Work"} << QStringList{"0 Work", "1 Servers"};
        QTest::newRow("no parent") << QStringList{"Work/Servers"} << QStringList{"0 Work/Servers"};
        QTest::newRow("a level missing") << QStringList{"A", "A/B/C"} << QStringList{"0 A", "1 B/C"};
        QTest::newRow("deep") << QStringList{"A/B/C", "A/B", "A"} << QStringList{"0 A", "1 B", "2 C"};
        QTest::newRow("a sibling between") << QStringList{"Work", "Work - old", "Work/Servers"}
                                           << QStringList{"0 Work", "1 Servers", "0 Work - old"};
        QTest::newRow("same name twice") << QStringList{"A", "A", "A/B"} << QStringList{"0 A", "1 B", "0 A"};
        QTest::newRow("stray slashes") << QStringList{"A", "A/", "/", "/A//B"} << QStringList{"0 /", "0 A", "1 B", "0 A/"};
        QTest::newRow("only a prefix") << QStringList{"Work", "Workshop/Tools"}
                                       << QStringList{"0 Work", "0 Workshop/Tools"};
    }

    void nestedFolderDepth() {
        QFETCH(QStringList, names);
        QFETCH(QStringList, wanted);
        QJsonArray folders;
        for (const QString &name : std::as_const(names))
            folders << folder(QString::number(folders.size()), name);
        Loaded v({{}, folders});
        QCOMPARE(v.folders(), wanted);
    }

    void folderSearchShowsParents() {
        Loaded v({{login("a", "A"), login("b", "B")},
                  {folder("w", "Work"), folder("s", "Work/Servers"), folder("o", "Work/Office"), folder("h", "Zażółć")}});
        v.vault.setFolderSearch("SERV");
        QCOMPARE(v.vault.sidebar()->keys(), QStringList({"folder:w", "folder:s"}));
        QCOMPARE(v.folders(), QStringList({"0 Work", "1 Servers"}));
        QCOMPARE(v.vault.visibleIds(), QStringList({"a", "b"}));
        v.vault.setFolderSearch("zazolc");
        QCOMPARE(v.vault.sidebar()->keys(), QStringList{"folder:h"});
        v.vault.setFolderSearch("nowhere");
        QCOMPARE(v.vault.sidebar()->rowCount(), 0);
        v.vault.setFolderSearch("serv");
        QVERIFY(v.vault.foundFolder("folder:s"));
        QVERIFY(!v.vault.foundFolder("folder:w")); // only its parent
        // What a place is called, though the search hides it.
        QCOMPARE(v.vault.name({Filter::Folder, "o"}), QString("Office"));
        QCOMPARE(v.vault.name({Filter::Trash}), QString("Trash"));
        QCOMPARE(v.vault.name({Filter::Folder, "gone"}), QString());
        // It outlasts a load, and clearing it brings everything back.
        v.vault.setFolderSearch("office");
        QVERIFY(v.load());
        QCOMPARE(v.vault.sidebar()->keys(), QStringList({"folder:w", "folder:o"}));
        v.vault.setFolderSearch("");
        QCOMPARE(v.folders().size(), 4);
        QCOMPARE(v.vault.sidebar()->rowOf("all"), 0);
    }

    // Items

    void permissions() {
        const auto can = [](const QJsonObject &json) {
            const Item item(json);
            return QList<bool>{item.canEdit(), item.canOrganise()};
        };
        const QList<bool> both{true, true}, neither{false, false}, organise{false, true};
        for (const int type : {Item::Login, Item::SecureNote, Item::Card, Item::Identity})
            QCOMPARE(can(thing(type, "a", "A", {{"organizationId", QJsonValue::Null}})), both);
        QCOMPARE(can(login("a", "A", {{"organizationId", "o"}})), neither);
        QCOMPARE(can(login("a", "A", {{"deletedDate", "2026-01-01"}})), neither);
        QCOMPARE(can(login("a", "A", {{"archivedDate", "2026-01-01"}})), neither);
        QCOMPARE(can(thing(Item::SshKey, "a", "A")), organise);
        QCOMPARE(can(thing(6, "a", "A")), neither);
        QCOMPARE(can(thing(0, "a", "A")), neither);
    }

    void unknownTypeIsListed() {
        Loaded v({{thing(8, "p", "Passport", {{"passport", QJsonObject{{"number", "X1"}}}, {"notes", "In the drawer"}})}});
        QCOMPARE(v.vault.visibleIds(), QStringList{"p"});
        QCOMPARE(v.vault.item("p")->subtitle(), QString());
        QCOMPARE(summary(v.vault.fields("p")), QStringList{"notes=In the drawer"});
    }

    void subtitles() {
        const auto subtitle = [](int type, const QJsonObject &more) { return Item(thing(type, "a", "A", more)).subtitle(); };
        QCOMPARE(subtitle(Item::Login, {{"login", QJsonObject{{"username", "sam"}, {"password", "p"}}}}), QString("sam"));
        QCOMPARE(subtitle(Item::Login, {{"login", QJsonValue::Null}}), QString());
        QCOMPARE(subtitle(Item::SecureNote, {}), QString("Secure note"));
        QCOMPARE(subtitle(Item::Card, {{"card", QJsonObject{{"brand", "Visa"}, {"number", "4000 0000 0000 1234"}}}}),
                 QString("Visa, *1234"));
        QCOMPARE(subtitle(Item::Card, {{"card", QJsonObject{{"number", "4000000000001234"}}}}), QString("*1234"));
        QCOMPARE(subtitle(Item::Card, {{"card", QJsonObject{{"brand", "Visa"}, {"number", "123"}}}}), QString("Visa"));
        // The number is a secret, and these digits are part of it.
        QCOMPARE(subtitle(Item::Card, {{"reprompt", 1}, {"card", QJsonObject{{"brand", "Visa"}, {"number", "4000000000001234"}}}}),
                 QString("Visa"));
        QCOMPARE(subtitle(Item::Card, {{"reprompt", 1}, {"card", QJsonObject{{"number", "4000000000001234"}}}}), QString());
        QCOMPARE(subtitle(Item::Login, {{"reprompt", 1}, {"login", QJsonObject{{"username", "sam"}}}}), QString("sam"));
        QCOMPARE(subtitle(Item::Identity, {{"identity", QJsonObject{{"title", "Dr"}, {"firstName", "Ada"},
                                                                    {"middleName", QJsonValue::Null}, {"lastName", "Test"}}}}),
                 QString("Dr Ada Test"));
        QCOMPARE(subtitle(Item::SshKey, {{"sshKey", QJsonObject{{"privateKey", "k"}, {"keyFingerprint", "SHA256:x"}}}}),
                 QString("SHA256:x"));
    }

    void loginFields() {
        Loaded v({{login("a", "A", {{"folderId", "f"}, {"notes", "one\ntwo"},
                                    {"login", QJsonObject{{"username", "sam"}, {"password", "pw"}, {"totp", "SEED"},
                                                          {"uris", QJsonArray{QJsonObject{{"uri", "one.test"}},
                                                                              QJsonObject{{"uri", QJsonValue::Null}},
                                                                              QJsonObject{{"uri", "two.test"}, {"match", QJsonValue::Null}},
                                                                              QJsonObject{{"uri", "^three"}, {"match", 4}},
                                                                              QJsonObject{{"uri", "four.test"}, {"match", 0}}}}}},
                                    {"fields", QJsonArray{QJsonObject{{"name", "Plain"}, {"value", "v0"}, {"type", 0}},
                                                          QJsonObject{{"name", "Empty"}, {"value", QJsonValue::Null}, {"type", 0}},
                                                          QJsonObject{{"name", "Hidden"}, {"value", "v2"}, {"type", 1}},
                                                          QJsonObject{{"name", "Yes"}, {"value", "true"}, {"type", 2}},
                                                          QJsonObject{{"name", "Link"}, {"value", QJsonValue::Null}, {"type", 3},
                                                                      {"linkedId", 101}}}}})},
                  {folder("f", "Work/Servers")}});
        const auto fields = v.vault.fields("a");
        QCOMPARE(summary(fields), QStringList({"login.username=sam", "login.password*=pw", "login.totp=",
                                               "login.uris.0@=one.test", "login.uris.2@=two.test",
                                               "login.uris.3=^three", "login.uris.4@=four.test", "fields.0=v0",
                                               "fields.2*=v2", "fields.3=true", "fields.4=Password", "folder=Work/Servers",
                                               "notes=one\ntwo"}));
        QCOMPARE(labelOf(fields, "login.password"), QString("Password"));
        QCOMPARE(labelOf(fields, "fields.2"), QString("Hidden"));
        for (const auto &field : fields)
            QVERIFY(!field.value.contains("SEED") && !field.label.contains("SEED"));
        QVERIFY(Item(login("b", "B")).fields().isEmpty());
        QCOMPARE(summary(Item(login("b", "B", {{"login", QJsonObject{{"username", ""}, {"totp", QJsonValue::Null}}}})).fields()),
                 none);
    }

    void otherFields() {
        const auto all = [](int type, const QString &part, const QStringList &names) {
            QJsonObject values;
            for (const QString &name : names)
                values[name] = "v";
            QStringList keys;
            for (const auto &field : Item(thing(type, "a", "A", {{part, values}})).fields()) {
                if (field.label.isEmpty() || field.value != "v")
                    keys << "wrong:";
                keys << field.key.mid(part.size() + 1) + (field.secret ? "*" : "");
            }
            return keys;
        };
        QCOMPARE(all(Item::Card, "card", {"brand", "cardholderName", "code", "expMonth", "expYear", "number"}),
                 QStringList({"cardholderName", "number*", "brand", "expMonth", "expYear", "code*"}));
        QCOMPARE(all(Item::Identity, "identity",
                     {"address1", "address2", "address3", "city", "company", "country", "email", "firstName", "lastName",
                      "licenseNumber", "middleName", "passportNumber", "phone", "postalCode", "ssn", "state", "title",
                      "username"}),
                 QStringList({"title", "firstName", "middleName", "lastName", "username", "company", "ssn*",
                              "passportNumber*", "licenseNumber*", "email", "phone", "address1", "address2", "address3",
                              "city", "state", "postalCode", "country"}));
        QCOMPARE(all(Item::SshKey, "sshKey", {"keyFingerprint", "privateKey", "publicKey"}),
                 QStringList({"privateKey*", "publicKey", "keyFingerprint"}));
    }

    void linkedFieldNamesItsTarget() {
        const auto linked = [](int type, const QJsonValue &id) {
            const auto fields = Item(thing(type, "a", "A", {{"fields", QJsonArray{QJsonObject{{"name", "L"}, {"type", 3},
                                                                                              {"linkedId", id}}}}})).fields();
            return fields.value(0).value;
        };
        QCOMPARE(linked(Item::Login, 100), QString("Username"));
        QCOMPARE(linked(Item::Card, 303), QString("Security code"));
        QCOMPARE(linked(Item::Identity, 418), QString("Full name"));
        QCOMPARE(linked(Item::Identity, 416), QString("First name"));
        QCOMPARE(linked(Item::Login, 999), QString("Another field"));
        for (const QJsonValue &id : {QJsonValue(QJsonValue::Undefined), QJsonValue(), QJsonValue("100"), QJsonValue(0)}) {
            QCOMPARE(linked(Item::Login, id), QString("Another field"));
            QCOMPARE(linked(Item::SshKey, id), QString("Another field"));
        }
    }

    void itemKeepsItsJson() {
        const QJsonObject json = login("a", "A", {{"somethingNew", QJsonArray{1, 2}}, {"reprompt", 1}, {"favorite", true}});
        const Item item(json);
        QVERIFY2(item.json() == json, "The JSON of the item \"A\" changed.");
        QVERIFY(item.reprompt() && item.favourite());
        QVERIFY(!Item(login("a", "A", {{"reprompt", 0}})).reprompt());
    }
};

QTEST_GUILESS_MAIN(VaultTests)
#include "tst_vault.moc"
