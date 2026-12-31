#pragma once

#include "bwclient.h"
#include "engine.h"

// The real thing: `bw` and the socket to it.
class BwEngine : public Engine {
    Q_OBJECT

public:
    explicit BwEngine(const QString &dataDir, const QString &program = "bw", int requestMs = 60000,
                      QObject *parent = nullptr);

    void start(Done done) override;
    void stop(std::function<void()> ended) override;
    void checkLogin(std::function<void(Account, QString)> done) override;
    void login(const Login &login, std::function<void(Code)> askCode, Done done) override;
    bool sendCode(const QString &code) override { return m_process.sendCode(code); }
    void cancelLogin() override { m_process.cancelLogin(); }
    void logout(Done done) override;
    VaultApi *api() override { return &m_client; }

private:
    BwProcess m_process;
    BwClient m_client;
};
