#include "demovault.h"

#include <QDateTime>
#include <QFile>
#include <QJsonDocument>
#include <QRandomGenerator>
#include <QUuid>

#include <algorithm>
#include <utility>

namespace {

ApiReply ok(const QJsonValue &data = {}) {
    return {ApiReply::Ok, data, {}};
}

ApiReply refused(const QString &message) {
    return {ApiReply::Refused, {}, message};
}

// As BwClient hands over a list.
QJsonObject list(const QJsonArray &rows) {
    return {{"object", "list"}, {"data", rows}};
}

QJsonArray only(const QJsonArray &items, bool trashed, bool archived) {
    QJsonArray found;
    for (const QJsonValue &item : items)
        if (item["deletedDate"].isString() == trashed && item["archivedDate"].isString() == archived)
            found.append(item);
    return found;
}

qsizetype find(const QJsonArray &rows, const QString &id) {
    for (qsizetype i = 0; i < rows.size() && !id.isEmpty(); ++i)
        if (rows[i]["id"].toString() == id)
            return i;
    return -1;
}

void put(QJsonArray &rows, const QJsonObject &row) {
    const qsizetype at = find(rows, row["id"].toString());
    if (at < 0)
        rows.append(row);
    else
        rows[at] = row;
}

QString now() {
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
}

// Never the same twice, even within a millisecond.
QString revisionAfter(const QJsonValue &last) {
    const QDateTime before = QDateTime::fromString(last.toString(), Qt::ISODateWithMs), current = QDateTime::currentDateTimeUtc();
    return (before.isValid() && before >= current ? before.addMSecs(1) : current).toUTC().toString(Qt::ISODateWithMs);
}

} // namespace

DemoVault::DemoVault(const int &delayMs) : m_delayMs(delayMs) {
    QFile file(":/demo/vault.json");
    if (file.open(QIODevice::ReadOnly)) {
        const QJsonObject vault = QJsonDocument::fromJson(file.readAll()).object();
        m_server = m_here = {vault["folders"].toArray(), vault["items"].toArray()};
    }
    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, &DemoVault::answerNext);
}

DemoVault::~DemoVault() {
    for (const Request &request : std::exchange(m_waiting, {}))
        request.done({ApiReply::Refused, {}, {}});
}

void DemoVault::call(const QByteArray &method, const QByteArray &path, const std::optional<QJsonObject> &body, Done done) {
    m_waiting.enqueue({method, path, body.value_or(QJsonObject()), std::move(done)});
    if (!m_timer.isActive())
        m_timer.start(m_delayMs);
}

void DemoVault::answerNext() {
    const Request request = m_waiting.dequeue();
    if (!m_waiting.isEmpty())
        m_timer.start(m_delayMs);
    request.done(answer(request));
}

void DemoVault::changeElsewhere(const QString &id, const QJsonObject &fields) {
    const qsizetype at = find(m_server.items, id);
    if (at < 0)
        return;
    if (fields.isEmpty()) {
        m_server.items.removeAt(at);
        return;
    }
    QJsonObject item = m_server.items[at].toObject();
    for (auto it = fields.begin(); it != fields.end(); ++it)
        item[it.key()] = it.value();
    item["revisionDate"] = revisionAfter(item["revisionDate"]);
    m_server.items[at] = item;
}

ApiReply DemoVault::answer(const Request &request) {
    const QByteArray what = request.method + ' ' + request.path;
    if (what == "POST /unlock") {
        if (request.body["password"] == "wrong")
            return refused("Cryptography error, The decryption operation failed");
        m_open = true;
        return ok();
    }
    if (what == "POST /lock") {
        m_open = false;
        return ok();
    }
    if (m_login == Revoked && request.method == "PUT")
        return refused("EditCipherError: error in response: status code 401 Unauthorized");
    if (m_login == Revoked && request.method != "GET") {
        m_login = Gone;
        return refused("Syncing failed: {\"statusCode\":401}");
    }
    if (m_login == Gone && what == "GET /status")
        return ok(QJsonObject{{"object", "template"}, {"template", QJsonObject{{"status", "unauthenticated"}}}});
    if (m_login == Gone)
        return what == "POST /sync" ? ok() : ApiReply{};
    if (what == "GET /status")
        return m_status.value_or(ok(QJsonObject{
            {"object", "template"},
            {"template", QJsonObject{{"serverUrl", m_serverUrl}, {"lastSync", QJsonValue::Null}, {"userEmail", "me@example.com"},
                                     {"userId", m_user}, {"status", m_open ? "unlocked" : "locked"}}}}));
    if (!m_open)
        return {ApiReply::Locked, {}, "Vault is locked."};
    if (what == "POST /sync") {
        m_here = m_server;
        return ok();
    }
    if (what == "GET /list/object/folders")
        return ok(list(m_here.folders));
    if (what.startsWith("GET /list/object/items"))
        return ok(list(only(m_here.items, what.contains("trash"), what.contains("archived"))));

    const QList<QByteArray> parts = request.path.split('?');
    const QUrlQuery query(QString::fromLatin1(parts.value(1)));
    if (request.method == "GET" && parts[0] == "/generate")
        return generate(query);
    const QStringList path = QString::fromLatin1(parts[0]).split('/', Qt::SkipEmptyParts);
    const QString kind = path.value(1), id = path.value(2);
    if (request.method == "GET" && path.value(0) == "object") {
        if (kind == "totp")
            return code(id);
        const QJsonArray &rows = kind == "item" ? m_here.items : m_here.folders;
        const qsizetype at = find(rows, id);
        return at < 0 ? refused("Not found.") : ok(rows[at]);
    }
    if ((kind == "item" || kind == "folder") && (path[0] == "object" || path[0] == "restore")) {
        if (std::exchange(m_dropping, false))
            return {};
        const ApiReply reply = change(request, kind, id, query.queryItemValue("permanent") == "true");
        return std::exchange(m_losing, false) ? ApiReply{} : reply;
    }
    return refused("The demo can't do this.");
}

