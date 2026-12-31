#include <QJsonArray>
#include <QJsonDocument>
#include <QRandomGenerator>
#include <QtTest>

#include <memory>

#include <sys/prctl.h>

#include "draft.h"

// A test that crashes leaves no core dump behind, and no notice on the desktop.
static const bool quietly = prctl(PR_SET_DUMPABLE, 0) == 0;

namespace {

using Edit = std::unique_ptr<Draft>;

const QJsonValue null = QJsonValue::Null;

QJsonObject with(QJsonObject json, const QJsonObject &more) {
    for (auto it = more.begin(); it != more.end(); ++it)
        json[it.key()] = it.value();
    return json;
}

QJsonObject site(const QString &uri, const QJsonValue &match = null) {
    return {{"uri", uri}, {"match", match}};
}
QJsonObject custom(const QString &name, const QString &value, int type = 0) {
    return {{"name", name}, {"value", value}, {"type", type}};
}

// All invented, and with keys no one knows.
QJsonObject login(const QJsonObject &more = {}, const QJsonObject &moreLogin = {}) {
    const QJsonObject own{{"username", "ann"},
                          {"password", "old-pw"},
                          {"totp", null},
                          {"uris", QJsonArray{site("https://a.example"), with(site("https://b.example", 3), {{"uriChecksum", "x"}})}},
                          {"fido2Credentials", QJsonArray{QJsonObject{{"credentialId", "c-1"}, {"counter", 7}}}},
                          {"passwordRevisionDate", "2026-01-01T00:00:00.000Z"},
                          {"newInLogin", QJsonObject{{"deep", QJsonArray{1, null, "x"}}}}};
    return with({{"object", "item"},
                 {"id", "item-1"},
                 {"organizationId", null},
                 {"folderId", "f-1"},
                 {"type", 1},
                 {"reprompt", 0},
                 {"name", "Mail"},
                 {"notes", null},
                 {"favorite", false},
                 {"fields", QJsonArray{custom("PIN", "1111", 1), custom("Team", "Red"),
                                       QJsonObject{{"name", "Signs in with"}, {"value", null}, {"type", 3}, {"linkedId", 100}}}},
                 {"login", with(own, moreLogin)},
                 {"attachments", QJsonArray{QJsonObject{{"id", "at-1"}, {"size", "12"}}}},
                 {"passwordHistory", QJsonArray{QJsonObject{{"password", "older"}, {"lastUsedDate", "2025-01-01T00:00:00.000Z"}}}},
                 {"collectionIds", QJsonArray{}},
                 {"revisionDate", "2026-02-01T00:00:00.000Z"},
                 {"somethingNew", QJsonArray{QJsonObject{{"k", 1.5}}, true, null}}},
                more);
}
QJsonObject card(const QJsonObject &own) {
    return {{"object", "item"}, {"id", "card-1"}, {"type", 3}, {"name", "Bank"}, {"card", own}};
}

Edit edit(const QJsonObject &json) {
    return Edit(Draft::edit(Item(json)));
}
QJsonObject own(const QJsonObject &json) {
    return json["login"].toObject();
}
// The server's, saved later.
QJsonObject newer(const QJsonObject &json, const QJsonObject &more = {}, const QJsonObject &moreLogin = {}) {
    QJsonObject later = with(json, {{"revisionDate", "2026-03-03T00:00:00.000Z"}});
    if (!moreLogin.isEmpty())
        later["login"] = with(own(later), moreLogin);
    return with(later, more);
}

QStringList paths(const QList<Draft::Difference> &differences) {
    QStringList all;
    for (const auto &difference : differences)
        all << difference.path;
    return all;
}
// "name=value" of each custom field.
QStringList pairs(const QJsonObject &json) {
    QStringList all;
    for (const QJsonValue &row : json["fields"].toArray())
        all << row["name"].toString() + '=' + row["value"].toString();
    return all;
}
QStringList sites(const QJsonObject &json) {
    QStringList all;
    for (const QJsonValue &row : own(json)["uris"].toArray())
        all << row["uri"].toString();
    return all;
}
QJsonObject withFields(const QStringList &all) {
    QJsonArray rows;
    for (const QString &one : all)
        rows << custom(one.section('=', 0, 0), one.section('=', 1));
    return login({{"fields", rows}});
}

const QStringList none;

} // namespace

#define UNCHANGED(draft, json) \
    do { \
        QVERIFY(!(draft)->dirty()); \
        QVERIFY2((draft)->toJson() == (json), QJsonDocument((draft)->toJson()).toJson()); \
    } while (false)

class DraftTests : public QObject {
    Q_OBJECT

private slots:
    void untouchedIsTheOriginal_data() {
        QTest::addColumn<QJsonObject>("json");
        QTest::newRow("login") << login();
        QTest::newRow("empty") << QJsonObject{};
        QTest::newRow("no login part") << QJsonObject{{"id", "x"}, {"type", 1}, {"name", "X"}};
        QTest::newRow("unknown type") << QJsonObject{{"id", "x"}, {"type", 9}, {"name", "X"}, {"passport", QJsonObject{{"n", 1}}}};
        QTest::newRow("ssh key") << QJsonObject{{"id", "x"}, {"type", 5}, {"sshKey", QJsonObject{{"privateKey", "k"}}}};
        QTest::newRow("shared") << login({{"organizationId", "o"}, {"deletedDate", "2026-01-01"}});
        QTest::newRow("wrong kinds") << QJsonObject{{"id", 4}, {"type", 1}, {"name", QJsonArray{1}}, {"login", "text"},
                                                    {"fields", QJsonObject{{"a", 1}}}, {"favorite", "yes"}};
        QTest::newRow("odd rows") << login({{"fields", QJsonArray{1, null, QJsonArray{}, custom("a", "b")}}});
    }
    void untouchedIsTheOriginal() {
        QFETCH(QJsonObject, json);
        const Edit draft = edit(json);
        UNCHANGED(draft, json);
        QVERIFY(!draft->isNew());
        // Nor does reading, or being refused, change it.
        for (const char *path : {"name", "login", "login.uris", "login.uris.0.uri", "fields", "fields.0.name", "nothing"})
            draft->value(path);
        UNCHANGED(draft, json);
    }

