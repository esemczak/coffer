#include <QDBusConnection>
#include <QDBusArgument>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusVariant>
#include <QDBusVirtualObject>
#include <QDBusUnixFileDescriptor>
#include <QKeyEvent>
#include <QLocalServer>
#include <QLocalSocket>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>

#include <atomic>
#include <memory>
#include <thread>

#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <wayland-client.h>
#include <wayland-server.h>

#include "ext-idle-notify-v1-server-protocol.h"
#include "locksignals.h"

// The type of a logind session's User property.
struct SessionUser {
    uint id = 0;
    QDBusObjectPath path{"/org/freedesktop/login1/user"};
};
Q_DECLARE_METATYPE(SessionUser)
QDBusArgument &operator<<(QDBusArgument &argument, const SessionUser &user) {
    argument.beginStructure();
    argument << user.id << user.path;
    argument.endStructure();
    return argument;
}
const QDBusArgument &operator>>(const QDBusArgument &argument, SessionUser &user) {
    argument.beginStructure();
    argument >> user.id >> user.path;
    argument.endStructure();
    return argument;
}

// A logind session that tells whose it is, or answers with something else.
class FakeSession : public QDBusVirtualObject {
public:
    QVariant user;
    bool asked = false;

    QString introspect(const QString &) const override { return {}; }
    bool handleMessage(const QDBusMessage &message, const QDBusConnection &connection) override {
        asked = message.arguments() == QVariantList{"org.freedesktop.login1.Session", "User"};
        connection.send(user.isValid() ? message.createReply(QVariant::fromValue(QDBusVariant(user)))
                                       : message.createErrorReply(QDBusError::AccessDenied, "No."));
        return true;
    }
};

// Plays logind's part on a bus of the test's own.
class FakeLogind : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.login1.Manager")

public:
    ~FakeLogind() override {
        for (const int fd : held)
            close(fd);
    }

    QStringList asked;
    QList<int> held; // our end of each lock handed out

    // Whether the nth lock is still held: its other end is open.
    bool holds(int n) const {
        pollfd fd{held[n], POLLIN, 0};
        return poll(&fd, 1, 0) == 0;
    }

public slots:
    QDBusUnixFileDescriptor Inhibit(const QString &what, const QString &, const QString &, const QString &mode) {
        asked << what + " " + mode;
        int fds[2];
        if (pipe2(fds, O_CLOEXEC) != 0)
            return {};
        held << fds[0];
        const QDBusUnixFileDescriptor lock(fds[1]);
        close(fds[1]);
        return lock;
    }
};

class FakeIdle : public IdleWatch {
public:
    void watch(int ms) override { watched << ms; }
    QList<int> watched;
};

// A compositor that knows seats and idleness, on a thread of its own.
class FakeCompositor {
public:
    explicit FakeCompositor(int version) {
        m_display = wl_display_create();
        if (version > 0)
            wl_global_create(m_display, &ext_idle_notifier_v1_interface, version, this,
                             [](wl_client *client, void *self, uint32_t bound, uint32_t id) {
                                 auto *resource = wl_resource_create(client, &ext_idle_notifier_v1_interface, int(bound), id);
                                 wl_resource_set_implementation(resource, &notifier, self, nullptr);
                             });
        wl_global_create(m_display, &wl_seat_interface, 1, this, [](wl_client *client, void *, uint32_t, uint32_t id) {
            wl_resource_create(client, &wl_seat_interface, 1, id);
        });
        int fds[2];
        socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds);
        wl_client_create(m_display, fds[0]);
        m_thread = std::thread([this] {
            while (!m_stop) {
                wl_display_flush_clients(m_display);
                wl_event_loop_dispatch(wl_display_get_event_loop(m_display), 5);
            }
        });
        client = wl_display_connect_to_fd(fds[1]);
        wl_registry *registry = wl_display_get_registry(client);
        static const wl_registry_listener listener{
            [](void *self, wl_registry *found, uint32_t name, const char *interface, uint32_t) {
                if (QByteArray(interface) == "wl_seat")
                    static_cast<FakeCompositor *>(self)->seat =
                        static_cast<wl_seat *>(wl_registry_bind(found, name, &wl_seat_interface, 1));
            },
            [](void *, wl_registry *, uint32_t) {},
        };
        wl_registry_add_listener(registry, &listener, this);
        wl_display_roundtrip(client);
        wl_registry_destroy(registry);
    }

    ~FakeCompositor() {
        wl_seat_destroy(seat);
        wl_display_disconnect(client);
        m_stop = true;
        m_thread.join();
        wl_display_destroy_clients(m_display);
        wl_display_destroy(m_display);
    }

    wl_display *client = nullptr;
    wl_seat *seat = nullptr;
    std::atomic<int> byInput = 0, byIdle = 0, alive = 0, lastMs = 0;

