#pragma once

#include "settings/streamingpreferences.h"
#include "backend/computermanager.h"

#include "SDL_compat.h"

struct GamepadState {
    SDL_GameController* controller;
    SDL_JoystickID jsId;
    short index;

#if !SDL_VERSION_ATLEAST(2, 0, 9)
    SDL_Haptic* haptic;
    int hapticMethod;
    int hapticEffectId;
#endif

    SDL_TimerID mouseEmulationTimer;
    uint32_t lastStartDownTime;

    bool clickpadButtonEmulationEnabled;
    bool emulatedClickpadButtonDown;

#if SDL_VERSION_ATLEAST(2, 0, 14)
    uint16_t gyroReportPeriodMs;
    float lastGyroEventData[SDL_arraysize(SDL_ControllerSensorEvent::data)];
    uint32_t lastGyroEventTime;

    uint16_t accelReportPeriodMs;
    float lastAccelEventData[SDL_arraysize(SDL_ControllerSensorEvent::data)];
    uint32_t lastAccelEventTime;
#endif

    int buttons;
    short lsX, lsY;
    short rsX, rsY;
    unsigned char lt, rt;

    // DualSense waveform haptics (7.0.0, from Nonary): this pad has a waveform
    // backend registered under its player index — see dualsensehaptics.h.
    bool hapticsAttached;
};

// DualSenseOutputReport and the adaptive-trigger report builder moved to
// dualsensetriggers.h with the waveform haptics (7.0.0), as in Nonary's tree.
#include "dualsensetriggers.h"

// activeGamepadMask is a short, so we're bounded by the number of mask bits
#define MAX_GAMEPADS 16

#define MAX_FINGERS 2

#define GAMEPAD_HAPTIC_METHOD_NONE 0
#define GAMEPAD_HAPTIC_METHOD_LEFTRIGHT 1
#define GAMEPAD_HAPTIC_METHOD_SIMPLERUMBLE 2

#define GAMEPAD_HAPTIC_SIMPLE_HIFREQ_MOTOR_WEIGHT 0.33
#define GAMEPAD_HAPTIC_SIMPLE_LOWFREQ_MOTOR_WEIGHT 0.8

// SDL user event: the pointer has rested on an edge of the stream (SdlInputHandler).
#define SDL_CODE_POINTER_EDGE_REPEAT 108

class SdlInputHandler
{
    friend class SessionMenu;
public:
    explicit SdlInputHandler(StreamingPreferences& prefs, int streamWidth, int streamHeight);

    ~SdlInputHandler();

    void setWindow(SDL_Window* window);

    void handleKeyEvent(SDL_KeyboardEvent* event);

    void handleMouseButtonEvent(SDL_MouseButtonEvent* event);

    void handleMouseMotionEvent(SDL_MouseMotionEvent* event);

    void handleMouseWheelEvent(SDL_MouseWheelEvent* event);

    void handleControllerAxisEvent(SDL_ControllerAxisEvent* event);

    void handleControllerButtonEvent(SDL_ControllerButtonEvent* event);

    void handleControllerDeviceEvent(SDL_ControllerDeviceEvent* event);

#if SDL_VERSION_ATLEAST(2, 0, 14)
    void handleControllerSensorEvent(SDL_ControllerSensorEvent* event);

    void handleControllerTouchpadEvent(SDL_ControllerTouchpadEvent* event);
#endif

#if SDL_VERSION_ATLEAST(2, 24, 0)
    void handleJoystickBatteryEvent(SDL_JoyBatteryEvent* event);
#endif

    void handleJoystickArrivalEvent(SDL_JoyDeviceEvent* event);

    void sendText(QString& string);

    void rumble(uint16_t controllerNumber, uint16_t lowFreqMotor, uint16_t highFreqMotor);

    void rumbleTriggers(uint16_t controllerNumber, uint16_t leftTrigger, uint16_t rightTrigger);

    void setMotionEventState(uint16_t controllerNumber, uint8_t motionType, uint16_t reportRateHz);

    void setControllerLED(uint16_t controllerNumber, uint8_t r, uint8_t g, uint8_t b);

    void setAdaptiveTriggers(uint16_t controllerNumber, DualSenseOutputReport *report);

    void handleTouchFingerEvent(SDL_TouchFingerEvent* event);

    int getAttachedGamepadMask();

    // 8.4.0: Mouse control from the Stream Settings panel, while streaming. Off also ends a
    // mouse emulation already running, as holding Start again would.
    void setGamepadMouse(bool on);

    void raiseAllKeys();

    void notifyMouseLeave();

    void notifyFocusLost();

    void notifyFocusGained();

    bool isCaptureActive();

