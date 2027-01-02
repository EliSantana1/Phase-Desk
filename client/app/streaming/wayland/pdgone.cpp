#include "pdgone.h"

#include <QtGlobal>

#if defined(HAS_WAYLAND) && defined(Q_OS_UNIX)
#include <cerrno>
#include <cstdlib>
#include <poll.h>
#include <thread>
#include <unistd.h>

#include <wayland-client.h>

// Straight to the log: by now the process may be on its way out, with SDL already unloaded
// (its log function then was a call to nowhere: a crash report at every such end).
template <size_t N> static void say(const char (&text)[N])
{
    if (write(STDERR_FILENO, text, N - 1) < 0) return;
}

void PdGone::watch(int secondsForANormalEnd)
{
    wl_display* display = wl_display_connect(nullptr);
    if (display == nullptr) return;

    std::thread([display, secondsForANormalEnd]() {
        // Nothing is ever asked for on this connection, so the only thing that can happen to
        // it is its end (a compositor may still ask whether we are alive: that is answered).
        for (;;) {
            while (wl_display_prepare_read(display) != 0) {
                if (wl_display_dispatch_pending(display) < 0) break;
            }
            if (wl_display_get_error(display) != 0) break;
            wl_display_flush(display);
            pollfd p = { wl_display_get_fd(display), POLLIN, 0 };
            int r = poll(&p, 1, -1);
            if (r < 0 && errno != EINTR) {
                wl_display_cancel_read(display);
                break;
            }
            if (r <= 0) {
                wl_display_cancel_read(display);
                continue;
            }
            if (wl_display_read_events(display) < 0 || wl_display_dispatch_pending(display) < 0) break;
        }

        say("The desktop this window was on is gone\n");
        sleep(secondsForANormalEnd);
        say("The session did not end by itself: ending the process\n");
        _Exit(1);
    }).detach();
}

#else

void PdGone::watch(int) {}

#endif
