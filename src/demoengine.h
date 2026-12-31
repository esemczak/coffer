#pragma once

#include "demovault.h"
#include "engine.h"

// For `--demo`: an invented vault that needs no `bw`, no account and no
// network. What is changed lasts until the app ends. Any master password opens it but "wrong".
class DemoEngine : public Engine {
    Q_OBJECT

public:
    enum Scene { AtUnlock, AtLogin, WithoutBw };

    explicit DemoEngine(Scene scene = AtUnlock, QObject *parent = nullptr);

    // For tests: how long each answer takes.
    void setDelay(int ms) { m_delayMs = ms; }

    void start(Done done) override;
    void stop(std::function<void()> ended) override;
    void checkLogin(std::function<void(Account, QString)> done) override;
    void login(const Login &login, std::function<void(Code)> askCode, Done done) override;
    bool sendCode(const QString &code) override;
    void cancelLogin() override;
    void logout(Done done) override;
    VaultApi *api() override { return &m_vault; }
    DemoVault *vault() { return &m_vault; }

private:
    void later(std::function<void()> what);

    Scene m_scene;
    int m_delayMs = 450;
    DemoVault m_vault{m_delayMs};
    Done m_login; // set while a login is under way
    std::function<void()> m_enter; // into its account, once the code is there
};
