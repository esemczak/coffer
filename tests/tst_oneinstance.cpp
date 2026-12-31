#include <QDir>
#include <QElapsedTimer>
#include <QLocalSocket>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest>

#include <memory>

#include <sys/stat.h>

#include "oneinstance.h"

// Two starts within one process: the kernel tells them apart by what each
// opened. tst_program does it with the program itself.
class OneInstanceTests : public QObject {
    Q_OBJECT

private:
    std::unique_ptr<QTemporaryDir> m_root;
    QString m_data, m_run;
    QList<QByteArray> m_tokens;

    std::unique_ptr<OneInstance> first() {
        auto one = std::make_unique<OneInstance>(m_data, m_run);
        one->setForward([this](const QByteArray &token) {
            m_tokens << token;
            return true;
        });
        return one;
    }
    // As another process would, while this one goes on.
    OneInstance::Result second(const QByteArray &token, int waitMs = 2000, const QString &run = "default") {
        auto result = OneInstance::First;
        const std::unique_ptr<QThread> other(QThread::create([&] {
            OneInstance two(m_data, run == "default" ? m_run : run);
            result = two.claim(token, waitMs);
        }));
        other->start();
        [&] { QTRY_VERIFY_WITH_TIMEOUT(other->isFinished(), 10000); }();
        return result;
    }

private slots:
    void init() {
        m_root = std::make_unique<QTemporaryDir>();
        m_data = m_root->filePath("data/coffer");
        m_run = m_root->filePath("run");
        QVERIFY(QDir().mkpath(m_run));
        m_tokens.clear();
    }

    void secondBringsTheFirstForward() {
        const auto one = first();
        QCOMPARE(one->claim("own-token"), OneInstance::First);
        QCOMPARE(second("invented-token_1"), OneInstance::Forwarded);
        QCOMPARE(second({}), OneInstance::Forwarded);
        QCOMPARE(second("two words"), OneInstance::Forwarded); // no token, so none is passed on
        QCOMPARE(m_tokens, (QList<QByteArray>{"invented-token_1", {}, {}}));
        struct stat about = {};
        QCOMPARE(stat(QFile::encodeName(one->socketPath()).constData(), &about), 0);
        QCOMPARE(about.st_mode & 0077, mode_t(0)); // for this user only
    }

    void lockGoesWithItsHolder() {
        auto one = first();
        QCOMPARE(one->claim({}), OneInstance::First);
        one.reset();
        QCOMPARE(QDir(m_run).entryList(QDir::AllEntries | QDir::System | QDir::NoDotAndDotDot), QStringList());
        QCOMPARE(second({}, 0), OneInstance::First);
    }

    void aSocketLeftBehindIsNoLock() {
        QString path;
        {
            const auto one = first();
            QCOMPARE(one->claim({}), OneInstance::First);
            path = one->socketPath();
        }
        QFile left(path);
        QVERIFY(left.open(QIODevice::WriteOnly));
        const auto one = first();
        QCOMPARE(one->claim({}), OneInstance::First);
        QCOMPARE(second("token"), OneInstance::Forwarded);
    }

    void anotherPathToTheFolderIsTheSame() {
        const auto one = first();
        QCOMPARE(one->claim({}), OneInstance::First);
        QVERIFY(QFile::link(m_root->filePath("data"), m_root->filePath("link")));
        m_data = m_root->filePath("link/coffer");
        QCOMPARE(second("token"), OneInstance::Forwarded);
        m_data = m_root->filePath("other/coffer"); // and this one isn't
        QCOMPARE(second("token"), OneInstance::First);
        QCOMPARE(m_tokens.size(), 1);
    }

    void locksWithoutARuntimeFolder_data() {
        QTest::addColumn<QString>("run");
        QTest::newRow("none") << "";
        QTest::newRow("relative") << "run";
        QTest::newRow("missing") << "/nonexistent/run";
        QTest::newRow("too long for a socket") << '/' + QString(200, 'x');
    }
    void locksWithoutARuntimeFolder() {
        QFETCH(QString, run);
        m_run = run;
        const auto one = first();
        QCOMPARE(one->claim({}), OneInstance::First);
        QCOMPARE(second("token", 150), OneInstance::NoAnswer);
        QCOMPARE(m_tokens.size(), 0);
    }

    void firstThatDoesNotAnswer() {
        const auto one = first();
        QCOMPARE(one->claim({}), OneInstance::First);
        QElapsedTimer passed;
        passed.start();
        OneInstance two(m_data, m_run); // within this thread, so nobody answers
        QCOMPARE(two.claim("token", 200), OneInstance::NoAnswer);
        QVERIFY(passed.elapsed() >= 200 && passed.elapsed() < 1500);
    }

    // It gives no answer then, and the next start waits for the lock.
    void firstThatIsQuitting() {
        auto one = first();
        one->setForward([](const QByteArray &) { return false; });
        QCOMPARE(one->claim({}), OneInstance::First);
        QCOMPARE(second("token", 200), OneInstance::NoAnswer);
        QTimer::singleShot(300, this, [&] { one.reset(); });
        QCOMPARE(second("token", 5000), OneInstance::First);
    }

    void folderThatCantBeUsed() {
        QFile file(m_root->filePath("file"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        m_data = file.fileName() + "/coffer";
        QCOMPARE(first()->claim({}), OneInstance::NoFolder);
    }

    void anythingElseIsIgnored_data() {
        QTest::addColumn<QByteArray>("said");
        QTest::newRow("another word") << QByteArray("unlock\n");
        QTest::newRow("nothing but a line") << QByteArray("\n");
        QTest::newRow("more after it") << QByteArray("come forward token\nunlock\n");
        QTest::newRow("a token of two words") << QByteArray("come forward to ken\n");
        QTest::newRow("control characters") << QByteArray("come forward to\x1b[2Jken\n");
        QTest::newRow("a token too long") << "come forward " + QByteArray(513, 'x') + '\n';
        QTest::newRow("no end") << QByteArray(1 << 20, 'x');
        QTest::newRow("half of it") << QByteArray("come for");
        QTest::newRow("silence") << QByteArray();
    }
    void anythingElseIsIgnored() {
        QFETCH(QByteArray, said);
        const auto one = first();
        one->setPatience(150);
        QCOMPARE(one->claim({}), OneInstance::First);
        QLocalSocket socket;
        socket.connectToServer(one->socketPath());
        QVERIFY(socket.waitForConnected(1000));
        socket.write(said);
        QTRY_COMPARE_WITH_TIMEOUT(socket.state(), QLocalSocket::UnconnectedState, 1000);
        QCOMPARE(socket.readAll(), QByteArray());
        QCOMPARE(m_tokens.size(), 0);
        QCOMPARE(second("token"), OneInstance::Forwarded);
    }

    void aCrowdKeepsNobodyOut() {
        const auto one = first();
        one->setPatience(300);
        QCOMPARE(one->claim({}), OneInstance::First);
        std::vector<std::unique_ptr<QLocalSocket>> crowd;
        for (int i = 0; i < 40; ++i) {
            crowd.push_back(std::make_unique<QLocalSocket>());
            crowd.back()->connectToServer(one->socketPath());
        }
        QCOMPARE(second("token", 4000), OneInstance::Forwarded);
        QCOMPARE(m_tokens, QList<QByteArray>{"token"});
    }
};

QTEST_GUILESS_MAIN(OneInstanceTests)
#include "tst_oneinstance.moc"
