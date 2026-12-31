#pragma once

#include <QHash>
#include <QQueue>
#include <QtTest>

#include "vaultapi.h"

// What `bw serve` answers to GET /status, as its status command builds it.
inline ApiReply statusReply(const QString &user = "user-1", const QJsonValue &server = QJsonValue::Null,
                            const QString &status = "unlocked") {
    return {ApiReply::Ok,
            QJsonObject{{"object", "template"},
                        {"template", QJsonObject{{"serverUrl", server}, {"lastSync", QJsonValue::Null},
                                                 {"userEmail", "me@example.com"}, {"userId", user}, {"status", status}}}},
            {}};
}

// The vault's API as a test plays it. Replies come later, from the event loop,
// as over the real connection. A call with no reply set fails the test.
class FakeApi : public VaultApi {
public:
    struct Call {
        QByteArray method, path;
        std::optional<QJsonObject> body;
    };

    using VaultApi::VaultApi;
    ~FakeApi() override {
        while (!m_pending.isEmpty())
            answerFirst(true);
    }

    // Sets what "GET /path" answers. Set several and they are served in order;
    // the last one repeats.
    void reply(QByteArray methodAndPath, ApiReply reply) { m_replies[methodAndPath].list.append(reply); }

    void call(const QByteArray &method, const QByteArray &path, const std::optional<QJsonObject> &body,
              Done done) override {
        calls.append({method, path, body});
        ApiReply reply{ApiReply::Refused, {}, "The test set no reply for this."};
        const QByteArray key = method + ' ' + path;
        const auto it = m_replies.find(key);
        if (it == m_replies.end() && key == "GET /status") {
            reply = statusReply(); // asked after anything that failed
        } else if (it == m_replies.end()) {
            QTest::qFail("Unexpected call: " + key, __FILE__, __LINE__);
        } else {
            const qsizetype at = qMin(it->next, it->list.size() - 1);
            it->next = at + 1;
            reply = it->list.at(at);
        }
        m_pending.enqueue({std::move(done), reply});
        QMetaObject::invokeMethod(this, [this] {
            if (hold)
                ++m_held;
            else
                answerFirst(false);
        }, Qt::QueuedConnection);
    }

    // While set, no answer comes until release().
    bool hold = false;
    void release() {
        hold = false;
        for (; m_held > 0; --m_held)
            answerFirst(false);
    }

    // Only the one that has waited longest; the rest go on waiting.
    void releaseOne() {
        if (m_held > 0) {
            --m_held;
            answerFirst(false);
        }
    }

    QList<Call> calls;

private:
    struct Replies {
        QList<ApiReply> list;
        qsizetype next = 0;
    };

    // Nothing may follow `done`: it may delete this.
    void answerFirst(bool gone) {
        const auto [done, reply] = m_pending.dequeue();
        if (done)
            done(gone ? ApiReply{ApiReply::Unknown, {}, "The fake is gone."} : reply);
    }

    QHash<QByteArray, Replies> m_replies;
    QQueue<std::pair<Done, ApiReply>> m_pending;
    int m_held = 0;
};
