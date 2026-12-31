#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest>

#include "httpframe.h"

namespace {

const QByteArray lengthReply = "HTTP/1.1 200 OK\r\n"
                               "Content-Type: application/json\r\n"
                               "Content-Length: 16\r\n"
                               "\r\n"
                               "{\"success\":true}";

const QByteArray chunkedReply = "HTTP/1.1 200 OK\r\n"
                                "Transfer-Encoding: chunked\r\n"
                                "\r\n"
                                "5\r\n{\"suc\r\n"
                                "B;note=x\r\ncess\":true}\r\n"
                                "0\r\n"
                                "X-Trailer: y\r\n"
                                "\r\n";

// The one reply in `bytes`, fed a byte at a time, so every split is covered.
// Nothing may come out before the last byte.
std::optional<HttpFrame::Reply> byteByByte(const QByteArray &bytes) {
    HttpFrame::Parser parser;
    for (qsizetype i = 0; i < bytes.size(); ++i) {
        parser.feed(bytes.mid(i, 1));
        const auto reply = parser.take();
        if (parser.broken())
            return std::nullopt;
        if (reply)
            return i == bytes.size() - 1 ? reply : std::nullopt;
    }
    return std::nullopt;
}

} // namespace

class HttpFrameTests : public QObject {
    Q_OBJECT

private slots:
    void requestHasHostAndLength() {
        const QJsonObject body{{"name", QString::fromUtf8("żółw")}};
        const QByteArray json = QJsonDocument(body).toJson(QJsonDocument::Compact);
        QVERIFY(json.size() > QString::fromUtf8(json).size());

        const QByteArray request = HttpFrame::request("POST", "/object/item", body);
        QVERIFY(request.startsWith("POST /object/item HTTP/1.1\r\n"));
        QVERIFY(request.contains("\r\nHost: localhost:8087\r\n"));
        QVERIFY(request.contains("\r\nConnection: keep-alive\r\n"));
        QVERIFY(request.contains("\r\nContent-Type: application/json\r\n"));
        QVERIFY(request.contains("\r\nContent-Length: " + QByteArray::number(json.size()) + "\r\n"));
        QVERIFY(request.endsWith("\r\n\r\n" + json));
    }

    void requestWithoutBody() {
        const QByteArray get = HttpFrame::request("GET", "/status", std::nullopt);
        QVERIFY(get.startsWith("GET /status HTTP/1.1\r\n"));
        QVERIFY(get.endsWith("\r\n\r\n"));
        QVERIFY(!get.contains("Content-"));
        QVERIFY(HttpFrame::request("POST", "/lock", std::nullopt).contains("\r\nContent-Length: 0\r\n"));
    }

    void refusesLineBreaks() {
        QVERIFY(HttpFrame::request("GET", "/a\r\nX: y", std::nullopt).isEmpty());
        QVERIFY(HttpFrame::request("GET", "/a\n", std::nullopt).isEmpty());
        QVERIFY(HttpFrame::request("GET\r", "/a", std::nullopt).isEmpty());
    }

    void parsesContentLength() {
        const auto reply = byteByByte(lengthReply);
        QVERIFY(reply);
        QCOMPARE(reply->status, 200);
        QCOMPARE(reply->body, QByteArray("{\"success\":true}"));
    }

    void parsesChunked() {
        const auto reply = byteByByte(chunkedReply);
        QVERIFY(reply);
        QCOMPARE(reply->status, 200);
        QCOMPARE(reply->body, QByteArray("{\"success\":true}"));
    }

    void parsesTwoRepliesInOneRead() {
        HttpFrame::Parser parser;
        parser.feed(chunkedReply + "HTTP/1.1 400 Bad Request\r\nContent-Length: 2\r\n\r\nno");
        const auto first = parser.take();
        const auto second = parser.take();
        QVERIFY(first && second);
        QCOMPARE(first->status, 200);
        QCOMPARE(first->body, QByteArray("{\"success\":true}"));
        QCOMPARE(second->status, 400);
        QCOMPARE(second->body, QByteArray("no"));
        QVERIFY(!parser.take());
        QVERIFY(!parser.broken());
    }

    void keepsPartOfASecondReply() {
        HttpFrame::Parser parser;
        const qsizetype half = lengthReply.size() / 2;
        parser.feed(chunkedReply + lengthReply.left(half));
        const auto first = parser.take();
        QVERIFY(first);
        QCOMPARE(first->body, QByteArray("{\"success\":true}"));
        QVERIFY(!parser.take());
        QVERIFY(!parser.idle());
        parser.feed(lengthReply.mid(half));
        const auto second = parser.take();
        QVERIFY(second);
        QCOMPARE(second->body, QByteArray("{\"success\":true}"));
        QVERIFY(parser.idle());
    }

