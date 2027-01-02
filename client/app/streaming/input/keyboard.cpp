#include "streaming/session.h"
#include "settings/shortcutmanager.h"
#include "streaming/sessionmenu.h"

#include <Limelight.h>
#include "SDL_compat.h"

#include <string.h>
#include <utility>

#define VK_0 0x30
#define VK_A 0x41

// These are real Windows VK_* codes
#ifndef VK_F1
#define VK_F1 0x70
#define VK_F13 0x7C
#define VK_NUMPAD0 0x60
#endif

#define MAKE_KEYPRESS_STATE(code, modifiers, flags) \
    ((uint32_t)(uint16_t)(code) | \
    ((uint32_t)(uint8_t)((modifiers) & MODIFIER_EXTENDED) << 16) | \
    ((uint32_t)(uint8_t)(flags) << 24))

#define GET_KEYPRESS_CODE(x) ((short)((x) & 0xFFFF))
#define GET_KEYPRESS_EXTENDED_MODIFIER(x) ((char)(((x) >> 16) & 0xFF))
#define GET_KEYPRESS_FLAGS(x) ((char)(((x) >> 24) & 0xFF))

void SdlInputHandler::performSpecialKeyCombo(KeyCombo combo)
{
    switch (combo) {
    case KeyComboQuit:
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Detected quit key combo");

        // Ends the stream and closes the app on the host
        Session::get()->requestEnd(true);
        break;

    case KeyComboPause:
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Detected pause key combo");

        // Ends the stream and leaves the app running on the host, to be resumed
        Session::get()->requestEnd(false);
        break;

    case KeyComboUngrabInput:
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Detected mouse capture toggle combo");

        // Stop handling future input
        setCaptureActive(!isCaptureActive());

        // Force raise all keys to ensure they aren't stuck,
        // since we won't get their key up events.
        raiseAllKeys();
        break;

    case KeyComboToggleFullScreen:
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Detected full-screen toggle combo");
        Session::s_ActiveSession->toggleFullscreen();

        // Force raise all keys just be safe across this full-screen/windowed
        // transition just in case key events get lost.
        raiseAllKeys();
        break;

    case KeyComboToggleStatsOverlay:
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Detected stats toggle combo");

        // Show or hide the stats overlay (what it shows is chosen in Settings > Overlay)
        Session::get()->togglePerfOverlay();
        break;

    case KeyComboToggleMouseMode:
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Detected mouse mode toggle combo");

        // Uncapture input
        setCaptureActive(false);

        // Toggle mouse mode. A chosen mode is kept by the session's settings, so a reconnect,
        // Settings and the next session have it; while automatic capture is in control the
        // switch only lasts until the app takes or gives back the pointer.
        if (toggleMouseModeByUser()) {
            const bool on = m_AbsoluteMouseMode;
            if (Session::get() != nullptr) Session::get()->m_Preferences->absoluteMouseMode = on;
            SessionMenu::saveGlobal([on](StreamingPreferences* g) { g->absoluteMouseMode = on; });
        }

        // Recapture input
        setCaptureActive(true);
        break;

    case KeyComboToggleCursorHide:
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Detected show mouse combo");

        if (!SDL_GetRelativeMouseMode()) {
            m_MouseCursorCapturedVisibilityState = !m_MouseCursorCapturedVisibilityState;
            if (isCaptureActive() && (!m_AbsoluteMouseMode || m_MouseWasInVideoRegion)) {
                SDL_ShowCursor(m_MouseCursorCapturedVisibilityState);
            }
            // Kept, as from the session menu.
            const bool on = m_MouseCursorCapturedVisibilityState == SDL_ENABLE;
            if (Session::get() != nullptr) Session::get()->m_Preferences->showLocalCursor = on;
            SessionMenu::saveGlobal([on](StreamingPreferences* g) { g->showLocalCursor = on; });
        }
        else {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                        "Cursor can only be shown in remote desktop mouse mode");
        }
        break;

    case KeyComboToggleMinimize:
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Detected minimize combo");
        SDL_MinimizeWindow(m_Window);
        break;

    case KeyComboPasteText:
    {
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Detected type clipboard text combo");

        // Force raise all keys to ensure that none of them interfere
        // with the text we're going to type.
        raiseAllKeys();

        char* text;
        if (SDL_HasClipboardText() && (text = SDL_GetClipboardText()) != nullptr) {
            // Sending both CR and LF will lead to two newlines in the destination for
            // each newline in the source, so we fix up any CRLFs into just a single LF.
            char* read = text;
            char* write = text;
            while (*read != '\0') {
                if (*read == '\r' && *(read + 1) == '\n') {
                    read++;
                }
                *write++ = *read++;
            }
            *write = '\0';

            // Send this text to the PC
            LiSendUtf8TextEvent(text, (unsigned int)(write - text));

            // SDL_GetClipboardText() allocates, so we must free
            SDL_free((void*)text);
        }
        else {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                        "No text in clipboard to paste!");
        }
        break;
    }

    case KeyComboTogglePointerRegionLock:
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Detected pointer region lock toggle combo");
        m_PointerRegionLockActive = !m_PointerRegionLockActive;

        // Remember that the user changed this manually, so we don't mess with it anymore
        // during windowed <-> full-screen transitions. Kept as the setting, as from the menu.
        m_PointerRegionLockToggledByUser = true;
        m_SessionMenu->pointerLockChanged(m_PointerRegionLockActive ? StreamingPreferences::PLM_ALWAYS
                                                                    : StreamingPreferences::PLM_NEVER);

        // Apply the new region lock
        updatePointerRegionLock();
        break;

    case KeyComboStreamSettings:
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Detected stream settings combo");
        // 8.7: the session menu; the same keys close it again.
        if (m_SessionMenu->isOpen()) m_SessionMenu->close();
        else m_SessionMenu->open();
        break;

    default:
        Q_UNREACHABLE();
    }
}

