#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QtTest>

#include <cerrno>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>

#include "bwclient.h"

namespace {

QByteArray http(int status, const QByteArray &body) {
    return "HTTP/1.1 " + QByteArray::number(status) + " X\r\nContent-Length: " + QByteArray::number(body.size())
           + "\r\n\r\n" + body;
}

QByteArray refusal(const QString &message) {
    return http(400, QJsonDocument(QJsonObject{{"success", false}, {"message", message}}).toJson());
}

const QByteArray fine = http(200, R"({"success":true,"data":{"n":1}})");

// A client on one end of a socket pair, and the test playing `bw` on the other.
struct Pair {
    explicit Pair(int timeoutMs = 60000) : client(new BwClient(timeoutMs)) {
        int fds[2];
        if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds) != 0)
            qFatal("socketpair failed");
        ours = fds[1];
        fcntl(ours, F_SETFL, O_NONBLOCK);
        client->attach(fds[0]);
    }
    ~Pair() {
        delete client;
        hangUp();
    }

    void hangUp() {
        if (ours >= 0)
            close(ours);
        ours = -1;
    }
    void say(const QByteArray &bytes) { QCOMPARE(write(ours, bytes.constData(), bytes.size()), bytes.size()); }
    // What has arrived since the last look.
    QByteArray heard() {
        QByteArray all;
        char buffer[65536];
        for (ssize_t n; (n = read(ours, buffer, sizeof buffer)) > 0;)
            all.append(buffer, n);
        return all;
    }
    bool closedByClient() {
        // Closing with input still unread shows as a reset.
        char byte;
        const ssize_t n = recv(ours, &byte, 1, MSG_PEEK);
        return n == 0 || (n < 0 && errno == ECONNRESET);
    }

    void call(const QByteArray &method, const QByteArray &path, const std::optional<QJsonObject> &body = std::nullopt) {
        client->call(method, path, body, [this, path](const ApiReply &reply) {
            order << path;
            replies << reply;
        });
    }

    QPointer<BwClient> client;
    int ours = -1;
    QList<QByteArray> order;
    QList<ApiReply> replies;
};

} // namespace

class BwClientTests : public QObject {
    Q_OBJECT

private slots:
    void sendsOneAtATime() {
        Pair pair;
        pair.call("GET", "/one");
        pair.call("GET", "/two");
        QTest::qWait(20);
        QByteArray heard = pair.heard();
        QVERIFY(heard.startsWith("GET /one HTTP/1.1\r\n"));
        QVERIFY(!heard.contains("/two"));

        // Half a reply is not one.
        pair.say(fine.left(30));
        QTest::qWait(20);
        QVERIFY(pair.replies.isEmpty());
        QVERIFY(pair.heard().isEmpty());

        pair.say(fine.mid(30));
        QTRY_COMPARE(pair.replies.size(), 1);
        QCOMPARE(pair.replies[0].kind, ApiReply::Ok);
        QCOMPARE(pair.replies[0].data.toObject().value("n").toInt(), 1);
        QTRY_VERIFY((heard += pair.heard()).contains("GET /two HTTP/1.1\r\n"));
        pair.say(fine);
        QTRY_COMPARE(pair.order, (QList<QByteArray>{"/one", "/two"}));
    }

    // More than the socket holds at once goes out in pieces.
    void sendsLargeBody() {
        Pair pair;
        const QString notes(3 << 20, 'x');
        pair.call("PUT", "/object/item/1", QJsonObject{{"notes", notes}});
        QByteArray heard;
        QTRY_VERIFY((heard += pair.heard()).endsWith("xx\"}"));
        QVERIFY(heard.size() > notes.size());
        pair.say(fine);
        QTRY_COMPARE(pair.replies.size(), 1);
        QCOMPARE(pair.replies[0].kind, ApiReply::Ok);
    }

    // For whoever finds out later that it wasn't done, and wants to say why.
    void unknownKeepsWhatWasSaid() {
        const QString said = "The field Name exceeds the maximum encrypted value length of 1000 characters.";
        Pair pair;
        pair.call("POST", "/object/folder", QJsonObject{{"name", "x"}});
        pair.say(refusal(said));
        QTRY_COMPARE(pair.replies.size(), 1);
        QCOMPARE(pair.replies[0].kind, ApiReply::Unknown);
        QCOMPARE(pair.replies[0].reason, said);
        QVERIFY(!pair.replies[0].message.contains("maximum"));
        QVERIFY(pair.replies[0].sent);
    }

