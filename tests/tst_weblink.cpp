#include <QtTest>

#include "weblink.h"

class WebLinkTests : public QObject {
    Q_OBJECT

private slots:
    void opens_data() {
        QTest::addColumn<QString>("saved");
        QTest::addColumn<QString>("address");
        const auto row = [](const char *saved, const char *address) { QTest::newRow(saved) << saved << address; };
        row("https://example.com/a?b=c#d", "https://example.com/a?b=c#d");
        row("http://192.168.1.1", "http://192.168.1.1");
        row("HTTPS://Example.com", "https://example.com");
        row("github.com", "https://github.com");
        row("  github.com \n", "https://github.com");
        row("example.com:8080/path", "https://example.com:8080/path");
        row("localhost:3000", "https://localhost:3000");
        row("//example.com/a", "https://example.com/a");
        row("[::1]:8080", "https://[::1]:8080");
        row("example.com/?next=http://other.example", "https://example.com/?next=http://other.example");
        row("https://example.com/a b", "https://example.com/a%20b");
        row("żółć.example", "https://xn--kda4b0koi.example");
    }

    void opens() {
        QFETCH(QString, saved);
        QFETCH(QString, address);
        QCOMPARE(webAddress(saved).toEncoded(), address.toUtf8());
    }

    void refuses_data() {
        QTest::addColumn<QString>("saved");
        for (const char *saved :
             {"", "   ", "file:///etc/passwd", "file:/etc/passwd", "javascript:alert(1)", "JavaScript:alert(1)",
              "javascript://example.com/%0aalert(1)", "data:text/html,hello", "mailto:me@example.com",
              "androidapp://com.example.app", "ftp://example.com", "ssh://example.com", "about:blank", "https://",
              "http:///etc/passwd", "https:example.com", "/etc/passwd", "?a", "#a", "https://good.example\\@bad.example",
              "https://exa\nmple.com", "-option://example.com", "^https://.*\\.example$", "https://user@", "a b"})
            QTest::newRow(saved) << QString(saved);
        QTest::newRow("null character") << QString("https://example.com/") + QChar(0);
    }

    void refuses() {
        QFETCH(QString, saved);
        QCOMPARE(webAddress(saved), QUrl());
        QVERIFY(webAddress(saved).isEmpty());
    }
};

QTEST_GUILESS_MAIN(WebLinkTests)
#include "tst_weblink.moc"
