#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>

#include <csignal>

// The program itself, from its start to its end: offscreen, in folders of its
// own, and with tests/fake-bw in place of `bw`.
class ProgramTests : public QObject {
    Q_OBJECT

private:
    std::unique_ptr<QTemporaryDir> m_root;

    QString path(const QString &name) const { return m_root->filePath(name); }
    QString bwData() const { return path("data/coffer/bw"); }

    void tell(const QString &name, const QByteArray &what) {
        QVERIFY(QDir().mkpath(bwData()));
        QFile file(bwData() + '/' + name);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(what);
    }

    // What `bw` was started for so far, and as which process.
    QList<std::pair<QString, pid_t>> calls() const {
        QList<std::pair<QString, pid_t>> found;
        QFile file(bwData() + "/calls");
        if (file.open(QIODevice::ReadOnly))
            for (const QByteArray &line : file.readAll().split('\n'))
                if (const QJsonObject call = QJsonDocument::fromJson(line).object(); !call.isEmpty())
                    found << std::pair(call["args"].toArray().first().toString(), pid_t(call["pid"].toInteger()));
        return found;
    }
    pid_t serving() const {
        const auto all = calls();
        return !all.isEmpty() && all.last().first == "serve" ? all.last().second : 0;
    }
    static bool gone(pid_t pid) { return kill(pid, 0) != 0 && errno == ESRCH; }

    struct Program : QProcess {
        // Not left behind by a failure.
        ~Program() override {
            kill();
            waitForFinished();
        }
        void signal(int number) { ::kill(pid_t(processId()), number); }
    };

    std::unique_ptr<Program> start(const QStringList &arguments = {}) {
        auto program = std::make_unique<Program>();
        QProcessEnvironment environment;
        environment.insert("PATH", path("bin") + ':' + qEnvironmentVariable("PATH"));
        environment.insert("QT_QPA_PLATFORM", "offscreen");
        for (const auto &[name, folder] : {std::pair("HOME", "home"), {"XDG_DATA_HOME", "data"}, {"XDG_CONFIG_HOME", "config"},
                                           {"XDG_CACHE_HOME", "cache"}, {"XDG_STATE_HOME", "state"}, {"XDG_RUNTIME_DIR", "run"},
                                           {"TMPDIR", "tmp"}})
            environment.insert(name, path(folder));
        // Nobody's lock signals but none.
        environment.insert("DBUS_SYSTEM_BUS_ADDRESS", "unix:path=" + path("none"));
        environment.insert("DBUS_SESSION_BUS_ADDRESS", "unix:path=" + path("none"));
        program->setProcessEnvironment(environment);
        program->start(COFFER_BINARY, arguments);
        return program;
    }

private slots:
    void init() {
        m_root = std::make_unique<QTemporaryDir>();
        for (const char *folder : {"bin", "home", "data", "config", "cache", "state", "run", "tmp"})
            QVERIFY(QDir(m_root->path()).mkdir(folder, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(QFile::link(QFINDTESTDATA("fake-bw"), path("bin/bw")));
        tell("account", "in");
    }

    // Ending

    void aSignalQuits_data() {
        QTest::addColumn<int>("number");
        QTest::newRow("SIGTERM") << SIGTERM;
        QTest::newRow("SIGHUP") << SIGHUP;
        QTest::newRow("SIGINT") << SIGINT;
    }

    void aSignalQuits() {
        QFETCH(int, number);
        const auto program = start();
        QTRY_VERIFY(serving());
        const pid_t bw = serving();
        QTest::qWait(100);
        program->signal(number);
        QVERIFY(program->waitForFinished(4000));
        QCOMPARE(program->exitStatus(), QProcess::NormalExit); // by itself, not by the signal
        QCOMPARE(program->exitCode(), 0);
        QTRY_VERIFY(gone(bw));
    }

    void theDemoTakesSignalsToo() {
        const auto program = start({"--demo"});
        QTest::qWait(700);
        program->signal(SIGTERM);
        QVERIFY(program->waitForFinished(4000));
        QCOMPARE(program->exitStatus(), QProcess::NormalExit);
    }

    void aSecondSignalEndsItAtOnce() {
        tell("serve", "stubborn"); // it takes a second to be killed
        const auto program = start();
        QTRY_VERIFY(serving());
        const pid_t bw = serving();
        QTest::qWait(100);
        program->signal(SIGTERM);
        QTest::qWait(200);
        QCOMPARE(program->state(), QProcess::Running);
        QElapsedTimer passed;
        passed.start();
        program->signal(SIGINT); // whichever
        QVERIFY(program->waitForFinished(2000));
        QVERIFY2(passed.elapsed() < 400, qPrintable(QString::number(passed.elapsed())));
        QCOMPARE(program->exitStatus(), QProcess::CrashExit);
        QCOMPARE(program->exitCode(), SIGINT);
        QTRY_VERIFY(gone(bw)); // it never outlives Coffer
    }
};

QTEST_GUILESS_MAIN(ProgramTests)
#include "tst_program.moc"