private:
    static void notify(wl_client *client, wl_resource *resource, uint32_t id, uint32_t ms, std::atomic<int> &count) {
        auto *self = static_cast<FakeCompositor *>(wl_resource_get_user_data(resource));
        ++count;
        ++self->alive;
        self->lastMs = int(ms);
        auto *made = wl_resource_create(client, &ext_idle_notification_v1_interface, wl_resource_get_version(resource), id);
        static const struct ext_idle_notification_v1_interface requests{
            [](wl_client *, wl_resource *gone) { wl_resource_destroy(gone); }};
        wl_resource_set_implementation(made, &requests, self, [](wl_resource *gone) {
            --static_cast<FakeCompositor *>(wl_resource_get_user_data(gone))->alive;
        });
        // Idle at once, whatever the time asked for.
        ext_idle_notification_v1_send_idled(made);
    }

    static const struct ext_idle_notifier_v1_interface notifier;

    wl_display *m_display;
    std::atomic<bool> m_stop = false;
    std::thread m_thread;
};

const struct ext_idle_notifier_v1_interface FakeCompositor::notifier{
    [](wl_client *, wl_resource *gone) { wl_resource_destroy(gone); },
    [](wl_client *client, wl_resource *resource, uint32_t id, uint32_t ms, wl_resource *) {
        notify(client, resource, id, ms, static_cast<FakeCompositor *>(wl_resource_get_user_data(resource))->byIdle);
    },
    [](wl_client *client, wl_resource *resource, uint32_t id, uint32_t ms, wl_resource *) {
        notify(client, resource, id, ms, static_cast<FakeCompositor *>(wl_resource_get_user_data(resource))->byInput);
    },
};

class LockSignalsTests : public QObject {
    Q_OBJECT

private:
    QTemporaryDir m_dir;
    QProcess m_bus;
    QString m_address;
    std::unique_ptr<FakeLogind> m_logind;
    std::unique_ptr<LockSignals> m_signals;
    QStringList m_reasons;

    QDBusConnection logindSide() { return QDBusConnection("logind"); }

    void use(const LockSignals::Sources &sources) {
        m_signals = std::make_unique<LockSignals>(sources);
        connect(m_signals.get(), &LockSignals::shouldLock, this, [this](const QString &reason) { m_reasons << reason; });
    }

    void useBus() {
        LockSignals::Sources sources;
        sources.bus = QDBusConnection("app");
        use(sources);
    }

    void say(const QString &path, const QString &interface, const QString &name, const QVariantList &arguments = {}) {
        auto signal = QDBusMessage::createSignal(path, interface, name);
        signal.setArguments(arguments);
        QVERIFY(logindSide().send(signal));
    }
    void sleep(bool before) {
        say("/org/freedesktop/login1", "org.freedesktop.login1.Manager", "PrepareForSleep", {before});
    }

private slots:
    void initTestCase() {
        QFile config(m_dir.filePath("bus.conf"));
        QVERIFY(config.open(QIODevice::WriteOnly));
        config.write("<busconfig><type>session</type><listen>unix:path=" + m_dir.filePath("bus").toUtf8()
                     + "</listen><policy context=\"default\"><allow send_destination=\"*\" eavesdrop=\"true\"/>"
                       "<allow eavesdrop=\"true\"/><allow own=\"*\"/></policy></busconfig>");
        config.close();
        m_bus.start("dbus-daemon", {"--nofork", "--print-address", "--config-file=" + config.fileName()});
        QVERIFY(m_bus.waitForReadyRead(5000));
        m_address = QString::fromUtf8(m_bus.readLine()).trimmed();
        QVERIFY(QDBusConnection::connectToBus(m_address, "app").isConnected());
        QVERIFY(QDBusConnection::connectToBus(m_address, "logind").isConnected());
        QVERIFY(logindSide().registerService("org.freedesktop.login1"));
    }

    void cleanupTestCase() {
        QDBusConnection::disconnectFromBus("app");
        QDBusConnection::disconnectFromBus("logind");
        m_bus.kill();
        m_bus.waitForFinished();
    }

    void init() {
        m_reasons.clear();
        m_logind = std::make_unique<FakeLogind>();
        QVERIFY(logindSide().registerObject("/org/freedesktop/login1", m_logind.get(), QDBusConnection::ExportAllSlots));
    }

    void cleanup() {
        m_signals.reset();
        logindSide().unregisterObject("/org/freedesktop/login1");
    }

