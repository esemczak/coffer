#pragma once

#include <QStyleHints>

#include "browsefixture.h"
#include "demoengine.h"
#include "editor.h"
#include "vaultchanges.h"

// The real window over the demo's vault, which answers as `bw` does: tests
// change it with real keys, and look at what the server has afterwards. Or
// over the fake one, with openVault(), for what the demo can't do.
class EditFixture : public BrowseFixture {
protected:
    static QString id(const char *end) { return QString("00c0ffe0-0000-0000-0000-0000000000") + end; }
    const QString github = id("68"), vpn = id("72"), guarded = id("65"), sshKey = id("6e"), shared = id("6f"),
                  gone = id("74"), looseEnd = id("70"), taxes = id("71");
    const QString home = id("01"), personal = id("02"), work = id("03"), servers = id("04"), staging = id("05"),
                  clients = id("06");
    const QString dots = QString::fromUtf8("••••••••••••");
    const QList<int> widths{1420, 700, 460, 360};

    std::unique_ptr<DemoEngine> m_demo;

    void startEditing() {
        start();
        m_settings->setEditingEnabled(true);
        QGuiApplication::styleHints()->setMouseDoubleClickInterval(20); // so a box is not waited for long
    }
    void stopEditing() {
        m_qml.reset();
        m_backend.reset();
        m_demo.reset();
        stop();
    }
    void openDemo() {
        m_demo = std::make_unique<DemoEngine>();
        m_demo->setDelay(1);
        openWindow(m_demo.get());
        browser()->vault()->setSettleTime(0);
        unlockDemo();
    }
    void unlockDemo() {
        QTRY_VERIFY(m_backend->session()->state() == Session::Locked);
        m_backend->session()->unlock("invented");
        QTRY_VERIFY(m_backend->session()->state() == Session::Unlocked);
        QTRY_VERIFY(browser()->items()->rowCount() > 0 && !browser()->syncing());
        done();
    }
    DemoVault *server() { return m_demo->vault(); }
    VaultChanges *changes() { return browser()->vault()->changes(); }
    Editor *editor() { return browser()->editor(); }

    // Once the panels that are open take clicks.
    void click(const QString &name) {
        for (const char *panel : {"questionPanel", "conflict", "namePanel", "picker", "settingsPanel"})
            QTRY_VERIFY(!item(panel)->property("settling").toBool());
        BrowseFixture::click(name);
    }

    // Until nothing runs any more.
    void done() {
        for (int quiet = 0; quiet < 3;) {
            QTest::qWait(8);
            quiet = changes()->busy() ? 0 : quiet + 1;
        }
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }
    // What the server has, asked for by itself: empty if nothing.
    QJsonObject onServer(const QString &item) {
        std::optional<QJsonObject> got;
        server()->call("POST", "/sync", std::nullopt, [](const ApiReply &) {});
        server()->call("GET", "/object/item/" + item.toLatin1(), std::nullopt,
                       [&](const ApiReply &reply) { got = reply.data.toObject(); });
        [&] { QTRY_VERIFY(got.has_value()); }();
        return got.value_or(QJsonObject());
    }
    QString loginOnServer(const QString &item, const QString &field) {
        return onServer(item)["login"].toObject()[field].toString();
    }
    QStringList namesOnServer(const char *what) {
        std::optional<QStringList> got;
        server()->call("POST", "/sync", std::nullopt, [](const ApiReply &) {});
        server()->call("GET", QByteArray("/list/object/") + what, std::nullopt, [&](const ApiReply &reply) {
            got = QStringList();
            for (const QJsonValue &one : reply.data["data"].toArray())
                *got << one["name"].toString();
        });
        [&] { QTRY_VERIFY(got.has_value()); }();
        return got.value_or(QStringList());
    }

    void place(const QString &key) {
        browser()->clickPlace(browser()->places()->rowOf(key));
        QCOMPARE(browser()->openPlace(), key);
    }
    // The keyboard in the folder list, on this folder, with keys only.
    void folder(const QString &id) {
        browser()->goTo(ListKeys::Sidebar);
        type("gg");
        for (int i = 0; i < 30 && browser()->openPlace() != "folder:" + id; ++i)
            type("j");
        QCOMPARE(browser()->openPlace(), "folder:" + id);
    }
    void edit(const QString &id) {
        select(id);
        type("i");
        done();
        QVERIFY2(editor()->isOpen(), qPrintable(message()));
        QVERIFY(shown("editForm"));
    }
    void reach(const QString &key) {
        for (int i = 0; i < 60 && editor()->current() != key; ++i)
            press(editor()->rows()->rowOf(key) < editor()->rows()->rowOf(editor()->current()) ? Qt::Key_Backtab : Qt::Key_Tab);
        QCOMPARE(editor()->current(), key);
        QTest::qWait(1);
    }
    // Puts this in the form's row in place of what is there.
    void put(const QString &key, const QString &text) {
        reach(key);
        if (!editor()->typing()) {
            press(Qt::Key_Return);
            QTest::qWait(1);
        }
        type("cc" + text);
        press(Qt::Key_Escape);
    }
    void command(const QString &keys) {
        type(keys);
        press(Qt::Key_Return);
        done();
    }
    QString draft(const QString &path) {
        return editor()->draft() ? editor()->draft()->value(path).toString() : QString("no draft");
    }
    // Answers the question that is there by its words, with keys.
    void answer(const QString &words) {
        const QString panel = browser()->questions()->isOpen() ? "questionPanel" : "choicePanel";
        QTRY_VERIFY(shown(panel));
        const auto rows = [&] { return find(item(panel), "choiceList")->property("count").toInt(); };
        QTRY_VERIFY(rows() > 0);
        for (int row = 0; row < rows(); ++row) {
            QTRY_VERIFY(find(item(panel), "choice" + QString::number(row)));
            auto *face = QAccessible::queryAccessibleInterface(part(panel, "choice" + QString::number(row)));
            if (!face->text(QAccessible::Name).contains(words))
                continue;
            type("g" + QString(row, 'j'));
            press(Qt::Key_Return);
            done();
            return;
        }
        QTest::qFail(qPrintable("no answer " + words), __FILE__, __LINE__);
    }
    // All that the terminal says.
    QString log() {
        QStringList lines;
        auto *terminal = browser()->terminal();
        for (int i = 0; i < terminal->rowCount(); ++i)
            lines << terminal->index(i).data(Qt::UserRole).toString();
        return lines.join('\n');
    }
    // What a screen reader can walk through.
    bool inAccessibleText(const QString &text) {
        QList<QAccessibleInterface *> faces{QAccessible::queryAccessibleInterface(m_window)};
        for (qsizetype i = 0; i < faces.size(); ++i) {
            for (int child = 0; child < faces[i]->childCount(); ++child)
                if (auto *face = faces[i]->child(child))
                    faces << face;
            for (const auto kind : {QAccessible::Name, QAccessible::Description, QAccessible::Value})
                if (faces[i]->text(kind).contains(text))
                    return true;
        }
        return faces.size() < 20; // it did not walk
    }
    static QJsonObject signedIn(const QString &user, const QString &password) {
        return {{"login", QJsonObject{{"username", user}, {"password", password}}}};
    }
};
