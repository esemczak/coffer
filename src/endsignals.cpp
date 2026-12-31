#include "endsignals.h"

#include <cerrno>
#include <csignal>

#include <fcntl.h>
#include <unistd.h>

namespace {

int pipeEnds[2] = {-1, -1};
pid_t owner = 0;
volatile sig_atomic_t came = 0;

// It may interrupt anything, so only async-signal-safe calls. A child between
// fork and exec has this handler too, but nothing to end but itself.
void handle(int number) {
    const int before = errno;
    if (getpid() != owner || came) {
        signal(number, SIG_DFL);
        raise(number); // takes effect once this returns
    } else {
        came = 1;
        // Full or gone, there is nobody to tell: then the next one ends it.
        [[maybe_unused]] const auto written = write(pipeEnds[1], "", 1);
    }
    errno = before;
}

} // namespace

EndSignals::EndSignals(QObject *parent) : QObject(parent) {
    if (pipe2(pipeEnds, O_CLOEXEC | O_NONBLOCK) != 0)
        return; // they end the program as they always did
    owner = getpid();
    connect(&m_notifier, &QSocketNotifier::activated, this, [this] {
        m_notifier.setEnabled(false);
        emit asked();
    });
    m_notifier.setSocket(pipeEnds[0]);
    m_notifier.setEnabled(true);
    for (const int number : {SIGTERM, SIGHUP, SIGINT}) {
        struct sigaction action = {}, now = {};
        if (sigaction(number, nullptr, &now) == 0 && now.sa_handler == SIG_IGN)
            continue;
        action.sa_handler = handle;
        action.sa_flags = SA_RESTART;
        sigemptyset(&action.sa_mask);
        sigaction(number, &action, nullptr);
    }
}
