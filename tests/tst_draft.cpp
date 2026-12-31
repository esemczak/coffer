#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRandomGenerator>
#include <QtTest>

#include <functional>
#include <limits>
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
QStringList paths(const std::optional<Draft::Comparison> &comparison) {
    return comparison ? paths(comparison->differences()) : QStringList{"can't be compared"};
}
QList<Draft::Difference> differences(const Edit &draft, const QJsonObject &theirs) {
    const auto comparison = draft->compare(theirs);
    return comparison ? comparison->differences() : QList<Draft::Difference>();
}
// Keeps mine wherever one of these paths turns out to differ.
bool rebased(const Edit &draft, const QJsonObject &theirs, const QStringList &mineIfAsked) {
    const auto comparison = draft->compare(theirs);
    if (!comparison)
        return false;
    QStringList keepMine;
    for (const Draft::Difference &difference : comparison->differences())
        if (mineIfAsked.contains(difference.path))
            keepMine << difference.path;
    return draft->rebase(*comparison, keepMine);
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
        QVERIFY(draft->set("login.password", "x"));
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
        QVERIFY(draft->set("login.password", ""));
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
        QVERIFY(rebased(draft, newer(login()), {}));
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
        QVERIFY(accent->set("name", QString::fromUtf8("\xc3\xa9")));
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
            QVERIFY(draft->set("name", name));
            QCOMPARE(draft->problems(), QStringList{"The item needs a name."});
        }
        QCOMPARE(Edit(Draft::create(Item::SecureNote, {}))->problems().size(), 1);
        const Edit bank = edit(card({}));
        for (const char *month : {"", "1", "01", "9", "10", "12"}) {
            QVERIFY(bank->set("card.expMonth", month));
            QCOMPARE(bank->problems(), none);
        }
        for (const char *month : {"0", "00", "13", "1 ", "-1", "May", "001", "1.5", "\xd9\xa1"}) {
            QVERIFY(bank->set("card.expMonth", month));
            QCOMPARE(bank->problems(), QStringList{"The expiry month must be a number from 1 to 12."});
        }
        QVERIFY(bank->set("name", ""));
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
        QVERIFY(draft->set("name", "Mine"));
        QVERIFY(draft->set("notes", "same"));
        QVERIFY(draft->set("login.username", "me"));
        QVERIFY(draft->set("favorite", true));
        QCOMPARE(paths(draft->compare(login())), none);
        QCOMPARE(paths(draft->compare(newer(login(), {{"notes", "same"}, {"favorite", true}}, {{"password", "other"}}))), none);
        QCOMPARE(paths(draft->compare(newer(login(), {{"name", "Theirs"}, {"notes", "same"}}, {{"username", "them"}}))),
                 QStringList({"name", "login.username"}));

        // Nothing, in all its forms.
        QJsonObject bare = newer(login());
        bare.remove("notes");
        bare["login"] = with(own(bare), {{"totp", ""}});
        QVERIFY(draft->set("notes", "mine"));
        QVERIFY(draft->set("login.totp", "SEED"));
        QCOMPARE(paths(draft->compare(bare)), none);
        const Edit cleared = edit(login({{"notes", "old"}}));
        QVERIFY(cleared->set("notes", ""));
        QVERIFY(cleared->removeRow("fields", 0) && cleared->removeRow("fields", 0) && cleared->removeRow("fields", 0));
        bare.remove("fields");
        QCOMPARE(paths(cleared->compare(bare)), none);
        bare["fields"] = null;
        QCOMPARE(paths(cleared->compare(bare)), none);
        QVERIFY(rebased(cleared, bare, {}));
        UNCHANGED(cleared, bare);
    }

    void differencesSayWhatTheyAre() {
        const Edit draft = edit(login());
        QVERIFY(draft->set("favorite", true));
        QVERIFY(draft->set("login.password", "mine-pw"));
        QVERIFY(draft->set("login.totp", "MINE"));
        QVERIFY(draft->set("notes", "mine"));
        QVERIFY(draft->set("login.uris.0.match", 1));
        QVERIFY(draft->set("folderId", "f-2"));
        QJsonObject theirs = newer(login(), {{"notes", "theirs"}, {"folderId", null}},
                                   {{"password", "their-pw"}, {"totp", "THEIRS"},
                                    {"uris", QJsonArray{site("https://a.example", 0)}}});
        const auto all = differences(draft, theirs);
        QCOMPARE(paths(all), QStringList({"folderId", "login.password", "login.totp", "login.uris", "notes"}));
        QCOMPARE(all[0].mine + '|' + all[0].theirs + '|' + all[0].label, QString("f-2||Folder"));
        QVERIFY(all[1].secret && all[1].label == "Password" && all[1].mine == "mine-pw" && all[1].theirs == "their-pw");
        QVERIFY(all[2].secret);
        QCOMPARE(all[3].mine, QString("https://a.example (Host)\nhttps://b.example (Exact)"));
        QCOMPARE(all[3].theirs, QString("https://a.example (Base domain)"));
        QVERIFY(!all[0].secret && !all[3].secret && !all[4].secret);
        // Asking again on either side makes the notes secret.
        theirs["reprompt"] = 1;
        QVERIFY(differences(draft, theirs)[4].secret);
        const Edit asking = edit(login({{"reprompt", 1}}));
        QVERIFY(asking->set("notes", "mine"));
        QVERIFY(differences(asking, newer(login(), {{"notes", "theirs"}}))[0].secret);
    }

    void customFieldsAreSecretIfAnyIs() {
        const auto secret = [](int before, int mine, int theirs, int reprompt) {
            const Edit draft = edit(login({{"fields", QJsonArray{custom("a", "1", before)}}}));
            if (!draft->set("fields.0.value", "2") || !draft->set("fields.0.type", mine))
                return -1;
            const auto all = differences(draft, newer(login(), {{"fields", QJsonArray{custom("a", "3", theirs)}}, {"reprompt", reprompt}}));
            return all.size() == 1 && all[0].path == "fields" ? int(all[0].secret) : -1;
        };
        QCOMPARE(secret(0, 0, 0, 0), 0);
        QCOMPARE(secret(1, 0, 0, 0), 1);
        QCOMPARE(secret(0, 1, 0, 0), 1);
        QCOMPARE(secret(0, 0, 1, 0), 1);
        QCOMPARE(secret(0, 0, 0, 1), 1);
        const Edit draft = edit(login());
        QVERIFY(draft->set("fields.2.linkedId", 101));
        QVERIFY(draft->set("fields.1.type", 2));
        const auto all = differences(draft, newer(login(), {{"fields", QJsonArray{custom("Signs in with", "x")}}}));
        QCOMPARE(all.value(0).mine, QString("PIN: 1111 (hidden)\nTeam: Red (checkbox)\nSigns in with: Password (linked)"));
        QCOMPARE(all.value(0).theirs, QString("Signs in with: x"));
    }

    void rebaseTakesTheirRevision() {
        const Edit draft = edit(login());
        QVERIFY(draft->set("name", "Mine"));
        QVERIFY(draft->set("login.username", "me"));
        QVERIFY(draft->set("notes", "my notes"));
        QVERIFY(draft->set("login.uris.0.uri", "https://mine.example"));
        const QJsonObject theirs = newer(login(), {{"name", "Theirs"}, {"newer", QJsonObject{{"a", 1}}}, {"passwordHistory", QJsonArray{}}},
                                         {{"username", "them"}, {"password", "their-pw"}, {"newInLogin", 5}});
        QCOMPARE(paths(draft->compare(theirs)), QStringList({"name", "login.username"}));
        QVERIFY(rebased(draft, theirs, {"login.username"}));

        QJsonArray uris = own(login())["uris"].toArray();
        uris[0] = site("https://mine.example");
        const QJsonObject expected = with(theirs, {{"notes", "my notes"},
                                                   {"login", with(own(theirs), {{"username", "me"}, {"uris", uris}})}});
        QVERIFY2(draft->toJson() == expected, QJsonDocument(draft->toJson()).toJson());
        QVERIFY(draft->dirty());
        QCOMPARE(paths(draft->compare(theirs)), none);
        // Now it is measured against theirs.
        QVERIFY(draft->set("login.username", "them"));
        QVERIFY(draft->set("notes", ""));
        QVERIFY(draft->set("login.uris.0.uri", "https://a.example"));
        UNCHANGED(draft, theirs);
    }

    void rebaseWithNothingOfMineIsTheirs() {
        const Edit draft = edit(login());
        const QJsonObject theirs = newer(login(), {{"name", "T"}, {"fields", QJsonArray{custom("z", "1")}}}, {{"uris", null}});
        QVERIFY(rebased(draft, theirs, {"name", "fields"}));
        UNCHANGED(draft, theirs);
        QCOMPARE(draft->value("fields"), QVariant(1));
        QVERIFY(draft->set("name", "Mine"));
        QVERIFY(rebased(draft, newer(theirs, {{"name", "Mine"}}), {}));
        QVERIFY(!draft->dirty());
        // Theirs was not chosen over mine, so mine goes.
        QVERIFY(draft->set("name", "A"));
        QVERIFY(rebased(draft, newer(theirs, {{"name", "B"}}), {}));
        QCOMPARE(draft->value("name"), QVariant("B"));
        QVERIFY(!draft->dirty());
    }

    void anotherItemIsNotTaken() {
        const Edit draft = edit(login());
        QVERIFY(draft->set("name", "Mine"));
        const QJsonObject before = draft->toJson();
        for (const QJsonObject &other : {QJsonObject{}, login({{"id", "item-2"}}), login({{"type", 3}}), login({{"id", null}})}) {
            QVERIFY(!draft->compare(other));
            QVERIFY(!rebased(draft, other, {"name"}));
            QVERIFY(draft->toJson() == before);
        }
        // A new one may turn out to have been saved.
        const Edit made(Draft::create(Item::Login, {}));
        QVERIFY(made->set("name", "N"));
        QVERIFY(made->set("notes", "more"));
        QVERIFY(rebased(made, login({{"name", "N"}}), {}));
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
        QVERIFY(rebased(draft, server, {"fields"}));
        QCOMPARE(pairs(draft->toJson()), clash ? mine : merged);
        QCOMPARE(draft->toJson()["revisionDate"], server["revisionDate"]);
        QCOMPARE(draft->dirty(), pairs(draft->toJson()) != theirs);
        // The same again changes nothing more.
        QCOMPARE(paths(draft->compare(server)), none);
        const QJsonObject once = draft->toJson();
        QVERIFY(rebased(draft, server, {}));
        QVERIFY(draft->toJson() == once);
    }

    // Over a lock. A row that forgot which of the original's it was would count
    // as added, and theirs of the same as another.
    void storedDraftIsTheSame() {
        const QStringList before{"a=1", "b=2", "c=3", "d=4"};
        const Edit draft = edit(withFields(before));
        QVERIFY(draft->set("name", "Mine"));
        QVERIFY(draft->set("fields.2.value", "9")); // changed
        QVERIFY(draft->removeRow("fields", 0));
        QVERIFY(draft->addRow("fields"));
        QVERIFY(draft->set("fields.3.name", "x") && draft->set("fields.3.value", "1"));
        QVERIFY(draft->set("login.uris.1.match", 5)); // in the other list, nothing added or removed
        const QJsonObject stored = QJsonDocument::fromJson(QJsonDocument(draft->store()).toJson()).object();
        const Edit back(Draft::restore(stored));
        QVERIFY(back);
        QCOMPARE(back->store(), stored);
        QCOMPARE(back->toJson(), draft->toJson());
        QVERIFY(back->dirty() && !back->isNew());

        const auto both = [&](const QStringList &theirs, const QStringList &conflicts, const QStringList &merged) {
            const Edit one(Draft::restore(draft->store())), other(Draft::restore(stored));
            const QJsonObject server = newer(withFields(theirs));
            QCOMPARE(paths(draft->compare(server)), conflicts);
            QCOMPARE(paths(other->compare(server)), conflicts);
            QVERIFY(rebased(one, server, {}) && rebased(other, server, {}));
            QCOMPARE(pairs(other->toJson()), merged);
            QCOMPARE(other->toJson(), one->toJson());
            QCOMPARE(other->store(), one->store());
        };
        both({"d=4", "c=3", "b=2", "a=1"}, none, {"d=4", "c=9", "b=2", "x=1"}); // moved
        both({"a=1", "b=7", "c=3", "d=4", "y=1"}, none, {"b=7", "c=9", "d=4", "y=1", "x=1"});
        both({"a=1", "b=2", "c=8", "d=4"}, {"fields"}, {"a=1", "b=2", "c=8", "d=4"}); // theirs is taken
        both({"a=5", "b=2", "c=3", "d=4"}, {"fields"}, {"a=5", "b=2", "c=3", "d=4"});

        // What it is an edit of stays what undoing leads to.
        QVERIFY(back->set("login.uris.1.match", 3) && back->set("name", "Mail"));
        QVERIFY(back->set("fields.1.value", "3") && back->removeRow("fields", 3));
        QVERIFY(back->dirty()); // for the row that was removed
    }

    void websitesMergeToo() {
        const Edit draft = edit(login());
        QVERIFY(draft->set("login.uris.1.match", 5));
        QJsonArray theirs = own(login())["uris"].toArray();
        theirs.prepend(site("https://first.example"));
        QJsonObject row = theirs[2].toObject();
        row["addedThere"] = null;
        theirs[2] = row;
        const QJsonObject server = newer(login(), {}, {{"uris", theirs}});
        QCOMPARE(paths(draft->compare(server)), none);
        QVERIFY(rebased(draft, server, {}));
        QCOMPARE(sites(draft->toJson()), QStringList({"https://first.example", "https://a.example", "https://b.example"}));
        row["match"] = 5;
        QCOMPARE(own(draft->toJson())["uris"][2], QJsonValue(row));
    }

    void rowsKeepTheirForm() {
        const QJsonObject bare{{"uri", "https://a.example"}}, plain{{"uri", "https://b.example"}};
        const QJsonObject json = login({}, {{"uris", QJsonArray{bare, plain}}});
        const auto row = [](const Edit &draft, int index) { return own(draft->toJson())["uris"].toArray()[index].toObject(); };
        const Edit draft = edit(json);
        QVERIFY(draft->set("login.uris.1.uri", "https://mine.example"));
        QVERIFY(draft->set("login.uris.0.match", 3));
        QVERIFY(draft->set("login.uris.0.match", QVariant()));
        QCOMPARE(row(draft, 0), bare);
        // The server now says nothing in another way. That is no change, but it is what goes back.
        const QJsonObject said{{"uri", "https://a.example"}, {"match", null}, {"new", null}};
        QVERIFY(rebased(draft, newer(json, {}, {{"uris", QJsonArray{said, with(plain, {{"new", null}})}}}), {}));
        QCOMPARE(row(draft, 0), said);
        QCOMPARE(row(draft, 1), QJsonObject({{"uri", "https://mine.example"}, {"new", null}}));

        // A row taken away and typed again is the original's own once more.
        const Edit again = edit(json);
        QVERIFY(again->removeRow("login.uris", 1));
        QVERIFY(again->addRow("login.uris"));
        QVERIFY(again->set("login.uris.1.uri", "https://b.example"));
        UNCHANGED(again, json);
        QVERIFY(again->set("login.uris.0.uri", "https://mine.example"));
        QCOMPARE(row(again, 1), plain);
        const QJsonObject theirs = newer(json, {}, {{"uris", QJsonArray{bare, site("https://b.example", 5)}}});
        QCOMPARE(paths(again->compare(theirs)), none);
        QVERIFY(rebased(again, theirs, {}));
        QCOMPARE(row(again, 1)["match"], QJsonValue(5));
    }

    // Kept whole, my order is a change of its own that a later one must not undo.
    void orderKeptAsMineStays() {
        const Edit draft = edit(withFields({"a=1", "b=2"}));
        QVERIFY(draft->set("fields.0.value", "9"));
        const QJsonObject theirs = newer(withFields({"b=2", "a=8"}));
        QVERIFY(rebased(draft, theirs, {"fields"}));
        QCOMPARE(pairs(draft->toJson()), QStringList({"a=9", "b=2"}));
        QCOMPARE(paths(draft->compare(newer(theirs, {{"name", "T"}}))), none);
        QCOMPARE(paths(draft->compare(newer(theirs, {{"fields", withFields({"b=2", "a=8", "c=1"})["fields"]}}))), QStringList{"fields"});
        QVERIFY(rebased(draft, newer(theirs, {{"name", "T"}}), {}));
        QCOMPARE(pairs(draft->toJson()), QStringList({"a=9", "b=2"}));
    }

    void differenceChosenAsTheirsIsTheirs() {
        const Edit draft = edit(withFields({"a=1", "b=2"}));
        QVERIFY(draft->set("fields.0.value", "9"));
        const QJsonObject theirs = newer(withFields({"a=8", "b=2"}));
        QVERIFY(rebased(draft, theirs, {}));
        UNCHANGED(draft, theirs);
    }

    void cannotCompareIsNotNoConflict() {
        const Edit draft = edit(login());
        QVERIFY(draft->set("login.password", "mine"));
        const QJsonObject before = draft->toJson(), theirs = newer(login(), {}, {{"password", "theirs"}});
        QCOMPARE(paths(draft->compare(theirs)), QStringList{"login.password"});
        QVERIFY(!draft->compare({}));
        QVERIFY(!draft->compare(with(theirs, {{"type", 3}})));
        QVERIFY(!draft->compare(with(theirs, {{"name", QJsonArray{1}}})));
        QVERIFY(!draft->compare(with(theirs, {{"favorite", "yes"}})));
        QVERIFY(!draft->compare(with(theirs, {{"fields", "none"}})));
        QVERIFY(!draft->compare(with(theirs, {{"login", "none"}})));
        QVERIFY(!draft->compare(with(theirs, {{"id", "item-2"}})));
        // A number is text said in another way, so this one can be, and shows the password.
        QCOMPARE(paths(draft->compare(with(theirs, {{"name", 5}}))), QStringList{"login.password"});
        QVERIFY(draft->toJson() == before);
    }

    void theirsNeedsARevision() {
        const Edit draft = edit(login());
        QVERIFY(draft->set("name", "Mine"));
        QJsonObject theirs = newer(login());
        for (const QJsonValue &date : {null, QJsonValue(5), QJsonValue(""), QJsonValue(QJsonObject{}), QJsonValue(QJsonValue::Undefined)}) {
            theirs.insert("revisionDate", date);
            QVERIFY(!draft->compare(theirs));
        }
        const Edit made(Draft::create(Item::Login, {}));
        QVERIFY(!made->compare(theirs));
        QCOMPARE(draft->toJson()["revisionDate"], login()["revisionDate"]);
    }

    void staleComparisonIsRefused() {
        const Edit draft = edit(login()), other = edit(login());
        QVERIFY(draft->set("name", "Mine") && other->set("name", "Mine"));
        const QJsonObject theirs = newer(login(), {{"name", "Theirs"}});
        const QList<std::function<bool()>> edits{[&] { return draft->set("notes", "x"); }, [&] { return draft->addRow("fields"); },
                                                 [&] { return draft->removeRow("fields", 0); },
                                                 [&] { return rebased(draft, newer(login(), {{"notes", "t"}}), {}); }};
        for (const auto &change : edits) {
            const auto comparison = draft->compare(theirs);
            QVERIFY(comparison && comparison->theirs() == theirs);
            QVERIFY(change());
            const QJsonObject before = draft->toJson();
            QVERIFY(!draft->rebase(*comparison, {"name"}));
            QVERIFY(draft->toJson() == before);
        }
        const auto comparison = draft->compare(theirs);
        QVERIFY(comparison);
        QVERIFY(!other->rebase(*comparison, {}));
        QVERIFY(!draft->rebase(Draft::Comparison(), {}));
        QVERIFY(!draft->set("nothing", 1)); // no edit
        QVERIFY(draft->rebase(*comparison, {"name"}));
        QVERIFY(!draft->rebase(*comparison, {"name"}));
        QCOMPARE(draft->value("name"), QVariant("Mine"));
    }

    void listDifferenceSaysWhatIsLost() {
        const Edit draft = edit(login({{"fields", QJsonArray{custom("PIN", "1", 1), custom("Team", "Red"), custom("Old", "o")}}}));
        QVERIFY(draft->set("fields.0.value", "2") && draft->addRow("fields") && draft->set("fields.3.name", "Mine") && draft->set("notes", "m"));
        const auto told = [](const QList<Draft::ListRow> &rows) {
            QStringList all;
            for (const auto &row : rows)
                all << row.label + '=' + row.value + '/' + row.note + (row.secret ? "*" : "");
            return all;
        };
        QJsonObject theirs = newer(login(), {{"notes", "t"}, {"fields", QJsonArray{custom("PIN", "3", 1), custom("Team", "Red"),
                                                                                    custom("Theirs", "x"), custom("Theirs", "x")}}});
        const auto one = draft->compare(theirs);
        QVERIFY(one && one->differences().size() == 2);
        const Draft::Difference list = one->differences()[0], notes = one->differences()[1];
        QVERIFY(list.wholeList && list.path == "fields" && list.secret);
        QCOMPARE(told(list.lostKeepingMine), QStringList({"PIN=3/hidden*", "Theirs=x/", "Theirs=x/"}));
        QCOMPARE(told(list.lostKeepingTheirs), QStringList({"PIN=2/hidden*", "Old=o/", "Mine=/"}));
        QVERIFY(!notes.wholeList && notes.lostKeepingMine.isEmpty() && notes.lostKeepingTheirs.isEmpty());

        // With re-prompt everything is, and what was hidden stays so when shown on one side.
        theirs["reprompt"] = 1;
        QCOMPARE(told(draft->compare(theirs)->differences()[0].lostKeepingTheirs), QStringList({"PIN=2/hidden*", "Old=o/*", "Mine=/*"}));
        theirs["reprompt"] = 0;
        QVERIFY(draft->set("fields.0.type", 0) && draft->set("fields.0.name", "Renamed") && draft->set("fields.0.value", "3"));
        QCOMPARE(told(draft->compare(theirs)->differences()[0].lostKeepingTheirs), QStringList({"Renamed=3/*", "Old=o/", "Mine=/"}));

        // Shown on my side, but hidden under that name on theirs.
        QVERIFY(draft->set("fields.0.name", "PIN") && draft->set("fields.0.value", "4"));
        QCOMPARE(told(draft->compare(theirs)->differences()[0].lostKeepingTheirs), QStringList({"PIN=4/*", "Old=o/", "Mine=/"}));

        const Edit web = edit(login());
        QVERIFY(web->set("login.uris.0.match", 1));
        const auto sites = web->compare(newer(login(), {}, {{"uris", QJsonArray{site("https://a.example", 0)}}}));
        QVERIFY(sites && sites->differences().size() == 1);
        QCOMPARE(told(sites->differences()[0].lostKeepingMine), QStringList{"https://a.example=/Base domain"});
        QCOMPARE(told(sites->differences()[0].lostKeepingTheirs), QStringList({"https://a.example=/Host", "https://b.example=/Exact"}));
    }

    void unknownDetailsAreMentioned() {
        const Edit draft = edit(login({{"fields", QJsonArray{with(custom("a", "1"), {{"k", 1}})}}}));
        QVERIFY(draft->set("fields.0.value", "2"));
        const auto all = draft->compare(newer(login(), {{"fields", QJsonArray{with(custom("a", "2"), {{"k", 2}})}}}));
        QVERIFY(all && all->differences().size() == 1);
        const auto difference = all->differences()[0];
        QCOMPARE(difference.mine, QString("a: 2\nOther details differ."));
        QCOMPARE(difference.theirs, QString("a: 2\nOther details differ."));
        QCOMPARE(difference.lostKeepingMine.value(0).note, QString("other details differ"));
        QCOMPARE(difference.lostKeepingTheirs.value(0).note, QString("other details differ"));

        // Also beside a row that differs in words.
        QVERIFY(draft->addRow("fields") && draft->set("fields.1.name", "b"));
        const auto more = draft->compare(newer(login(), {{"fields", QJsonArray{with(custom("a", "2", 0), {{"k", 2}})}}}));
        QVERIFY(more && more->differences().size() == 1);
        QCOMPARE(more->differences()[0].mine, QString("a: 2\nb: \nOther details differ."));
        QCOMPARE(more->differences()[0].theirs, QString("a: 2\nOther details differ."));
    }

    // It would name something that can't be read or set.
    void unreadableLinkHasNoPath() {
        const Edit draft(Draft::edit(Item(login({{"fields", QJsonArray{QJsonObject{{"name", "n"}, {"type", 3}, {"linkedId", "odd"}},
                                                                    QJsonObject{{"name", "n"}, {"type", 3}}}}}))));
        QCOMPARE(draft->pathOf("fields.0"), QString());
        QCOMPARE(draft->pathOf("fields.1"), QString("fields.1.linkedId"));
    }

    // "folder" for "folderId" would silently become theirs.
    void rebaseRefusesToKeepWhatIsNoDifference() {
        const Edit draft(Draft::edit(Item(login())));
        QVERIFY(draft->set("name", "Mine"));
        QJsonObject theirs = login();
        theirs["name"] = "Theirs";
        const auto comparison = draft->compare(theirs);
        QVERIFY(comparison && comparison->differences().size() == 1);
        for (const QStringList &kept : {QStringList{"title"}, QStringList{"name", "notes"}, QStringList{""}}) {
            QVERIFY(!draft->rebase(*comparison, kept));
            QCOMPARE(draft->value("name").toString(), QString("Mine"));
        }
        QVERIFY(draft->rebase(*comparison, {"name"})); // and it can still be used
        QCOMPARE(draft->value("name").toString(), QString("Mine"));
    }

    void itemFieldsHavePaths() {
        QFile file(QFINDTESTDATA("../src/demo/vault.json"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonArray items = QJsonDocument::fromJson(file.readAll()).object()["items"].toArray();
        QVERIFY(!items.isEmpty());
        QSet<QString> met;
        for (const QJsonValue &json : items) {
            const Item item(json.toObject());
            const Edit draft(Draft::edit(item));
            for (const Item::Field &field : item.fields("folder's name") + QList<Item::Field>{{"name", "", item.name()}}) {
                const QString path = draft->pathOf(field.key);
                QVERIFY2(!path.isEmpty(), qPrintable(field.key));
                const QVariant value = draft->value(path);
                QVERIFY2(value.isValid(), qPrintable(path));
                if (path.endsWith(".linkedId"))
                    QVERIFY(value.toInt() > 0);
                else if (field.key == "folder")
                    QCOMPARE(value.toString(), item.folderId());
                else if (field.key == "login.totp")
                    QVERIFY(!value.toString().isEmpty());
                else
                    QVERIFY2(value.toString() == field.value, qPrintable(path));
                met << QString(path).replace(QRegularExpression("\\d+"), "N");
            }
            UNCHANGED(draft, item.json());
        }
        for (const char *path : {"folderId", "login.uris.N.uri", "fields.N.value", "notes", "card.number"})
            QVERIFY2(met.contains(path), path);
        const Edit draft = edit(login());
        QCOMPARE(draft->pathOf("fields.2"), QString("fields.2.linkedId"));
        QVERIFY(!draft->value("folder").isValid() && !draft->set("folder", "f-2"));
        for (const char *key : {"", "nothing", "card.number", "fields", "login.uris", "fields.7", "login.uris.-1", "id"})
            QCOMPARE(draft->pathOf(key), QString());
    }

    void numbersAndTextAreTheSameInRows() {
        const auto numeric = [](const QJsonValue &value, const QJsonValue &match) {
            return login({{"fields", QJsonArray{QJsonObject{{"name", "n"}, {"value", value}, {"type", 0}}}}},
                         {{"uris", QJsonArray{site("https://a.example", match)}}});
        };
        const QJsonObject json = numeric(12, 3), theirs = newer(numeric("12", "3"));
        const Edit draft = edit(json);
        QVERIFY(draft->set("fields.0.name", "m") && draft->set("login.uris.0.uri", "https://m.example"));
        QCOMPARE(paths(draft->compare(theirs)), none);
        QVERIFY(rebased(draft, theirs, {}));
        QCOMPARE(pairs(draft->toJson()), QStringList{"m=12"});
        QCOMPARE(sites(draft->toJson()), QStringList{"https://m.example"});
        QVERIFY(sameJson(QJsonArray{1}, QJsonArray{"1"}) && sameJson(1.5, "1.5") && !sameJson(1, 2) && !sameJson(true, "true"));
        QVERIFY(!sameJson(QJsonArray{null}, QJsonArray{}) && !sameJson(QJsonArray{"a", "b"}, QJsonArray{"ab"}));
        QVERIFY(!sameJson(QJsonObject{{"a", "1"}}, QJsonObject{{"b", "1"}}) && !sameJson(QJsonArray{1}, "1"));
        QVERIFY(!sameJson(9007199254740993LL, 9007199254740992LL));
    }

    void numbersStoredAsTextCanBeCleared() {
        const QJsonObject json = login({{"fields", QJsonArray{QJsonObject{{"name", "n"}, {"type", "3"}, {"linkedId", "100"}},
                                                              QJsonObject{{"name", "h"}, {"type", "1"}, {"value", "v"}}}}},
                                       {{"uris", QJsonArray{site("https://a.example", "3"), site("https://b.example", "host"), site("https://c.example", 2.5)}}});
        const Edit draft = edit(json);
        QCOMPARE(draft->value("login.uris.0.match"), QVariant(3));
        QCOMPARE(draft->value("fields.0.linkedId"), QVariant(100));
        QCOMPARE(draft->value("fields.0.type"), QVariant(3));
        QVERIFY(draft->set("login.uris.0.match", 3) && draft->set("fields.0.linkedId", 100) && draft->set("fields.0.type", 3));
        UNCHANGED(draft, json);
        QVERIFY(draft->set("login.uris.0.match", QVariant()) && draft->set("fields.0.linkedId", QVariant()));
        QVERIFY(own(draft->toJson())["uris"].toArray()[0].toObject()["match"].isNull());
        QVERIFY(draft->toJson()["fields"].toArray()[0].toObject()["linkedId"].isNull());
        // What can't be read can't be set either.
        QVERIFY(!draft->value("login.uris.1.match").isValid());
        for (const char *path : {"login.uris.1.match", "login.uris.2.match"})
            QVERIFY(!draft->set(path, QVariant()) && !draft->set(path, 1));
        QVERIFY(draft->set("fields.1.value", "w"));
        const auto hidden = draft->compare(newer(json, {{"fields", QJsonArray{QJsonObject{{"name", "h"}, {"type", "1"}, {"value", "x"}}}}}));
        QVERIFY(hidden && hidden->differences().value(0).secret);
    }

    void sharedOrTrashedMeanwhileIsForTheCaller() {
        for (const char *key : {"organizationId", "deletedDate", "archivedDate"}) {
            const Edit draft = edit(login());
            QVERIFY(draft->set("name", "Mine"));
            QVERIFY(rebased(draft, newer(login(), {{key, "2026-03-03"}}), {}));
            QVERIFY(draft->dirty() && !Item(draft->toJson()).canEdit());
        }
    }

    void aThousandRowsAreQuick() {
        QJsonArray before;
        for (int i = 0; i < 1000; ++i)
            before << custom(QString("name %1").arg(i), QString("value %1").arg(i));
        QJsonArray after = before;
        after.prepend(custom("new", "x"));
        for (int i = 1; i < 1000; i += 3)
            after[i] = with(after[i].toObject(), {{"value", "changed"}});
        const QJsonObject theirs = newer(login(), {{"fields", after}});
        qint64 best = std::numeric_limits<qint64>::max();
        for (int i = 0; i < 3; ++i) {
            const Edit draft = edit(login({{"fields", before}}));
            QVERIFY(draft->set("fields.2.value", "mine") && draft->removeRow("fields", 998));
            QElapsedTimer timer;
            timer.start();
            const auto comparison = draft->compare(theirs);
            QVERIFY(comparison && comparison->differences().isEmpty() && draft->rebase(*comparison, {}));
            best = qMin(best, timer.elapsed());
            QCOMPARE(draft->value("fields"), QVariant(1000));
        }
        QVERIFY2(best < 100, QByteArray::number(best) + " ms");
    }

    void randomEditsNeverLoseAnything();
};

// Random edits on both sides, against a second, plain telling of the rules. Each
// row carries who it is: the row of the original it was, whatever became of it.
namespace {

const QStringList texts{"name", "notes", "folderId", "favorite", "login.username", "login.password", "login.totp"};
const QStringList lists{"login.uris", "fields"};

struct Known {
    QJsonObject json;
    int id = -1; // its row in the original
};
using Rows = QList<Known>;

QString keyOf(const QString &list) {
    return list == "fields" ? "name" : "uri";
}
QString nameOf(const Known &row, const QString &list) {
    return row.json[keyOf(list)].toString();
}
QByteArray shown(QJsonObject json) { // nothing, however it is said, left out
    for (const QString &key : json.keys())
        if (json[key].isNull() || json[key] == QJsonValue(""))
            json.remove(key);
    return QJsonDocument(json).toJson(QJsonDocument::Compact);
}
QByteArrayList shown(const Rows &rows) {
    QByteArrayList all;
    for (const Known &row : rows)
        all << shown(row.json);
    return all;
}
Rows numbered(const QJsonArray &array) {
    Rows rows;
    for (const QJsonValue &row : array)
        rows << Known{row.toObject(), int(rows.size())};
    return rows;
}
QJsonArray arrayOf(const Rows &rows) {
    QJsonArray array;
    for (const Known &row : rows)
        array << row.json;
    return array;
}
QJsonValue at(const QJsonObject &json, const QString &path) {
    return path.startsWith("login.") ? own(json)[path.mid(6)] : json[path];
}
QString plain(const QJsonValue &value) {
    return value.isBool() ? (value.toBool() ? "true" : "") : value.toString();
}

struct Random {
    QRandomGenerator generator;
    int serial = 0;

    int below(int n) { return generator.bounded(n); }
    bool chance(int percent) { return below(100) < percent; }
    // Some repeat, most don't.
    QString text() { return chance(25) ? QString("r%1").arg(below(3)) : QString("v%1").arg(++serial); }
    QJsonValue maybe() { return chance(15) ? null : QJsonValue(chance(10) ? QString() : text()); }
    QString name(const QString &list) { return list == "fields" && chance(40) ? QString("n%1").arg(below(3)) : text(); }

    QJsonObject row(const QString &list) {
        QJsonObject json = list == "fields" ? QJsonObject{{"name", name(list)}, {"value", maybe()}, {"type", below(3)}}
                                            : site(text(), chance(50) ? null : QJsonValue(below(6)));
        ++serial;
        if (chance(40))
            json["unknown" + QString::number(serial)] = serial;
        return json;
    }
    QJsonObject item() {
        QJsonObject json = login({{"notes", maybe()}, {"folderId", maybe()}, {"favorite", chance(50)}},
                                 {{"username", maybe()}, {"totp", maybe()}, {"password", maybe()}});
        for (const QString &list : lists) {
            QJsonArray rows;
            for (int i = below(5); i > 0; --i)
                rows << (!rows.isEmpty() && chance(20) ? rows.last().toObject() : row(list));
            setAt(json, list, rows);
        }
        for (const char *key : {"notes", "folderId", "fields", "favorite"})
            if (chance(10))
                json.remove(key);
        return json;
    }
    static void setAt(QJsonObject &json, const QString &path, const QJsonValue &value) {
        if (!path.startsWith("login."))
            json[path] = value;
        else
            json["login"] = with(own(json), {{path.mid(6), value}});
    }

    // What another program might do to it.
    Rows changed(Rows rows, const QString &list) {
        for (int i = below(4); i > 0; --i) {
            const int what = below(5), at = rows.isEmpty() ? 0 : below(int(rows.size()));
            if (what == 0 || rows.isEmpty())
                rows.insert(at, Known{row(list), -1});
            else if (what == 1)
                rows.removeAt(at);
            else if (what == 2)
                rows.move(at, below(int(rows.size())));
            else if (what == 3 && chance(40))
                rows.insert(at, Known{rows[at].json, -1});
            else
                rows[at].json[chance(40) ? keyOf(list) : list == "fields" ? "value" : "match"] =
                    list == "fields" || chance(50) ? QJsonValue(name(list)) : QJsonValue(below(6));
        }
        for (Known &row : rows) // an address is never a number here, nor a match a text
            if (list != "fields") {
                if (!row.json["uri"].isString())
                    row.json["uri"] = text();
                if (row.json["match"].isString())
                    row.json["match"] = below(6);
            }
        return rows;
    }
    QJsonObject changed(QJsonObject json) {
        json["revisionDate"] = QString("revision %1").arg(++serial);
        ++serial;
        if (chance(30))
            json["extra" + QString::number(serial)] = serial;
        for (const QString &path : texts)
            if (chance(25))
                setAt(json, path, path == "favorite" ? QJsonValue(chance(50)) : maybe());
        return json;
    }
};

// Which row of the original each of theirs can be seen to be, whoever it really is.
QList<int> recognised(const Rows &before, const Rows &theirs, const QString &list) {
    const QByteArrayList old = shown(before), now = shown(theirs);
    QStringList oldNames, newNames;
    for (const Known &row : before)
        oldNames << nameOf(row, list);
    for (const Known &row : theirs)
        newNames << nameOf(row, list);
    QList<int> seen(theirs.size(), -1);
    for (int i = 0; i < theirs.size(); ++i) {
        const int nth = int(now.first(i).count(now[i]));
        if (old.count(now[i]) == now.count(now[i]))
            for (int j = 0, n = 0; j < old.size(); ++j)
                if (old[j] == now[i] && n++ == nth)
                    seen[i] = j;
    }
    for (int i = 0; i < theirs.size(); ++i)
        if (const int j = int(oldNames.indexOf(newNames[i]));
            seen[i] < 0 && j >= 0 && !seen.contains(j) && !newNames[i].isEmpty()
            && oldNames.count(newNames[i]) == 1 && newNames.count(newNames[i]) == 1)
            seen[i] = j;
    return seen;
}

struct Expected {
    bool clash = false;
    Rows rows = {}; // numbered as in theirs
};

Expected expected(const Rows &before, const Rows &mine, const Rows &theirs, const QString &list) {
    const QByteArrayList old = shown(before), now = shown(theirs), my = shown(mine);
    Rows all = theirs;
    for (int i = 0; i < all.size(); ++i)
        all[i].id = i;
    if (my == old || my == now)
        return {false, all};
    if (now == old)
        return {false, mine};

    const Expected clash{true};
    for (int i = 1, last = mine[0].id; i < mine.size(); last = mine[i++].id)
        if (mine[i].id >= 0 && mine[i].id <= last)
            return clash;
        else if (mine[i].id >= 0 && last < 0)
            return clash;

    const QList<int> seen = recognised(before, theirs, list);
    QSet<int> strangers;
    for (int i = 0; i < seen.size(); ++i)
        if (seen[i] < 0)
            strangers << i;
    const auto meet = [&](const QByteArray &row) {
        for (int i = 0; i < now.size(); ++i)
            if (strangers.contains(i) && now[i] == row)
                return strangers.remove(i);
        return false;
    };
    const auto known = [&](const Known &row) {
        const QString name = nameOf(row, list);
        return !name.isEmpty() && std::any_of(strangers.begin(), strangers.end(), [&](int i) { return nameOf(theirs[i], list) == name; });
    };
    Rows added;
    for (int i = 0; i < mine.size(); ++i) {
        const int id = mine[i].id;
        if (id < 0) {
            if (meet(my[i]))
                continue;
            if (known(mine[i]))
                return clash;
            added << mine[i];
        } else if (my[i] != old[id]) {
            const int there = int(seen.indexOf(id));
            if (there < 0 ? !meet(my[i]) : now[there] != old[id] && now[there] != my[i])
                return clash;
            if (there >= 0 && now[there] == old[id]) {
                if (nameOf(mine[i], list) != nameOf(before[id], list) && known(mine[i]))
                    return clash;
                all[there].json = mine[i].json;
            }
        }
    }
    QList<int> gone;
    for (int id = 0; id < before.size(); ++id) {
        if (std::any_of(mine.begin(), mine.end(), [&](const Known &row) { return row.id == id; }))
            continue;
        const int there = int(seen.indexOf(id));
        if (there < 0 ? !strangers.isEmpty() : now[there] != old[id])
            return clash;
        gone << there;
    }
    all.removeIf([&](const Known &row) { return gone.contains(row.id); });
    return {false, all + added};
}

// By who the rows really are: whether one that I changed or removed was changed
// in another way there, so that taking either without asking would be wrong.
bool mustAsk(const Rows &before, const Rows &mine, const Rows &theirs, const QString &list) {
    const QByteArrayList old = shown(before), now = shown(theirs), my = shown(mine);
    if (my == old || my == now || now == old)
        return false;
    const QList<int> seen = recognised(before, theirs, list);
    for (int i = 0; i < theirs.size(); ++i) {
        const int id = theirs[i].id;
        if (id < 0 || now[i] == old[id])
            continue;
        if (seen[i] != id && (seen[i] >= 0 || seen.contains(id)))
            continue; // it looks just like another row now, which no one can tell
        int at = -1;
        for (int j = 0; j < mine.size(); ++j)
            if (mine[j].id == id)
                at = j;
        // Not if both made the same row of it, whichever way each got there.
        if (at < 0 ? !my.contains(now[i]) : my[at] != old[id] && !now.contains(my[at]))
            return true;
    }
    return false;
}

struct Mine {
    QMap<QString, QString> values;
    QMap<QString, Rows> before, rows;

    // The draft's edits, made here as well.
    [[nodiscard]] bool change(Draft &draft, Random &random) {
        bool ok = true;
        for (const QString &path : texts) {
            if (!random.chance(20))
                continue;
            const bool flag = path == "favorite";
            const QString text = flag ? (random.chance(50) ? "true" : "") : random.chance(15) ? QString() : random.text();
            ok &= draft.set(path, flag ? QVariant(!text.isEmpty()) : QVariant(text));
            values[path] = text;
        }
        for (const QString &list : lists) {
            Rows &mine = rows[list];
            const bool field = list == "fields";
            for (int i = random.chance(60) ? random.below(4) : 0; i > 0; --i) {
                const int what = random.below(3);
                int at = mine.isEmpty() ? 0 : random.below(int(mine.size()));
                if (what == 0 || mine.isEmpty()) {
                    at = int(mine.size());
                    ok &= draft.addRow(list);
                    mine << Known{field ? custom("", "") : site(""), -1};
                } else if (what == 1) {
                    ok &= draft.removeRow(list, at);
                    mine.removeAt(at);
                    settle(list);
                    continue;
                }
                const QString key = what == 0 || random.chance(40) ? keyOf(list) : field ? "value" : "match";
                const QVariant value = key == "match" ? QVariant(random.below(6)) : QVariant(random.name(list));
                ok &= draft.set(QString("%1.%2.%3").arg(list).arg(at).arg(key), value);
                mine[at].json[key] = QJsonValue::fromVariant(value);
                settle(list);
            }
        }
        return ok;
    }
    void settle(const QString &list) {
        if (shown(rows[list]) == shown(before[list]))
            rows[list] = before[list];
    }
};

} // namespace

void DraftTests::randomEditsNeverLoseAnything() {
    const quint32 seed = qEnvironmentVariableIntValue("DRAFT_SEED");
    const quint32 rounds = qEnvironmentVariableIsSet("DRAFT_ROUNDS") ? qEnvironmentVariableIntValue("DRAFT_ROUNDS") : 2500;
    int merges = 0, clashes = 0;
    for (quint32 round = 0; round < rounds; ++round) {
        Random random{QRandomGenerator(seed + round)};
        QJsonObject before = random.item();
        const Edit draft = edit(before);
        Mine mine;
        for (const QString &path : texts)
            mine.values[path] = plain(at(before, path));
        for (const QString &list : lists)
            mine.before[list] = mine.rows[list] = numbered(at(before, list).toArray());

        for (int step = 0; step < 4; ++step) {
            const QByteArray where = "round " + QByteArray::number(seed + round) + " step " + QByteArray::number(step) + ' ';
            QVERIFY2(mine.change(*draft, random), where);
            QJsonObject theirs = random.changed(before);
            QMap<QString, Rows> there;
            for (const QString &list : lists) {
                there[list] = random.chance(60) ? random.changed(mine.before[list], list) : mine.before[list];
                if (!there[list].isEmpty() || at(theirs, list).isArray())
                    Random::setAt(theirs, list, arrayOf(there[list]));
            }

            QStringList differing, kept;
            QMap<QString, Expected> outcome;
            for (const QString &path : texts) {
                const QString b = plain(at(before, path)), m = mine.values[path], t = plain(at(theirs, path));
                if (m != b && t != b && m != t)
                    differing << path;
            }
            for (const QString &list : lists) {
                outcome[list] = expected(mine.before[list], mine.rows[list], there[list], list);
                if (outcome[list].clash)
                    differing << list;
                QVERIFY2(outcome[list].clash || !mustAsk(mine.before[list], mine.rows[list], there[list], list), where + "model");
                ++(outcome[list].clash ? clashes : merges);
            }
            const auto comparison = draft->compare(theirs);
            QVERIFY2(comparison, where);
            QStringList found = paths(comparison);
            found.sort();
            differing.sort();
            QVERIFY2(found == differing, where + "found " + found.join(' ').toUtf8() + ", expected " + differing.join(' ').toUtf8());
            for (const QString &path : differing)
                if (random.chance(50))
                    kept << path;
            QVERIFY2(draft->rebase(*comparison, kept), where);
            const QJsonObject result = draft->toJson();

            for (const QString &path : texts) {
                const QString b = plain(at(before, path)), m = mine.values[path], t = plain(at(theirs, path));
                mine.values[path] = differing.contains(path) ? (kept.contains(path) ? m : t) : m != b ? m : t;
                QVERIFY2(plain(at(result, path)) == mine.values[path], where + path.toUtf8());
            }
            for (const QString &list : lists) {
                Rows rows = outcome[list].rows;
                if (outcome[list].clash && kept.contains(list)) {
                    const QList<int> seen = recognised(mine.before[list], there[list], list);
                    rows = mine.rows[list];
                    for (Known &row : rows)
                        row.id = row.id < 0 ? -1 : int(seen.indexOf(row.id));
                } else if (outcome[list].clash) {
                    rows = numbered(at(theirs, list).toArray());
                }
                // Every row, how often, and in what order.
                QVERIFY2(shown(numbered(at(result, list).toArray())) == shown(rows), where + list.toUtf8());
                mine.before[list] = numbered(at(theirs, list).toArray());
                mine.rows[list] = rows;
                mine.settle(list);
            }
            // Nothing else of theirs is gone or altered.
            for (const QString &part : {QString(), QString("login.")}) {
                const QJsonObject from = part.isEmpty() ? theirs : own(theirs), to = part.isEmpty() ? result : own(result);
                for (auto it = from.begin(); it != from.end(); ++it) {
                    QVERIFY2(to.contains(it.key()), where + it.key().toUtf8());
                    const QString path = part + it.key();
                    if (path != "login" && !texts.contains(path) && !lists.contains(path))
                        QVERIFY2(to[it.key()] == it.value(), where + path.toUtf8());
                }
            }
            QVERIFY2(draft->dirty() == (result != theirs), where);
            before = theirs;
        }
    }
    QVERIFY2(merges > int(rounds) && clashes > int(rounds) / 10, "The random edits say too little.");
}

QTEST_GUILESS_MAIN(DraftTests)
#include "tst_draft.moc"
