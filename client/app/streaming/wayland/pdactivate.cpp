#include "pdactivate.h"

#include <SDL_syswm.h>
#include <algorithm>
#include <cstring>
#ifndef _WIN32
#include <unistd.h>
#endif

#ifdef HAS_WAYLAND
#include <wayland-client.h>
#include "xdg-activation-v1-client-protocol.h"

namespace {
struct Bind {
    xdg_activation_v1* activation = nullptr;
};

void onGlobal(void* data, wl_registry* registry, uint32_t name, const char* interface, uint32_t version)
{
    auto* b = static_cast<Bind*>(data);
    if (!b->activation && std::strcmp(interface, xdg_activation_v1_interface.name) == 0)
        b->activation = static_cast<xdg_activation_v1*>(wl_registry_bind(registry, name, &xdg_activation_v1_interface, 1));
    (void)version;
}
void onGlobalRemove(void*, wl_registry*, uint32_t) {}
const wl_registry_listener k_Listener = { onGlobal, onGlobalRemove };

struct TokenResult {
    std::string token;
    bool done = false;
};
void onTokenDone(void* data, xdg_activation_token_v1*, const char* token)
{
    auto* r = static_cast<TokenResult*>(data);
    r->token = token != nullptr ? token : "";
    r->done = true;
}
const xdg_activation_token_v1_listener k_TokenListener = { onTokenDone };

// The serial of this window's latest click, touch or key press. KWin lets a token bring
// another window forward only when it carries the serial of the user's latest interaction
// (an older or missing one only makes that window ask for attention); SDL keeps its serials
// to itself, so the session watches its own input on a queue of its own.
struct Watcher {
    wl_display* display = nullptr;
    wl_event_queue* queue = nullptr;
    wl_display* wrapped = nullptr;
    wl_registry* registry = nullptr;
    wl_seat* seat = nullptr;
    wl_pointer* pointer = nullptr;
    wl_keyboard* keyboard = nullptr;
    wl_touch* touch = nullptr;
    uint32_t serial = 0;
    bool hasSerial = false;
};
Watcher g_Watcher;

void noteSerial(uint32_t serial) { g_Watcher.serial = serial; g_Watcher.hasSerial = true; }

void ptrEnter(void*, wl_pointer*, uint32_t, wl_surface*, wl_fixed_t, wl_fixed_t) {}
void ptrLeave(void*, wl_pointer*, uint32_t, wl_surface*) {}
void ptrMotion(void*, wl_pointer*, uint32_t, wl_fixed_t, wl_fixed_t) {}
void ptrButton(void*, wl_pointer*, uint32_t serial, uint32_t, uint32_t, uint32_t) { noteSerial(serial); }
void ptrAxis(void*, wl_pointer*, uint32_t, uint32_t, wl_fixed_t) {}
void ptrFrame(void*, wl_pointer*) {}
void ptrAxisSource(void*, wl_pointer*, uint32_t) {}
void ptrAxisStop(void*, wl_pointer*, uint32_t, uint32_t) {}
void ptrAxisDiscrete(void*, wl_pointer*, uint32_t, int32_t) {}
void ptrAxisValue120(void*, wl_pointer*, uint32_t, int32_t) {}
void ptrAxisRelativeDirection(void*, wl_pointer*, uint32_t, uint32_t) {}
const wl_pointer_listener k_Pointer = { ptrEnter, ptrLeave, ptrMotion, ptrButton, ptrAxis,
                                        ptrFrame, ptrAxisSource, ptrAxisStop, ptrAxisDiscrete,
                                        ptrAxisValue120, ptrAxisRelativeDirection };

void kbKeymap(void*, wl_keyboard*, uint32_t, int32_t fd, uint32_t) { close(fd); }
void kbEnter(void*, wl_keyboard*, uint32_t, wl_surface*, wl_array*) {}
void kbLeave(void*, wl_keyboard*, uint32_t, wl_surface*) {}
void kbKey(void*, wl_keyboard*, uint32_t serial, uint32_t, uint32_t, uint32_t) { noteSerial(serial); }
void kbModifiers(void*, wl_keyboard*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) {}
void kbRepeat(void*, wl_keyboard*, int32_t, int32_t) {}
const wl_keyboard_listener k_Keyboard = { kbKeymap, kbEnter, kbLeave, kbKey, kbModifiers, kbRepeat };

void tDown(void*, wl_touch*, uint32_t serial, uint32_t, wl_surface*, int32_t, wl_fixed_t, wl_fixed_t) { noteSerial(serial); }
void tUp(void*, wl_touch*, uint32_t serial, uint32_t, int32_t) { noteSerial(serial); }
void tMotion(void*, wl_touch*, uint32_t, int32_t, wl_fixed_t, wl_fixed_t) {}
void tFrame(void*, wl_touch*) {}
void tCancel(void*, wl_touch*) {}
const wl_touch_listener k_Touch = { tDown, tUp, tMotion, tFrame, tCancel, nullptr, nullptr };

void seatCaps(void*, wl_seat* seat, uint32_t caps)
{
    if ((caps & WL_SEAT_CAPABILITY_POINTER) && !g_Watcher.pointer) {
        g_Watcher.pointer = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(g_Watcher.pointer, &k_Pointer, nullptr);
    }
    if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !g_Watcher.keyboard) {
        g_Watcher.keyboard = wl_seat_get_keyboard(seat);
        wl_keyboard_add_listener(g_Watcher.keyboard, &k_Keyboard, nullptr);
    }
    if ((caps & WL_SEAT_CAPABILITY_TOUCH) && !g_Watcher.touch) {
        g_Watcher.touch = wl_seat_get_touch(seat);
        wl_touch_add_listener(g_Watcher.touch, &k_Touch, nullptr);
    }
}
void seatName(void*, wl_seat*, const char*) {}
const wl_seat_listener k_Seat = { seatCaps, seatName };

