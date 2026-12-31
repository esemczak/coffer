#pragma once

#include <QAbstractItemModel>
#include <QSemaphore>

#include "editfixture.h"
#include "sealeddraft.h"

// Holds up the making of keys for as long as it lives.
class Holding {
public:
    explicit Holding(SealedDraft *sealed) : m_pool(sealed->pool()) {
        m_pool->waitForDone();
        m_pool->setMaxThreadCount(1);
        m_pool->start([this] { m_go.acquire(); });
    }
    ~Holding() { release(); }
    void release() {
        m_go.release();
        m_pool->waitForDone();
    }

private:
    QThreadPool *const m_pool;
    QSemaphore m_go;
};

inline void collect(const QVariant &value, QStringList *texts, QObjectList *objects) {
    if (auto *object = value.value<QObject *>()) {
        *objects << object;
    } else if (value.metaType() == QMetaType::fromType<QJSValue>()) {
        const auto js = value.value<QJSValue>();
        if (js.isQObject())
            *objects << js.toQObject();
        else if (js.isObject())
            collect(js.toVariant(), texts, objects);
        else
            *texts << js.toString();
    } else if (value.metaType() == QMetaType::fromType<QStringList>()) {
        *texts << value.toStringList();
    } else if (value.metaType() == QMetaType::fromType<QVariantList>()) {
        for (const QVariant &one : value.toList())
            collect(one, texts, objects);
    } else if (value.metaType() == QMetaType::fromType<QVariantMap>()) {
        for (const QVariant &one : value.toMap())
            collect(one, texts, objects);
    } else if (value.canConvert<QString>()) {
        *texts << value.toString();
    }
}

// The real window with an unsaved draft, for tests to lock with keys.
class LockFixture : public EditFixture {
protected:
    QHash<QString, QString> m_owners;
    QString m_owner; // of what readable() found
    VimField *field() {
        auto *found = qobject_cast<VimField *>(find(m_window->contentItem(), "formText"));
        static VimField none; // so a test fails, and goes on
        return found ? found : &none;
    }
    QString drawn(const QString &key) {
        const auto *rows = editor()->rows();
        return rows->index(rows->rowOf(key)).data(rows->roleNames().key("value")).toString();
    }
    void lock() {
        press(Qt::Key_L, Qt::ControlModifier);
        QCOMPARE(m_backend->session()->state(), Session::Locked);
        QVERIFY(!shown("vault") && !editor()->isOpen());
    }
    void enter(const QString &password) {
        QTRY_VERIFY(shown("masterPassword") && m_backend->session()->state() == Session::Locked);
        type(password);
        press(Qt::Key_Return);
        QTRY_VERIFY(m_backend->session()->state() != Session::Unlocking);
    }
    void unlockByKeys(const QString &password = "invented") {
        enter(password);
        QCOMPARE(m_backend->session()->state(), Session::Unlocked);
        QTRY_VERIFY(browser()->items()->rowCount() > 0 && !browser()->syncing());
        QTRY_VERIFY(browser()->sealed()->ready() && !browser()->sealed()->waiting());
        done();
    }
    // What is said of a draft on the way from the login to the open vault.
    QStringList notesInFrontOf(const std::function<void()> &logIn) {
        QStringList notes;
        const auto watching = connect(m_backend->session(), &Session::stateChanged, this, [&] {
            if (m_backend->session()->state() != Session::LoggedOut && !browser()->keptNote().isEmpty())
                notes << browser()->keptNote();
        });
        logIn();
        [&] { QTRY_COMPARE(m_backend->session()->state(), Session::Unlocked); }();
        disconnect(watching);
        return notes;
    }
    bool isBack() { return editor()->isOpen() && editor()->dirty() && message().contains("unsaved changes are back"); }
    void newLogin(const QString &name) {
        select(vpn);
        type("o");
        answer("Login");
        put("name", name);
    }
    // The rows a list removed are deleted when the event loop is next reached.
    // After a key it has been; after a signal sent by a test it has not.
    void turn() {
        QCoreApplication::processEvents();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }
    // Everything that can be reached from the window and from what QML is given.
    QStringList everythingReadable() {
        QStringList texts;
        QObjectList all = everything();
        all << m_backend.get() << m_translator.get() << m_theme.get();
        QSet<QObject *> seen(all.begin(), all.end());
        for (qsizetype i = 0; i < all.size(); ++i) {
            QObjectList next = all[i]->children();
            if (auto *item = qobject_cast<QQuickItem *>(all[i]))
                for (auto *child : item->childItems())
                    next << child;
            const auto *meta = all[i]->metaObject();
            for (int p = 0; p < meta->propertyCount(); ++p) {
                const qsizetype before = texts.size();
                collect(meta->property(p).read(all[i]), &texts, &next);
                for (qsizetype t = before; t < texts.size(); ++t) // so a test that fails can say who has it
                    m_owners[texts[t]] = QString("%1 %2.%3").arg(meta->className(), all[i]->objectName(), meta->property(p).name());
            }
            for (const QByteArray &name : all[i]->dynamicPropertyNames())
                collect(all[i]->property(name), &texts, &next);
            if (auto *model = qobject_cast<QAbstractItemModel *>(all[i]))
                for (int row = 0; row < model->rowCount(); ++row)
                    for (const int role : model->roleNames().keys())
                        collect(model->index(row, 0).data(role), &texts, &next);
            for (auto *one : std::as_const(next)) {
                if (one && !seen.contains(one)) {
                    seen << one;
                    all << one;
                }
            }
        }
        return texts;
    }
    bool readable(const QString &text) {
        const QStringList all = everythingReadable();
        const auto found = std::find_if(all.begin(), all.end(), [&](const QString &one) { return one.contains(text, Qt::CaseInsensitive); });
        m_owner = found == all.end() ? QString() : m_owners.value(*found);
        return found != all.end();
    }
};