    bool isSystemKeyCaptureActive();

    void setCaptureActive(bool active);

    /**
     * Tells the handler the stream window is hidden behind the launch curtain, so nothing
     * the user does should reach the host — a stray press would land in a game that is still
     * loading, or in a launcher's dialog — and B means "show me the host now" instead.
     *
     * <p>While hidden it also forces background controller events on: no SDL window has the
     * focus during the curtain, so without this the pad is not polled at all and B could
     * never arrive. The user's own preference is restored when the window comes up.</p>
     */
    void setStreamWindowHidden(bool hidden);

    // How many of the window's pixels, at its right and bottom, count as its edge for the pointer
    // (see handleMouseMotionEvent()). Set by the session from the screen's scale.
    void setPointerEdgeBand(int pixels);

    // The pointer has rested on an edge of the stream: send its position once more (see
    // handleMouseMotionEvent()).
    void repeatPointerEdgePosition();

    // The host says whether an app has taken over the pointer (Phase Desk hosts), and where
    // its pointer is (refWidth 0: unknown).
    struct PointerNotice {
        bool hidden;
        int x, y, refWidth, refHeight;
    };
    void handlePointerNotice(const PointerNotice& notice);

    // Turn automatic capture on or off (Settings / session menu).
    void setAutoCaptureMouse(bool on);
    bool autoCaptureMouse() const { return m_AutoCaptureMouse; }

    // True while automatic capture decides the mouse mode: it is on and the chosen mode is
    // remote desktop mode.
    bool autoMouseModeInControl() const { return m_AutoCaptureMouse && m_BaseAbsoluteMouseMode; }

    // Switch the mouse mode by hand (the shortcut, the session menu). While automatic capture
    // is in control this is a temporary override that lasts until the app takes or gives back
    // the pointer, and returns false (nothing to save). Otherwise the new mode is the chosen
    // one and true is returned: the caller saves m_AbsoluteMouseMode. Capture is the caller's.
    bool toggleMouseModeByUser();

    // Remote PIN unlock: the hidden window is showing a QML pad, not a launch curtain, so the
    // controller has to drive that pad instead of being dropped. Re-enabling
    // SdlGamepadKeyNavigation is not an option — it polls SDL on its own timer and would fight
    // the session's own pump for one event queue — so the buttons are translated here into Qt
    // key events and posted to the Qt window, which is the one on screen.
    void setUnlockMode(bool on);

    // The session button and menu (8.7): called from the session loop, it shows the button
    // once the stream has a picture and keeps it the picture's size.
    void sessionMenuTick();
    // The button is fading: the session loop wakes every frame instead of once a second.
    bool sessionMenuAnimating() const;
    // The window went in or out of full screen (the menu, the shortcut): kept as the setting.
    void sessionWindowModeChanged(bool fullScreen);

    /**
     * Opens the controllers SDL never told us about.
     *
     * <p>SDL emits its one arrival burst on the first init of the gamecontroller subsystem
     * only. When something else is still holding that subsystem — GUI navigation, which stays
     * alive while the launch screen is up — our init is a refcount bump and no burst arrives,
     * leaving this handler with no controllers at all. Call once the connection is up.</p>
     */
    void attachAlreadyConnectedGamepads();

    bool isMouseInVideoRegion(int mouseX, int mouseY, int windowWidth = -1, int windowHeight = -1);

    void updateKeyboardGrabState();

    void updatePointerRegionLock();

    static
    QString getUnmappedGamepads();

private:
    enum KeyCombo {
        KeyComboQuit,
        KeyComboUngrabInput,
        KeyComboToggleFullScreen,
        KeyComboToggleStatsOverlay,
        KeyComboToggleMouseMode,
        KeyComboToggleCursorHide,
        KeyComboToggleMinimize,
        KeyComboPasteText,
        KeyComboTogglePointerRegionLock,
        KeyComboStreamSettings,
        KeyComboPause,          // = ShortcutManager::KB_PAUSE, appended there too
        KeyComboMax
    };

    GamepadState*
    findStateForGamepad(SDL_JoystickID id);

    void sendGamepadState(GamepadState* state);

    void sendGamepadBatteryState(GamepadState* state, SDL_JoystickPowerLevel level);

    void handleAbsoluteFingerEvent(SDL_TouchFingerEvent* event);

    void emulateAbsoluteFingerEvent(SDL_TouchFingerEvent* event);

    void disableTouchFeedback();

    void handleRelativeFingerEvent(SDL_TouchFingerEvent* event);

    void performSpecialKeyCombo(KeyCombo combo);

    int matchSpecialKeyCombo(const SDL_KeyboardEvent* event, int heldMods) const;