    void idleOnlyBetweenReplies() {
        HttpFrame::Parser parser;
        QVERIFY(parser.idle());
        parser.feed("H");
        QVERIFY(!parser.idle());
        parser.feed(lengthReply.mid(1));
        QVERIFY(!parser.idle()); // not taken yet
        QVERIFY(parser.take());
        QVERIFY(parser.idle());
        // An interim reply promises a real one.
        parser.feed("HTTP/1.1 100 Continue\r\n\r\n");
        QVERIFY(!parser.idle());
        parser.feed(lengthReply);
        QVERIFY(parser.take());
        QVERIFY(parser.idle());
        parser.feed("nonsense\r\n");
        QVERIFY(!parser.idle());
    }

    void parsesRepliesWithoutBody() {
        // A 204 or 304 has no body whatever it says, and needs no length.
        HttpFrame::Parser parser;
        parser.feed("HTTP/1.1 204 No Content\r\nContent-Length: 5\r\n\r\n"
                    "HTTP/1.1 304 Not Modified\r\n\r\n"
                    "HTTP/1.1 100 Continue\r\n\r\n"
                    "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n");
        for (const int status : {204, 304, 200}) {
            const auto reply = parser.take();
            QVERIFY(reply);
            QCOMPARE(reply->status, status);
            QVERIFY(reply->body.isEmpty());
        }
        QVERIFY(!parser.take());
        QVERIFY(!parser.broken());
    }

    void readsHeaderNamesInAnyCase() {
        HttpFrame::Parser parser;
        parser.feed("HTTP/1.1 200 OK\r\ncontent-LENGTH:2\r\n\r\nok"
                    "HTTP/1.1 200 OK\r\nTRANSFER-encoding: Chunked\r\n\r\n2\r\nok\r\n0\r\n\r\n");
        for (int i = 0; i < 2; ++i) {
            const auto reply = parser.take();
            QVERIFY(reply);
            QCOMPARE(reply->body, QByteArray("ok"));
        }
        QVERIFY(!parser.broken());
    }

    void rejectsGarbage_data() {
        QTest::addColumn<QByteArray>("bytes");
        const QByteArray ok = "HTTP/1.1 200 OK\r\n";
        const QByteArray chunked = ok + "Transfer-Encoding: chunked\r\n\r\n";
        QTest::newRow("no status line") << QByteArray("nonsense\r\n\r\n");
        QTest::newRow("header without colon") << ok + "nonsense\r\n\r\n";
        QTest::newRow("negative length") << ok + "Content-Length: -1\r\n\r\n";
        QTest::newRow("non-numeric length") << ok + "Content-Length: abc\r\n\r\n";
        QTest::newRow("empty length") << ok + "Content-Length:\r\n\r\n";
        QTest::newRow("overflowing length") << ok + "Content-Length: 99999999999999999999\r\n\r\n";
        QTest::newRow("two lengths") << ok + "Content-Length: 1\r\nContent-Length: 2\r\n\r\n";
        QTest::newRow("no length") << ok + "\r\n";
        QTest::newRow("no length on an error") << QByteArray("HTTP/1.1 400 Bad Request\r\n\r\n");
        QTest::newRow("unsupported encoding") << ok + "Transfer-Encoding: gzip\r\n\r\n";
        QTest::newRow("two encodings") << ok + "Transfer-Encoding: gzip, chunked\r\n\r\n";
        QTest::newRow("encoding, then length") << ok + "Transfer-Encoding: chunked\r\nContent-Length: 2\r\n\r\n";
        QTest::newRow("length, then encoding") << ok + "Content-Length: 2\r\nTransfer-Encoding: chunked\r\n\r\n";
        QTest::newRow("space before colon") << ok + "Content-Length : 2\r\n\r\n";
        QTest::newRow("tab before colon") << ok + "Content-Length\t: 2\r\n\r\n";
        QTest::newRow("bad chunk size") << chunked + "zz\r\n";
        QTest::newRow("negative chunk size") << chunked + "-1\r\n";
        QTest::newRow("chunk longer than its size") << chunked + "1\r\nab\r\n";
    }

    void rejectsGarbage() {
        QFETCH(QByteArray, bytes);
        HttpFrame::Parser parser;
        parser.feed(bytes);
        QVERIFY(parser.broken());
        QVERIFY(!parser.take());
        // Nothing after the break is trusted.
        parser.feed(lengthReply);
        QVERIFY(parser.broken());
        QVERIFY(!parser.take());
    }
};

QTEST_GUILESS_MAIN(HttpFrameTests)
#include "tst_httpframe.moc"
