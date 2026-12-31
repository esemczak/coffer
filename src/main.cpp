// Coffer: Bitwarden vault, driven from the keyboard.

#include <QDesktopServices>
#include <QGuiApplication>
#include <QIcon>
#include <QKeyEvent>
#include <QKeySequence>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>

#include <cstdio>
#include <memory>
#include <optional>

#include <sys/prctl.h>

#include "backend.h"
#include "bwengine.h"
#include "demoengine.h"
#include "endsignals.h"
#include "locksignals.h"
#include "oneinstance.h"
#include "theme.h"
#include "translator.h"

namespace {

// `omarchy agent look app` runs the app offscreen with these variables set, to
// see the window without a display: it is sized to OMARCHY_LOOK_SIZE when
// given, gets the keys in OMARCHY_LOOK_KEYS, is saved once it has settled, and
// the app quits. Only in the demo, or anything able to set a variable could
// have a real vault drawn into a file.
void lookAt(QQuickWindow *window) {
    const QString shot = qEnvironmentVariable("OMARCHY_LOOK_SCREENSHOT");
    if (shot.isEmpty())
        return;
    const QStringList size = qEnvironmentVariable("OMARCHY_LOOK_SIZE").split('x');
    if (size.size() == 2)
        window->resize(size[0].toInt(), size[1].toInt());
    // Offscreen, nothing else gives it the keyboard.
    window->requestActivate();

    const QStringList keys = qEnvironmentVariable("OMARCHY_LOOK_KEYS").split(' ', Qt::SkipEmptyParts);
    for (int i = 0; i < keys.size(); ++i) {
        QTimer::singleShot(800 + i * 300, window, [window, name = keys[i]] {
            const QKeySequence sequence(name);
            for (QObject *shortcut : window->findChildren<QObject *>()) {
                if (qstrcmp(shortcut->metaObject()->className(), "QQuickShortcut") == 0
                    && shortcut->property("enabled").toBool()
                    && QKeySequence(shortcut->property("sequence").toString()) == sequence) {
                    QMetaObject::invokeMethod(shortcut, "activated");
                    return;
                }
            }
            // No shortcut: a key for whatever has the keyboard, or text for it.
            const bool named = name.size() > 1 && sequence.count() == 1;
            const auto key = named ? sequence[0].key() : Qt::Key_unknown;
            const auto modifiers = named ? sequence[0].keyboardModifiers() : Qt::NoModifier;
            const QString text = key == Qt::Key_unknown ? name : QString();
            for (const auto type : {QEvent::KeyPress, QEvent::KeyRelease}) {
                QKeyEvent event(type, key, modifiers, text);
                QCoreApplication::sendEvent(window, &event);
            }
        });
    }
    const int delay = qEnvironmentVariableIsSet("OMARCHY_LOOK_DELAY_MS")
                          ? qEnvironmentVariableIntValue("OMARCHY_LOOK_DELAY_MS") : 1500;
    QTimer::singleShot(800 + keys.size() * 300 + delay, window, [window, shot] {
        window->grabWindow().save(shot);
        QCoreApplication::exit();
    });
}

} // namespace

int main(int argc, char *argv[]) {
    // Secrets pass through this process: no core dumps, and no other program
    // of this user may read its memory.
    prctl(PR_SET_DUMPABLE, 0);

    // From the launcher, for a window that comes forward. Left for Qt too.
    const QByteArray activationToken = qgetenv("XDG_ACTIVATION_TOKEN");

    QGuiApplication app(argc, argv);
    app.setApplicationName("coffer");
    app.setApplicationVersion("0.1.0");

    // Matches the window to coffer.desktop, so the compositor (Wayland app_id)
    // and the launcher pick up the installed icon. The compiled-in copy covers
    // a run from build/, and needs qt6-svg's icon engine.
    app.setDesktopFileName("coffer");
    app.setWindowIcon(QIcon::fromTheme("coffer", QIcon(":/coffer.svg")));

    QQuickStyle::setStyle("Material");

    // Installed before anything is translated, and every qsTr() binding is
    // re-evaluated when the Omarchy language changes.
    Translator translator;
    app.installTranslator(&translator);

    // `--demo` shows an invented vault, and touches neither `bw` nor this
    // user's settings. `--demo=login` and `--demo=broken` begin elsewhere.
    const QString option = app.arguments().value(1);
    const bool demo = option == "--demo" || option.startsWith("--demo=");
    std::optional<QTemporaryDir> demoFolder;
    if (demo)
        demoFolder.emplace();

    // Before anything touches the data, and until `bw` is gone.
    const QString data = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    std::optional<OneInstance> instance;
    if (!demo) {
        QString problem;
        switch (instance.emplace(data, qEnvironmentVariable("XDG_RUNTIME_DIR")).claim(activationToken)) {
        case OneInstance::First:
            break;
        case OneInstance::Forwarded:
            return 0;
        case OneInstance::NoAnswer:
            problem = OneInstance::tr("Coffer is already running, but it doesn't answer.");
            break;
        case OneInstance::NoFolder:
            problem = OneInstance::tr("Coffer can't use its data folder.");
            break;
        }
        if (!problem.isEmpty()) {
            std::fprintf(stderr, "%s\n", qPrintable(problem));
            return 1;
        }
    }

    Theme theme;
    Settings settings(demo ? demoFolder->filePath("settings.ini") : QString());
    std::unique_ptr<Engine> bw;
    if (demo) {
        settings.setEditingEnabled(true); // nothing real to lose
        settings.setEmail(option.endsWith("=login") ? QString() : "me@example.com");
        bw = std::make_unique<DemoEngine>(option.endsWith("=login")    ? DemoEngine::AtLogin
                                          : option.endsWith("=broken") ? DemoEngine::WithoutBw
                                                                       : DemoEngine::AtUnlock);
    } else {
        bw = std::make_unique<BwEngine>(data + "/bw");
    }
    LockSignals lockSignals(demo ? LockSignals::Sources() : LockSignals::system());
    Backend backend(bw.get(), &lockSignals, &settings);
    backend.browser()->setOpener(&QDesktopServices::openUrl);
    // The window goes first, and `bw` a moment later.
    app.setQuitOnLastWindowClosed(false);
    // exit(), as quit() would ask the window first, which refuses to close.
    QObject::connect(&backend, &Backend::finished, &app, [] { QCoreApplication::exit(); }, Qt::QueuedConnection);

    QQmlApplicationEngine engine;
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    engine.rootContext()->setContextProperty("translator", &translator);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;

    if (instance)
        instance->setForward([&](const QByteArray &token) {
            if (backend.isQuitting())
                return false; // the other one waits for the lock then
            comeForward(qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()), token);
            return true;
        });

    // The system asks, and won't wait: out as when the window is closed, but
    // without a question about unsaved changes.
    const EndSignals endSignals;
    QObject::connect(&endSignals, &EndSignals::asked, &backend, [&] {
        qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst())->hide();
        backend.quit();
    });

    backend.begin();
    if (demo)
        lookAt(qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()));

    return app.exec();
}