ApiReply DemoVault::change(const Request &request, const QString &kind, const QString &id, bool permanent) {
    const bool folder = kind == "folder", create = request.method == "POST" && request.path == "/object/" + kind.toLatin1();
    if (!create && find(folder ? m_here.folders : m_here.items, id) < 0)
        return refused("Not found.");
    const qsizetype at = find(folder ? m_server.folders : m_server.items, id);
    if (!create && at < 0)
        return refused("Not found.");
    const QString newId = create ? QUuid::createUuid().toString(QUuid::WithoutBraces) : id;

    if (folder) {
        if (request.method == "DELETE") {
            for (Contents *contents : {&m_server, &m_here}) {
                if (const qsizetype row = find(contents->folders, id); row >= 0)
                    contents->folders.removeAt(row);
                for (qsizetype i = 0; i < contents->items.size(); ++i) {
                    QJsonObject item = contents->items[i].toObject();
                    if (item["folderId"] == id) {
                        item["folderId"] = QJsonValue();
                        contents->items[i] = item;
                    }
                }
            }
            return ok();
        }
        const QJsonObject saved{{"object", "folder"}, {"id", newId}, {"name", request.body["name"]}};
        put(m_server.folders, saved);
        put(m_here.folders, saved);
        return ok(saved);
    }

    if (create || request.method == "PUT")
        return saveItem(newId, request.body);
    if (permanent) {
        m_server.items.removeAt(at);
        m_here.items.removeAt(find(m_here.items, id));
        return ok();
    }
    // The trash, there or back. The date changes with it.
    QJsonObject item = m_server.items[at].toObject();
    item["deletedDate"] = request.method == "DELETE" ? QJsonValue(now()) : QJsonValue();
    item["revisionDate"] = revisionAfter(item["revisionDate"]);
    m_server.items[at] = item;
    put(m_here.items, item);
    return ok();
}

ApiReply DemoVault::saveItem(const QString &id, QJsonObject item) {
    const qsizetype at = find(m_server.items, id);
    const QJsonObject before = at < 0 ? QJsonObject() : m_server.items[at].toObject();
    if (at >= 0 && item["revisionDate"] != before["revisionDate"])
        return {ApiReply::Conflict, {}, "The client copy of this cipher is out of date. Resync the client and try again."};
    for (const auto &[key, most] : {std::pair("name", 1000), std::pair("notes", 10000)})
        if (item[key].toString().size() > most)
            return refused(QString("The field %1 exceeds the maximum encrypted value length of %2 characters.")
                               .arg(key == QLatin1String("name") ? "Name" : "Notes").arg(most));
    item["object"] = "item";
    item["id"] = id;
    item["revisionDate"] = revisionAfter(before["revisionDate"]);
    item["creationDate"] = at < 0 ? item["revisionDate"] : before["creationDate"];
    put(m_server.items, item);
    put(m_here.items, item);
    return ok(item);
}

// Six digits that change every 30 seconds, and are no real code.
ApiReply DemoVault::code(const QString &id) const {
    const qsizetype at = find(m_here.items, id);
    if (at < 0 || !m_here.items[at]["login"]["totp"].isString())
        return refused("No TOTP available for this login.");
    const qint64 round = QDateTime::currentSecsSinceEpoch() / 30;
    const QString digits = QString::number(round * 7919 % 1000000).rightJustified(6, '0');
    return ok(QJsonObject{{"object", "string"}, {"data", digits}});
}

// A password with at least one of each kind asked for.
ApiReply DemoVault::generate(const QUrlQuery &wanted) {
    const auto on = [&](const QString &name) {
        return wanted.hasQueryItem(name) && wanted.queryItemValue(name) != "false";
    };
    QStringList kinds;
    for (const auto &[name, letters] : {std::pair("uppercase", "ABCDEFGHJKLMNPQRSTUVWXYZ"),
                                        std::pair("lowercase", "abcdefghijkmnopqrstuvwxyz"),
                                        std::pair("number", "23456789"), std::pair("special", "!@#$%^&*")})
        if (on(name))
            kinds << letters;
    if (on("passphrase"))
        return refused("The demo can't do this.");
    if (kinds.isEmpty())
        kinds = QStringList{"ABCDEFGHJKLMNPQRSTUVWXYZ", "abcdefghijkmnopqrstuvwxyz", "23456789"};
    QRandomGenerator *const random = QRandomGenerator::system();
    bool given = false;
    const int length = wanted.queryItemValue("length").toInt(&given);
    QString password;
    for (int i = 0; i < (given ? std::clamp(length, 5, 128) : 14); ++i) {
        const QString from = i < kinds.size() ? kinds[i] : kinds.join(QString());
        password += from[random->bounded(int(from.size()))];
    }
    std::shuffle(password.begin(), password.end(), *random);
    return ok(QJsonObject{{"object", "string"}, {"data", password}});
}