void watchGlobal(void*, wl_registry* registry, uint32_t name, const char* interface, uint32_t version)
{
    if (!g_Watcher.seat && std::strcmp(interface, wl_seat_interface.name) == 0) {
        g_Watcher.seat = static_cast<wl_seat*>(wl_registry_bind(registry, name, &wl_seat_interface, std::min(version, 5u)));
        wl_seat_add_listener(g_Watcher.seat, &k_Seat, nullptr);
    }
}
const wl_registry_listener k_WatchListener = { watchGlobal, onGlobalRemove };
}
#endif

void PdActivate::watchInput(SDL_Window* window)
{
#ifdef HAS_WAYLAND
    if (g_Watcher.display != nullptr || window == nullptr)
        return;
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (!SDL_GetWindowWMInfo(window, &info) || info.subsystem != SDL_SYSWM_WAYLAND || info.info.wl.display == nullptr)
        return;
    g_Watcher.display = info.info.wl.display;
    g_Watcher.queue = wl_display_create_queue(g_Watcher.display);
    g_Watcher.wrapped = static_cast<wl_display*>(wl_proxy_create_wrapper(g_Watcher.display));
    wl_proxy_set_queue(reinterpret_cast<wl_proxy*>(g_Watcher.wrapped), g_Watcher.queue);
    g_Watcher.registry = wl_display_get_registry(g_Watcher.wrapped);
    wl_registry_add_listener(g_Watcher.registry, &k_WatchListener, nullptr);
    wl_display_roundtrip_queue(g_Watcher.display, g_Watcher.queue);   // the seat
    wl_display_roundtrip_queue(g_Watcher.display, g_Watcher.queue);   // its capabilities
#else
    (void)window;
#endif
}

void PdActivate::pumpInput()
{
#ifdef HAS_WAYLAND
    if (g_Watcher.display != nullptr)
        wl_display_dispatch_queue_pending(g_Watcher.display, g_Watcher.queue);
#endif
}

void PdActivate::stopWatching()
{
#ifdef HAS_WAYLAND
    if (g_Watcher.display == nullptr)
        return;
    if (g_Watcher.pointer) wl_pointer_release(g_Watcher.pointer);
    if (g_Watcher.keyboard) wl_keyboard_release(g_Watcher.keyboard);
    if (g_Watcher.touch) wl_touch_release(g_Watcher.touch);
    if (g_Watcher.seat) wl_seat_release(g_Watcher.seat);
    wl_registry_destroy(g_Watcher.registry);
    wl_display_flush(g_Watcher.display);
    wl_proxy_wrapper_destroy(g_Watcher.wrapped);
    wl_event_queue_destroy(g_Watcher.queue);
    g_Watcher = Watcher();
#endif
}