    void keepsWhatItDoesNotKnow() {
        const Edit draft = edit(login());
        QVERIFY(draft->set("name", "Post"));
        QVERIFY(draft->set("notes", "n"));
        QVERIFY(draft->set("favorite", true));
        QVERIFY(draft->set("folderId", ""));
        QVERIFY(draft->set("login.password", "new-pw"));
        QVERIFY(draft->set("login.uris.1.uri", "https://c.example"));
        QVERIFY(draft->set("fields.0.value", "2222"));
        QVERIFY(draft->dirty());

        QJsonArray uris = own(login())["uris"].toArray(), fields = login()["fields"].toArray();
        uris[1] = with(uris[1].toObject(), {{"uri", "https://c.example"}});
        fields[0] = custom("PIN", "2222", 1);
        const QJsonObject expected = login({{"name", "Post"}, {"notes", "n"}, {"favorite", true}, {"folderId", null},
                                            {"fields", fields}},
                                           {{"password", "new-pw"}, {"uris", uris}});
        QVERIFY2(draft->toJson() == expected, QJsonDocument(draft->toJson()).toJson());
    }

    void valuesAreReadable() {
        const Edit draft = edit(login());
        QCOMPARE(draft->value("name"), QVariant("Mail"));
        QCOMPARE(draft->value("notes"), QVariant(QString()));
        QCOMPARE(draft->value("notes").typeId(), int(QMetaType::QString));
        QCOMPARE(draft->value("favorite"), QVariant(false));
        QCOMPARE(draft->value("login.uris"), QVariant(2));
        QCOMPARE(draft->value("fields"), QVariant(3));
        QCOMPARE(draft->value("login.uris.0.match"), QVariant());
        QCOMPARE(draft->value("login.uris.1.match"), QVariant(3));
        QCOMPARE(draft->value("fields.0.type"), QVariant(1));
        QCOMPARE(draft->value("fields.2.linkedId"), QVariant(100));
        draft->set("login.password", "x");
        QCOMPARE(draft->value("login.password"), QVariant("x"));
        // Sent as a number once, it still reads as text and stays a number.
        const QJsonObject json = card({{"expMonth", 4}});
        const Edit bank = edit(json);
        QCOMPARE(bank->value("card.expMonth"), QVariant("4"));
        QVERIFY(bank->set("card.expMonth", "4"));
        UNCHANGED(bank, json);
        const QJsonObject key{{"id", "k"}, {"type", 5}, {"sshKey", QJsonObject{{"privateKey", "k"}}}};
        QCOMPARE(edit(key)->value("sshKey.privateKey"), QVariant("k"));
        QVERIFY(!edit(key)->set("sshKey.privateKey", "other"));
    }

    void impossiblePathsAreRefused() {
        const Edit draft = edit(login());
        for (const char *path : {"", ".", "..", "id", "type", "revisionDate", "passwordHistory", "somethingNew", "login",
                                 "login.", "login.nothing", "login.newInLogin", "login.fido2Credentials", "card.number",
                                 "identity.username", "sshKey.privateKey", "secureNote.type", "login.uris", "fields",
                                 "login.uris.2.uri", "login.uris.-1.uri", "login.uris.x.uri", "login.uris.00.uri",
                                 "login.uris.+1.uri", "login.uris. 1.uri", "login.uris.0", "login.uris.0.", "login.uris.0.uri.x",
                                 "login.uris.0.uriChecksum", "login.uris.99999999999999999999.uri", "fields.3.name",
                                 "fields.0.nothing", "fields..name", "name.x", "Name", " name"}) {
            QVERIFY2(!draft->set(path, "x"), path);
            UNCHANGED(draft, login());
        }
        for (const char *path : {"card.number", "id", "login", "login.uris.2.uri", "fields.-1.name", ""})
            QVERIFY2(!draft->value(path).isValid(), path);
        for (const char *list : {"", "name", "login", "uris", "attachments", "passwordHistory", "fields.0"}) {
            QVERIFY2(!draft->addRow(list), list);
            QVERIFY2(!draft->removeRow(list, 0), list);
        }
        for (const int index : {-1, 3, 1000})
            QVERIFY(!draft->removeRow("fields", index));
        QVERIFY(!edit(card({}))->addRow("login.uris"));
        UNCHANGED(draft, login());

        const QJsonObject odd{{"id", "x"}, {"type", 1}, {"name", QJsonArray{1}}, {"login", "text"},
                              {"fields", QJsonObject{{"a", 1}}}};
        const Edit other = edit(odd);
        for (const char *path : {"name", "login.username", "login.uris.0.uri", "fields.0.name"})
            QVERIFY2(!other->set(path, "x"), path);
        QVERIFY(!other->addRow("fields") && !other->addRow("login.uris"));
        UNCHANGED(other, odd);
        const QJsonObject rows = login({{"fields", QJsonArray{1, null}}});
        const Edit third = edit(rows);
        QVERIFY(!third->set("fields.0.name", "x") && !third->set("fields.1.name", "x"));
        UNCHANGED(third, rows);
    }

    void wrongKindsOfValueAreRefused() {
        const Edit draft = edit(login());
        QVERIFY(!draft->set("name", true));
        QVERIFY(!draft->set("name", QVariantList{1}));
        QVERIFY(!draft->set("favorite", "yes"));
        QVERIFY(!draft->set("favorite", QVariant()));
        for (const QVariant &match : {QVariant(-1), QVariant(6), QVariant("host"), QVariant(1.5), QVariant(true)})
            QVERIFY(!draft->set("login.uris.0.match", match));
        for (const QVariant &type : {QVariant(-1), QVariant(4), QVariant(), QVariant("1")})
            QVERIFY(!draft->set("fields.0.type", type));
        QVERIFY(!draft->set("fields.0.linkedId", 0));
        UNCHANGED(draft, login());
        // QML sends whole numbers as either kind, and null for none.
        QVERIFY(draft->set("login.uris.0.match", 5.0));
        QCOMPARE(own(draft->toJson())["uris"][0].toObject()["match"], QJsonValue(5));
        QVERIFY(draft->set("login.uris.0.match", QVariant::fromValue(nullptr)));
        UNCHANGED(draft, login());
        const Edit bank = edit(card({}));
        QVERIFY(bank->set("card.expMonth", 3));
        QCOMPARE(bank->toJson()["card"].toObject()["expMonth"], QJsonValue("3"));
    }

