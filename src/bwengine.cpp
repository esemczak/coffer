#include "bwengine.h"

BwEngine::BwEngine(const QString &dataDir, const QString &program, int requestMs, QObject *parent)
    : Engine(parent), m_process(dataDir, program), m_client(requestMs) {
    connect(&m_process, &BwProcess::died, this, [this] {
        m_client.detach();
        emit died();
    });
}

// Everything that ends `bw serve` lets go of its socket first, so no request
// is left waiting for an answer from it.

void BwEngine::start(Done done) {
    m_client.detach();
    m_process.start([this, done = std::move(done)](int fd, const QString &error) {
        if (fd >= 0)
            m_client.attach(fd);
        done(fd >= 0, error);
    });
}

void BwEngine::stop(std::function<void()> ended) {
    m_client.detach();
    m_process.stop(std::move(ended));
}

void BwEngine::checkLogin(std::function<void(Account, QString)> done) {
    m_client.detach();
    m_process.checkLogin(std::move(done));
}

void BwEngine::login(const Login &login, std::function<void(Code)> askCode, Done done) {
    m_client.detach();
    m_process.login(login, std::move(askCode), std::move(done));
}

void BwEngine::logout(Done done) {
    m_client.detach();
    m_process.logout(std::move(done));
}