    void tellsOfSleepOnce() {
        useBus();
        sleep(true);
        sleep(false);
        QTest::qWait(50);
        QCOMPARE(m_reasons, QStringList());
        m_signals->setActive(true);
        sleep(true);
        QTRY_COMPARE(m_reasons, QStringList{"sleep"});
        sleep(false);
        QTest::qWait(50);
        QCOMPARE(m_reasons, QStringList{"sleep"});
        m_signals->setActive(false);
        sleep(true);
        QTest::qWait(50);
        QCOMPARE(m_reasons, QStringList{"sleep"});
    }

    // Opened between the warning and the sleep: then on waking.
    void tellsOfMissedSleep() {
        useBus();
        m_signals->setActive(true);
        sleep(false);
        QTRY_COMPARE(m_reasons, QStringList{"sleep"});
    }

    void tellsOfSessionLock() {
        useBus();
        const auto lock = [this] {
            say("/org/freedesktop/login1/session/_31", "org.freedesktop.login1.Session", "Lock");
        };
        lock();
        QTest::qWait(50);
        QCOMPARE(m_reasons, QStringList());
        m_signals->setActive(true);
        lock();
        QTRY_COMPARE(m_reasons, QStringList{"screen"});
    }

    void onlyOurSessionsLock_data() {
        QTest::addColumn<QVariant>("user");
        QTest::addColumn<bool>("locks");
        qDBusRegisterMetaType<SessionUser>();
        QTest::newRow("ours") << QVariant::fromValue(SessionUser{getuid()}) << true;
        QTest::newRow("somebody else's") << QVariant::fromValue(SessionUser{getuid() + 1}) << false;
        QTest::newRow("refused") << QVariant() << true;
        QTest::newRow("nonsense") << QVariant("text") << true;
    }

    void onlyOurSessionsLock() {
        QFETCH(QVariant, user);
        QFETCH(bool, locks);
        const QString path = "/org/freedesktop/login1/session/_32";
        FakeSession session;
        session.user = user;
        QVERIFY(logindSide().registerVirtualObject(path, &session));
        useBus();
        m_signals->setActive(true);
        say(path, "org.freedesktop.login1.Session", "Lock");
        QTRY_VERIFY(session.asked);
        if (locks)
            QTRY_COMPARE(m_reasons, QStringList{"screen"});
        QTest::qWait(50);
        QCOMPARE(m_reasons, locks ? QStringList{"screen"} : QStringList());
        logindSide().unregisterObject(path);
    }

    void holdsSleepWhileActive() {
        useBus();
        QTest::qWait(30);
        QVERIFY(m_logind->asked.isEmpty());
        m_signals->setActive(true);
        QTRY_COMPARE(m_logind->asked, QStringList{"sleep delay"});
        QTest::qWait(30);
        QVERIFY(m_logind->holds(0));
        // Not let go of by the warning itself, only when the keys are gone.
        sleep(true);
        QTRY_COMPARE(m_reasons.size(), 1);
        QVERIFY(m_logind->holds(0));
        m_signals->setActive(false);
        QTRY_VERIFY(!m_logind->holds(0));
        sleep(false);
        QTest::qWait(30);
        m_signals->setActive(true);
        QTRY_COMPARE(m_logind->asked.size(), 2);
        QVERIFY(m_logind->holds(1));
        m_signals.reset();
        QTRY_VERIFY(!m_logind->holds(1));
    }

    void lateSleepLockIsLetGo() {
        useBus();
        m_signals->setActive(true);
        m_signals->setActive(false);
        QTRY_COMPARE(m_logind->asked.size(), 1);
        QTRY_VERIFY(!m_logind->holds(0));
    }

    void asksHyprland() {
        QLocalServer hyprland;
        QVERIFY(hyprland.listen(m_dir.filePath("hyprland")));
        QByteArray answer = "{\n    \"locked\": false\n}\n";
        QStringList asked;
        connect(&hyprland, &QLocalServer::newConnection, this, [&] {
            auto *socket = hyprland.nextPendingConnection();
            connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            connect(socket, &QLocalSocket::readyRead, this, [&, socket] {
                asked << QString::fromUtf8(socket->readAll());
                socket->write(answer.left(5)); // in two pieces
                socket->flush();
                QTimer::singleShot(2, socket, [&answer, socket] {
                    socket->write(answer.mid(5));
                    socket->disconnectFromServer();
                });
            });
        });
        LockSignals::Sources sources;
        sources.hyprland = hyprland.fullServerName();
        sources.screenMs = 20;
        use(sources);
        QTest::qWait(60);
        QVERIFY(asked.isEmpty());
        m_signals->setActive(true);
        QTRY_VERIFY(asked.size() > 1);
        QCOMPARE(asked[0], QString("j/locked"));
        QCOMPARE(m_reasons, QStringList());
        answer = "{\"locked\": true}";
        QTRY_COMPARE(m_reasons, QStringList{"screen"});
        const auto before = asked.size();
        QTRY_VERIFY(asked.size() > before + 2);
        QCOMPARE(m_reasons, QStringList{"screen"});
        m_signals->setActive(false);
        QTest::qWait(30);
        asked.clear();
        QTest::qWait(60);
        QVERIFY(asked.isEmpty());
        // Opened behind a screen that is locked already.
        m_signals->setActive(true);
        QTRY_COMPARE(m_reasons, (QStringList{"screen", "screen"}));
    }

