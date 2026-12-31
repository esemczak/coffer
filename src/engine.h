#pragma once

#include <QObject>
#include <functional>

#include "bwprocess.h"

class VaultApi;

// What Session drives: `bw` itself, a fake in the tests, or invented data for
// `--demo`. Callbacks run once, possibly before the function returns, but not
// after this object is gone. One thing at a time, as in BwProcess.
class Engine : public QObject {
    Q_OBJECT

public:
    using Login = BwProcess::Login;
    using Code = BwProcess::Code;
    using Account = BwProcess::Account;
    using Done = std::function<void(bool ok, QString error)>;
    using QObject::QObject;

    // Once this works, api() reaches a locked vault.
    virtual void start(Done done) = 0;
    // `ended` runs when `bw`, and the vault's keys with it, is gone.
    virtual void stop(std::function<void()> ended) = 0;

    virtual void checkLogin(std::function<void(Account, QString error)> done) = 0;
    virtual void login(const Login &login, std::function<void(Code)> askCode, Done done) = 0;
    // Whether it could be a code; if not, the question stands.
    virtual bool sendCode(const QString &code) = 0;
    virtual void cancelLogin() = 0;
    virtual void logout(Done done) = 0;

    // The same object for as long as this lives.
    virtual VaultApi *api() = 0;

signals:
    // It ended by itself after a start that worked. The vault is locked.
    void died();
};
