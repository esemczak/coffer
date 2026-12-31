#pragma once

#include <QAccessible>
#include <QClipboard>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QMetaProperty>
#include <QMimeData>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

#include <sys/prctl.h>

#include "backend.h"
#include "browser.h"
#include "fakeapi.h"
#include "fakeengine.h"
#include "locksignals.h"
#include "theme.h"
#include "translator.h"

// A test that crashes leaves no core dump behind, and no notice on the desktop.
static const bool quietly = prctl(PR_SET_DUMPABLE, 0) == 0;

// All invented.
namespace Fake {

inline QJsonObject with(QJsonObject json, const QJsonObject &more) {
    for (auto it = more.begin(); it != more.end(); ++it)
        json[it.key()] = it.value();
    return json;
}
inline QJsonObject thing(int type, const QString &id, const QString &name, const QJsonObject &more = {}) {
    return with({{"object", "item"}, {"id", id}, {"type", type}, {"name", name}, {"revisionDate", "2026-05-01T10:00:00.000Z"}}, more);
}
inline QJsonObject login(const QString &id, const QString &name, const QJsonObject &login, const QJsonObject &more = {}) {
    return with(thing(1, id, name, more), {{"login", login}});
}
inline QJsonObject site(const QString &uri, const QJsonValue &match = {}) {
    return {{"uri", uri}, {"match", match}};
}
inline QJsonObject folder(const QString &id, const QString &name) {
    return {{"object", "folder"}, {"id", id}, {"name", name}};
}
inline ApiReply listOf(const QJsonArray &array) {
    return {ApiReply::Ok, QJsonObject{{"object", "list"}, {"data", array}}, {}};
}

const QString masterPassword = "invented password";
const QString note = "first line here\nsecond \"quoted words\" line\nthird";
const QString code = "492031";

inline QJsonArray items() {
    return {
        login("alpha", "Alpha",
              {{"username", "ann@example.com"}, {"password", "pw-alpha-1234"}, {"totp", "SEEDALPHA"},
               {"uris", QJsonArray{site("github.com"), site("https://second.example/x")}}},
              {{"folderId", "f-work"}, {"favorite", true}, {"notes", note},
               {"fields", QJsonArray{QJsonObject{{"name", "Recovery"}, {"value", "hidden-value-9"}, {"type", 1}},
                                     QJsonObject{{"name", "Team"}, {"value", "Platform"}, {"type", 0}},
                                     QJsonObject{{"name", "Signs in with"}, {"type", 3}, {"linkedId", 100}}}}}),
        thing(3, "bank", "Bank card",
              {{"card", QJsonObject{{"cardholderName", "Ann Example"}, {"number", "5555444433332222"},
                                    {"brand", "Mastercard"}, {"expMonth", "7"}, {"expYear", "2033"}, {"code", "987"}}}}),
        thing(2, "diary", "Diary", {{"notes", "dear diary\r\nnothing happened"}, {"folderId", "f-servers"}}),
        login("guarded", "Guarded",
              {{"username", "gus"}, {"password", "pw-guarded-77"}, {"totp", "SEEDGUARDED"},
               {"uris", QJsonArray{site("https://guarded.example")}}},
              {{"reprompt", 1}, {"folderId", "f-work"}}),
        thing(4, "me", "Me",
              {{"identity", QJsonObject{{"firstName", "Ann"}, {"lastName", "Example"}, {"username", "ann.e"},
                                        {"passportNumber", "PX0000001"}, {"address1", "1 Invented Street"}}}}),
        login("nopass", "No password", {{"username", "nora"}, {"uris", QJsonArray{site("https://nopass.example")}}}),
        login("rules", "Rules",
              {{"password", "pw-rules-5"},
               {"uris", QJsonArray{site("^https://.*\\.example$", 4), site("file:///etc/passwd"),
                                   site("javascript:alert(1)"), site("http://ok.example")}}}),
        thing(5, "ssh", "SSH key",
              {{"sshKey", QJsonObject{{"privateKey", "BEGIN\ninvented-key-body\nEND\n"}, {"publicKey", "ssh-ed25519 AAAA"},
                                      {"keyFingerprint", "SHA256:madeup"}}}}),
        login("tiny", "Tiny", {{"password", "wxyz"}, {"uris", QJsonArray{site("javascript:alert(1)")}}}),
        login("vast", "Vast", {{"username", "val"}, {"password", QString("0123456789").repeated(4)}}),
    };
}
inline QJsonArray folders() {
    return {folder("f-work", "Work"), folder("f-servers", "Work/Servers"), folder("f-home", "Home")};
}

} // namespace Fake

class BrowseEngine : public FakeEngine {
public:
    VaultApi *api() override { return &fake; }
    FakeApi fake;
};