    // Something in between spoke, not the server: that is no reason.
    void openStatusGivesNoReason() {
        for (const char *said : {"status code 504 Gateway Timeout: the upstream server took too long to respond",
                                 "status code 408 Request Timeout: maximum length", R"({"response":"status code 429","statusCode":502})",
                                 "status code 400: exceeds the maximum length of 9, status code 503"}) {
            Pair pair;
            pair.call("POST", "/object/item", QJsonObject{{"name", "x"}});
            pair.say(refusal(said));
            QTRY_COMPARE(pair.replies.size(), 1);
            QCOMPARE(pair.replies[0].kind, ApiReply::Unknown);
            QCOMPARE(pair.replies[0].reason, QString());
        }
    }

    void saysWhatNeverWentOut() {
        Pair pair;
        pair.call("PUT", "/object/item/1", QJsonObject{});
        pair.call("PUT", "/object/item/2", QJsonObject{});
        QTest::qWait(20);
        pair.client->detach();
        pair.call("PUT", "/object/item/3", QJsonObject{});
        QCOMPARE(pair.replies.size(), 3);
        QCOMPARE(pair.replies[0].kind, ApiReply::Unknown);
        QVERIFY(pair.replies[0].sent);
        for (int i : {1, 2}) {
            QCOMPARE(pair.replies[i].kind, ApiReply::Refused);
            QVERIFY(!pair.replies[i].sent);
        }
    }

    void mapsReply_data() {
        QTest::addColumn<QByteArray>("method");
        QTest::addColumn<QByteArray>("path");
        QTest::addColumn<QByteArray>("reply");
        QTest::addColumn<int>("kind");
        const QByteArray item = "/object/item/1";
        QTest::newRow("no body") << QByteArray("GET") << item << http(200, "") << int(ApiReply::Unknown);
        QTest::newRow("not JSON") << QByteArray("GET") << item << http(404, "Not Found") << int(ApiReply::Unknown);
        QTest::newRow("no success") << QByteArray("GET") << item << http(200, "{}") << int(ApiReply::Unknown);
        QTest::newRow("success with an error status")
            << QByteArray("GET") << item << http(500, R"({"success":true})") << int(ApiReply::Unknown);
        QTest::newRow("read refused") << QByteArray("GET") << item << refusal("Whatever.") << int(ApiReply::Refused);
        QTest::newRow("unlock refused") << QByteArray("POST") << QByteArray("/unlock")
                                        << refusal("Cryptography error, The decryption operation failed")
                                        << int(ApiReply::Refused);
        QTest::newRow("no such item") << QByteArray("PUT") << item << refusal("Not found.") << int(ApiReply::Refused);
        QTest::newRow("server refused")
            << QByteArray("PUT") << item
            << refusal("EditCipherError: error in response: status code 400 Bad Request: {}") << int(ApiReply::Refused);
        // What the real bw says when the server may have saved the change.
        QTest::newRow("no answer from the server")
            << QByteArray("PUT") << item
            << refusal("EditCipherError: error in reqwest-middleware: error sending request") << int(ApiReply::Unknown);
        QTest::newRow("gateway failed")
            << QByteArray("DELETE") << item
            << refusal("DeleteCipherError: error in response: status code 502 Bad Gateway: status code 400")
            << int(ApiReply::Unknown);
        QTest::newRow("gateway failed, page says out of date")
            << QByteArray("PUT") << item
            << refusal("EditCipherError: error in response: status code 502 Bad Gateway: "
                       "<p>Your browser is out of date</p>")
            << int(ApiReply::Unknown);
        QTest::newRow("server timed out, page says out of date")
            << QByteArray("PUT") << item << refusal("status code 408 Request Timeout: it is out of date")
            << int(ApiReply::Unknown);
        QTest::newRow("gateway failed, page names another status")
            << QByteArray("POST") << QByteArray("/object/folder")
            << refusal(R"({"response":{"page":"status code 400, is out of date"},"statusCode":502})")
            << int(ApiReply::Unknown);
        QTest::newRow("gateway failed, folder")
            << QByteArray("POST") << QByteArray("/object/folder")
            << refusal(R"({"response":null,"statusCode":502})") << int(ApiReply::Unknown);
        QTest::newRow("server timed out") << QByteArray("PUT") << item << refusal("status code 408 Request Timeout")
                                          << int(ApiReply::Unknown);
    }