std::string PdActivate::requestTokenFor(SDL_Window* window)
{
#ifdef HAS_WAYLAND
    if (window == nullptr)
        return {};
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (!SDL_GetWindowWMInfo(window, &info) || info.subsystem != SDL_SYSWM_WAYLAND)
        return {};
    wl_display* display = info.info.wl.display;
    wl_surface* surface = info.info.wl.surface;
    if (display == nullptr || surface == nullptr)
        return {};

    // Our own queue on SDL's connection, so nothing of SDL's is dispatched here.
    wl_event_queue* queue = wl_display_create_queue(display);
    auto* wrapped = static_cast<wl_display*>(wl_proxy_create_wrapper(display));
    wl_proxy_set_queue(reinterpret_cast<wl_proxy*>(wrapped), queue);
    wl_registry* registry = wl_display_get_registry(wrapped);
    Bind bind;
    wl_registry_add_listener(registry, &k_Listener, &bind);
    wl_display_roundtrip_queue(display, queue);

    TokenResult result;
    if (bind.activation) {
        xdg_activation_token_v1* request = xdg_activation_v1_get_activation_token(bind.activation);
        xdg_activation_token_v1_add_listener(request, &k_TokenListener, &result);
        xdg_activation_token_v1_set_surface(request, surface);
        xdg_activation_token_v1_set_app_id(request, "local.phasedesk.PhaseDesk");
        // The click or key press that asked for this (see Watcher): without it KWin only
        // lets the other window ask for attention.
        pumpInput();
        if (g_Watcher.seat != nullptr && g_Watcher.hasSerial)
            xdg_activation_token_v1_set_serial(request, g_Watcher.serial, g_Watcher.seat);
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "Activation token requested %s an input serial",
                    g_Watcher.hasSerial ? "with" : "without");
        xdg_activation_token_v1_commit(request);
        for (int i = 0; i < 5 && !result.done; ++i) {
            if (wl_display_roundtrip_queue(display, queue) < 0) break;
        }
        xdg_activation_token_v1_destroy(request);
        xdg_activation_v1_destroy(bind.activation);
    }
    wl_registry_destroy(registry);
    wl_proxy_wrapper_destroy(wrapped);
    wl_event_queue_destroy(queue);
    return result.token;
#else
    (void)window;
    return {};
#endif
}

bool PdActivate::activateSdlWindow(SDL_Window* window, const char* token)
{
#ifdef HAS_WAYLAND
    if (window == nullptr || token == nullptr || *token == '\0')
        return false;
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (!SDL_GetWindowWMInfo(window, &info) || info.subsystem != SDL_SYSWM_WAYLAND)
        return false;
    wl_display* display = info.info.wl.display;
    wl_surface* surface = info.info.wl.surface;
    if (display == nullptr || surface == nullptr)
        return false;

    // Our own queue on SDL's connection, so nothing of SDL's is dispatched here.
    wl_event_queue* queue = wl_display_create_queue(display);
    auto* wrapped = static_cast<wl_display*>(wl_proxy_create_wrapper(display));
    wl_proxy_set_queue(reinterpret_cast<wl_proxy*>(wrapped), queue);
    wl_registry* registry = wl_display_get_registry(wrapped);
    Bind bind;
    wl_registry_add_listener(registry, &k_Listener, &bind);
    wl_display_roundtrip_queue(display, queue);

    bool ok = false;
    if (bind.activation) {
        xdg_activation_v1_activate(bind.activation, token, surface);
        wl_display_flush(display);
        xdg_activation_v1_destroy(bind.activation);
        ok = true;
    }
    wl_registry_destroy(registry);
    wl_proxy_wrapper_destroy(wrapped);
    wl_event_queue_destroy(queue);
    return ok;
#else
    (void)window; (void)token;
    return false;
#endif
}