// The real window with an open vault, for tests to use with keys and mouse.
class BrowseFixture : public QObject {
protected:
    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<Translator> m_translator;
    std::unique_ptr<Theme> m_theme;
    std::unique_ptr<Settings> m_settings;
    std::unique_ptr<BrowseEngine> m_engine;
    std::unique_ptr<LockSignals> m_signals;
    std::unique_ptr<Backend> m_backend;
    std::unique_ptr<QQmlApplicationEngine> m_qml;
    QQuickWindow *m_window = nullptr;
    std::unique_ptr<QQuickWindow> m_empty;
    QStringList m_warnings;
    QList<QUrl> m_opened;
    QQuickItem m_missing; // stands in for an item there is not, so a test fails and goes on

    void start() {
        m_warnings.clear();
        m_opened.clear();
        QGuiApplication::clipboard()->setText("before");
        m_dir = std::make_unique<QTemporaryDir>();
        m_translator = std::make_unique<Translator>(m_dir->filePath("language"));
        QCoreApplication::installTranslator(m_translator.get());
        m_theme = std::make_unique<Theme>(m_dir->path());
        m_settings = std::make_unique<Settings>(m_dir->filePath("settings.ini"));
        m_settings->setEffects(false);
        m_engine = std::make_unique<BrowseEngine>();
        m_signals = std::make_unique<LockSignals>(LockSignals::Sources());
        for (const char *path : {"POST /unlock", "POST /sync", "POST /lock"})
            api().reply(path, {ApiReply::Ok, {}, {}});
        api().reply("GET /status", statusReply());
        for (const char *id : {"alpha", "guarded"})
            api().reply(QByteArray("GET /object/totp/") + id,
                        {ApiReply::Ok, QJsonObject{{"object", "string"}, {"data", Fake::code}}, {}});
    }

    void stop() {
        m_qml.reset();
        m_backend.reset();
        m_engine.reset();
        m_signals.reset();
        QCoreApplication::removeTranslator(m_translator.get());
        QVERIFY2(m_warnings.isEmpty(), qPrintable(m_warnings.join('\n')));
    }

    FakeApi &api() { return m_engine->fake; }
    void serve(const QJsonArray &items, const QJsonArray &folders = Fake::folders(), const QJsonArray &trash = {},
               const QJsonArray &archived = {}) {
        api().reply("GET /list/object/items", Fake::listOf(items));
        api().reply("GET /list/object/items?archived", Fake::listOf(archived));
        api().reply("GET /list/object/items?trash", Fake::listOf(trash));
        api().reply("GET /list/object/items?trash&archived", Fake::listOf({}));
        api().reply("GET /list/object/folders", Fake::listOf(folders));
    }

