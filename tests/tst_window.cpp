#include <QAccessible>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QQmlApplicationEngine>
#include <QProcess>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

#include "backend.h"
#include "demoengine.h"
#include "fakeengine.h"
#include "locksignals.h"
#include "oneinstance.h"
#include "theme.h"
#include "translator.h"

namespace {

const QString password = "invented password";

// The item with this objectName, also when a Repeater or Loader made it.
QQuickItem *find(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = find(child, name))
            return found;
    }
    return nullptr;
}

ApiReply listOf(int count) {
    QJsonArray all;
    for (int i = 0; i < count; ++i)
        all << QJsonObject{{"id", QString::number(i)}, {"type", 1}, {"name", QString("Item %1").arg(i)}};
    return {ApiReply::Ok, QJsonObject{{"object", "list"}, {"data", all}}, {}};
}

const QStringList reading{"GET /list/object/items", "GET /list/object/items?archived", "GET /list/object/items?trash",
                          "GET /list/object/items?trash&archived", "GET /list/object/folders"};

class FakeIdle : public IdleWatch {
public:
    void watch(int ms) override { watched << ms; }
    QList<int> watched;
};

QStringList spoken; // what screen readers were told of changes

void hear(QAccessibleEvent *event) {
    if (event->type() == QAccessible::TextInserted)
        spoken << static_cast<QAccessibleTextInsertEvent *>(event)->textInserted();
    else if (event->type() == QAccessible::TextUpdated)
        spoken << static_cast<QAccessibleTextUpdateEvent *>(event)->textInserted();
    else if (event->type() == QAccessible::ValueChanged)
        spoken << static_cast<QAccessibleValueChangeEvent *>(event)->value().toString();
}

} // namespace

// The real window, with a fake `bw` behind it.
class WindowTests : public QObject {
    Q_OBJECT

private:
    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<Translator> m_translator;
    std::unique_ptr<Theme> m_theme;
    std::unique_ptr<Settings> m_settings;
    std::unique_ptr<FakeEngine> m_engine;
    FakeIdle *m_idle = nullptr;
    std::unique_ptr<LockSignals> m_signals;
    std::unique_ptr<Backend> m_backend;
    std::unique_ptr<QQmlApplicationEngine> m_qml;
    QQuickWindow *m_window = nullptr;
    QStringList m_warnings;

