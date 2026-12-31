#pragma once

#include <QHash>
#include <QStringList>

#include <utility>

#include "engine.h"
#include "fakeapi.h"
#include "vaultapi.h"

// A vault that answers as told, at once or, while `hold` is set, on release().
class FakeVault : public VaultApi {
public:
    ~FakeVault() override {
        while (!waiting.isEmpty())
            waiting.takeFirst().second({ApiReply::Refused, {}, "The connection to bw is closed."});
    }

    void call(const QByteArray &method, const QByteArray &path, const std::optional<QJsonObject> &body,
              Done done) override {
        const QString name = method + " " + path;
        *log << name;
        bodies << body.value_or(QJsonObject());
        if (hold)
            waiting.append({name, std::move(done)});
        else
            done(replies.value(name, ok()));
    }

    static ApiReply ok() { return {ApiReply::Ok, {}, {}}; }

    // Answers the oldest call, if any.
    void release() {
        if (waiting.isEmpty())
            return;
        const auto next = waiting.takeFirst();
        next.second(replies.value(next.first, ok()));
    }

    // As BwClient does when `bw` stops answering.
    void lose() {
        const auto unanswered = std::exchange(waiting, {});
        emit lost();
        for (const auto &call : unanswered)
            call.second({ApiReply::Unknown, {}, {}});
    }

    QStringList *log = nullptr;
    QList<QJsonObject> bodies;
    QHash<QString, ApiReply> replies{{"GET /status", statusReply()}};
    bool hold = false;
    QList<std::pair<QString, Done>> waiting;
};

class FakeEngine : public Engine {
public:
    FakeEngine() { vault.log = &log; }

    void start(Done done) override {
        log << "start";
        if (holdStart)
            starting = std::move(done);
        else
            done(startError.isEmpty(), startError);
    }
    void stop(std::function<void()> ended) override {
        log << "stop";
        drop();
        if (holdStop)
            stopping = std::move(ended);
        else
            ended();
    }
    void checkLogin(std::function<void(Account, QString)> done) override {
        log << "check";
        done(account, account == Account::Unknown ? "No bw." : "");
    }
    void login(const Login &login, std::function<void(Code)> askCode, Done done) override {
        log << "login";
        given = login;
        ask = std::move(askCode);
        finish = std::move(done);
    }
    bool sendCode(const QString &code) override {
        if (code == "bad")
            return false;
        codes << code;
        return true;
    }
    void cancelLogin() override {
        log << "cancel";
        endLogin(false, "The login was cancelled.");
    }
    void logout(Done done) override {
        log << "logout";
        drop();
        finish = std::move(done);
    }
    VaultApi *api() override { return &vault; }

    // The running login or logout ends.
    void endLogin(bool ok, const QString &error = {}) {
        if (const auto done = std::exchange(finish, {}))
            done(ok, error);
    }
    // As BwClient does when its socket goes.
    void drop() {
        for (const auto &call : std::exchange(vault.waiting, {}))
            call.second({ApiReply::Unknown, {}, {}});
    }

    QStringList log; // what was asked of it and of the vault, in order
    FakeVault vault;
    Account account = Account::LoggedIn;
    QString startError;
    bool holdStop = false;
    std::function<void()> stopping;
    bool holdStart = false;
    Done starting;
    Login given;
    std::function<void(Code)> ask;
    Done finish;
    QStringList codes;
};