// The shortcut a key press means, or -1. Exact modifiers first; then, for shortcuts without
// Meta, the same with Meta also held: a Meta that only reads as held (its release went to
// another window, or the desktop kept it) must not make every shortcut miss and send the keys
// to the host instead. The key printed on the keyboard first, then its position (non-latin
// layouts), so one shortcut's key can't collide with another's position.
int SdlInputHandler::matchSpecialKeyCombo(const SDL_KeyboardEvent* event, int heldMods) const
{
    for (int relaxed = 0; relaxed < 2; relaxed++) {
        const int mods = relaxed ? (heldMods & ~ShortcutManager::SMOD_GUI) : heldMods;
        if (relaxed && mods == heldMods) {
            break;      // no Meta held: nothing more to try
        }
        for (int byScancode = 0; byScancode < 2; byScancode++) {
            for (int i = 0; i < KeyComboMax; i++) {
                const auto& c = m_SpecialKeyCombos[i];
                if (!c.enabled || c.modifiers != mods || (relaxed && (c.modifiers & ShortcutManager::SMOD_GUI))) {
                    continue;
                }
                if (byScancode ? event->keysym.scancode == c.scanCode : event->keysym.sym == c.keyCode) {
                    return i;
                }
            }
        }
    }
    return -1;
}

