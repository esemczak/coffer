#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QQueue>
#include <QTimer>
#include <QUrlQuery>

#include "vaultapi.h"

// The invented vault of `--demo`, which answers as `bw serve` does, one request
// at a time. It lasts as long as this. There are two copies, as with `bw`: the
// server's, and the one read from, which a sync brings up to date.
class DemoVault : public VaultApi {
public:
    explicit DemoVault(const int &delayMs);
    ~DemoVault() override;
    void call(const QByteArray &method, const QByteArray &path, const std::optional<QJsonObject> &body,
              Done done) override;
    void lock() { m_open = false; }

    // For tests, what another device does: these fields of the item change, or
    // with none it is deleted for good. Seen after the next sync.
    void changeElsewhere(const QString &id, const QJsonObject &fields);
    // For tests: carries out the next change, and then answers Unknown.
    void loseNextAnswer() { m_losing = true; }
    // For tests: answers Unknown to the next change, and doesn't carry it out.
    void loseNextChange() { m_dropping = true; }

private:
    struct Contents {
        QJsonArray folders, items;
    };
    struct Request {
        QByteArray method, path;
        QJsonObject body;
        Done done;
    };
    void answerNext();
    ApiReply answer(const Request &request);
    ApiReply change(const Request &request, const QString &kind, const QString &id, bool permanent);
    ApiReply saveItem(const QString &id, QJsonObject item);
    ApiReply code(const QString &id) const;
    static ApiReply generate(const QUrlQuery &wanted);

    const int &m_delayMs;
    QTimer m_timer;
    QQueue<Request> m_waiting;
    Contents m_server, m_here;
    bool m_open = false, m_losing = false, m_dropping = false;
};