    void mapsReply() {
        QFETCH(QByteArray, method);
        QFETCH(QByteArray, path);
        QFETCH(QByteArray, reply);
        QFETCH(int, kind);
        Pair pair;
        pair.call(method, path);
        pair.say(reply);
        QTRY_COMPARE(pair.replies.size(), 1);
        QCOMPARE(int(pair.replies[0].kind), kind);
        QVERIFY(!pair.replies[0].message.isEmpty());
        // A whole reply leaves the connection usable, whatever it said.
        pair.call("GET", "/status");
        pair.say(fine);
        QTRY_COMPARE(pair.replies.size(), 2);
        QCOMPARE(pair.replies[1].kind, ApiReply::Ok);
    }

    void mapsConflict_data() {
        QTest::addColumn<QString>("message");
        QTest::newRow("item") << "The item cannot be saved because it is out of date. Sync and try again.";
        QTest::newRow("cipher") << "The client copy of this cipher is out of date. Resync the client and try again.";
        QTest::newRow("as bw wraps it") << "EditCipherError: error in response: status code 400 Bad Request: "
                                           "{\"message\":\"The client copy of this cipher is out of date.\"}";
    }

    void mapsConflict() {
        QFETCH(QString, message);
        Pair pair;
        pair.call("PUT", "/object/item/1", QJsonObject{});
        pair.say(refusal(message));
        QTRY_COMPARE(pair.replies.size(), 1);
        QCOMPARE(pair.replies[0].kind, ApiReply::Conflict);
        QCOMPARE(pair.replies[0].message, message);
    }

    void mapsLocked() {
        Pair pair;
        pair.call("PUT", "/object/item/1", QJsonObject{});
        pair.say(refusal("Vault is locked."));
        QTRY_COMPARE(pair.replies.size(), 1);
        QCOMPARE(pair.replies[0].kind, ApiReply::Locked);
    }

    void socketClosedMidCall() {
        Pair pair;
        pair.call("PUT", "/one");
        pair.call("PUT", "/two");
        pair.call("PUT", "/three");
        QTest::qWait(20);
        QVERIFY(!pair.heard().contains("/two"));
        pair.hangUp();
        QTRY_COMPARE(pair.replies.size(), 3);
        QCOMPARE(pair.order, (QList<QByteArray>{"/one", "/two", "/three"}));
        QCOMPARE(pair.replies[0].kind, ApiReply::Unknown);
        QCOMPARE(pair.replies[1].kind, ApiReply::Refused);
        QCOMPARE(pair.replies[2].kind, ApiReply::Refused);
    }

    void timesOut() {
        Pair pair(50);
        pair.call("PUT", "/one");
        pair.call("PUT", "/two");
        QTRY_COMPARE(pair.replies.size(), 2);
        QCOMPARE(pair.replies[0].kind, ApiReply::Unknown);
        QCOMPARE(pair.replies[1].kind, ApiReply::Refused);
        QVERIFY(!pair.heard().contains("/two"));
        QVERIFY(pair.closedByClient());
    }

    void tellsWhenTheConnectionIsLost_data() {
        QTest::addColumn<QByteArray>("how");
        QTest::addColumn<int>("told");
        for (const char *how : {"no answer", "hung up", "hung up between", "garbage", "answered, then hung up"})
            QTest::newRow(how) << QByteArray(how) << 1;
        for (const char *how : {"detached", "attached anew", "deleted"})
            QTest::newRow(how) << QByteArray(how) << 0;
    }

