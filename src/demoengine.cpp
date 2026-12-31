#include "demoengine.h"

#include <QDateTime>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QUrl>
#include <QUrlQuery>

#include <utility>

namespace {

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

} // namespace

DemoEngine::DemoEngine(Scene scene, QObject *parent) : Engine(parent), m_scene(scene) {}

void DemoEngine::later(std::function<void()> what) {
    QTimer::singleShot(m_delayMs, this, std::move(what));
}

void DemoEngine::start(Done done) {
    later([done] { done(true, {}); });
}

void DemoEngine::stop(std::function<void()> ended) {
    m_vault.lock();
    ended();
}

void DemoEngine::checkLogin(std::function<void(Account, QString)> done) {
    switch (m_scene) {
    case AtUnlock:
        done(Account::LoggedIn, {});
        break;
    case AtLogin:
        done(Account::LoggedOut, {});
        break;
    case WithoutBw:
        done(Account::Unknown, tr("bw is missing or can't be run. Run bin/get-bw to install it."));
        break;
    }
}

void DemoEngine::login(const Login &login, std::function<void(Code)> askCode, Done done) {
    m_login = std::move(done);
    later([this, askCode, wrong = login.password == "wrong", withKey = !login.clientId.isEmpty()] {
        if (!m_login)
            return;
        if (!wrong && !withKey) {
            askCode(Code::TwoStep);
            return;
        }
        if (withKey)
            m_scene = AtUnlock;
        std::exchange(m_login, {})(withKey, withKey ? QString() : tr("bw could not log in."));
    });
}

bool DemoEngine::sendCode(const QString &) {
    if (!m_login)
        return false;
    later([this] {
        if (!m_login)
            return;
        m_scene = AtUnlock;
        std::exchange(m_login, {})(true, {});
    });
    return true;
}

void DemoEngine::cancelLogin() {
    if (const Done done = std::exchange(m_login, {}))
        done(false, {});
}

void DemoEngine::logout(Done done) {
    m_vault.lock();
    later([this, done] {
        m_scene = AtLogin;
        done(true, {});
    });
}

DemoEngine::Vault::Vault(const int &delayMs) : m_delayMs(delayMs) {
    QFile file(":/demo/vault.json");
    if (file.open(QIODevice::ReadOnly)) {
        const QJsonObject vault = QJsonDocument::fromJson(file.readAll()).object();
        m_folders = vault["folders"].toArray();
        m_items = vault["items"].toArray();
    }
    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, &Vault::answerNext);
}

DemoEngine::Vault::~Vault() {
    for (const Request &request : std::exchange(m_waiting, {}))
        request.done({ApiReply::Refused, {}, {}});
}

void DemoEngine::Vault::call(const QByteArray &method, const QByteArray &path, const std::optional<QJsonObject> &body,
                             Done done) {
    const QString password = body.value_or(QJsonObject())["password"].toString();
    m_waiting.enqueue({method + ' ' + path, password, std::move(done)});
    if (!m_timer.isActive())
        m_timer.start(m_delayMs);
}

void DemoEngine::Vault::answerNext() {
    const Request request = m_waiting.dequeue();
    if (!m_waiting.isEmpty())
        m_timer.start(m_delayMs);
    request.done(answer(request));
}

ApiReply DemoEngine::Vault::answer(const Request &request) {
    if (request.what == "POST /unlock") {
        if (request.password == "wrong")
            return {ApiReply::Refused, {}, "Cryptography error, The decryption operation failed"};
        m_open = true;
        return {ApiReply::Ok, {}, {}};
    }
    if (request.what == "POST /lock") {
        m_open = false;
        return {ApiReply::Ok, {}, {}};
    }
    if (!m_open)
        return {ApiReply::Locked, {}, "Vault is locked."};
    if (request.what == "POST /sync")
        return {ApiReply::Ok, {}, {}};
    if (request.what == "GET /list/object/folders")
        return {ApiReply::Ok, list(m_folders), {}};
    if (request.what.startsWith("GET /list/object/items"))
        return {ApiReply::Ok, list(only(m_items, request.what.contains("trash"), request.what.contains("archived"))), {}};
    if (request.what.startsWith("GET /object/totp/"))
        return code(request.what.sliced(request.what.lastIndexOf('/') + 1));
    if (request.what.startsWith("GET /generate?"))
        return password(QUrlQuery(QUrl(request.what.sliced(4))));
    return {ApiReply::Refused, {}, "The demo can't do this."};
}

// As bw makes them, or nearly.
ApiReply DemoEngine::Vault::password(const QUrlQuery &wanted) {
    QString characters, made;
    for (const auto &[name, set] : {std::pair("uppercase", "ABCDEFGHJKLMNPQRSTUVWXYZ"), std::pair("lowercase", "abcdefghijkmnopqrstuvwxyz"),
                                    std::pair("number", "23456789"), std::pair("special", "!@#$%^&*")})
        if (wanted.hasQueryItem(name))
            characters += set;
    if (characters.isEmpty())
        return {ApiReply::Refused, {}, "No characters to choose from."};
    for (int left = wanted.queryItemValue("length").toInt(); left > 0; --left)
        made += characters[QRandomGenerator::system()->bounded(int(characters.size()))];
    return {ApiReply::Ok, QJsonObject{{"object", "string"}, {"data", made}}, {}};
}

// Six digits that change every 30 seconds, and are no real code.
ApiReply DemoEngine::Vault::code(const QString &id) const {
    for (const QJsonValue &item : m_items) {
        if (item["id"].toString() != id || !item["login"]["totp"].isString())
            continue;
        const qint64 round = QDateTime::currentSecsSinceEpoch() / 30;
        const QString digits = QString::number(round * 7919 % 1000000).rightJustified(6, '0');
        return {ApiReply::Ok, QJsonObject{{"object", "string"}, {"data", digits}}, {}};
    }
    return {ApiReply::Refused, {}, "No TOTP available for this login."};
}
