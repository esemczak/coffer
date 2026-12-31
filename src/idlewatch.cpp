#include "idlewatch.h"

#include <QEvent>
#include <QGuiApplication>

#include <cstring>

#include "ext-idle-notify-v1-client-protocol.h"

IdleWatch *IdleWatch::create(QObject *parent) {
    if (auto *wayland = qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>())
        if (auto *watch = WaylandIdle::create(wayland->display(), wayland->seat(), parent))
            return watch;
    return new WindowIdle(parent);
}

WaylandIdle *WaylandIdle::create(wl_display *display, wl_seat *seat, QObject *parent) {
    if (!display || !seat)
        return nullptr;

    // One round trip on a queue of its own, so Qt's events stay out of it.
    static const wl_registry_listener listener{
        [](void *found, wl_registry *registry, uint32_t name, const char *interface, uint32_t version) {
            auto **notifier = static_cast<ext_idle_notifier_v1 **>(found);
            if (!*notifier && std::strcmp(interface, ext_idle_notifier_v1_interface.name) == 0)
                *notifier = static_cast<ext_idle_notifier_v1 *>(
                    wl_registry_bind(registry, name, &ext_idle_notifier_v1_interface, qMin(version, 2u)));
        },
        [](void *, wl_registry *, uint32_t) {},
    };
    ext_idle_notifier_v1 *notifier = nullptr;
    wl_event_queue *queue = wl_display_create_queue(display);
    auto *wrapper = static_cast<wl_display *>(wl_proxy_create_wrapper(display));
    wl_proxy_set_queue(reinterpret_cast<wl_proxy *>(wrapper), queue);
    wl_registry *registry = wl_display_get_registry(wrapper);
    wl_proxy_wrapper_destroy(wrapper);
    wl_registry_add_listener(registry, &listener, &notifier);
    wl_display_roundtrip_queue(display, queue);
    wl_registry_destroy(registry);
    // From here on its events come with Qt's own.
    if (notifier)
        wl_proxy_set_queue(reinterpret_cast<wl_proxy *>(notifier), nullptr);
    wl_event_queue_destroy(queue);
    return notifier ? new WaylandIdle(display, seat, notifier, parent) : nullptr;
}

WaylandIdle::WaylandIdle(wl_display *display, wl_seat *seat, ext_idle_notifier_v1 *notifier, QObject *parent)
    : IdleWatch(parent), m_display(display), m_seat(seat), m_notifier(notifier) {}

WaylandIdle::~WaylandIdle() {
    watch(0);
    ext_idle_notifier_v1_destroy(m_notifier);
    wl_display_flush(m_display);
}

void WaylandIdle::watch(int ms) {
    if (m_notification)
        ext_idle_notification_v1_destroy(m_notification);
    m_notification = nullptr;
    if (ms > 0) {
        static const ext_idle_notification_v1_listener listener{
            [](void *self, ext_idle_notification_v1 *) { emit static_cast<WaylandIdle *>(self)->idle(); },
            [](void *, ext_idle_notification_v1 *) {},
        };
        // The rule is that nobody uses the computer. The newer request goes by
        // input alone; the older one never fires while a video keeps the
        // screen on, for instance.
        const bool byInput = ext_idle_notifier_v1_get_version(m_notifier)
                             >= EXT_IDLE_NOTIFIER_V1_GET_INPUT_IDLE_NOTIFICATION_SINCE_VERSION;
        m_notification = byInput ? ext_idle_notifier_v1_get_input_idle_notification(m_notifier, uint32_t(ms), m_seat)
                                 : ext_idle_notifier_v1_get_idle_notification(m_notifier, uint32_t(ms), m_seat);
        ext_idle_notification_v1_add_listener(m_notification, &listener, this);
    }
    wl_display_flush(m_display);
}

WindowIdle::WindowIdle(QObject *parent) : IdleWatch(parent) {
    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, &IdleWatch::idle);
}

void WindowIdle::watch(int ms) {
    qApp->removeEventFilter(this);
    m_timer.stop();
    if (ms > 0) {
        m_timer.start(ms);
        qApp->installEventFilter(this);
    }
}

bool WindowIdle::eventFilter(QObject *, QEvent *event) {
    switch (event->type()) {
    case QEvent::KeyPress:
    case QEvent::MouseButtonPress:
    case QEvent::MouseMove:
    case QEvent::Wheel:
    case QEvent::TouchBegin:
    case QEvent::TouchUpdate:
    case QEvent::TabletPress:
    case QEvent::TabletMove:
        m_timer.start();
        break;
    default:
        break;
    }
    return false;
}
