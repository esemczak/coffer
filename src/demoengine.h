#pragma once

#include <QJsonArray>
#include <QQueue>
#include <QTimer>
#include <QUrlQuery>

#include "engine.h"
#include "vaultapi.h"

// For `--demo`: an invented vault that needs no `bw`, no account and no
// network, and saves nothing. Any master password opens it but "wrong".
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

private:
    // One request at a time, like BwClient.
    class Vault : public VaultApi {
    public:
        explicit Vault(const int &delayMs);
        ~Vault() override;
        void call(const QByteArray &method, const QByteArray &path, const std::optional<QJsonObject> &body,
                  Done done) override;
        void lock() { m_open = false; }

    private:
        struct Request {
            QByteArray what; // method and path
            QString password;
            Done done;
        };
        void answerNext();
        ApiReply answer(const Request &request);
        ApiReply code(const QString &id) const;
        static ApiReply password(const QUrlQuery &wanted);

        const int &m_delayMs;
        QTimer m_timer;
        QQueue<Request> m_waiting;
        QJsonArray m_folders, m_items;
        bool m_open = false;
    };

    void later(std::function<void()> what);

    Scene m_scene;
    int m_delayMs = 450;
    Vault m_vault{m_delayMs};
    Done m_login; // set while a login is under way
};