    void undoingAnEditIsClean() {
        const Edit draft = edit(login());
        const QList<std::pair<QString, QVariant>> edits{
            {"name", "x"}, {"notes", "x"}, {"favorite", true}, {"folderId", "f-2"}, {"login.username", "x"},
            {"login.totp", "x"}, {"login.uris.0.uri", "x"}, {"login.uris.0.match", 2}, {"login.uris.1.match", QVariant()},
            {"fields.1.name", "x"}, {"fields.1.value", ""}, {"fields.1.type", 2}, {"fields.2.linkedId", 101}, {"fields.2.value", "x"}};
        QList<QVariant> before;
        for (const auto &[path, value] : edits) {
            before << draft->value(path);
            QVERIFY2(draft->set(path, value), qPrintable(path));
            QVERIFY2(draft->dirty(), qPrintable(path));
        }
        for (qsizetype i = 0; i < edits.size(); ++i) {
            QVERIFY(draft->dirty());
            QVERIFY(draft->set(edits[i].first, before[i]));
        }
        UNCHANGED(draft, login());

        QVERIFY(draft->addRow("login.uris"));
        QVERIFY(draft->dirty());
        QVERIFY(draft->removeRow("login.uris", 2));
        UNCHANGED(draft, login());
        // Typed again just as it was. The one with a key we don't know is lost.
        QVERIFY(draft->removeRow("fields", 2) && draft->removeRow("fields", 1));
        QVERIFY(draft->addRow("fields") && draft->set("fields.1.name", "Team") && draft->set("fields.1.value", "Red"));
        QVERIFY(draft->addRow("fields") && draft->set("fields.2.name", "Signs in with") && draft->set("fields.2.type", 3)
                && draft->set("fields.2.linkedId", 100));
        UNCHANGED(draft, login());
        QVERIFY(draft->removeRow("login.uris", 1) && draft->addRow("login.uris"));
        QVERIFY(draft->set("login.uris.1.uri", "https://b.example") && draft->set("login.uris.1.match", 3));
        QVERIFY(draft->dirty());
    }

    void emptyKeepsItsForm() {
        for (const QJsonObject &json : {QJsonObject{{"id", "x"}, {"type", 1}, {"name", "X"}},
                                        QJsonObject{{"id", "x"}, {"type", 1}, {"name", "X"}, {"login", null}, {"notes", null},
                                                    {"fields", null}, {"favorite", null}, {"folderId", null}},
                                        QJsonObject{{"id", "x"}, {"type", 1}, {"name", "X"}, {"notes", ""}, {"folderId", ""},
                                                    {"fields", QJsonArray{}}, {"login", QJsonObject{{"uris", null}, {"username", ""}}}}}) {
            const Edit draft = edit(json);
            for (const char *path : {"notes", "folderId", "login.username", "login.password"}) {
                QVERIFY(draft->set(path, ""));
                UNCHANGED(draft, json);
                QVERIFY(draft->set(path, "x"));
                QVERIFY(draft->dirty());
                QVERIFY(draft->set(path, QVariant()));
                UNCHANGED(draft, json);
            }
            QVERIFY(draft->set("favorite", false));
            for (const char *list : {"login.uris", "fields"}) {
                QVERIFY(draft->addRow(list));
                QVERIFY(draft->dirty());
                QVERIFY(draft->removeRow(list, 0));
            }
            UNCHANGED(draft, json);
        }
        // Cleared text is sent as such.
        const Edit draft = edit(login());
        draft->set("login.password", "");
        QCOMPARE(own(draft->toJson())["password"], QJsonValue(""));
    }

    // `bw` keeps its own rows if the list is null or missing.
    void emptiedListIsSentEmpty() {
        const Edit draft = edit(login());
        while (draft->value("fields").toInt() > 0)
            QVERIFY(draft->removeRow("fields", 0));
        while (draft->value("login.uris").toInt() > 0)
            QVERIFY(draft->removeRow("login.uris", 0));
        QCOMPARE(draft->toJson()["fields"], QJsonValue(QJsonArray()));
        QCOMPARE(own(draft->toJson())["uris"], QJsonValue(QJsonArray()));
        QVERIFY(draft->rebase(newer(login()), {}));
        QCOMPARE(draft->toJson()["fields"], QJsonValue(QJsonArray()));
    }

    void textIsKeptAsTyped() {
        const Edit draft = edit(login());
        const QString text = QString::fromUtf8("  a\r\nb\rc\n\n\te\xcc\x81 \xc3\xa9 \xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x92\xbb \xe2\x80\xa8 ") + QChar(0) + "x ";
        for (const char *path : {"name", "notes", "login.password", "fields.0.value", "login.uris.0.uri"}) {
            QVERIFY(draft->set(path, text));
            QVERIFY(draft->value(path).toString() == text);
        }
        QVERIFY(draft->toJson()["notes"].toString() == text);
        QVERIFY(draft->toJson()["fields"][0]["value"].toString() == text);
        // An accent written another way is a change.
        const QJsonObject json = login({{"name", QString::fromUtf8("e\xcc\x81")}});
        const Edit accent = edit(json);
        accent->set("name", QString::fromUtf8("\xc3\xa9"));
        QVERIFY(accent->dirty());
    }