    void asksHyprlandAtOnce() {
        QLocalServer hyprland;
        QVERIFY(hyprland.listen(m_dir.filePath("hyprland-once")));
        LockSignals::Sources sources;
        sources.hyprland = hyprland.fullServerName();
        use(sources);
        m_signals->setActive(true);
        QTRY_VERIFY_WITH_TIMEOUT(hyprland.hasPendingConnections(), 1000);
    }

    void hyprlandRecovers_data() {
        QTest::addColumn<QByteArray>("bad"); // empty: no answer at all
        QTest::newRow("silent") << QByteArray();
        QTest::newRow("broken") << QByteArray("{\"locked\": tr");
        QTest::newRow("not JSON") << QByteArray("unknown request");
    }

    void hyprlandRecovers() {
        QFETCH(QByteArray, bad);
        QLocalServer hyprland;
        QVERIFY(hyprland.listen(m_dir.filePath("hyprland-bad")));
        int asked = 0;
        connect(&hyprland, &QLocalServer::newConnection, this, [&] {
            auto *socket = hyprland.nextPendingConnection();
            connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            connect(socket, &QLocalSocket::readyRead, this, [&, socket] {
                socket->readAll();
                socket->write(++asked <= 3 ? bad : QByteArray("{\"locked\": true}"));
                socket->flush();
            });
        });
        LockSignals::Sources sources;
        sources.hyprland = hyprland.fullServerName();
        sources.screenMs = 20;
        use(sources);
        m_signals->setActive(true);
        QTRY_COMPARE(m_reasons, QStringList{"screen"});
        QVERIFY(asked > 3); // by the good answer, not by a bad one
    }

    void watchesIdleWhileActive() {
        LockSignals::Sources sources;
        auto *idle = new FakeIdle;
        sources.idle = idle;
        sources.minuteMs = 100;
        use(sources);
        m_signals->setIdleMinutes(3);
        QVERIFY(idle->watched.isEmpty());
        emit idle->idle();
        QCOMPARE(m_reasons, QStringList());
        m_signals->setActive(true);
        emit idle->idle();
        QCOMPARE(m_reasons, QStringList{"idle"});
        m_signals->setIdleMinutes(5);
        m_signals->setActive(false);
        QCOMPARE(idle->watched, (QList<int>{300, 500, 0}));
    }

    void asksTheCompositor_data() {
        QTest::addColumn<int>("version");
        QTest::newRow("by input") << 2;
        QTest::newRow("older") << 1;
        QTest::newRow("not at all") << 0;
    }

    void asksTheCompositor() {
        QFETCH(int, version);
        FakeCompositor compositor(version);
        const std::unique_ptr<WaylandIdle> watch(WaylandIdle::create(compositor.client, compositor.seat));
        QCOMPARE(watch != nullptr, version > 0);
        if (!watch)
            return;
        QSignalSpy idle(watch.get(), &IdleWatch::idle);
        watch->watch(1234);
        wl_display_roundtrip(compositor.client);
        QCOMPARE(idle.count(), 1);
        QCOMPARE(compositor.lastMs.load(), 1234);
        QCOMPARE(compositor.byInput.load(), version == 2 ? 1 : 0);
        QCOMPARE(compositor.byIdle.load(), version == 2 ? 0 : 1);
        watch->watch(50);
        wl_display_roundtrip(compositor.client);
        QCOMPARE(compositor.alive.load(), 1);
        watch->watch(0);
        wl_display_roundtrip(compositor.client);
        QCOMPARE(compositor.alive.load(), 0);
        QCOMPARE(idle.count(), 2);
    }

    void windowIdleCountsFromTheLastKey() {
        WindowIdle watch;
        QSignalSpy idle(&watch, &IdleWatch::idle);
        watch.watch(200);
        for (int i = 0; i < 5; ++i) {
            QTest::qWait(60);
            QKeyEvent key(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier);
            QCoreApplication::sendEvent(this, &key);
        }
        QCOMPARE(idle.count(), 0);
        QTRY_COMPARE(idle.count(), 1);
        watch.watch(200);
        watch.watch(0);
        QTest::qWait(250);
        QCOMPARE(idle.count(), 1);
    }
};

// Also when run by hand: never on the desktop of whoever is working here.
static const bool offscreen = qputenv("QT_QPA_PLATFORM", "offscreen");

QTEST_MAIN(LockSignalsTests)
#include "tst_locksignals.moc"