void SdlInputHandler::handleKeyEvent(SDL_KeyboardEvent* event)
{
    short keyCode;
    char modifiers;
    char flags;
    bool shouldNotConvertToScanCodeOnServer = false;

    // The session menu: while open, it has the keyboard and nothing reaches the host. The
    // shortcut that opened it closes it (below, through the combos).
    if (m_SessionMenu->isOpen()) {
        if (event->state == SDL_PRESSED) {
            switch (event->keysym.sym) {
            case SDLK_UP:        m_SessionMenu->navUp();    return;
            case SDLK_DOWN:      m_SessionMenu->navDown();  return;
            case SDLK_LEFT:      m_SessionMenu->navLeft();  return;
            case SDLK_RIGHT:     m_SessionMenu->navRight(); return;
            case SDLK_RETURN:
            case SDLK_KP_ENTER:
            case SDLK_SPACE:     if (!event->repeat) m_SessionMenu->activate(); return;
            case SDLK_ESCAPE:
            case SDLK_BACKSPACE: if (!event->repeat) m_SessionMenu->back(); return;
            default: break;
            }
        }
        if (event->state != SDL_PRESSED || event->repeat) {
            return;
        }
        // The menu's own shortcut closes it; the ones that end or leave the session do that here too.
        int heldMods = 0;
        if (event->keysym.mod & KMOD_CTRL)  heldMods |= ShortcutManager::SMOD_CTRL;
        if (event->keysym.mod & KMOD_ALT)   heldMods |= ShortcutManager::SMOD_ALT;
        if (event->keysym.mod & KMOD_SHIFT) heldMods |= ShortcutManager::SMOD_SHIFT;
        if (event->keysym.mod & KMOD_GUI)   heldMods |= ShortcutManager::SMOD_GUI;
        const int match = matchSpecialKeyCombo(event, heldMods);
        if (match >= 0) {
            const KeyCombo combo = m_SpecialKeyCombos[match].keyCombo;
            if (combo == KeyComboStreamSettings || combo == KeyComboQuit || combo == KeyComboPause) {
                m_SessionMenu->close();
            }
            if (combo == KeyComboQuit || combo == KeyComboPause) {
                performSpecialKeyCombo(combo);
            }
        }
        return;
    }

    if (event->repeat) {
        // Ignore repeat key down events
        SDL_assert(event->state == SDL_PRESSED);
        return;
    }

    // Check for our configurable special key combos. Each binding stores its own
    // modifier set (default Ctrl+Alt+Shift) so users can rebind to avoid
    // conflicts — e.g. nested streaming through a middle machine.
    if (event->state == SDL_PRESSED) {
        int heldMods = 0;
        if (event->keysym.mod & KMOD_CTRL)  heldMods |= ShortcutManager::SMOD_CTRL;
        if (event->keysym.mod & KMOD_ALT)   heldMods |= ShortcutManager::SMOD_ALT;
        if (event->keysym.mod & KMOD_SHIFT) heldMods |= ShortcutManager::SMOD_SHIFT;
        if (event->keysym.mod & KMOD_GUI)   heldMods |= ShortcutManager::SMOD_GUI;

        // Require at least one modifier so an unmodified keystroke is never
        // swallowed as a hotkey while typing on the host.
        if (heldMods != 0) {
            const int match = matchSpecialKeyCombo(event, heldMods);
            if (match >= 0) {
                performSpecialKeyCombo(m_SpecialKeyCombos[match].keyCombo);
                return;
            }

            // Ctrl+Alt+Shift with a key that is no shortcut: what arrived, so a shortcut that
            // seems to be ignored can be told apart (the key, or the modifiers as read).
            const int cas = ShortcutManager::SMOD_CTRL | ShortcutManager::SMOD_ALT | ShortcutManager::SMOD_SHIFT;
            const SDL_Scancode sc = event->keysym.scancode;
            const bool modifierKey = (sc >= SDL_SCANCODE_LCTRL && sc <= SDL_SCANCODE_RGUI);
            if ((heldMods & cas) == cas && !modifierKey) {
                SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                            "Key with Ctrl+Alt+Shift is no shortcut: key %s (scancode %d), modifiers 0x%x",
                            SDL_GetKeyName(event->keysym.sym), (int)sc, (unsigned)event->keysym.mod);
            }
        }
    }

    // Set modifier flags
    modifiers = 0;
    if (event->keysym.mod & KMOD_CTRL) {
        modifiers |= MODIFIER_CTRL;
    }
    if (event->keysym.mod & KMOD_ALT) {
        modifiers |= MODIFIER_ALT;
    }
    if (event->keysym.mod & KMOD_SHIFT) {
        modifiers |= MODIFIER_SHIFT;
    }
    if (event->keysym.mod & KMOD_GUI) {
        if (isSystemKeyCaptureActive()) {
            modifiers |= MODIFIER_META;
        }
    }

    // Set keycode. We explicitly use scancode here because GFE will try to correct
    // for AZERTY layouts on the host but it depends on receiving VK_ values matching
    // a QWERTY layout to work.
    if (event->keysym.scancode >= SDL_SCANCODE_1 && event->keysym.scancode <= SDL_SCANCODE_9) {
        // SDL defines SDL_SCANCODE_0 > SDL_SCANCODE_9, so we need to handle that manually
        keyCode = (event->keysym.scancode - SDL_SCANCODE_1) + VK_0 + 1;
    }
    else if (event->keysym.scancode >= SDL_SCANCODE_A && event->keysym.scancode <= SDL_SCANCODE_Z) {
        keyCode = (event->keysym.scancode - SDL_SCANCODE_A) + VK_A;
    }
    else if (event->keysym.scancode >= SDL_SCANCODE_F1 && event->keysym.scancode <= SDL_SCANCODE_F12) {
        keyCode = (event->keysym.scancode - SDL_SCANCODE_F1) + VK_F1;
    }
    else if (event->keysym.scancode >= SDL_SCANCODE_F13 && event->keysym.scancode <= SDL_SCANCODE_F24) {
        keyCode = (event->keysym.scancode - SDL_SCANCODE_F13) + VK_F13;
    }
    else if (event->keysym.scancode >= SDL_SCANCODE_KP_1 && event->keysym.scancode <= SDL_SCANCODE_KP_9) {
        // SDL defines SDL_SCANCODE_KP_0 > SDL_SCANCODE_KP_9, so we need to handle that manually
        keyCode = (event->keysym.scancode - SDL_SCANCODE_KP_1) + VK_NUMPAD0 + 1;
    }
    else {
        switch (event->keysym.scancode) {
            case SDL_SCANCODE_BACKSPACE:
                keyCode = 0x08;
                break;
            case SDL_SCANCODE_TAB:
                keyCode = 0x09;
                break;
            case SDL_SCANCODE_CLEAR:
                keyCode = 0x0C;
                break;
            case SDL_SCANCODE_KP_ENTER:
                modifiers |= MODIFIER_EXTENDED;
                Q_FALLTHROUGH();
            case SDL_SCANCODE_RETURN:
                keyCode = 0x0D;
                break;
            case SDL_SCANCODE_PAUSE:
                keyCode = 0x13;
                break;
            case SDL_SCANCODE_CAPSLOCK:
                keyCode = 0x14;
                break;
            case SDL_SCANCODE_ESCAPE:
                keyCode = 0x1B;
                break;
            case SDL_SCANCODE_SPACE:
                keyCode = 0x20;
                break;
            case SDL_SCANCODE_PAGEUP:
                keyCode = 0x21;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_PAGEDOWN:
                keyCode = 0x22;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_END:
                keyCode = 0x23;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_HOME:
                keyCode = 0x24;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_LEFT:
                keyCode = 0x25;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_UP:
                keyCode = 0x26;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_RIGHT:
                keyCode = 0x27;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_DOWN:
                keyCode = 0x28;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_SELECT:
                keyCode = 0x29;
                break;
            case SDL_SCANCODE_EXECUTE:
                keyCode = 0x2B;
                break;
            case SDL_SCANCODE_PRINTSCREEN:
                keyCode = 0x2C;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_INSERT:
                keyCode = 0x2D;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_DELETE:
                keyCode = 0x2E;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_HELP:
                keyCode = 0x2F;
                break;
            case SDL_SCANCODE_KP_0:
                // See comment above about why we only handle SDL_SCANCODE_KP_0 here
                keyCode = VK_NUMPAD0;
                break;
            case SDL_SCANCODE_0:
                // See comment above about why we only handle SDL_SCANCODE_0 here
                keyCode = VK_0;
                break;
            case SDL_SCANCODE_KP_MULTIPLY:
                keyCode = 0x6A;
                break;
            case SDL_SCANCODE_KP_PLUS:
                keyCode = 0x6B;
                break;
            case SDL_SCANCODE_KP_COMMA:
                keyCode = 0x6C;
                break;
            case SDL_SCANCODE_KP_MINUS:
                keyCode = 0x6D;
                break;
            case SDL_SCANCODE_KP_PERIOD:
                keyCode = 0x6E;
                break;
            case SDL_SCANCODE_KP_DIVIDE:
                keyCode = 0x6F;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_NUMLOCKCLEAR:
                keyCode = 0x90;
                break;
            case SDL_SCANCODE_SCROLLLOCK:
                keyCode = 0x91;
                break;
            case SDL_SCANCODE_LSHIFT:
                keyCode = 0xA0;
                break;
            case SDL_SCANCODE_RSHIFT:
                keyCode = 0xA1;
                break;
            case SDL_SCANCODE_LCTRL:
                keyCode = 0xA2;
                break;
            case SDL_SCANCODE_RCTRL:
                keyCode = 0xA3;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_LALT:
                keyCode = 0xA4;
                break;
            case SDL_SCANCODE_RALT:
                keyCode = 0xA5;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_LGUI:
                keyCode = 0x5B;
                modifiers |= MODIFIER_EXTENDED;
                if (!isSystemKeyCaptureActive() &&
                        (event->state == SDL_PRESSED ||
                         !m_KeysDown.contains(MAKE_KEYPRESS_STATE(keyCode | 0x8000, modifiers, 0)))) {
                    return;
                }
                break;
            case SDL_SCANCODE_RGUI:
                keyCode = 0x5C;
                modifiers |= MODIFIER_EXTENDED;
                if (!isSystemKeyCaptureActive() &&
                        (event->state == SDL_PRESSED ||
                         !m_KeysDown.contains(MAKE_KEYPRESS_STATE(keyCode | 0x8000, modifiers, 0)))) {
                    return;
                }
                break;
            case SDL_SCANCODE_APPLICATION:
                keyCode = 0x5D;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_AC_BACK:
                keyCode = 0xA6;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_AC_FORWARD:
                keyCode = 0xA7;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_AC_REFRESH:
                keyCode = 0xA8;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_AC_STOP:
                keyCode = 0xA9;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_AC_SEARCH:
                keyCode = 0xAA;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_AC_BOOKMARKS:
                keyCode = 0xAB;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_AC_HOME:
                keyCode = 0xAC;
                modifiers |= MODIFIER_EXTENDED;
                break;
            case SDL_SCANCODE_SEMICOLON:
                keyCode = 0xBA;
                break;
            case SDL_SCANCODE_EQUALS:
                keyCode = 0xBB;
                break;
            case SDL_SCANCODE_COMMA:
                keyCode = 0xBC;
                break;
            case SDL_SCANCODE_MINUS:
                keyCode = 0xBD;
                break;
            case SDL_SCANCODE_PERIOD:
                keyCode = 0xBE;
                break;
            case SDL_SCANCODE_SLASH:
                keyCode = 0xBF;
                break;
            case SDL_SCANCODE_GRAVE:
                keyCode = 0xC0;
                break;
            case SDL_SCANCODE_LEFTBRACKET:
                keyCode = 0xDB;
                break;
            case SDL_SCANCODE_INTERNATIONAL3:
                shouldNotConvertToScanCodeOnServer = true;
                Q_FALLTHROUGH();
            case SDL_SCANCODE_BACKSLASH:
                keyCode = 0xDC;
                break;
            case SDL_SCANCODE_RIGHTBRACKET:
                keyCode = 0xDD;
                break;
            case SDL_SCANCODE_APOSTROPHE:
                keyCode = 0xDE;
                break;
            case SDL_SCANCODE_INTERNATIONAL1:
                shouldNotConvertToScanCodeOnServer = true;
                Q_FALLTHROUGH();
            case SDL_SCANCODE_NONUSBACKSLASH:
                keyCode = 0xE2;
                break;
            case SDL_SCANCODE_LANG1:
                keyCode = 0x1C;
                break;
            case SDL_SCANCODE_LANG2:
                keyCode = 0x1D;
                break;
            default:
                SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                            "Unhandled button event: %d",
                             event->keysym.scancode);
                return;
        }
    }

    keyCode |= 0x8000;
    flags = shouldNotConvertToScanCodeOnServer ? SS_KBE_FLAG_NON_NORMALIZED : 0;

    // Track the key state so we always know which keys are down
    if (event->state == SDL_PRESSED) {
        m_KeysDown.insert(MAKE_KEYPRESS_STATE(keyCode, modifiers, flags));
    }
    else {
        m_KeysDown.remove(MAKE_KEYPRESS_STATE(keyCode, modifiers, flags));
    }

    LiSendKeyboardEvent2(keyCode,
                         event->state == SDL_PRESSED ?
                             KEY_ACTION_DOWN : KEY_ACTION_UP,
                         modifiers,
                         flags);
}

void SdlInputHandler::raiseAllKeys()
{
    if (m_KeysDown.isEmpty()) {
        return;
    }

    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "Raising %d keys",
                (int)m_KeysDown.count());

    for (auto keyDown : std::as_const(m_KeysDown)) {
        LiSendKeyboardEvent2(GET_KEYPRESS_CODE(keyDown),
                             KEY_ACTION_UP,
                             GET_KEYPRESS_EXTENDED_MODIFIER(keyDown),
                             GET_KEYPRESS_FLAGS(keyDown));
    }

    m_KeysDown.clear();
}