    void open() {
        m_backend = std::make_unique<Backend>(m_engine.get(), m_signals.get(), m_settings.get());
        m_backend->browser()->sealed()->setWork(1024);
        m_qml = std::make_unique<QQmlApplicationEngine>();
        connect(m_qml.get(), &QQmlEngine::warnings, this, [this](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                m_warnings << error.toString();
        });
        m_qml->rootContext()->setContextProperty("translator", m_translator.get());
        m_qml->rootContext()->setContextProperty("theme", m_theme.get());
        m_qml->rootContext()->setContextProperty("backend", m_backend.get());
        m_qml->load(QUrl("qrc:/Main.qml"));
        QVERIFY2(!m_qml->rootObjects().isEmpty(), qPrintable(m_warnings.join('\n')));
        m_window = qobject_cast<QQuickWindow *>(m_qml->rootObjects().constFirst());
        QVERIFY(QTest::qWaitForWindowExposed(m_window));
        m_window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(m_window));
        item("gate")->setProperty("tick", 4);
        m_backend->begin();
    }

    QQuickItem *item(const QString &name) {
        auto *found = find(m_window->contentItem(), name);
        if (!found)
            qFatal("no item %s", qPrintable(name));
        return found;
    }
    QString text(const QString &name) { return item(name)->property("text").toString(); }
    QString scene() { return item("gate")->property("scene").toString(); }
    bool shown(const QString &name) { return item(name)->isVisible(); }
    void type(const QString &text) {
        for (const QChar c : text)
            QTest::keyClick(m_window, c.toLatin1());
    }
    void press(int key) { QTest::keyClick(m_window, Qt::Key(key)); }
    void click(const QString &name) {
        QTest::qWait(20); // for the layout
        auto *target = item(name);
        QVERIFY2(target->isVisible(), qPrintable(name));
        QTest::mouseClick(m_window, Qt::LeftButton, {},
                          target->mapToScene({target->width() / 2, target->height() / 2}).toPoint());
    }
    void submit() {
        type(password);
        press(Qt::Key_Return);
    }
    void openVault() {
        m_settings->setEffects(false);
        open();
        submit();
        QCOMPARE(scene(), QString("open"));
        m_settings->setEffects(true);
        m_engine->log.clear();
    }

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }

    void init() {
        m_warnings.clear();
        m_dir = std::make_unique<QTemporaryDir>();
        m_translator = std::make_unique<Translator>(m_dir->filePath("language"));
        QCoreApplication::installTranslator(m_translator.get());
        m_theme = std::make_unique<Theme>(m_dir->path());
        m_settings = std::make_unique<Settings>(m_dir->filePath("settings.ini"));
        m_engine = std::make_unique<FakeEngine>();
        for (const QString &list : reading)
            m_engine->vault.replies[list] = listOf(0);
        m_engine->vault.replies["GET /list/object/items"] = listOf(3);
        LockSignals::Sources sources;
        sources.idle = m_idle = new FakeIdle;
        sources.minuteMs = 1;
        m_signals = std::make_unique<LockSignals>(sources);
    }

    void cleanup() {
        m_qml.reset();
        m_backend.reset();
        m_engine.reset();
        m_signals.reset();
        QCoreApplication::removeTranslator(m_translator.get());
        QVERIFY2(m_warnings.isEmpty(), qPrintable(m_warnings.join('\n')));
    }

    void unlockEffectWaitsForVault() {
        open();
        m_engine->vault.hold = true;
        type(password);
        QCOMPARE(text("masterPassword"), password);
        press(Qt::Key_Return);
        QCOMPARE(text("masterPassword"), QString());
        QCOMPARE(scene(), QString("breach"));
        QCOMPARE(m_engine->vault.bodies.last()["password"].toString(), password);

        // Every cell but the last locks, and it all goes on moving.
        auto *breach = item("breach");
        QTRY_COMPARE(breach->property("cells").toInt(), 15);
        for (int i = 0; i < 2; ++i) {
            const int ticks = breach->property("ticks").toInt();
            QTRY_VERIFY(breach->property("ticks").toInt() > ticks + 10);
            QCOMPARE(breach->property("cells").toInt(), 15);
            QCOMPARE(scene(), QString("breach"));
            QVERIFY(!shown("granted"));
            QVERIFY(!shown("vault"));
        }
        m_engine->vault.release(); // unlocked; the sync may take its time
        QCOMPARE(m_engine->log.mid(2), (QStringList{"POST /unlock"} + reading + QStringList{"GET /status", "POST /sync"}));
        QTRY_COMPARE(scene(), QString("granted"));
        QVERIFY(shown("granted"));
        QVERIFY(!shown("vault"));
        QTRY_COMPARE(scene(), QString("open"));
        QVERIFY(shown("vault"));
        const auto release = [this](int answers) {
            while (answers--)
                m_engine->vault.release();
        };
        const auto *items = m_backend->browser()->items();
        release(5);
        QCOMPARE(items->rowCount(), 3);
        // A sync that worked may have brought more.
        m_engine->vault.replies["GET /list/object/items"] = listOf(4);
        release(2); // whose vault it is, and the sync
        QCOMPARE(m_engine->log.last(), reading.last());
        release(5);
        QCOMPARE(items->rowCount(), 4);
    }

    // The answer comes before most cells have locked.
    void unlockEffectAfterQuickReply() {
        open();
        item("gate")->setProperty("tick", 20);
        submit();
        QCOMPARE(m_backend->session()->state(), Session::Unlocked);
        QCOMPARE(scene(), QString("breach"));
        QVERIFY(!shown("vault"));
        QTRY_COMPARE(scene(), QString("granted"));
        QCOMPARE(item("breach")->property("running").toBool(), false);
        QTRY_COMPARE(scene(), QString("open"));
    }

    void keySkipsEffect_data() {
        QTest::addColumn<bool>("granted");
        QTest::newRow("cells") << false;
        QTest::newRow("granted") << true;
    }

    void keySkipsEffect() {
        QFETCH(bool, granted);
        open();
        if (!granted)
            item("gate")->setProperty("tick", 1000);
        m_engine->vault.hold = true;
        submit();
        type("x");
        press(Qt::Key_Escape);
        QCOMPARE(scene(), QString("breach"));
        QCOMPARE(m_backend->session()->state(), Session::Unlocking);
        m_engine->vault.release();
        m_engine->vault.release();
        if (granted)
            QTRY_COMPARE(scene(), QString("granted"));
        // Enter, held down since.
        QKeyEvent repeat(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, "\r", true);
        QCoreApplication::sendEvent(m_window, &repeat);
        QCOMPARE(scene(), granted ? QString("granted") : QString("breach"));
        press(Qt::Key_Q); // skips, and no more than that
        QCOMPARE(scene(), QString("open"));
        QVERIFY(shown("vault"));
        QVERIFY(m_window->isVisible());
        QCOMPARE(text("masterPassword"), QString());
    }

    void deniedShowsPlainMessage() {
        m_engine->vault.replies["POST /unlock"] = {ApiReply::Refused, {},
                                                       "Cryptography error, The decryption operation failed <b>raw</b>"};
        open();
        m_engine->vault.hold = true;
        submit();
        QCOMPARE(scene(), QString("breach"));
        m_engine->vault.release();
        QCOMPARE(scene(), QString("denied"));
        QVERIFY(shown("deniedMessage"));
        QCOMPARE(text("deniedMessage"), QString("Wrong master password."));
        // By itself it ends at the question, with the message still there.
        QTRY_COMPARE(scene(), QString("prompt"));
        QVERIFY(shown("unlockMessage"));
        QCOMPARE(text("unlockMessage"), QString("Wrong master password."));
        submit();
        m_engine->vault.release();
        QCOMPARE(scene(), QString("denied"));
        // Typing on skips it, and nothing typed is lost.
        type("again");
        QCOMPARE(scene(), QString("prompt"));
        QCOMPARE(text("masterPassword"), QString("again"));
    }

    void effectsOffGoesStraightThrough() {
        m_settings->setEffects(false);
        m_engine->vault.replies["POST /unlock"] = {ApiReply::Refused, {},
                                                       "Cryptography error, The decryption operation failed"};
        open();
        m_engine->vault.hold = true;
        submit();
        QCOMPARE(scene(), QString("prompt"));
        QCOMPARE(text("unlockMessage"), QString("Unlocking…"));
        m_engine->vault.release();
        QCOMPARE(scene(), QString("prompt"));
        QCOMPARE(text("unlockMessage"), QString("Wrong master password."));
        QVERIFY(!shown("rain"));
        QVERIFY(!item("rain")->property("running").toBool());
        m_engine->vault.replies.remove("POST /unlock");
        submit();
        m_engine->vault.release();
        m_engine->vault.release();
        QCOMPARE(scene(), QString("open"));
        QVERIFY(shown("vault"));
        press(Qt::Key_L); // no shortcut without Ctrl
        QTest::keyClick(m_window, Qt::Key_L, Qt::ControlModifier);
        QVERIFY(!shown("lockEffect"));
        QVERIFY(!shown("vault"));
        QCOMPARE(scene(), QString("prompt"));
    }

    void lockScreenRestsWhenInactive() {
        open();
        QVERIFY(item("rain")->property("running").toBool());
        QVERIFY(item("globe")->property("turning").toBool());
        QWindow other;
        other.show();
        other.requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(&other));
        QTRY_VERIFY(!item("rain")->property("running").toBool());
        QVERIFY(!item("globe")->property("turning").toBool());
        const qreal angle = item("globe")->property("angle").toReal();
        QTest::qWait(80);
        QCOMPARE(item("globe")->property("angle").toReal(), angle);
        m_window->requestActivate();
        QTRY_VERIFY(item("rain")->property("running").toBool());
    }

    // It costs too much to go on all day, for nobody.
    void lockScreenRestsWhenLeftAlone() {
        open();
        const auto moves = [&] {
            const bool rain = item("rain")->property("running").toBool();
            [&] { QCOMPARE(item("globe")->property("turning").toBool(), rain); }();
            return rain;
        };
        QVERIFY(item("gate")->property("patience").toInt() == 30000);
        QVERIFY(moves());
        item("gate")->setProperty("patience", 60);
        const auto rests = [&] {
            [&] { QTRY_VERIFY(!moves()); }();
            const qreal angle = item("globe")->property("angle").toReal();
            QTest::qWait(80);
            return item("globe")->property("angle").toReal() == angle;
        };
        QVERIFY(rests());
        type("i"); // the password field takes it, and still it counts
        QCOMPARE(text("masterPassword"), QString("i"));
        QVERIFY(moves());
        QVERIFY(rests());
        press(Qt::Key_Shift); // no letter
        QVERIFY(moves());
        QVERIFY(rests());
        QTest::mouseMove(m_window, {40, 40});
        QVERIFY(moves());
        QVERIFY(rests());
        click("masterPassword"); // which still gets it
        QVERIFY(moves());
        QVERIFY(rests());
        // Another window, and back.
        QWindow other;
        other.show();
        other.requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(&other));
        QVERIFY(!moves());
        QTest::mouseMove(m_window, {60, 60});
        QVERIFY(!moves());
        m_window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(m_window));
        QVERIFY(moves());
        QVERIFY(rests());
        // However long bw takes.
        m_engine->vault.hold = true;
        type(password.mid(1));
        press(Qt::Key_Return);
        QCOMPARE(scene(), QString("breach"));
        QTest::qWait(150);
        QVERIFY(moves());
        m_engine->vault.release();
        QTRY_COMPARE(scene(), QString("open"));
        QVERIFY(!moves());
        m_backend->lock();
        QVERIFY(moves());
        QVERIFY(rests());
    }

    // Another window has the keyboard: the vault opens and locks without a show.
    void noShowWhenNobodyLooks() {
        open();
        item("gate")->setProperty("tick", 4);
        m_engine->vault.hold = true;
        submit();
        QCOMPARE(scene(), QString("breach"));
        QWindow other;
        other.show();
        other.requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(&other));
        QTRY_VERIFY(!m_window->isActive());
        const int ticks = item("breach")->property("ticks").toInt();
        QTest::qWait(40);
        QCOMPARE(item("breach")->property("ticks").toInt(), ticks);
        m_engine->vault.release();
        QCOMPARE(scene(), QString("open"));
        m_backend->lock();
        QVERIFY(!shown("lockEffect"));
        QVERIFY(!shown("vault"));
        QCOMPARE(scene(), QString("prompt"));
    }

    void showEndsWhenNobodyLooks_data() {
        QTest::addColumn<QString>("during");
        for (const char *scene : {"granted", "denied", "lock"})
            QTest::newRow(scene) << scene;
    }

    void showEndsWhenNobodyLooks() {
        QFETCH(QString, during);
        if (during == "denied")
            m_engine->vault.replies["POST /unlock"] = {ApiReply::Refused, {}, "The decryption operation failed"};
        if (during == "lock") {
            openVault();
            m_backend->lock();
            QVERIFY(shown("lockEffect"));
        } else {
            open();
            submit();
            QTRY_COMPARE(scene(), during);
        }
        QWindow other;
        other.show();
        other.requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(&other));
        QVERIFY(!shown("lockEffect"));
        QCOMPARE(scene(), during == "granted" ? QString("open") : QString("prompt"));
        QCOMPARE(text("unlockMessage").contains("Wrong"), during == "denied");
    }

    void openVaultRests() {
        openVault();
        QVERIFY(!item("rain")->property("running").toBool());
        QVERIFY(!item("globe")->property("turning").toBool());
        QVERIFY(!item("breach")->property("running").toBool());
    }

    void lockShowsNothingReal() {
        openVault();
        m_engine->vault.hold = true;
        QTest::keyClick(m_window, Qt::Key_L, Qt::ControlModifier);
        // At once, before `bw` has answered; the effect is only on top.
        QCOMPARE(m_engine->log, QStringList{"POST /lock"});
        QCOMPARE(m_backend->session()->state(), Session::Locked);
        QCOMPARE(m_backend->browser()->items()->rowCount(), 0);
        QVERIFY(!shown("vault"));
        QVERIFY(shown("lockEffect"));
        type("n"); // already into the field
        QVERIFY(!shown("lockEffect"));
        QCOMPARE(text("masterPassword"), QString("n"));
    }

    void lockEffectEnds() {
        openVault();
        QTest::keyClick(m_window, Qt::Key_L, Qt::ControlModifier);
        QVERIFY(shown("lockEffect"));
        QTRY_VERIFY(!shown("lockEffect"));
    }

    void signalsLock_data() {
        QTest::addColumn<QString>("reason");
        QTest::addColumn<bool>("effect");
        QTest::newRow("idle") << "idle" << true;
        QTest::newRow("screen") << "screen" << false;
        QTest::newRow("sleep") << "sleep" << false;
    }

    void signalsLock() {
        QFETCH(QString, reason);
        QFETCH(bool, effect);
        openVault();
        emit m_signals->shouldLock(reason);
        QCOMPARE(m_backend->session()->state(), Session::Locked);
        QVERIFY(!shown("vault"));
        QCOMPARE(shown("lockEffect"), effect);
    }

    // The wiring all automatic locking hangs on.
    void idleLocks() {
        m_settings->setIdleMinutes(7);
        open();
        QCOMPARE(m_idle->watched, QList<int>());
        m_engine->vault.hold = true;
        submit();
        QCOMPARE(m_idle->watched, QList<int>{7}); // from the password on
        m_engine->vault.release();
        m_settings->setIdleMinutes(9);
        QCOMPARE(m_idle->watched, (QList<int>{7, 9}));
        while (!m_engine->vault.waiting.isEmpty())
            m_engine->vault.release();
        m_engine->log.clear();
        emit m_idle->idle();
        QCOMPARE(m_backend->session()->state(), Session::Locked);
        QCOMPARE(m_engine->log, QStringList{"POST /lock"});
        QCOMPARE(m_idle->watched, (QList<int>{7, 9})); // not before `bw` agrees
        m_engine->vault.release();
        QCOMPARE(m_idle->watched, (QList<int>{7, 9, 0}));
    }

    void idleCancelsLogin_data() {
        QTest::addColumn<bool>("starting");
        QTest::newRow("at the code") << false;
        QTest::newRow("while bw starts") << true;
    }

    void idleCancelsLogin() {
        QFETCH(bool, starting);
        m_engine->account = Engine::Account::LoggedOut;
        open();
        m_engine->holdStart = true;
        type("a@example.com");
        press(Qt::Key_Return);
        submit();
        QCOMPARE(m_idle->watched, QList<int>{15});
        if (starting)
            m_engine->endLogin(true);
        else
            m_engine->ask(Engine::Code::TwoStep);
        QCOMPARE(m_idle->watched, QList<int>{15});
        emit m_idle->idle();
        QCOMPARE(m_idle->watched, (QList<int>{15, 0}));
        if (starting)
            std::exchange(m_engine->starting, {})(true, {});
        QVERIFY(shown(starting ? "masterPassword" : "email"));
        // Only a login that was cut short has something to explain.
        QCOMPARE(m_backend->session()->message().contains("you were away"), !starting);
        QVERIFY(!m_engine->log.contains("POST /unlock"));
    }

    void lockKeyDuringTheEffect_data() {
        QTest::addColumn<bool>("answered");
        QTest::newRow("before the reply") << false;
        QTest::newRow("after the reply") << true;
    }

    void lockKeyDuringTheEffect() {
        QFETCH(bool, answered);
        open();
        item("gate")->setProperty("tick", 1000);
        m_engine->vault.hold = true;
        submit();
        if (answered)
            m_engine->vault.release();
        QCOMPARE(scene(), QString("breach"));
        QTest::keyClick(m_window, Qt::Key_L, Qt::ControlModifier);
        QCOMPARE(m_engine->log.last(), QString("POST /lock"));
        QCOMPARE(scene(), QString("prompt"));
        while (!m_engine->vault.waiting.isEmpty())
            m_engine->vault.release();
        QCOMPARE(m_backend->session()->state(), Session::Locked);
        QVERIFY(!m_backend->session()->exposed());
        QVERIFY(!shown("vault"));
    }

    void lockDuringTheEffect() {
        open();
        m_engine->vault.hold = true;
        submit();
        emit m_signals->shouldLock("sleep");
        QCOMPARE(scene(), QString("prompt"));
        QCOMPARE(text("unlockMessage"), QString());
        m_engine->vault.release();
        m_engine->vault.release();
        QTest::qWait(30);
        QCOMPARE(scene(), QString("prompt"));
        QCOMPARE(m_backend->session()->state(), Session::Locked);
    }

    void logsIn() {
        m_engine->account = Engine::Account::LoggedOut;
        open();
        type("a@example.com");
        press(Qt::Key_Return);
        type(password);
        press(Qt::Key_Return);
        QCOMPARE(m_engine->given.server, QString("https://vault.bitwarden.com"));
        QCOMPARE(m_engine->given.email, QString("a@example.com"));
        QCOMPARE(m_engine->given.password, password);
        QCOMPARE(m_engine->given.method, QString());
        QCOMPARE(text("loginPassword"), QString());
        QVERIFY(!shown("loginPassword"));
        m_engine->ask(Engine::Code::NewDevice);
        QVERIFY(text("codeQuestion").contains("sent a code to your email"));
        type("123456");
        press(Qt::Key_Return);
        QCOMPARE(m_engine->codes, QStringList{"123456"});
        QCOMPARE(text("code"), QString());
        m_engine->ask(Engine::Code::TwoStep);
        QVERIFY(text("codeQuestion").contains("authenticator"));
        type("654321");
        press(Qt::Key_Return);
        m_engine->vault.hold = true;
        m_engine->endLogin(true);
        // Straight on to the vault, with the effect.
        QCOMPARE(scene(), QString("breach"));
        QCOMPARE(m_engine->vault.bodies.first()["password"].toString(), password);

        QCOMPARE(m_settings->server(), QString("https://vault.bitwarden.com"));
        QCOMPARE(m_settings->email(), QString("a@example.com"));
        m_settings.reset(); // writes the file
        QFile file(m_dir->filePath("settings.ini"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray saved = file.readAll();
        QVERIFY(saved.contains("a@example.com"));
        for (const char *secret : {"invented", "123456", "654321"})
            QVERIFY(!saved.contains(secret));
        m_qml.reset();
        m_backend.reset();
    }

    void loginFormChecksFirst() {
        m_engine->account = Engine::Account::LoggedOut;
        open();
        press(Qt::Key_Return);
        press(Qt::Key_Return);
        QCOMPARE(text("loginMessage"), QString("Enter your email and master password."));
        type(password);
        click("email");
        type("a@example.com");
        // Another server, but no address: never sent to Bitwarden instead.
        item("server")->setProperty("index", 2);
        click("logIn");
        QCOMPARE(text("loginMessage"), QString("Enter the server's address."));
        QCOMPARE(text("loginPassword"), password);
        QVERIFY(!m_engine->log.contains("login"));
        click("address");
        type("https://vault.example.com");
        click("logIn");
        QCOMPARE(m_engine->given.server, QString("https://vault.example.com"));
        m_engine->endLogin(false, BwProcess::needsMethod());
        QCOMPARE(text("loginMessage"), BwProcess::needsMethod());
        QVERIFY(shown("method"));
        item("method")->setProperty("index", 2);
        type(password); // where the keyboard is again
        press(Qt::Key_Return);
        QCOMPARE(m_engine->given.method, QString("3"));
        press(Qt::Key_Escape);
        QVERIFY(m_engine->log.contains("cancel"));
        QVERIFY(shown("email"));
        // The method was that account's.
        type(password);
        click("email");
        type("x");
        click("logIn");
        QCOMPARE(m_engine->given.method, QString());
        m_engine->endLogin(false, BwProcess::needsMethod());
        QCOMPARE(item("method")->property("index").toInt(), 0);
        item("method")->setProperty("index", 1);
        type(password);
        item("server")->setProperty("index", 0);
        click("logIn");
        QCOMPARE(m_engine->given.method, QString());
    }

    void logsInWithKey() {
        m_engine->account = Engine::Account::LoggedOut;
        open();
        click("useKey");
        type("user.1");
        press(Qt::Key_Return);
        type("invented-secret");
        press(Qt::Key_Return);
        QCOMPARE(m_engine->given.clientId, QString("user.1"));
        QCOMPARE(m_engine->given.clientSecret, QString("invented-secret"));
        QCOMPARE(m_engine->given.email, QString());
        QCOMPARE(text("clientSecret"), QString());
    }

    void logoutAsksFirst() {
        open();
        click("logOut");
        QVERIFY(shown("reallyLogOut"));
        press(Qt::Key_Return); // on "Stay logged in"
        QVERIFY(!shown("reallyLogOut"));
        click("logOut");
        press(Qt::Key_Escape);
        QVERIFY(!shown("reallyLogOut"));
        QVERIFY(!m_engine->log.contains("logout"));
        click("logOut");
        click("reallyLogOut");
        m_engine->endLogin(false, "raw");
        QVERIFY(text("unlockMessage").contains("may still be on this computer"));
        click("logOut");
        click("reallyLogOut");
        m_engine->endLogin(true);
        QVERIFY(shown("email"));
    }

    void brokenSaysWhy() {
        m_engine->account = Engine::Account::Unknown;
        open();
        QCOMPARE(text("brokenMessage"), QString("No bw."));
        m_engine->account = Engine::Account::LoggedIn;
        press(Qt::Key_Return);
        QVERIFY(shown("masterPassword"));
        type("x");
        QCOMPARE(text("masterPassword"), QString("x"));
    }

    void closingLocksAndQuits_data() {
        QTest::addColumn<bool>("obliging");
        QTest::newRow("obliging") << true;
        QTest::newRow("hanging") << false;
    }

    void closingLocksAndQuits() {
        QFETCH(bool, obliging);
        openVault();
        m_engine->holdStop = !obliging;
        m_backend->setQuitLimit(100);
        QSignalSpy finished(m_backend.get(), &Backend::finished);
        m_window->close();
        QVERIFY(!m_window->isVisible());
        QVERIFY(!shown("lockEffect"));
        QCOMPARE(m_engine->log, (QStringList{"POST /lock", "stop"}));
        QCOMPARE(finished.count(), obliging ? 1 : 0);
        QTRY_COMPARE(finished.count(), 1);
        QTest::qWait(120);
        QCOMPARE(finished.count(), 1);
    }

    void screenReadersKnowTheControls() {
        QAccessible::setActive(true);
        const auto old = QAccessible::installUpdateHandler(hear);
        spoken.clear();
        m_engine->account = Engine::Account::LoggedOut;
        open();
        const auto spokenOf = [](QQuickItem *target) { return QAccessible::queryAccessibleInterface(target); };
        const auto check = [&](QQuickItem *target, QAccessible::Role role, const QString &name) {
            auto *found = spokenOf(target);
            QVERIFY2(found, qPrintable(name));
            QCOMPARE(found->role(), role);
            QCOMPARE(found->text(QAccessible::Name), name);
        };
        check(item("logIn"), QAccessible::Button, "Log in");
        check(item("server"), QAccessible::Grouping, "Server");
        check(find(item("server"), "option1"), QAccessible::RadioButton, "bitwarden.eu");
        QVERIFY(spokenOf(find(item("server"), "option0"))->state().checked);
        check(item("emailInput"), QAccessible::EditableText, "Email");
        // Qt gives a secret input no name, so the group around it has it.
        check(item("loginPassword"), QAccessible::Grouping, "Master password");
        QCOMPARE(spokenOf(item("loginPasswordInput"))->role(), QAccessible::EditableText);
        QVERIFY(!spokenOf(item("emailInput"))->state().passwordEdit);
        QVERIFY(spokenOf(item("loginPasswordInput"))->state().passwordEdit);

        item("loginPassword")->forceActiveFocus();
        type(password);
        QCOMPARE(text("loginPassword"), password);
        auto *secret = spokenOf(item("loginPasswordInput"));
        for (int kind = QAccessible::Name; kind <= QAccessible::Accelerator; ++kind)
            QVERIFY(!secret->text(QAccessible::Text(kind)).contains("invented"));
        if (auto *whole = secret->textInterface())
            QVERIFY(!whole->text(0, whole->characterCount()).contains("invented"));
        if (auto *value = secret->valueInterface())
            QVERIFY(!value->currentValue().toString().contains("invented"));
        // Said letter by letter, it would be the same.
        QVERIFY2(!spoken.join(QString()).contains("invented"), qPrintable(spoken.join('|')));
        QAccessible::installUpdateHandler(old);
        QAccessible::setActive(false);
    }

    void staysInsideTheWindow_data() {
        QTest::addColumn<int>("width");
        for (const int width : {360, 700, 1420})
            QTest::addRow("%d", width) << width;
    }

    void staysInsideTheWindow() {
        QFETCH(int, width);
        m_settings->setEmail("somebody.with.a.long.name@a-long-domain.example.com");
        open();
        m_window->resize(width, 460);
        const auto check = [&](const QString &where) {
            QTest::qWait(20);
            QList<QQuickItem *> items{m_window->contentItem()};
            while (!items.isEmpty()) {
                auto *next = items.takeFirst();
                items << next->childItems();
                if (!next->isVisible() || !next->inherits("QQuickText"))
                    continue;
                const QRectF at = next->mapRectToScene(
                    next->clip() ? QRectF(0, 0, next->width(), next->height()) : next->boundingRect());
                QVERIFY2(at.left() >= -1 && at.right() <= width + 1,
                         qPrintable(where + ": " + next->property("text").toString().left(40)));
            }
        };
        check("unlock");
        click("logOut");
        check("log out");
        press(Qt::Key_Escape);
        m_engine->vault.hold = true;
        submit();
        QTest::qWait(40);
        check("breach");
        m_backend->session()->lock();
        m_engine->vault.release();
        m_engine->vault.release();
        m_backend->session()->logOut();
        m_engine->endLogin(true);
        item("server")->setProperty("index", 2);
        click("logIn");
        check("log in");
        // Low windows scroll to the field with the keyboard.
        for (const char *name : {"address", "loginPassword"}) {
            item(name)->forceActiveFocus();
            QTest::qWait(10);
            const QRectF at = item(name)->mapRectToScene(item(name)->boundingRect());
            QVERIFY2(at.top() >= 0 && at.bottom() <= m_window->height(), name);
        }
    }

    // Coffer was started again while this window is open.
    void comesForwardAsItWas_data() {
        QTest::addColumn<bool>("locked");
        QTest::addColumn<bool>("behind");
        QTest::newRow("in front") << false << false;
        QTest::newRow("behind another window") << false << true;
        QTest::newRow("locked, and behind") << true << true;
    }

    void comesForwardAsItWas() {
        QFETCH(bool, locked);
        QFETCH(bool, behind);
        if (locked) {
            open();
            type("half");
        } else {
            openVault();
            type("/ab"); // in the search of the items
        }
        QWindow other;
        if (behind) {
            other.show();
            other.requestActivate();
            QVERIFY(QTest::qWaitForWindowActive(&other));
            QTRY_VERIFY(!m_window->isActive());
        }
        const QStringList before = m_engine->log;
        comeForward(m_window, "invented-token");
        QTRY_VERIFY(m_window->isActive());
        QVERIFY(!qEnvironmentVariableIsSet("XDG_ACTIVATION_TOKEN")); // nor for any later window
        QCOMPARE(m_engine->log, before);
        if (locked) {
            QCOMPARE(m_backend->session()->state(), Session::Locked);
            QCOMPARE(text("masterPassword"), QString("half"));
        } else {
            QCOMPARE(text("itemSearch"), QString("ab"));
            QVERIFY(item("itemSearch")->hasActiveFocus());
        }
    }

    void comesForwardWithHalfACommand() {
        openVault();
        type("j5y");
        const QString pending = m_backend->browser()->pending();
        const int pane = m_backend->browser()->pane();
        QCOMPARE(pending, QString("5y"));
        comeForward(m_window, "invented-token");
        QCoreApplication::processEvents();
        QCOMPARE(m_backend->browser()->pending(), pending);
        QCOMPARE(m_backend->browser()->pane(), pane);
    }

    // The real program, to its end: after its window was closed, and after
    // a screenshot. Neither may be held up by the window, which refuses to
    // close by itself.
    void programEnds_data() {
        QTest::addColumn<QString>("keys");
        QTest::addColumn<int>("shotAfter");
        QTest::newRow("window closed") << "Ctrl+Q" << 20000;
        QTest::newRow("screenshot taken") << "" << 0;
    }

    void programEnds() {
        QFETCH(QString, keys);
        QFETCH(int, shotAfter);
        QProcess program;
        auto environment = QProcessEnvironment::systemEnvironment();
        for (const char *name : {"HOME", "XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_RUNTIME_DIR"})
            environment.insert(name, m_dir->path());
        environment.insert("OMARCHY_LOOK_SCREENSHOT", m_dir->filePath("shot.png"));
        environment.insert("OMARCHY_LOOK_KEYS", keys);
        environment.insert("OMARCHY_LOOK_DELAY_MS", QString::number(shotAfter));
        program.setProcessEnvironment(environment);
        program.start(COFFER_BINARY, {"--demo"});
        QVERIFY(program.waitForFinished(6000));
        QCOMPARE(program.exitStatus(), QProcess::NormalExit);
        QCOMPARE(program.exitCode(), 0);
        QCOMPARE(QFile::exists(m_dir->filePath("shot.png")), keys.isEmpty());
    }

    // Or whoever can set a variable could have a real vault drawn into a file.
    void noScreenshotWithoutDemo() {
        QProcess program;
        auto environment = QProcessEnvironment::systemEnvironment();
        for (const char *name : {"HOME", "XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_RUNTIME_DIR", "PATH"})
            environment.insert(name, m_dir->path()); // an empty PATH, so no `bw` either
        environment.insert("OMARCHY_LOOK_SCREENSHOT", m_dir->filePath("shot.png"));
        environment.insert("OMARCHY_LOOK_DELAY_MS", "0");
        program.setProcessEnvironment(environment);
        program.start(COFFER_BINARY, QStringList());
        QVERIFY(program.waitForStarted());
        QVERIFY(!program.waitForFinished(2000));
        program.kill();
        QVERIFY(program.waitForFinished());
        QVERIFY(!QFile::exists(m_dir->filePath("shot.png")));
    }

    void demoVaultHasEveryKind() {
        DemoEngine demo;
        demo.setDelay(1);
        QList<ApiReply> replies;
        const auto ask = [&](const char *method, const QByteArray &path, const QString &given = {}) {
            const auto before = replies.size();
            demo.api()->call(method, path, QJsonObject{{"password", given}},
                             [&](const ApiReply &reply) { replies << reply; });
            [&] { QTRY_COMPARE(replies.size(), before + 1); }();
            return replies.last();
        };
        QCOMPARE(ask("GET", "/list/object/items").kind, ApiReply::Locked);
        QCOMPARE(ask("POST", "/unlock", "wrong").kind, ApiReply::Refused);
        QCOMPARE(ask("POST", "/unlock", "anything").kind, ApiReply::Ok);
        QCOMPARE(ask("POST", "/sync").kind, ApiReply::Ok);
        const QJsonArray items = ask("GET", "/list/object/items").data["data"].toArray();
        QSet<int> types;
        QSet<QString> folders;
        for (const QJsonValue &item : items) {
            types << item["type"].toInt();
            folders << item["folderId"].toString();
            QVERIFY(item["deletedDate"].isNull());
        }
        QVERIFY(items.size() >= 15);
        QCOMPARE(types, (QSet<int>{1, 2, 3, 4, 5}));
        QVERIFY(folders.size() > 3);
        QCOMPARE(ask("GET", "/list/object/items?trash").data["data"].toArray().size(), 1);
        QCOMPARE(ask("GET", "/list/object/items?archived").data["data"].toArray().size(), 1);
        QCOMPARE(ask("GET", "/list/object/items?trash&archived").data["data"].toArray().size(), 0);
        QVERIFY(ask("GET", "/list/object/folders").data["data"].toArray().size() > 3);
        int withCode = 0;
        for (const QJsonValue &item : items) {
            const ApiReply code = ask("GET", "/object/totp/" + item["id"].toString().toLatin1());
            const bool has = item["login"]["totp"].isString();
            QCOMPARE(code.kind, has ? ApiReply::Ok : ApiReply::Refused);
            QCOMPARE(code.data["data"].toString().size(), has ? 6 : 0);
            withCode += has;
        }
        QVERIFY(withCode > 0);
        QCOMPARE(ask("POST", "/lock").kind, ApiReply::Ok);
        QCOMPARE(ask("GET", "/list/object/items").kind, ApiReply::Locked);
    }
};

// Also when run by hand: never on the desktop of whoever is working here.
static const bool offscreen = qputenv("QT_QPA_PLATFORM", "offscreen");

QTEST_MAIN(WindowTests)
#include "tst_window.moc"