    void rowsAreAddedAndRemoved() {
        const Edit draft = edit(login());
        QVERIFY(draft->removeRow("fields", 0));
        QCOMPARE(draft->value("fields.0.name"), QVariant("Team"));
        QVERIFY(draft->addRow("fields"));
        QVERIFY(draft->set("fields.2.name", "New") && draft->set("fields.2.value", "v"));
        QCOMPARE(pairs(draft->toJson()), QStringList({"Team=Red", "Signs in with=", "New=v"}));
        QCOMPARE(draft->toJson()["fields"][2], QJsonValue(custom("New", "v")));
        QVERIFY(draft->addRow("login.uris"));
        QVERIFY(draft->set("login.uris.2.uri", "https://n.example"));
        QCOMPARE(own(draft->toJson())["uris"][2], QJsonValue(site("https://n.example")));
    }

    void needsAName() {
        const Edit draft = edit(login());
        QCOMPARE(draft->problems(), none);
        for (const char *name : {"", "  "}) {
            draft->set("name", name);
            QCOMPARE(draft->problems(), QStringList{"The item needs a name."});
        }
        QCOMPARE(Edit(Draft::create(Item::SecureNote, {}))->problems().size(), 1);
        const Edit bank = edit(card({}));
        for (const char *month : {"", "1", "01", "9", "10", "12"}) {
            bank->set("card.expMonth", month);
            QCOMPARE(bank->problems(), none);
        }
        for (const char *month : {"0", "00", "13", "1 ", "-1", "May", "001", "1.5", "\xd9\xa1"}) {
            bank->set("card.expMonth", month);
            QCOMPARE(bank->problems(), QStringList{"The expiry month must be a number from 1 to 12."});
        }
        bank->set("name", "");
        QCOMPARE(bank->problems().size(), 2);
    }

    void newItemHasRequiredShape_data() {
        QTest::addColumn<int>("type");
        QTest::addColumn<QString>("part");
        QTest::addColumn<QString>("path");
        QTest::newRow("login") << 1 << "login" << "login.username";
        QTest::newRow("note") << 2 << "secureNote" << "notes";
        QTest::newRow("card") << 3 << "card" << "card.number";
        QTest::newRow("identity") << 4 << "identity" << "identity.lastName";
    }
    // As in SAMPLES of tests/live/check_bw.py.
    void newItemHasRequiredShape() {
        QFETCH(int, type);
        QFETCH(QString, part);
        QFETCH(QString, path);
        const Edit draft(Draft::create(type, "f-1"));
        QVERIFY(draft && draft->isNew() && !draft->dirty());
        QCOMPARE(draft->value("folderId"), QVariant("f-1"));
        QVERIFY(draft->set("name", "N") && draft->set(path, "v"));
        QVERIFY(draft->dirty());
        const QJsonObject json = draft->toJson();
        QVERIFY(!json.contains("id") && !json.contains("revisionDate"));
        QCOMPARE(json["type"], QJsonValue(type));
        QCOMPARE(json["name"], QJsonValue("N"));
        QCOMPARE(json["folderId"], QJsonValue("f-1"));
        QCOMPARE(json["favorite"], QJsonValue(false));
        QCOMPARE(json["reprompt"], QJsonValue(0));
        QCOMPARE(json["fields"], QJsonValue(QJsonArray()));
        QVERIFY(json.contains("organizationId") && json["organizationId"].isNull() && json.contains("notes"));
        for (const char *other : {"login", "secureNote", "card", "identity"}) {
            QVERIFY(json.contains(other));
            QCOMPARE(json[other].isObject(), part == other);
        }
        if (type == 1)
            QCOMPARE(json["login"]["uris"], QJsonValue(QJsonArray()));
        if (type == 2)
            QCOMPARE(json["secureNote"], QJsonValue(QJsonObject{{"type", 0}}));
        QVERIFY(Edit(Draft::create(type, {}))->toJson()["folderId"].isNull());
    }

    void otherTypesAreNotMade() {
        for (const int type : {-1, 0, 5, 6, 99})
            QVERIFY(!Edit(Draft::create(type, {})));
    }

    void compareListsOnlyRealDifferences() {
        const Edit draft = edit(login());
        QCOMPARE(paths(draft->compare(newer(login(), {{"name", "Theirs"}}))), none);
        draft->set("name", "Mine");
        draft->set("notes", "same");
        draft->set("login.username", "me");
        draft->set("favorite", true);
        QCOMPARE(paths(draft->compare(login())), none);
        QCOMPARE(paths(draft->compare(newer(login(), {{"notes", "same"}, {"favorite", true}}, {{"password", "other"}}))), none);
        QCOMPARE(paths(draft->compare(newer(login(), {{"name", "Theirs"}, {"notes", "same"}}, {{"username", "them"}}))),
                 QStringList({"name", "login.username"}));

        // Nothing, in all its forms.
        QJsonObject bare = newer(login());
        bare.remove("notes");
        bare["login"] = with(own(bare), {{"totp", ""}});
        draft->set("notes", "mine");
        draft->set("login.totp", "SEED");
        QCOMPARE(paths(draft->compare(bare)), none);
        const Edit cleared = edit(login({{"notes", "old"}}));
        cleared->set("notes", "");
        cleared->removeRow("fields", 0), cleared->removeRow("fields", 0), cleared->removeRow("fields", 0);
        bare.remove("fields");
        QCOMPARE(paths(cleared->compare(bare)), none);
        bare["fields"] = null;
        QCOMPARE(paths(cleared->compare(bare)), none);
        QVERIFY(cleared->rebase(bare, {}));
        UNCHANGED(cleared, bare);
    }

