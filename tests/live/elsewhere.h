#pragma once

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QtTest>

#include <sys/prctl.h>
#include <sys/socket.h>
#include <unistd.h>

// What the live tests ask of tests/live/run-local: a second device of the same
// user, which is `bw` again but spoken to by other code than the app's, the
// server, and looks at files and ports. Each call waits for its answer.
namespace Elsewhere {

inline const QString server = qEnvironmentVariable("LIVE_SERVER"), email = qEnvironmentVariable("LIVE_EMAIL"),
                     password = qEnvironmentVariable("LIVE_PASSWORD");

// Where the app would keep the data of `bw`, in the run's temporary folder.
inline QString dataFolder() {
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/coffer-data/bw";
}

inline const QJsonObject ask(const QJsonObject &what) {
    static const int fd = qEnvironmentVariableIntValue("LIVE_SOCKET");
    const QByteArray line = QJsonDocument(what).toJson(QJsonDocument::Compact) + '\n';
    if (fd < 3 || ::send(fd, line.constData(), line.size(), MSG_NOSIGNAL) != line.size())
        qFatal("Run this with tests/live/run-local.");
    QByteArray answer;
    while (!answer.endsWith('\n')) {
        char part[65536];
        const auto got = ::read(fd, part, sizeof part);
        if (got <= 0)
            qFatal("run-local is gone.");
        answer.append(part, got);
    }
    return QJsonDocument::fromJson(answer).object();
}

inline const QJsonObject bw(const char *method, const QString &path, const QJsonValue &body = {}) {
    return ask({{"do", "bw"}, {"method", method}, {"path", path}, {"body", body}});
}
inline bool sync() { return bw("POST", "/sync")["ok"].toBool(); }

// The item as the server has it now, or nothing.
inline const QJsonObject item(const QString &id) {
    return sync() ? bw("GET", "/object/item/" + id)["data"].toObject() : QJsonObject{{"error", "no sync"}};
}
inline const QJsonObject login(const QString &id) { return item(id)["login"].toObject(); }

inline QStringList folders() {
    QStringList names;
    if (sync())
        for (const QJsonValue &folder : bw("GET", "/list/object/folders")["data"]["data"].toArray())
            if (!folder["id"].toString().isEmpty()) // that one is "No Folder"
                names << folder["name"].toString();
    return names;
}

// Makes an item, and returns it as the server has it.
inline const QJsonObject make(int type, const QString &name, const QJsonObject &more) {
    QJsonObject json{{"type", type}, {"name", name}, {"favorite", false}, {"reprompt", 0}};
    for (auto it = more.begin(); it != more.end(); ++it)
        json[it.key()] = it.value();
    const QJsonObject reply = bw("POST", "/object/item", json);
    if (!reply["ok"].toBool())
        qWarning() << "not made elsewhere:" << reply["message"].toString();
    return item(reply["data"]["id"].toString());
}

// Changes an item, which `change` gets. It waits until two seconds after the
// last change: the server takes a save for a conflict only if the item has
// changed more than a second after the version the save goes by, and Vaultwarden
// counts only whole seconds, so that it can miss one up to two seconds later.
inline bool change(const QString &id, const std::function<void(QJsonObject &)> &change) {
    QJsonObject json = item(id);
    const auto last = QDateTime::fromString(json["revisionDate"].toString(), Qt::ISODateWithMs);
    QTest::qWait(qBound(0, int(QDateTime::currentDateTimeUtc().msecsTo(last)) + 2100, 2100));
    change(json);
    const QJsonObject reply = bw("PUT", "/object/item/" + id, json);
    if (!reply["ok"].toBool())
        qWarning() << "not changed elsewhere:" << reply["message"].toString();
    return reply["ok"].toBool();
}
inline bool changeLogin(const QString &id, const QString &key, const QString &value) {
    return change(id, [&](QJsonObject &json) {
        QJsonObject login = json["login"].toObject();
        login[key] = value;
        json["login"] = login;
    });
}

inline void stopServer() { ask({{"do", "stop server"}}); }
inline void startServer() { ask({{"do", "start server"}}); }
// Ends every login of this account, on all devices.
inline void revokeLogin() { ask({{"do", "revoke"}}); }

// From now on this may be in no file of the run, and in no output.
inline QString secret(const QString &text) {
    ask({{"do", "secret"}, {"text", text}});
    return text;
}
inline QStringList strings(const QJsonValue &list) { return list.toVariant().toStringList(); }
inline QStringList leaks() { return strings(ask({{"do", "leaks"}})["data"]); }
inline QStringList filesWith(const QString &text) { return strings(ask({{"do", "files with"}, {"text", text}})["data"]); }

// How many run: the app, and each `bw` it started.
inline int programs() { return ask({{"do", "programs"}})["data"].toInt(); }

// The app and its `bw` have no port open, and the look was a good one.
inline void checkPorts() {
    // The window's tests turn this off as the app does, and then ss can't see
    // whose a port is.
    const int before = prctl(PR_GET_DUMPABLE);
    prctl(PR_SET_DUMPABLE, 1);
    const QJsonValue seen = ask({{"do", "ports"}})["data"];
    prctl(PR_SET_DUMPABLE, before);
    QVERIFY(seen["programs"].toInt() >= 2);
    QVERIFY(seen["server"].toInt() >= 1);
    QCOMPARE(strings(seen["open"]), QStringList());
}
// The files of the app and its `bw`, and all they wrote, hold no secret.
inline void checkLeaks() {
    QVERIFY2(!filesWith(email).filter("data.json").isEmpty(), "the search does not see the data of bw");
    // run-local puts what `bw` was given and what it wrote there.
    QVERIFY2(!filesWith("bw serve --hostname fd+connected://").filter("bw.log").isEmpty(), "bw is not watched");
    QCOMPARE(leaks(), QStringList());
}

} // namespace Elsewhere