    void openWindow(Engine *engine = nullptr) {
        m_backend = std::make_unique<Backend>(engine ? engine : m_engine.get(), m_signals.get(), m_settings.get());
        browser()->sealed()->setWork(1024); // a moment, in place of the real one
        browser()->setOpener([this](const QUrl &url) {
            m_opened << url;
            return true;
        });
        m_qml = std::make_unique<QQmlApplicationEngine>();
        connect(m_qml.get(), &QQmlEngine::warnings, this, [this](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                m_warnings << error.toString();
        });
        m_qml->rootContext()->setContextProperty("translator", m_translator.get());
        m_qml->rootContext()->setContextProperty("theme", m_theme.get());
        m_qml->rootContext()->setContextProperty("backend", m_backend.get());
        m_qml->load(QUrl("qrc:/Main.qml"));
        if (m_qml->rootObjects().isEmpty()) {
            m_empty = std::make_unique<QQuickWindow>(); // so the test fails, and goes on
            m_window = m_empty.get();
            QFAIL(qPrintable(m_warnings.join('\n')));
        }
        m_window = qobject_cast<QQuickWindow *>(m_qml->rootObjects().constFirst());
        m_window->resize(1420, 800);
        m_window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(m_window));
        m_backend->begin();
    }
    void unlock() {
        m_backend->session()->unlock(Fake::masterPassword);
        // The answer, the first reading, the sync and the second reading.
        QTRY_VERIFY(m_backend->session()->state() == Session::Unlocked);
        settle();
    }
    void openVault() {
        openWindow();
        unlock();
    }
    // Until the fake has answered everything, and the window is laid out.
    void settle() {
        for (qsizetype before = -1; before != api().calls.size();) {
            before = api().calls.size();
            QTest::qWait(10);
        }
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }

    Browser *browser() { return m_backend->browser(); }
    static QQuickItem *find(QQuickItem *from, const QString &name) {
        for (auto *child : from->childItems()) {
            if (child->objectName() == name)
                return child;
            if (auto *found = find(child, name))
                return found;
        }
        return nullptr;
    }
    QQuickItem *item(const QString &name) {
        if (auto *found = find(m_window->contentItem(), name))
            return found;
        QTest::qFail(qPrintable("no item " + name), __FILE__, __LINE__);
        return &m_missing;
    }
    // A part of a row, such as the value of a field.
    QQuickItem *part(const QString &row, const QString &name) {
        if (auto *found = find(item(row), name))
            return found;
        QTest::qFail(qPrintable("no " + name + " in " + row), __FILE__, __LINE__);
        return &m_missing;
    }
    bool exists(const QString &name) { return find(m_window->contentItem(), name); }
    bool shown(const QString &name) {
        auto *found = find(m_window->contentItem(), name);
        return found && found->isVisible();
    }
    QString text(const QString &name) { return item(name)->property("text").toString(); }
    QString value(const QString &key) { return part("field:" + key, "value")->property("text").toString(); }
    QString message() { return browser()->message(); }

    void type(const QString &keys) {
        for (const QChar c : keys)
            QTest::keyClick(m_window, c.toLatin1());
    }
    void press(int key, Qt::KeyboardModifiers held = {}) { QTest::keyClick(m_window, Qt::Key(key), held); }
    void repeat(int key, const QString &text) {
        QKeyEvent event(QEvent::KeyPress, key, Qt::NoModifier, text, true);
        QCoreApplication::sendEvent(m_window, &event);
    }
    QPoint middle(QQuickItem *target) {
        return target->mapToScene({target->width() / 2, target->height() / 2}).toPoint();
    }
    void click(const QString &name) {
        settle();
        QTest::mouseClick(m_window, Qt::LeftButton, {}, middle(item(name)));
    }

    // Puts the keyboard on this item, in the list.
    void select(const QString &id) {
        browser()->goTo(ListKeys::Items);
        browser()->clickItem(browser()->items()->rowOf(id));
        QCOMPARE(browser()->item()->id(), id);
    }
    // And on one of its fields.
    void selectField(const QString &id, const QString &key) {
        select(id);
        const int row = browser()->item()->rows()->rowOf(key);
        QVERIFY2(row >= 0, qPrintable(key));
        browser()->clickField(row);
        QCOMPARE(browser()->fieldRow(), row);
        QCOMPARE(browser()->pane(), int(ListKeys::Details));
    }
    QString currentField() { return browser()->item()->rows()->keys().value(browser()->fieldRow()); }

    static QString clip() { return QGuiApplication::clipboard()->text(); }
    static bool clipIsSecret() {
        const auto *data = QGuiApplication::clipboard()->mimeData();
        return data && data->data("x-kde-passwordManagerHint") == "secret";
    }
    static void clearClip() { QGuiApplication::clipboard()->setText("before"); }

    int calls(const QByteArray &path) {
        int count = 0;
        for (const auto &call : api().calls)
            count += call.path == path;
        return count;
    }
    // What was asked of the API that could change the vault.
    QStringList writes() {
        QStringList all;
        for (const auto &call : api().calls)
            if (call.method != "GET" && call.path != "/unlock" && call.path != "/lock" && call.path != "/sync")
                all << call.method + ' ' + call.path;
        return all;
    }

    QList<QObject *> everything() {
        QList<QObject *> all{m_window};
        QSet<QObject *> seen{m_window};
        for (qsizetype i = 0; i < all.size(); ++i) {
            QObjectList next = all[i]->children();
            if (auto *item = qobject_cast<QQuickItem *>(all[i]))
                for (auto *child : item->childItems())
                    next << child;
            if (auto *window = qobject_cast<QQuickWindow *>(all[i]))
                next << window->contentItem();
            for (auto *one : next) {
                if (!seen.contains(one)) {
                    seen << one;
                    all << one;
                }
            }
        }
        return all;
    }
    // Every text any object in the window holds, seen or not.
    QStringList everyText() {
        QStringList all;
        for (auto *object : everything()) {
            const auto *meta = object->metaObject();
            for (int i = 0; i < meta->propertyCount(); ++i) {
                const QVariant value = meta->property(i).read(object);
                if (value.metaType() == QMetaType::fromType<QString>() || value.metaType().id() == qMetaTypeId<QJSValue>())
                    all << value.toString();
                else if (value.metaType() == QMetaType::fromType<QStringList>())
                    all << value.toStringList();
            }
        }
        all.removeAll(QString());
        return all;
    }
    bool anywhere(const QString &text) {
        for (const QString &one : everyText())
            if (one.contains(text))
                return true;
        return false;
    }

    // Nothing that shows may reach out of the window or its pane.
    void checkInside(const QString &where) {
        settle();
        for (auto *object : everything()) {
            auto *item = qobject_cast<QQuickItem *>(object);
            if (!item || !item->isVisible() || !item->inherits("QQuickText"))
                continue;
            const QRectF at = item->mapRectToScene(item->clip() ? QRectF(0, 0, item->width(), item->height())
                                                                : item->boundingRect());
            QVERIFY2(at.left() >= -1 && at.right() <= m_window->width() + 1,
                     qPrintable(where + ": " + item->property("text").toString().left(40)));
        }
    }
};