    void differencesSayWhatTheyAre() {
        const Edit draft = edit(login());
        draft->set("favorite", true);
        draft->set("login.password", "mine-pw");
        draft->set("login.totp", "MINE");
        draft->set("notes", "mine");
        draft->set("login.uris.0.match", 1);
        draft->set("folderId", "f-2");
        QJsonObject theirs = newer(login(), {{"notes", "theirs"}, {"folderId", null}},
                                   {{"password", "their-pw"}, {"totp", "THEIRS"},
                                    {"uris", QJsonArray{site("https://a.example", 0)}}});
        const auto all = draft->compare(theirs);
        QCOMPARE(paths(all), QStringList({"folderId", "login.password", "login.totp", "login.uris", "notes"}));
        QCOMPARE(all[0].mine + '|' + all[0].theirs + '|' + all[0].label, QString("f-2||Folder"));
        QVERIFY(all[1].secret && all[1].label == "Password" && all[1].mine == "mine-pw" && all[1].theirs == "their-pw");
        QVERIFY(all[2].secret);
        QCOMPARE(all[3].mine, QString("https://a.example (Host)\nhttps://b.example (Exact)"));
        QCOMPARE(all[3].theirs, QString("https://a.example (Base domain)"));
        QVERIFY(!all[0].secret && !all[3].secret && !all[4].secret);
        // Asking again on either side makes the notes secret.
        theirs["reprompt"] = 1;
        QVERIFY(draft->compare(theirs)[4].secret);
        const Edit asking = edit(login({{"reprompt", 1}}));
        asking->set("notes", "mine");
        QVERIFY(asking->compare(newer(login(), {{"notes", "theirs"}}))[0].secret);
    }

    void customFieldsAreSecretIfAnyIs() {
        const auto secret = [](int before, int mine, int theirs, int reprompt) {
            const Edit draft = edit(login({{"fields", QJsonArray{custom("a", "1", before)}}}));
            draft->set("fields.0.value", "2");
            draft->set("fields.0.type", mine);
            const auto all = draft->compare(newer(login(), {{"fields", QJsonArray{custom("a", "3", theirs)}}, {"reprompt", reprompt}}));
            return all.size() == 1 && all[0].path == "fields" ? int(all[0].secret) : -1;
        };
        QCOMPARE(secret(0, 0, 0, 0), 0);
        QCOMPARE(secret(1, 0, 0, 0), 1);
        QCOMPARE(secret(0, 1, 0, 0), 1);
        QCOMPARE(secret(0, 0, 1, 0), 1);
        QCOMPARE(secret(0, 0, 0, 1), 1);
        const Edit draft = edit(login());
        draft->set("fields.2.linkedId", 101);
        draft->set("fields.1.type", 2);
        const auto all = draft->compare(newer(login(), {{"fields", QJsonArray{custom("Signs in with", "x")}}}));
        QCOMPARE(all.value(0).mine, QString("PIN: 1111 (hidden)\nTeam: Red (checkbox)\nSigns in with: Password (linked)"));
        QCOMPARE(all.value(0).theirs, QString("Signs in with: x"));
    }

    void rebaseTakesTheirRevision() {
        const Edit draft = edit(login());
        draft->set("name", "Mine");
        draft->set("login.username", "me");
        draft->set("notes", "my notes");
        draft->set("login.uris.0.uri", "https://mine.example");
        const QJsonObject theirs = newer(login(), {{"name", "Theirs"}, {"newer", QJsonObject{{"a", 1}}}, {"passwordHistory", QJsonArray{}}},
                                         {{"username", "them"}, {"password", "their-pw"}, {"newInLogin", 5}});
        QCOMPARE(paths(draft->compare(theirs)), QStringList({"name", "login.username"}));
        QVERIFY(draft->rebase(theirs, {"login.username", "login.password", "nonsense", "fields"}));

        QJsonArray uris = own(login())["uris"].toArray();
        uris[0] = site("https://mine.example");
        const QJsonObject expected = with(theirs, {{"notes", "my notes"},
                                                   {"login", with(own(theirs), {{"username", "me"}, {"uris", uris}})}});
        QVERIFY2(draft->toJson() == expected, QJsonDocument(draft->toJson()).toJson());
        QVERIFY(draft->dirty());
        QCOMPARE(paths(draft->compare(theirs)), none);
        // Now it is measured against theirs.
        draft->set("login.username", "them");
        draft->set("notes", "");
        draft->set("login.uris.0.uri", "https://a.example");
        UNCHANGED(draft, theirs);
    }

    void rebaseWithNothingOfMineIsTheirs() {
        const Edit draft = edit(login());
        const QJsonObject theirs = newer(login(), {{"name", "T"}, {"fields", QJsonArray{custom("z", "1")}}}, {{"uris", null}});
        QVERIFY(draft->rebase(theirs, {"name", "fields"}));
        UNCHANGED(draft, theirs);
        QCOMPARE(draft->value("fields"), QVariant(1));
        draft->set("name", "Mine");
        QVERIFY(draft->rebase(newer(theirs, {{"name", "Mine"}}), {}));
        QVERIFY(!draft->dirty());
        // Theirs was not chosen over mine, so mine goes.
        draft->set("name", "A");
        QVERIFY(draft->rebase(newer(theirs, {{"name", "B"}}), {}));
        QCOMPARE(draft->value("name"), QVariant("B"));
        QVERIFY(!draft->dirty());
    }

    void anotherItemIsNotTaken() {
        const Edit draft = edit(login());
        draft->set("name", "Mine");
        const QJsonObject before = draft->toJson();
        for (const QJsonObject &other : {QJsonObject{}, login({{"id", "item-2"}}), login({{"type", 3}}), login({{"id", null}})}) {
            QVERIFY(draft->compare(other).isEmpty());
            QVERIFY(!draft->rebase(other, {"name"}));
            QVERIFY(draft->toJson() == before);
        }
        // A new one may turn out to have been saved.
        const Edit made(Draft::create(Item::Login, {}));
        made->set("name", "N");
        made->set("notes", "more");
        QVERIFY(made->rebase(login({{"name", "N"}}), {}));
        QVERIFY(!made->isNew() && made->dirty());
        QCOMPARE(made->toJson()["id"], QJsonValue("item-1"));
        QCOMPARE(made->toJson()["notes"], QJsonValue("more"));
    }