    void tellsWhenTheConnectionIsLost() {
        QFETCH(QByteArray, how);
        QFETCH(int, told);
        Pair pair(how == "no answer" ? 50 : 60000);
        int lost = 0;
        connect(pair.client, &VaultApi::lost, this, [&] { ++lost; });
        if (how != "hung up between")
            pair.call("GET", "/one");
        if (how == "garbage")
            pair.say("nonsense\r\n\r\n");
        if (how == "answered, then hung up")
            pair.say(fine);
        if (how.contains("hung up"))
            pair.hangUp();
        int fds[2];
        QCOMPARE(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds), 0);
        if (how == "detached")
            pair.client->detach();
        else if (how == "attached anew")
            pair.client->attach(dup(fds[0]));
        else if (how == "deleted")
            delete std::exchange(pair.client, nullptr);
        if (told)
            QTRY_COMPARE(lost, told);
        QTest::qWait(30);
        QCOMPARE(lost, told);
        if (how != "hung up between")
            QCOMPARE(pair.replies.size(), 1);
        close(fds[0]);
        close(fds[1]);
    }

    void timesOutOnlyWhileRunning() {
        Pair pair(50);
        QTest::qWait(80);
        pair.call("GET", "/one");
        pair.say(fine);
        QTRY_COMPARE(pair.replies.size(), 1);
        QCOMPARE(pair.replies[0].kind, ApiReply::Ok);
        QTest::qWait(80);
        QVERIFY(!pair.closedByClient());
    }

    void waitingIsNotCounted() {
        Pair pair(300);
        pair.call("GET", "/one");
        pair.call("GET", "/two");
        for (int answered = 1; answered <= 2; ++answered) {
            QTest::qWait(200); // together more than the limit
            pair.say(fine);
            QTRY_COMPARE(pair.replies.size(), answered);
            QCOMPARE(pair.replies.last().kind, ApiReply::Ok);
        }
        QVERIFY(!pair.closedByClient());
    }

    // It may wait long for the network. Those behind it have their own limit.
    void syncMayTakeLonger() {
        Pair pair(200);
        pair.call("POST", "/sync");
        pair.call("GET", "/one");
        QTest::qWait(350);
        QVERIFY(pair.replies.isEmpty());
        QVERIFY(!pair.heard().contains("/one"));
        pair.say(fine);
        QTRY_COMPARE(pair.replies.size(), 1);
        QCOMPARE(pair.replies[0].kind, ApiReply::Ok);
        QTest::qWait(100);
        QCOMPARE(pair.replies.size(), 1);
        QVERIFY(pair.heard().contains("/one"));
        // And only their own.
        QElapsedTimer since;
        since.start();
        QTRY_COMPARE(pair.replies.size(), 2);
        QCOMPARE(pair.replies[1].kind, ApiReply::Unknown);
        QVERIFY2(since.elapsed() < 250, qPrintable(QString::number(since.elapsed())));
    }

    void syncHasALimitToo() {
        Pair pair(50);
        QElapsedTimer since;
        since.start();
        pair.call("POST", "/sync");
        QTRY_COMPARE(pair.replies.size(), 1);
        QVERIFY2(since.elapsed() >= 140, qPrintable(QString::number(since.elapsed())));
        pair.heard();
        QVERIFY(pair.closedByClient());
    }

    void ignoresInputBetweenRequests_data() {
        QTest::addColumn<QByteArray>("stray");
        QTest::addColumn<bool>("noticed"); // the event loop saw it before the call
        QTest::newRow("whole reply") << fine << true;
        QTest::newRow("whole reply, unread") << fine << false;
        QTest::newRow("interim reply") << QByteArray("HTTP/1.1 100 Continue\r\n\r\n") << true;
        QTest::newRow("one byte, unread") << QByteArray("H") << false;
    }

    void ignoresInputBetweenRequests() {
        QFETCH(QByteArray, stray);
        QFETCH(bool, noticed);
        Pair pair;
        pair.say(stray);
        if (noticed)
            QTRY_VERIFY(pair.closedByClient());
        pair.call("GET", "/one");
        QCOMPARE(pair.replies.size(), 1);
        QCOMPARE(pair.replies[0].kind, ApiReply::Refused);
        QVERIFY(pair.closedByClient());
        QVERIFY(pair.heard().isEmpty());
    }

    void breaksOnInputAfterReply_data() {
        QTest::addColumn<QByteArray>("extra");
        QTest::newRow("second reply") << fine;
        QTest::newRow("part of one") << fine.left(10);
        QTest::newRow("garbage") << QByteArray("nonsense\r\n");
        QTest::newRow("interim reply") << QByteArray("HTTP/1.1 100 Continue\r\n\r\n");
    }

    void breaksOnInputAfterReply() {
        QFETCH(QByteArray, extra);
        Pair pair;
        pair.call("GET", "/one");
        pair.call("GET", "/two");
        pair.say(fine + extra);
        QTRY_COMPARE(pair.replies.size(), 2);
        QCOMPARE(pair.replies[0].kind, ApiReply::Ok);
        QCOMPARE(pair.replies[1].kind, ApiReply::Refused);
        QVERIFY(!pair.heard().contains("/two"));
        QVERIFY(pair.closedByClient());
    }

    void garbageInsteadOfReply() {
        Pair pair;
        pair.call("PUT", "/one");
        pair.say("nonsense\r\n");
        QTRY_COMPARE(pair.replies.size(), 1);
        QCOMPARE(pair.replies[0].kind, ApiReply::Unknown);
        QVERIFY(!pair.replies[0].message.contains("nonsense"));
    }

    // A reply before the whole request is out leaves the rest of it in the way.
    void replyBeforeRequestIsSent() {
        Pair pair;
        pair.call("PUT", "/one", QJsonObject{{"notes", QString(3 << 20, 'x')}});
        pair.say(fine);
        QTRY_COMPARE(pair.replies.size(), 1);
        QCOMPARE(pair.replies[0].kind, ApiReply::Unknown);
    }

    void refusesUnsafePath() {
        Pair pair;
        pair.call("GET", "/one\r\nX: y");
        QCOMPARE(pair.replies.size(), 1);
        QCOMPARE(pair.replies[0].kind, ApiReply::Refused);
        QTest::qWait(20);
        QVERIFY(pair.heard().isEmpty());
        QVERIFY(!pair.closedByClient());
    }

    void refusesWhenDetached() {
        BwClient client;
        int kind = -1;
        client.call("GET", "/one", std::nullopt, [&](const ApiReply &reply) { kind = reply.kind; });
        QCOMPARE(kind, int(ApiReply::Refused));
    }

    void detachAndDestroyFinishCalls_data() {
        QTest::addColumn<bool>("destroy");
        QTest::newRow("detach") << false;
        QTest::newRow("destroy") << true;
    }

    void detachAndDestroyFinishCalls() {
        QFETCH(bool, destroy);
        Pair pair;
        pair.call("PUT", "/one");
        pair.call("PUT", "/two");
        if (destroy)
            delete pair.client;
        else
            pair.client->detach();
        QCOMPARE(pair.replies.size(), 2);
        QCOMPARE(pair.replies[0].kind, ApiReply::Unknown);
        QCOMPARE(pair.replies[1].kind, ApiReply::Refused);
        QTest::qWait(20);
        QCOMPARE(pair.replies.size(), 2);
    }

    void attachReplacesConnection() {
        Pair pair;
        pair.call("PUT", "/one");
        int fds[2];
        QCOMPARE(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds), 0);
        pair.client->attach(fds[0]);
        QCOMPARE(pair.replies.size(), 1);
        QCOMPARE(pair.replies[0].kind, ApiReply::Unknown);
        pair.heard();
        QVERIFY(pair.closedByClient());
        pair.hangUp();
        pair.ours = fds[1];
        fcntl(pair.ours, F_SETFL, O_NONBLOCK);
        pair.call("GET", "/two");
        pair.say(fine);
        QTRY_COMPARE(pair.replies.size(), 2);
        QCOMPARE(pair.replies[1].kind, ApiReply::Ok);
    }

    // The callback's own call waits its turn behind those already queued.
    void callsFromCallback() {
        Pair pair;
        pair.client->call("GET", "/one", std::nullopt, [&](const ApiReply &) {
            pair.order << "/one";
            pair.call("GET", "/three");
        });
        pair.call("GET", "/two");
        for (int done = 1; done <= 3; ++done) {
            pair.say(fine);
            QTRY_COMPARE(pair.order.size(), done);
        }
        QCOMPARE(pair.order, (QList<QByteArray>{"/one", "/two", "/three"}));
    }

    void callbackDeletesClient_data() {
        QTest::addColumn<QString>("end");
        for (const char *end : {"reply", "hang up", "time out", "detach", "attach"})
            QTest::newRow(end) << end;
    }

    void callbackDeletesClient() {
        QFETCH(QString, end);
        Pair pair(end == "time out" ? 50 : 60000);
        int first = 0;
        pair.client->call("GET", "/one", std::nullopt, [&](const ApiReply &) {
            ++first;
            delete pair.client;
        });
        pair.call("GET", "/two");
        int fds[2] = {-1, -1};
        if (end == "reply") {
            pair.say(fine);
        } else if (end == "hang up") {
            pair.hangUp();
        } else if (end == "detach") {
            pair.client->detach();
        } else if (end == "attach") {
            QCOMPARE(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds), 0);
            pair.client->attach(fds[0]);
        }
        QTRY_COMPARE(pair.replies.size(), 1);
        QCOMPARE(pair.replies[0].kind, ApiReply::Refused);
        QTest::qWait(20);
        QCOMPARE(first, 1);
        QCOMPARE(pair.replies.size(), 1);
        if (fds[1] >= 0) {
            char byte;
            QCOMPARE(read(fds[1], &byte, 1), 0); // the new socket was closed too
            close(fds[1]);
        }
    }
};

QTEST_GUILESS_MAIN(BwClientTests)
#include "tst_bwclient.moc"
