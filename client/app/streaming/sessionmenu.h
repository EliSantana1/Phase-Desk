#pragma once

#include <QList>
#include <functional>
#include <QPoint>
#include <QSize>
#include <QStringList>
#include <QVector>

#include "SDL_compat.h"
#include "streaming/video/overlaymanager.h"

class SdlInputHandler;
class StreamingPreferences;

/**
 * The session button and the session menu (8.7). The button is the app icon over the session.
 * By default it shows only under the pointer (or a finger); each time the picture comes up
 * (connect, and every reconnect) it fades in and out, so its place is known. It can be off:
 * the shortcut and the controller combination still open the menu. Dragged, it moves, and that becomes its place;
 * clicked or tapped, it opens the menu. The menu also opens with Ctrl+Alt+Shift+O and the
 * controller combination.
 *
 * The menu gathers what someone at the session may need without leaving it: keys this computer
 * would otherwise keep (Ctrl+Alt+Del, lock and Alt+F4 ask first), input, the view, the overlays' own settings (applied at once), the stream's
 * settings (applied in one reconnect when the menu closes), the session (reconnect,
 * disconnect, quit, which asks) and the connection's details.
 *
 * Every setting changed here is kept: in this computer's connection profile when one is on
 * (or this app's own settings, when it has some), else in the app's settings — so new
 * sessions start with it, and Settings shows it.
 *
 * ⚠️ Everything here runs on the session's SDL thread, from SdlInputHandler, which hands every
 * pointer, key, touch and controller event to this first: while the menu is open, or the
 * pointer is on the button, nothing of it reaches the host.
 */
class SessionMenu
{
public:
    SessionMenu(StreamingPreferences* prefs, SdlInputHandler* input);

    bool isOpen() const { return m_Open; }
    // fromKeys: opened from the keyboard or a controller, so the selection shows at once.
    void open(bool fromKeys = true);
    // Closes, and applies the stream settings changed while it was open (one reconnect).
    void close();

    // The button, as its settings say.
    void showButton();
    // From the session loop: the first-connect fade, and a redraw when the picture's size or
    // the statistics bar changes.
    void tick();
    // The button's fade is running (or due): the session loop wakes every frame for it.
    bool animating() const;

    // The window went in or out of full screen (this menu, the shortcut): kept as the setting.
    void windowModeChanged(bool fullScreen);
    // The pointer lock changed by its shortcut (StreamingPreferences::PointerLockMode): kept.
    void pointerLockChanged(int mode);
    // A setting changed during the session (a shortcut, this menu), kept in the app's own
    // settings so the next session and Settings have it.
    static void saveGlobal(const std::function<void(StreamingPreferences*)>& change);

    // Navigation: keyboard and controller, while the menu is open.
    void navUp();
    void navDown();
    void navLeft();
    void navRight();
    void activate();
    void back();
    void scroll(int steps);

    // Pointer and touch, in window coordinates (SDL's) / fractions of the window. True when the
    // event was the menu's, the button's or Alt+Tab's and must not reach the host.
    bool pointerMotion(int x, int y);
    bool pointerButton(int x, int y, bool down);
    bool touch(float nx, float ny, bool down, bool motion);

private:
    enum ItemId {
        I_KEY_CAD = 1, I_KEY_LOCK, I_KEY_WIN, I_KEY_ALTTAB, I_KEY_ALTF4, I_KEY_PRTSC, I_KEY_TYPECLIP,
        I_IN_MOUSEMODE, I_IN_POINTERLOCK, I_IN_CURSOR, I_IN_SYSKEYS, I_IN_PADMOUSE,
        I_VIEW_FULLSCREEN, I_VIEW_TEXTSIZE,
        I_OV_STATS, I_OV_STATSPOS, I_OV_STATSSIZE, I_OV_STATSTRANS,
        I_OV_BTNSHOW, I_OV_BTNSIZE, I_OV_BTNTRANS, I_OV_BTNRESET,
        I_ST_BITRATE, I_ST_FPS, I_ST_RES, I_ST_CODEC, I_ST_HDR, I_ST_PACING,
        I_S_RECONNECT, I_S_DISCONNECT, I_S_QUIT,
        I_INFO, I_COPY,
        I_RM_OPEN, I_RM_END, I_RM_MAIN,
        I_KEY_TASKVIEW,     // appended: shown after Switch windows
        I_ST_HOSTSCALE,     // appended: shown in Stream, for a virtual display
        I_IN_AUTOCAPTURE,   // appended: shown in Input, after the cursor switch
        I_SHORTCUTS,        // appended: shows or hides the keyboard shortcut list
        I_S_STOPHOST,       // appended: ends the stream and stops Phase Desk Host
    };
    enum Confirm { C_NONE, C_CAD, C_LOCK, C_ALTF4, C_QUIT, C_BTNOFF, C_STOPHOST };