    void rowsMerge_data() {
        QTest::addColumn<QStringList>("before");
        QTest::addColumn<QStringList>("edits"); // "-1" removes, "+a=1" adds, "0a=1" sets
        QTest::addColumn<QStringList>("theirs");
        QTest::addColumn<QStringList>("merged"); // "?" if it is a difference
        const QStringList three{"a=1", "b=2", "c=3"}, clash{"?"};
        const auto row = [&](const char *name, const QStringList &before, const QStringList &edits, const QStringList &theirs,
                             const QStringList &merged) { QTest::newRow(name) << before << edits << theirs << merged; };
        row("they removed the first, I edited the last", three, {"2c=9"}, {"b=2", "c=3"}, {"b=2", "c=9"});
        row("they added at the top, I edited", three, {"1b=9"}, {"x=0", "a=1", "b=2", "c=3"}, {"x=0", "a=1", "b=9", "c=3"});
        row("they moved, I edited", three, {"0a=9"}, {"c=3", "b=2", "a=1"}, {"c=3", "b=2", "a=9"});
        row("they moved, I renamed", three, {"0z=1"}, {"c=3", "b=2", "a=1"}, {"c=3", "b=2", "z=1"});
        row("each edited another", three, {"0a=9"}, {"a=1", "b=8", "c=3"}, {"a=9", "b=8", "c=3"});
        row("I removed one, they edited another", three, {"-0"}, {"a=1", "b=8", "c=3"}, {"b=8", "c=3"});
        row("I removed one, they removed another", three, {"-0"}, {"a=1", "c=3"}, {"c=3"});
        row("both removed the same, I edited", three, {"-0", "0b=9"}, {"b=2", "c=3"}, {"b=9", "c=3"});
        row("both added", three, {"+x=1"}, {"a=1", "b=2", "c=3", "y=1"}, {"a=1", "b=2", "c=3", "y=1", "x=1"});
        row("both added the same, I edited", three, {"+x=1", "0a=9"}, {"a=1", "b=2", "c=3", "x=1"}, {"a=9", "b=2", "c=3", "x=1"});
        row("both edited alike, I added", three, {"0z=9", "+x=1"}, {"z=9", "b=2", "c=3"}, {"z=9", "b=2", "c=3", "x=1"});
        row("I added, they rewrote", three, {"+x=1"}, {"q=1"}, {"q=1", "x=1"});
        row("into nothing", {}, {"+x=1"}, {"y=1"}, {"y=1", "x=1"});
        row("equal names, each its own", {"n=1", "n=2", "n=3"}, {"1n=9"}, {"n=3", "n=1", "n=2"}, {"n=3", "n=1", "n=9"});
        row("equal names, one removed there", {"n=1", "n=2", "n=3"}, {"2n=9"}, {"n=2", "n=3"}, {"n=2", "n=9"});
        row("equal rows, both kept there", {"n=1", "n=1"}, {"1n=2"}, {"n=1", "n=1", "x=1"}, {"n=1", "n=2", "x=1"});

        row("both edited one", three, {"0a=9"}, {"a=8", "b=2", "c=3"}, clash);
        row("I renamed, they set its value", three, {"0z=1"}, {"a=8", "b=2", "c=3"}, clash);
        row("I set its value, they renamed", three, {"0a=9"}, {"z=1", "b=2", "c=3"}, clash);
        row("I edited what they removed", three, {"0a=9"}, {"b=2", "c=3"}, clash);
        row("I removed what they edited", three, {"-0"}, {"a=8", "b=2", "c=3"}, clash);
        row("I removed what they may have renamed", three, {"-0"}, {"z=1", "b=2", "c=3"}, clash);
        row("both added one name", three, {"+x=1"}, {"a=1", "b=2", "c=3", "x=2"}, clash);
        row("I renamed to what they added", three, {"0x=1"}, {"a=1", "b=2", "c=3", "x=2"}, clash);
        row("equal rows, one removed there", {"n=1", "n=1"}, {"0n=2"}, {"n=1"}, clash);
        row("equal names, which one is unsure", {"n=1", "n=2"}, {"0n=9"}, {"n=3", "n=2"}, clash);
        row("equal names, one removed, one unsure", {"n=1", "n=2"}, {"-0"}, {"n=2", "n=3"}, clash);
    }
    void rowsMerge() {
        QFETCH(QStringList, before);
        QFETCH(QStringList, edits);
        QFETCH(QStringList, theirs);
        QFETCH(QStringList, merged);
        const Edit draft = edit(withFields(before));
        for (const QString &one : edits) {
            if (one[0] == '-') {
                QVERIFY(draft->removeRow("fields", one.mid(1).toInt()));
                continue;
            }
            const bool added = one[0] == '+';
            if (added)
                QVERIFY(draft->addRow("fields"));
            const QString row = QString("fields.%1.").arg(added ? draft->value("fields").toInt() - 1 : one.left(1).toInt());
            QVERIFY(draft->set(row + "name", one.mid(1).section('=', 0, 0)));
            QVERIFY(draft->set(row + "value", one.section('=', 1)));
        }
        const QStringList mine = pairs(draft->toJson());
        const QJsonObject server = newer(withFields(theirs));
        const bool clash = merged == QStringList{"?"};
        QCOMPARE(paths(draft->compare(server)), clash ? QStringList{"fields"} : none);
        QVERIFY(draft->rebase(server, {"fields"}));
        QCOMPARE(pairs(draft->toJson()), clash ? mine : merged);
        QCOMPARE(draft->toJson()["revisionDate"], server["revisionDate"]);
        QCOMPARE(draft->dirty(), pairs(draft->toJson()) != theirs);
        // The same again changes nothing more.
        QCOMPARE(paths(draft->compare(server)), none);
        const QJsonObject once = draft->toJson();
        QVERIFY(draft->rebase(server, {}));
        QVERIFY(draft->toJson() == once);
    }

