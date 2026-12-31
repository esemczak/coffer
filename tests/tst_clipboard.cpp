#include <QClipboard>
#include <QGuiApplication>
#include <QMimeData>
#include <QPointer>
#include <QSignalSpy>
#include <QTimer>
#include <QtTest>

#include "clipboard.h"

namespace {

const QString hint = "x-kde-passwordManagerHint";
constexpr int soon = 40; // ms
constexpr int never = 60000;

QClipboard *system() { return QGuiApplication::clipboard(); }

} // namespace

// Offscreen has a clipboard of its own, inside this process, so the owner's is
// never touched.
class ClipboardTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QCOMPARE(QGuiApplication::platformName(), QString("offscreen")); }
    void init() { system()->setText("before"); }

    void secretIsMarked() {
        Clipboard clipboard;
        clipboard.copySecret("invented-secret");
        QCOMPARE(system()->text(), QString("invented-secret"));
        QCOMPARE(system()->mimeData()->data(hint), QByteArray("secret"));
        QCOMPARE(clipboard.secondsLeft(), 30);
    }

    void plainIsNot() {
        Clipboard clipboard(soon);
        clipboard.copyPlain("Example item");
        QCOMPARE(system()->text(), QString("Example item"));
        QVERIFY(!system()->mimeData()->hasFormat(hint));
        QCOMPARE(clipboard.secondsLeft(), 0);
        QTest::qWait(2 * soon);
        QCOMPARE(system()->text(), QString("Example item"));
    }

    void textStaysAsItIs() {
        Clipboard clipboard(never);
        for (const QString text : {"one line", "two\nlines", "ends in a break\n", "  spaces  ", "zażółć 🔑"}) {
            clipboard.copySecret(text);
            QCOMPARE(system()->text(), text);
            clipboard.copyPlain(text);
            QCOMPARE(system()->text(), text);
        }
    }

    void secretIsClearedAfterTheDelay() {
        Clipboard clipboard(soon);
        clipboard.copySecret("invented-secret");
        const QPointer<const QMimeData> data = system()->mimeData();
        QTRY_COMPARE(clipboard.secondsLeft(), 0);
        QCOMPARE(system()->text(), QString());
        QVERIFY(data.isNull());
    }

    void laterCopyIsLeftAlone_data() {
        QTest::addColumn<QString>("text");
        QTest::newRow("other text") << "from elsewhere";
        QTest::newRow("the same text") << "invented-secret";
    }
    void laterCopyIsLeftAlone() {
        QFETCH(QString, text);
        Clipboard clipboard(soon);
        clipboard.copySecret("invented-secret");
        system()->setText(text);
        QCOMPARE(clipboard.secondsLeft(), 0); // nothing left to count down to
        QTest::qWait(2 * soon);
        QCOMPARE(system()->text(), text);
        clipboard.clearNow();
        QCOMPARE(system()->text(), text);
    }

    void copyingAgainRestartsTheDelay() {
        Clipboard clipboard(750);
        clipboard.copySecret("invented-one");
        QTest::qWait(500);
        clipboard.copySecret("invented-two");
        QTest::qWait(300); // past the first delay, 450 ms before the second ends
        QCOMPARE(system()->text(), QString("invented-two"));

        Clipboard quick(soon);
        quick.copySecret("invented-one");
        quick.copySecret("invented-two");
        QTRY_COMPARE(system()->text(), QString());
    }

    void copyPlainCancelsTheDelay() {
        Clipboard clipboard(soon);
        clipboard.copySecret("invented-secret");
        clipboard.copyPlain("Example item");
        QCOMPARE(clipboard.secondsLeft(), 0);
        QVERIFY(!system()->mimeData()->hasFormat(hint));
        QTest::qWait(2 * soon);
        QCOMPARE(system()->text(), QString("Example item"));
    }

    void emptyTextCopiesNothing() {
        Clipboard clipboard(150);
        clipboard.copySecret({});
        clipboard.copyPlain("");
        QCOMPARE(system()->text(), QString("before"));
        QCOMPARE(clipboard.secondsLeft(), 0);

        clipboard.copySecret("invented-secret");
        clipboard.copySecret("");
        clipboard.copyPlain({});
        QCOMPARE(system()->text(), QString("invented-secret"));
        QCOMPARE(clipboard.secondsLeft(), 1);
        QTRY_COMPARE(system()->text(), QString());
    }

    void clearNow() {
        Clipboard clipboard(never);
        clipboard.clearNow();
        QCOMPARE(system()->text(), QString("before"));
        clipboard.copyPlain("Example item");
        clipboard.clearNow();
        QCOMPARE(system()->text(), QString("Example item"));

        clipboard.copySecret("invented-secret");
        QCOMPARE(clipboard.secondsLeft(), 60);
        clipboard.clearNow();
        QCOMPARE(system()->text(), QString());
        QCOMPARE(clipboard.secondsLeft(), 0);
    }

    // What a compositor that takes no clear from us would still hand on.
    void withdrawnDataGivesNothing() {
        SecretData data("zażółć 🔑");
        const QByteArray utf8 = QString("zażółć 🔑").toUtf8();
        const QString plain = "text/plain", utf8Plain = "text/plain;charset=utf-8";
        QCOMPARE(data.text(), QString("zażółć 🔑"));
        QVERIFY(data.hasText());
        for (const QString &format : {plain, utf8Plain}) {
            QVERIFY(data.hasFormat(format)); // or Qt's Wayland plugin adds a copy of its own
            QVERIFY(data.formats().contains(format));
            QCOMPARE(data.data(format), utf8);
        }
        QCOMPARE(data.data(hint), QByteArray("secret"));
        QVERIFY(!data.hasFormat("text/html") && data.data("text/html").isEmpty());

        data.setData("text/x-copy", utf8); // whatever was put in besides
        data.withdraw();
        QCOMPARE(data.formats(), QStringList());
        QCOMPARE(data.text(), QString());
        QVERIFY(!data.hasText());
        for (const QString &format : {plain, utf8Plain, hint, QString("text/x-copy")}) {
            QVERIFY(!data.hasFormat(format));
            QCOMPARE(data.data(format), QByteArray());
        }
        data.withdraw();
    }

    // A compositor may take no clear from a window without the keyboard.
    void clearThatIsRefused_data() {
        QTest::addColumn<QString>("how");
        for (const char *how : {"after the delay", "at once", "with the app"})
            QTest::newRow(how) << how;
    }
    void clearThatIsRefused() {
        QFETCH(QString, how);
        auto clipboard = std::make_unique<Clipboard>(how == "after the delay" ? soon : never);
        QString atTheClear = "none";
        clipboard->setClear([&] { atTheClear = system()->text(); });
        clipboard->copySecret("invented-secret");
        const QMimeData *const data = system()->mimeData();
        if (how == "at once")
            clipboard->clearNow();
        else if (how == "with the app")
            clipboard.reset();
        else
            QTRY_COMPARE(clipboard->secondsLeft(), 0);
        if (clipboard)
            QCOMPARE(atTheClear, QString()); // it was empty before
        QCOMPARE(system()->mimeData(), data); // still there, for anyone who asks
        QCOMPARE(system()->text(), QString());
        QCOMPARE(data->formats(), QStringList());
    }

    void countsDownOnlyWhileASecretIsOut() {
        Clipboard clipboard(1350); // 350 ms of it with 2 seconds left
        const auto *timer = clipboard.findChild<QTimer *>();
        QVERIFY(timer && !timer->isActive());
        QList<int> seen;
        connect(&clipboard, &Clipboard::secondsLeftChanged, this, [&] { seen << clipboard.secondsLeft(); });
        clipboard.copySecret("invented-secret");
        QCOMPARE(clipboard.property("secondsLeft").toInt(), 2);
        QVERIFY(timer->isActive());
        QTRY_COMPARE(clipboard.secondsLeft(), 1);
        QCOMPARE(system()->text(), QString("invented-secret"));
        clipboard.clearNow();
        QVERIFY(!timer->isActive());
        QCOMPARE(seen, QList<int>({2, 1, 0}));
    }
};

int main(int argc, char *argv[]) {
    qputenv("QT_QPA_PLATFORM", "offscreen"); // however this is started
    QGuiApplication app(argc, argv);
    ClipboardTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "tst_clipboard.moc"