    // Model
    Overlay::OverlayMenu buildModel() const;
    QVector<int> selectableColumn(int column) const;
    void render(bool ensureFocus = false);
    void runItem(int id);
    void runConfirmed(int button);
    void openChoice(int id);
    void pickOption(int index);
    QStringList optionsFor(int id, int* current) const;
    void refreshBitrates();
    int  streamChangeCount() const;
    bool pacingLocked() const;
    QString connectionDetails() const;

    // Keeping what was changed
    void saveStream();
    QString targetName() const;

    // Keys
    void sendChord(const QVector<short>& vks);
    void applyPointerLock(int mode);

    // Pointer helpers
    QPoint toViewport(int x, int y) const;
    bool overButton(const QPoint& vp) const;
    const Overlay::OverlayMenuHit* hitAt(const QPoint& vp, QVector<Overlay::OverlayMenuHit>& hits) const;
    void setButtonHover(bool hover);
    void moveButtonTo(const QPoint& pointer);
    bool press(const QPoint& viewportPoint, bool down);

    StreamingPreferences* m_Prefs;      // the app's own (global) settings
    SdlInputHandler* m_Input;
    bool m_Open = false;
    bool m_ShowFocus = true;
    int m_Column = 0;
    int m_Focus = -1;
    int m_Hover = -1;
    int m_Choice = -1;
    bool m_ShowShortcuts = false;  // the keyboard shortcut list is open
    int m_ChoiceFocus = -1;
    int m_ChoiceHover = -1;
    Confirm m_Confirm = C_NONE;
    int m_ConfirmFocus = -1;
    int m_ConfirmHover = -1;

    // The stream settings as they will be after close (seeded at open from what runs).
    QList<QSize> m_ResValues;
    QList<int> m_FpsValues;
    QList<int> m_BitrateValues;  // kbps
    QList<int> m_CodecValues;    // VideoCodecConfig
    int m_W = 0, m_H = 0, m_Fps = 0, m_Kbps = 0, m_Codec = 0, m_Pacing = 0;
    bool m_Hdr = false;
    int m_BaseW = 0, m_BaseH = 0, m_BaseFps = 0, m_BaseKbps = 0, m_BaseCodec = 0, m_BasePacing = 0;
    // Host scaling (StreamingPreferences::hostScale) and the values it can take, in menu order.
    int m_HostScale = 0, m_BaseHostScale = 0;
    QVector<int> m_HostScaleValues;
    bool m_BaseHdr = false;

    // The pointer as it was before the menu opened, given back when it closes.
    bool m_HadCapture = false;
    int m_CursorBefore = SDL_DISABLE;

    // The button
    bool m_ButtonHover = false;
    bool m_ButtonPressed = false;
    bool m_Dragging = false;
    bool m_TouchOwned = false;
    QPoint m_PressAt;
    QPoint m_PressOffset;
    QSize m_LastViewport;
    int m_LastBarBottom = -1;
    int m_LastDisplay = -2;
    double m_IntroOpacity = -1;  // the connect fade, while it runs
    double m_IntroDrawn = -2;    // what was last drawn of it
    Uint64 m_IntroStart = 0;
    bool m_IntroDone = false;    // once per session: a reconnect is a new session, and fades again
};