    void websitesMergeToo() {
        const Edit draft = edit(login());
        draft->set("login.uris.1.match", 5);
        QJsonArray theirs = own(login())["uris"].toArray();
        theirs.prepend(site("https://first.example"));
        QJsonObject row = theirs[2].toObject();
        row["addedThere"] = null;
        theirs[2] = row;
        const QJsonObject server = newer(login(), {}, {{"uris", theirs}});
        QCOMPARE(paths(draft->compare(server)), none);
        QVERIFY(draft->rebase(server, {}));
        QCOMPARE(sites(draft->toJson()), QStringList({"https://first.example", "https://a.example", "https://b.example"}));
        row["match"] = 5;
        QCOMPARE(own(draft->toJson())["uris"][2], QJsonValue(row));
    }

    void rowsKeepTheirForm() {
        const QJsonObject bare{{"uri", "https://a.example"}}, plain{{"uri", "https://b.example"}};
        const QJsonObject json = login({}, {{"uris", QJsonArray{bare, plain}}});
        const auto row = [](const Edit &draft, int index) { return own(draft->toJson())["uris"].toArray()[index].toObject(); };
        const Edit draft = edit(json);
        draft->set("login.uris.1.uri", "https://mine.example");
        draft->set("login.uris.0.match", 3);
        draft->set("login.uris.0.match", QVariant());
        QCOMPARE(row(draft, 0), bare);
        // The server now says nothing in another way. That is no change, but it is what goes back.
        const QJsonObject said{{"uri", "https://a.example"}, {"match", null}, {"new", null}};
        QVERIFY(draft->rebase(newer(json, {}, {{"uris", QJsonArray{said, with(plain, {{"new", null}})}}}), {}));
        QCOMPARE(row(draft, 0), said);
        QCOMPARE(row(draft, 1), QJsonObject({{"uri", "https://mine.example"}, {"new", null}}));

        // A row taken away and typed again is the original's own once more.
        const Edit again = edit(json);
        again->removeRow("login.uris", 1);
        again->addRow("login.uris");
        again->set("login.uris.1.uri", "https://b.example");
        UNCHANGED(again, json);
        again->set("login.uris.0.uri", "https://mine.example");
        QCOMPARE(row(again, 1), plain);
        const QJsonObject theirs = newer(json, {}, {{"uris", QJsonArray{bare, site("https://b.example", 5)}}});
        QCOMPARE(paths(again->compare(theirs)), none);
        QVERIFY(again->rebase(theirs, {}));
        QCOMPARE(row(again, 1)["match"], QJsonValue(5));
    }

    // Kept whole, my order is a change of its own that a later one must not undo.
    void orderKeptAsMineStays() {
        const Edit draft = edit(withFields({"a=1", "b=2"}));
        draft->set("fields.0.value", "9");
        const QJsonObject theirs = newer(withFields({"b=2", "a=8"}));
        QVERIFY(draft->rebase(theirs, {"fields"}));
        QCOMPARE(pairs(draft->toJson()), QStringList({"a=9", "b=2"}));
        QCOMPARE(paths(draft->compare(newer(theirs, {{"name", "T"}}))), none);
        QCOMPARE(paths(draft->compare(newer(theirs, {{"fields", withFields({"b=2", "a=8", "c=1"})["fields"]}}))), QStringList{"fields"});
        QVERIFY(draft->rebase(newer(theirs, {{"name", "T"}}), {}));
        QCOMPARE(pairs(draft->toJson()), QStringList({"a=9", "b=2"}));
    }

    void differenceChosenAsTheirsIsTheirs() {
        const Edit draft = edit(withFields({"a=1", "b=2"}));
        draft->set("fields.0.value", "9");
        const QJsonObject theirs = newer(withFields({"a=8", "b=2"}));
        QVERIFY(draft->rebase(theirs, {}));
        UNCHANGED(draft, theirs);
    }

    void randomEditsNeverLoseAnything();
};

namespace {

struct Random {
    QRandomGenerator generator;
    int serial = 0;

    int below(int n) { return generator.bounded(n); }
    bool chance(int percent) { return below(100) < percent; }
    // Some repeat, most don't.
    QString text() { return chance(25) ? QString("r%1").arg(below(3)) : QString("v%1").arg(++serial); }
    QJsonValue maybe() { return chance(15) ? null : QJsonValue(chance(10) ? QString() : text()); }

