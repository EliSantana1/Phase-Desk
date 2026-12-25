#pragma once

#include <QObject>
#include <QRect>
#include <QVariantMap>
#include <QThread>

#include "SDL_compat.h"

class SystemProperties : public QObject
{
    Q_OBJECT

    friend class SystemPropertyQueryThread;

public:
    SystemProperties();
    ~SystemProperties();

    // Static properties queried synchronously during the constructor
    Q_PROPERTY(bool isRunningWayland MEMBER isRunningWayland CONSTANT)
    Q_PROPERTY(bool isRunningXWayland MEMBER isRunningXWayland CONSTANT)
    Q_PROPERTY(bool isWow64 MEMBER isWow64 CONSTANT)
    Q_PROPERTY(QString friendlyNativeArchName MEMBER friendlyNativeArchName CONSTANT)
    Q_PROPERTY(bool hasDesktopEnvironment MEMBER hasDesktopEnvironment CONSTANT)
    Q_PROPERTY(bool hasBrowser MEMBER hasBrowser CONSTANT)
    Q_PROPERTY(bool hasDiscordIntegration MEMBER hasDiscordIntegration CONSTANT)
    Q_PROPERTY(bool hasPyroWave MEMBER hasPyroWave CONSTANT)
    Q_PROPERTY(bool usesMaterial3Theme MEMBER usesMaterial3Theme CONSTANT)
    Q_PROPERTY(QString versionString MEMBER versionString CONSTANT)

    // True on the first launch after upgrading from a build that shared Moonlight's
    // settings store (5.3.0 and earlier), where nothing carries over. Drives the
    // one-time notice on the host list — see storereset.h. CONSTANT because the
    // answer is decided once at startup, before any of this exists.
    Q_PROPERTY(bool settingsWereReset MEMBER settingsWereReset CONSTANT)

    /*
     * True when this machine is configured for the Xbox full screen experience — a handheld
     * device form, or a gaming home app set. Windows-only; false everywhere else.
     *
     * It gates rebuilding the native window on the way out of a stream (main.qml), which is
     * the only known cure for the grey screen that shell leaves behind and a pointless step
     * anywhere else.
     *
     * ⚠️ It says DEVICE, not SESSION, and that is not a shortcut — it is what the data
     * allows. Measured on 01/09/2026, an Ally in the Xbox experience and an ordinary desktop
     * are indistinguishable from inside the process: explorer.exe is the shell in both,
     * GetShellWindow, the taskbar, Progman and Winlogon all read the same. The only thing
     * that moved with the shell was Progman's visibility, and only when the device had
     * BOOTED into the experience — not when it was entered from the desktop, which is the
     * case where the grey screen was actually observed. So a session detector would have
     * skipped the fix exactly where it is needed.
     *
     * The consequence, stated rather than hidden: on a handheld the rebuild runs even in
     * desktop mode. That errs towards the working behaviour and away from the hitch, which
     * is the right way round for a defect that reads as a broken app.
     */
    Q_PROPERTY(bool isGamingPostureDevice MEMBER isGamingPostureDevice CONSTANT)

    // Properties queried asynchronously (startAsyncLoad() must be called!)
    Q_PROPERTY(bool hasHardwareAcceleration MEMBER hasHardwareAcceleration NOTIFY hasHardwareAccelerationChanged)
    Q_PROPERTY(bool rendererAlwaysFullScreen MEMBER rendererAlwaysFullScreen NOTIFY rendererAlwaysFullScreenChanged)
    Q_PROPERTY(QString unmappedGamepads MEMBER unmappedGamepads NOTIFY unmappedGamepadsChanged)
    Q_PROPERTY(QSize maximumResolution MEMBER maximumResolution NOTIFY maximumResolutionChanged)
    Q_PROPERTY(bool supportsHdr MEMBER supportsHdr NOTIFY supportsHdrChanged)

    Q_INVOKABLE void startAsyncLoad();
    Q_INVOKABLE void waitForAsyncLoad();
    Q_INVOKABLE void refreshDisplays();

    // Powers off THIS (client) PC. Used by the Power dialog's "Client" / "Both"
    // targets. Windows-only; a no-op on other platforms.
    // installUpdates: install pending Windows updates before powering off
    // ("Update and shut down", via InitiateShutdown + SHUTDOWN_INSTALL_UPDATES).
    Q_INVOKABLE void shutdownClient(bool installUpdates = false);

    // Carries out one of clientPowerModes(). installUpdates applies to restart and shutdown.
    Q_INVOKABLE void powerClient(const QString& mode, bool installUpdates = false);

    // Destroys and rebuilds the native window behind our top-level QWindow, preserving
    // geometry and visibility. Used on return from a stream under the Xbox full screen
    // experience, where Qt keeps presenting frames at full rate (frameSwapped climbs,
    // isExposed() is true, the window is foreground and not cloaked) yet nothing reaches
    // the display — the window's composition binding did not survive the stream window
    // taking exclusive full screen. Showing, raising and re-entering full screen all leave
    // the same HWND in place and change nothing; only a new HWND gets a new swap chain and
    // a fresh binding. Windows-only in effect, harmless elsewhere.
    Q_INVOKABLE void recreateNativeWindow();

    // Phase Desk: every setting goes back to its default the next time the app starts.
    Q_INVOKABLE void scheduleSettingsReset();

signals:
    void unmappedGamepadsChanged();
    void hasHardwareAccelerationChanged();
    void rendererAlwaysFullScreenChanged();
    void maximumResolutionChanged();
    void supportsHdrChanged();

private slots:
    void updateDecoderProperties(bool hasHardwareAcceleration, bool rendererAlwaysFullScreen, QSize maximumResolution, bool supportsHdr);

private:
    QThread* systemPropertyQueryThread = nullptr;
    SDL_Window* testWindow = nullptr;

    // Properties set by the constructor
    bool isRunningWayland;
    bool isRunningXWayland;
    bool isWow64;
    QString friendlyNativeArchName;
    bool hasDesktopEnvironment;
    bool hasBrowser;
    bool hasDiscordIntegration;
    bool hasPyroWave;
    QString versionString;
    bool usesMaterial3Theme;
    bool settingsWereReset;
    bool isGamingPostureDevice;

    // Properties only set if startAsyncLoad() is called
    bool hasHardwareAcceleration;
    bool rendererAlwaysFullScreen;
    QSize maximumResolution;
    bool supportsHdr;
    QString unmappedGamepads;

    // Properties set by refreshDisplays()
    QList<QRect> monitorNativeResolutions;
    QList<QRect> monitorSafeAreaResolutions;
    QList<int> monitorRefreshRates;
};