    static
    Uint32 longPressTimerCallback(Uint32 interval, void* param);

    static
    Uint32 mouseEmulationTimerCallback(Uint32 interval, void* param);

    static
    Uint32 releaseLeftButtonTimerCallback(Uint32 interval, void* param);

    static
    Uint32 releaseRightButtonTimerCallback(Uint32 interval, void* param);

    static
    Uint32 dragTimerCallback(Uint32 interval, void* param);

    SDL_Window* m_Window;
    bool m_MultiController;
    bool m_GamepadMouse;
    bool m_SwapMouseButtons;
    bool m_ReverseScrollDirection;
    bool m_SwapFaceButtons;

    // The launch curtain is up and the stream window is hidden behind it. Remembered
    // alongside the user's background-gamepad preference, because the curtain overrides it
    // for its duration and has to put it back.
    bool m_StreamWindowHidden = false;
    bool m_UnlockMode = false;
    bool m_BackgroundGamepad = false;

    // The gamecontroller subsystem was already up when we initialized it, so SDL owes us no
    // arrival events. Cleared by attachAlreadyConnectedGamepads(), which makes up for them.
    bool m_MissedGamepadArrivals = false;

    bool m_NeedsManualCaptureOnLeave;
    bool m_MouseWasInVideoRegion;
    bool m_PendingMouseButtonsAllUpOnVideoRegionLeave;
    bool m_PointerRegionLockActive;
    bool m_PointerRegionLockToggledByUser;

    int m_GamepadMask;
    GamepadState m_GamepadState[MAX_GAMEPADS];
    QSet<uint32_t> m_KeysDown;
    bool m_FakeMouseCaptureActive;
    bool m_KeyboardCaptureActive;
    QString m_OldIgnoreDevices;
    QString m_OldIgnoreDevicesExcept;
    QStringList m_IgnoreDeviceGuids;
    StreamingPreferences::CaptureSysKeysMode m_CaptureSystemKeysMode;
    int m_MouseCursorCapturedVisibilityState;

    struct {
        KeyCombo keyCombo;
        int modifiers;          // ShortcutManager::Modifier bitmask
        SDL_Keycode keyCode;
        SDL_Scancode scanCode;
        bool enabled;
    } m_SpecialKeyCombos[KeyComboMax];

    // User-configurable gamepad combos (held-button masks). 0 = disabled.
    int m_PadQuitMask;
    int m_PadPauseMask;
    int m_PadStatsMask;
    int m_PadStreamSettingsMask;

    // In-stream live "Stream Settings" overlay (4.4.0). While active, keyboard
    // and controller input drive the panel instead of being forwarded to the host.
    class SessionMenu* m_SessionMenu;

    SDL_TouchFingerEvent m_LastTouchDownEvent;
    SDL_TouchFingerEvent m_LastTouchUpEvent;
    SDL_TimerID m_LongPressTimer;
    int m_StreamWidth;
    int m_StreamHeight;
    bool m_AbsoluteMouseMode;

    // Automatic capture (handlePointerNotice()): the setting and the host's latest notice.
    bool m_AutoCaptureMouse;
    bool m_PointerTakenByApp;
    // The mode the user chose (saved); m_AbsoluteMouseMode is the one in effect.
    bool m_BaseAbsoluteMouseMode;
    // A hand switch while automatic capture is in control: flips its choice until the next
    // notice from the host.
    bool m_AutoOverride;
    bool desiredAbsoluteMouseMode() const;
    // The host pointer's position from the latest notice (refWidth 0: unknown).
    PointerNotice m_HostPointer;
    // Set when this computer's pointer was put where the host's is: the next capture skips
    // its usual position sync, which would move the host's pointer.
    bool m_SkipCaptureSync;
    void placeLocalPointerAtHostPointer();
    void applyAutoCapture();
    void switchMouseModeAutomatically(bool absolute);

    // Pointer at the stream's edges (handleMouseMotionEvent()).
    int m_PointerEdgeBand;
    struct {
        short x, y, refWidth, refHeight;
        bool atEdge;
    } m_LastAbsolutePosition;
    SDL_TimerID m_PointerEdgeRepeatTimer;
    static Uint32 pointerEdgeRepeatCallback(Uint32 interval, void* param);
    bool m_AbsoluteTouchMode;
    bool m_DisabledTouchFeedback;

    SDL_TouchFingerEvent m_TouchDownEvent[MAX_FINGERS];
    SDL_TimerID m_LeftButtonReleaseTimer;
    SDL_TimerID m_RightButtonReleaseTimer;
    SDL_TimerID m_DragTimer;
    char m_DragButton;
    int m_NumFingersDown;

    static const int k_ButtonMap[];
};