    // An unknown key travels with its row, so rows can be told apart afterwards.
    QJsonObject row(bool isSite) {
        QJsonObject json = isSite ? site(text(), chance(50) ? null : QJsonValue(below(6)))
                                  : QJsonObject{{"name", chance(40) ? QString("n%1").arg(below(3)) : text()},
                                                {"value", maybe()}, {"type", below(3)}};
        ++serial;
        if (chance(50))
            json["unknown" + QString::number(serial)] = serial;
        return json;
    }
    QJsonArray rows(bool isSite) {
        QJsonArray all;
        for (int i = below(5); i > 0; --i)
            all << row(isSite);
        return all;
    }
    QJsonObject item() {
        QJsonObject json = login({{"fields", rows(false)}, {"notes", maybe()}, {"folderId", maybe()}, {"favorite", chance(50)}},
                                 {{"uris", rows(true)}, {"username", maybe()}, {"totp", maybe()}, {"password", maybe()}});
        for (const char *key : {"notes", "folderId", "fields", "favorite"})
            if (chance(10))
                json.remove(key);
        return json;
    }
    // What another program might do to it.
    QJsonArray changed(QJsonArray rows, bool isSite) {
        for (int i = below(4); i > 0; --i) {
            const int what = below(4), at = rows.isEmpty() ? 0 : below(int(rows.size()));
            if (what == 0 || rows.isEmpty()) {
                rows.insert(at, row(isSite));
            } else if (what == 1) {
                rows.removeAt(at);
            } else if (what == 2) {
                const QJsonValue moved = rows.takeAt(at);
                rows.insert(below(int(rows.size()) + 1), moved);
            } else {
                QJsonObject json = rows[at].toObject();
                json[isSite ? "uri" : chance(30) ? "name" : "value"] = text();
                rows[at] = json;
            }
        }
        return rows;
    }
    QJsonObject changed(QJsonObject json) {
        json["revisionDate"] = QString("revision %1").arg(++serial);
        for (const char *key : {"name", "notes", "folderId"})
            if (chance(25))
                json[key] = maybe();
        if (chance(25))
            json["favorite"] = chance(50);
        ++serial;
        if (chance(30))
            json["extra" + QString::number(serial)] = serial;
        QJsonObject part = own(json);
        for (const char *key : {"username", "password", "totp"})
            if (chance(25))
                part[key] = maybe();
        if (chance(50))
            part["uris"] = changed(part["uris"].toArray(), true);
        json["login"] = part;
        if (chance(50))
            json["fields"] = changed(json["fields"].toArray(), false);
        return json;
    }
    void change(Draft &draft) {
        for (const char *path : {"name", "notes", "folderId", "login.username", "login.password", "login.totp"})
            if (chance(25))
                draft.set(path, chance(15) ? QString() : text());
        if (chance(25))
            draft.set("favorite", chance(50));
        for (const QString list : {"login.uris", "fields"}) {
            for (int i = chance(50) ? below(4) : 0; i > 0; --i) {
                const int count = draft.value(list).toInt(), what = below(3), at = count ? below(count) : 0;
                if (what == 0 || !count) {
                    draft.addRow(list);
                    draft.set(QString("%1.%2.%3").arg(list).arg(count).arg(list == "fields" ? "name" : "uri"), text());
                    if (list == "fields")
                        draft.set(QString("fields.%1.value").arg(count), text());
                } else if (what == 1) {
                    draft.removeRow(list, at);
                } else {
                    draft.set(QString("%1.%2.%3").arg(list).arg(at).arg(list != "fields" ? "uri" : chance(30) ? "name" : "value"), text());
                }
            }
        }
    }
};

QString plain(const QJsonValue &value) {
    return value.isBool() ? (value.toBool() ? "true" : "") : value.toString();
}
QJsonValue at(const QJsonObject &json, const QString &path) {
    return path.startsWith("login.") ? own(json)[path.mid(6)] : json[path];
}
QByteArray shown(const QJsonValue &row) {
    QJsonObject json = row.toObject(); // nothing, however it is said, left out
    for (const QString &key : json.keys())
        if (json[key].isNull() || json[key] == QJsonValue(""))
            json.remove(key);
    return QJsonDocument(json).toJson(QJsonDocument::Compact);
}
QMap<QByteArray, int> counted(const QJsonValue &rows) {
    QMap<QByteArray, int> all;
    for (const QJsonValue &row : rows.toArray())
        ++all[shown(row)];
    return all;
}

} // namespace

void DraftTests::randomEditsNeverLoseAnything() {
    const quint32 seed = qEnvironmentVariableIntValue("DRAFT_SEED");
    int merges = 0, clashes = 0;
    for (quint32 round = 0; round < 5000; ++round) {
        Random random{QRandomGenerator(seed + round)};
        const QByteArray where = "round " + QByteArray::number(seed + round);
        const QJsonObject before = random.item(), theirs = random.changed(before);
        const Edit draft = edit(before);
        random.change(*draft);
        const QJsonObject mine = draft->toJson();
        QVERIFY2(draft->dirty() == (mine != before), where);

        const QStringList differing = paths(draft->compare(theirs));
        QStringList kept;
        for (const QString &path : differing)
            if (random.chance(50))
                kept << path;
        QVERIFY2(draft->rebase(theirs, kept), where);
        const QJsonObject result = draft->toJson();
        QVERIFY2(draft->compare(theirs).isEmpty(), where);
        QVERIFY2(draft->dirty() == (result != theirs), where);

        // Nothing of theirs is gone or altered, but for the paths checked below.
        const QStringList texts{"name", "notes", "folderId", "favorite", "login.username", "login.password", "login.totp"};
        const QStringList lists{"login.uris", "fields"};
        for (const QString &part : {QString(), QString("login.")}) {
            const QJsonObject from = part.isEmpty() ? theirs : own(theirs), to = part.isEmpty() ? result : own(result);
            for (auto it = from.begin(); it != from.end(); ++it) {
                QVERIFY2(to.contains(it.key()), where);
                const QString path = part + it.key();
                if (path != "login" && !texts.contains(path) && !lists.contains(path))
                    QVERIFY2(to[it.key()] == it.value(), where);
            }
        }
        for (const QString &path : texts) {
            const QString b = plain(at(before, path)), m = plain(at(mine, path)), t = plain(at(theirs, path));
            const bool differs = m != b && t != b && m != t;
            QVERIFY2(differing.contains(path) == differs, where + ' ' + path.toUtf8());
            const QString expected = differs ? (kept.contains(path) ? m : t) : m != b ? m : t;
            QVERIFY2(plain(at(result, path)) == expected, where + ' ' + path.toUtf8());
        }
        for (const QString &path : lists) {
            const auto b = counted(at(before, path)), m = counted(at(mine, path)), t = counted(at(theirs, path)),
                       r = counted(at(result, path));
            const QByteArray what = where + ' ' + path.toUtf8();
            if (differing.contains(path)) {
                ++clashes;
                QVERIFY2(at(kept.contains(path) ? mine : theirs, path).toArray() == at(result, path).toArray(), what);
                continue;
            }
            if (m != b && t != b)
                ++merges;
            // Every row is whole one of the three's, and a row either side
            // made or changed is there. One that is gone, a side took away.
            for (auto it = r.begin(); it != r.end(); ++it)
                QVERIFY2(m.contains(it.key()) || t.contains(it.key()), what);
            for (const auto &side : {m, t})
                for (auto it = side.begin(); it != side.end(); ++it)
                    if (it.value() > b.value(it.key()))
                        QVERIFY2(r.value(it.key()) > 0, what);
            for (auto it = b.begin(); it != b.end(); ++it)
                if (m.value(it.key()) >= it.value() && t.value(it.key()) >= it.value())
                    QVERIFY2(r.value(it.key()) >= it.value(), what);
        }
    }
    QVERIFY2(merges > 100 && clashes > 100, "The random edits say too little.");
}

QTEST_GUILESS_MAIN(DraftTests)
#include "tst_draft.moc"
