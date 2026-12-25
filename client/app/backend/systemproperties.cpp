#include "systemproperties.h"
#include "linkspeed.h"
#include "singleinstance.h"
#include "storereset.h"
#include "utils.h"
#include "streaming/vrrratepolicy.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QGuiApplication>
#include <QWindow>
#include <QLibraryInfo>
#include <QProcess>
#include <QStringList>
#include <QFile>
#include <QRegularExpression>
#include <QVersionNumber>
#include <QSysInfo>
#include <QThread>

#include <thread>

#include "settings/videooptions.h"
#include "streaming/session.h"
#include "streaming/streamutils.h"

#ifdef Q_OS_WIN32
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <QSettings>
// Advapi32: OpenProcessToken / LookupPrivilegeValue / AdjustTokenPrivileges /
// InitiateShutdownW (SeShutdownPrivilege handling in shutdownClient()).
#pragma comment(lib, "Advapi32.lib")
// PowrProf: GetPwrCapabilities / SetSuspendState (clientPowerModes(), powerClient()).
#include <powrprof.h>
#pragma comment(lib, "PowrProf.lib")
// InitiateShutdown flags are not always exposed by the SDK headers in scope here.
#ifndef SHUTDOWN_FORCE_SELF
#define SHUTDOWN_FORCE_SELF      0x00000002
#endif
#ifndef SHUTDOWN_POWEROFF
#define SHUTDOWN_POWEROFF        0x00000008
#endif
#ifndef SHUTDOWN_INSTALL_UPDATES
#define SHUTDOWN_INSTALL_UPDATES 0x00000040
#endif
#ifndef SHUTDOWN_RESTART
#define SHUTDOWN_RESTART         0x00000004
#endif
#ifndef EWX_HYBRID_SHUTDOWN
#define EWX_HYBRID_SHUTDOWN      0x00400000
#endif
#endif

#ifdef Q_OS_WIN32
namespace
{
    /*
     * Is this machine set up for the Xbox full screen experience? Two independent markers,
     * either of which is enough: the handheld device form, and a gaming home app pointing at
     * the Xbox app. Both are what the community tools write to turn the experience on, so a
     * desktop that has been converted counts too.
     *
     * ⚠️ Either, not both: this gate must never say "no" where the grey screen can happen.
     * An unnecessary window rebuild is a hitch; a skipped necessary one is an app that looks
     * broken.
     *
     * ⚠️ And it says DEVICE, not SESSION, which is what the data allows and not a shortcut.
     * Measured 01/09/2026 across four cases: an Ally in the Xbox experience and an ordinary
     * desktop are indistinguishable from inside the process — explorer.exe is the shell in
     * both, and GetShellWindow, the taskbar, Progman and the Winlogon shell value all read
     * the same. The one signal that moved with the shell was Progman's visibility, and only
     * when the device had BOOTED into the experience; entering it from the desktop looked
     * exactly like a desktop — and that is the case where the grey screen was observed. A
     * session detector would therefore have skipped the fix precisely where it is needed.
     *
     * Measured values. Ally: DeviceForm 46 (0x2E), GamingHomeApp set. Desktop PC: neither.
     */
    bool detectGamingPostureDevice()
    {
        const QSettings oem(QStringLiteral("HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\OEM"),
                            QSettings::NativeFormat);
        const QString deviceForm = oem.value(QStringLiteral("DeviceForm")).toString();

        const QSettings gaming(QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\GamingConfiguration"),
                               QSettings::NativeFormat);
        const QString gamingHomeApp = gaming.value(QStringLiteral("GamingHomeApp")).toString();

        // 0x2E is the handheld device form. Stored as a number, read back as text.
        const bool handheld = (deviceForm.toInt() == 0x2E);
        const bool gamingHome = !gamingHomeApp.isEmpty();
        const bool result = handheld || gamingHome;

        qInfo() << "[gaming posture] DeviceForm:" << deviceForm
                << " GamingHomeApp:" << (gamingHome ? gamingHomeApp : QStringLiteral("<none>"))
                << " => window rebuild after a full-screen stream:"
                << (result ? "ON" : "off");

        return result;
    }
}
#endif

class SystemPropertyQueryThread : public QThread
{
public:
    SystemPropertyQueryThread(SystemProperties* properties)
        : QThread(properties), m_Properties(properties)
    {
        setObjectName("System Properties Async Query Thread");
    }

private:
    void run() override
    {
        bool hasHardwareAcceleration;
        bool rendererAlwaysFullScreen;
        bool supportsHdr;
        QSize maximumResolution;

        Session::getDecoderInfo(m_Properties->testWindow, hasHardwareAcceleration, rendererAlwaysFullScreen, supportsHdr, maximumResolution);

        // Propagate the decoder properties to the SystemProperties singleton and emit any change signals on the main thread
        QMetaObject::invokeMethod(m_Properties, "updateDecoderProperties",
                                  Qt::QueuedConnection,
                                  Q_ARG(bool, hasHardwareAcceleration),
                                  Q_ARG(bool, rendererAlwaysFullScreen),
                                  Q_ARG(QSize, maximumResolution),
                                  Q_ARG(bool, supportsHdr));
    }

private:
    SystemProperties* m_Properties;
};

SystemProperties::SystemProperties()
{
    versionString = QString(VERSION_STR);

#ifdef Q_OS_WIN32
    // Read once: it describes the machine, and the machine does not change under us.
    isGamingPostureDevice = detectGamingPostureDevice();
#else
    isGamingPostureDevice = false;
#endif

    hasDesktopEnvironment = WMUtils::isRunningDesktopEnvironment();
    isRunningWayland = WMUtils::isRunningWayland();
    isRunningXWayland = isRunningWayland && QGuiApplication::platformName() == "xcb";
    usesMaterial3Theme = QLibraryInfo::version() >= QVersionNumber(6, 5, 0);
    settingsWereReset = StoreReset::settingsWereReset();
    QString nativeArch = QSysInfo::currentCpuArchitecture();

#ifdef Q_OS_WIN32
    {
        USHORT processArch, machineArch;

        // Use IsWow64Process2() because it doesn't lie on ARM64
        if (IsWow64Process2(GetCurrentProcess(), &processArch, &machineArch)) {
            switch (machineArch) {
            case IMAGE_FILE_MACHINE_I386:
                nativeArch = "i386";
                break;
            case IMAGE_FILE_MACHINE_AMD64:
                nativeArch = "x86_64";
                break;
            case IMAGE_FILE_MACHINE_ARM64:
                nativeArch = "arm64";
                break;
            }
        }

        isWow64 = nativeArch != QSysInfo::buildCpuArchitecture();
    }
#else
    isWow64 = false;
#endif

    if (nativeArch == "i386") {
        friendlyNativeArchName = "x86";
    }
    else if (nativeArch == "x86_64") {
        friendlyNativeArchName = "x64";
    }
    else {
        friendlyNativeArchName = nativeArch.toUpper();
    }

    // Assume we can probably launch a browser if we're in a GUI environment
    hasBrowser = hasDesktopEnvironment;

#ifdef HAVE_DISCORD
    hasDiscordIntegration = true;
#else
    hasDiscordIntegration = false;
#endif

    // PyroWave has a D3D11 path on Windows and a Vulkan path on Linux.
#if defined(HAVE_PYROWAVE) && (defined(Q_OS_WIN32) || defined(Q_OS_LINUX))
    hasPyroWave = true;
#else
    hasPyroWave = false;
#endif

    // These will be queried asynchronously to avoid blocking the UI
    hasHardwareAcceleration = true;
    rendererAlwaysFullScreen = false;
    supportsHdr = true;
    maximumResolution = QSize(0, 0);
}

SystemProperties::~SystemProperties()
{
    waitForAsyncLoad();
}

void SystemProperties::updateDecoderProperties(bool hasHardwareAcceleration, bool rendererAlwaysFullScreen, QSize maximumResolution, bool supportsHdr)
{
    SDL_assert(testWindow);

    if (hasHardwareAcceleration != this->hasHardwareAcceleration) {
        this->hasHardwareAcceleration = hasHardwareAcceleration;
        emit hasHardwareAccelerationChanged();
    }

    if (rendererAlwaysFullScreen != this->rendererAlwaysFullScreen) {
        this->rendererAlwaysFullScreen = rendererAlwaysFullScreen;
        emit rendererAlwaysFullScreenChanged();
    }

    if (maximumResolution != this->maximumResolution) {
        this->maximumResolution = maximumResolution;
        emit maximumResolutionChanged();
    }

    if (supportsHdr != this->supportsHdr) {
        this->supportsHdr = supportsHdr;
        emit supportsHdrChanged();
    }

    SDL_DestroyWindow(testWindow);
    testWindow = nullptr;
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

void SystemProperties::startAsyncLoad()
{
    if (systemPropertyQueryThread) {
        // Already started/completed
        return;
    }

    // This isn't actually asynchronous (due to the need to synchronize with
    // SdlGamepadKeyNavigation), but we don't query it in the constructor
    // because it's expensive.
    unmappedGamepads = SdlInputHandler::getUnmappedGamepads();
    if (!unmappedGamepads.isEmpty()) {
        emit unmappedGamepadsChanged();
    }

    // We initialize the video subsystem and test window on the main thread
    // because some platforms (macOS) do not support window creation on
    // non-main threads.
    if (SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "SDL_InitSubSystem(SDL_INIT_VIDEO) failed: %s",
                     SDL_GetError());
        return;
    }

    testWindow = StreamUtils::createTestWindow();
    if (!testWindow) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "Failed to create window for hardware decode test: %s",
                     SDL_GetError());
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        return;
    }

    // Update display related attributes (max FPS, native resolution, etc).
    //
    // NB: SDL3 will forcefully refresh displays when a window is created,
    // so we place this after the window creation to ensure we don't pay
    // the penalty for mode enumeration twice.
    refreshDisplays();

    systemPropertyQueryThread = new SystemPropertyQueryThread(this);
    systemPropertyQueryThread->start();
}

void SystemProperties::waitForAsyncLoad()
{
    if (systemPropertyQueryThread) {
        systemPropertyQueryThread->wait();
    }
}

void SystemProperties::refreshDisplays()
{
    // Wait for any in-flight async decoder probe to finish using SDL video
    waitForAsyncLoad();

    if (SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "SDL_InitSubSystem(SDL_INIT_VIDEO) failed: %s",
                     SDL_GetError());
        return;
    }

    monitorNativeResolutions.clear();
    monitorSafeAreaResolutions.clear();
    monitorRefreshRates.clear();

    SDL_DisplayMode bestMode;
    for (int displayIndex = 0; displayIndex < SDL_GetNumVideoDisplays(); displayIndex++) {
        SDL_DisplayMode desktopMode;
        SDL_Rect safeArea;

        if (StreamUtils::getNativeDesktopMode(displayIndex, &desktopMode, &safeArea)) {
            if (desktopMode.w <= 8192 && desktopMode.h <= 8192) {
                // Keep these lists compact because their QML consumers iterate until
                // the first empty entry. Inserting by SDL display index is invalid if
                // an earlier display was skipped (for example, a >8K virtual display).
                monitorNativeResolutions.append(QRect(0, 0, desktopMode.w, desktopMode.h));
                monitorSafeAreaResolutions.append(QRect(0, 0, safeArea.w, safeArea.h));
            }
            else {
                SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                            "Skipping resolution over 8K: %dx%d",
                            desktopMode.w, desktopMode.h);
            }

            // Start at desktop mode and work our way up
            bestMode = desktopMode;
            int numDisplayModes = SDL_GetNumDisplayModes(displayIndex);
            for (int i = 0; i < numDisplayModes; i++) {
                SDL_DisplayMode mode;
                if (SDL_GetDisplayMode(displayIndex, i, &mode) == 0) {
                    if (mode.w == desktopMode.w && mode.h == desktopMode.h) {
                        if (mode.refresh_rate > bestMode.refresh_rate) {
                            bestMode = mode;
                        }
                    }
                }
            }

            // Try to normalize values around our our standard refresh rates.
            // Some displays/OSes report values that are slightly off.
            if (bestMode.refresh_rate >= 58 && bestMode.refresh_rate <= 62) {
                monitorRefreshRates.append(60);
            }
            else if (bestMode.refresh_rate >= 28 && bestMode.refresh_rate <= 32) {
                monitorRefreshRates.append(30);
            }
            else {
                monitorRefreshRates.append(bestMode.refresh_rate);
            }
        }
    }

    // Hand the pickers what the displays reported (5.5.0). Here rather than at each call
    // site so there is exactly one moment where "what this machine can do" is decided, and
    // it is the moment the numbers are read.
    QList<QSize> nativeSizes;
    for (const QRect& r : monitorNativeResolutions) {
        nativeSizes.append(r.size());
    }
    VideoOptions::setNativeDisplays(nativeSizes, monitorRefreshRates);

    SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

void SystemProperties::shutdownClient(bool installUpdates)
{
#ifdef Q_OS_WIN32
    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "SystemProperties: powering off client PC%s",
                installUpdates ? " (installing pending updates first)" : "");

    // Enable SeShutdownPrivilege on our process token, then request a full power-off.
    HANDLE token = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) {
        TOKEN_PRIVILEGES tp;
        tp.PrivilegeCount = 1;
        tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        if (LookupPrivilegeValue(nullptr, SE_SHUTDOWN_NAME, &tp.Privileges[0].Luid)) {
            AdjustTokenPrivileges(token, FALSE, &tp, 0, nullptr, nullptr);
        }
        CloseHandle(token);
    }

    // "Update and shut down": InitiateShutdown is the only documented way to install
    // pending updates before power-off (ExitWindowsEx does not). SHUTDOWN_FORCE_SELF
    // guarantees our own session logs off; a planned reason avoids the unplanned-state
    // file delay. Falls through to the plain power-off if it is refused.
    if (installUpdates) {
        DWORD rc = InitiateShutdownW(nullptr, nullptr, 0,
                                     SHUTDOWN_INSTALL_UPDATES | SHUTDOWN_POWEROFF | SHUTDOWN_FORCE_SELF,
                                     SHTDN_REASON_MAJOR_APPLICATION | SHTDN_REASON_FLAG_PLANNED);
        if (rc == ERROR_SUCCESS) {
            return;
        }
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "SystemProperties: InitiateShutdown(install updates) failed (rc %lu); plain power-off",
                    rc);
    }

    /*
     * ⚠️ 8.5.0: with Fast Startup on, a Fast Startup shut down, as the Start menu's — until then
     * this was always a full one, and the next boot a cold, slower one (05/11/2026). On means
     * "Turn on fast startup" (HiberbootEnabled = 1) and a hibernation file to write the kernel to;
     * either one missing, or the call refused, and it is the full shut down as before. Never with
     * updates: the Start menu's "Update and shut down" is a full one too.
     */
    bool fastStartup = false;
    if (!installUpdates) {   // also when the update path above was refused: still a full one
        const QSettings power(QStringLiteral("HKEY_LOCAL_MACHINE\\SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Power"),
                              QSettings::NativeFormat);
        SYSTEM_POWER_CAPABILITIES caps = {};
        fastStartup = power.value(QStringLiteral("HiberbootEnabled")).toInt() == 1
                      && GetPwrCapabilities(&caps) && caps.HiberFilePresent;
    }
    if (fastStartup) {
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "SystemProperties: a Fast Startup shut down");
        if (ExitWindowsEx(EWX_SHUTDOWN | EWX_POWEROFF | EWX_HYBRID_SHUTDOWN, SHTDN_REASON_MAJOR_OTHER)) {
            return;
        }
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "SystemProperties: ExitWindowsEx(Fast Startup) failed (err %lu); a full shut down instead",
                    GetLastError());
    }

    if (ExitWindowsEx(EWX_SHUTDOWN | EWX_POWEROFF, SHTDN_REASON_MAJOR_OTHER)) {
        return;
    }

    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                "SystemProperties: ExitWindowsEx failed (err %lu); falling back to shutdown.exe",
                GetLastError());

    // Fallback: the shutdown CLI does its own privilege handling. Use the full
    // System32 path (not bare "shutdown") so a hijacked PATH can't redirect it.
    const QString shutdownExe = qEnvironmentVariable("SystemRoot", QStringLiteral("C:\\Windows"))
                                + QStringLiteral("\\System32\\shutdown.exe");
    QProcess::startDetached(shutdownExe, { QStringLiteral("/s"), QStringLiteral("/t"), QStringLiteral("0") });
#else
    Q_UNUSED(installUpdates);
    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                "SystemProperties: shutdownClient is only supported on Windows");
#endif
}

void SystemProperties::scheduleSettingsReset()
{
    QSettings s;
    s.setValue("pdresetpending", true);
    s.sync();
}

void SystemProperties::recreateNativeWindow()
{
    const auto windows = QGuiApplication::topLevelWindows();
    for (QWindow* win : windows) {
        if (win == nullptr || win->handle() == nullptr || !win->isVisible()) {
            continue;
        }

        // Captured before the teardown: destroy() drops the platform window, and with it
        // everything Windows knew about this one.
        const QWindow::Visibility visibility = win->visibility();
        const QRect geometry = win->geometry();

        // Releases the HWND and the graphics resources hanging off it, the stale swap chain
        // included. Qt Quick handles losing the platform window here and rebuilds the scene
        // graph against the new one.
        win->destroy();

        win->setGeometry(geometry);
        // Recreates the platform window and re-applies the state in one step, so a
        // full-screen window comes back full screen rather than windowed.
        win->setVisibility(visibility);
        win->requestActivate();

        // One top-level window is ours; anything else Qt owns (popups, tooltips) must not
        // be dragged through this.
        break;
    }
}

#ifdef Q_OS_WIN32
namespace
{
    // Enables SeShutdownPrivilege on our token; false when the account does not hold it.
    bool enableShutdownPrivilege()
    {
        HANDLE token = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token))
            return false;
        TOKEN_PRIVILEGES tp;
        tp.PrivilegeCount = 1;
        tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        bool ok = LookupPrivilegeValue(nullptr, SE_SHUTDOWN_NAME, &tp.Privileges[0].Luid)
                  && AdjustTokenPrivileges(token, FALSE, &tp, 0, nullptr, nullptr)
                  // TRUE even when nothing was assigned: ERROR_NOT_ALL_ASSIGNED says it wasn't.
                  && GetLastError() == ERROR_SUCCESS;
        CloseHandle(token);
        return ok;
    }
}
#endif

void SystemProperties::powerClient(const QString& mode, bool installUpdates)
{
    if (mode == QLatin1String("shutdown")) {
        shutdownClient(installUpdates);
        return;
    }

#ifdef Q_OS_WIN32
    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "SystemProperties: client power action '%s'%s",
                qPrintable(mode), installUpdates ? " (installing pending updates first)" : "");
    enableShutdownPrivilege();

    if (mode == QLatin1String("restart")) {
        DWORD rc = InitiateShutdownW(nullptr, nullptr, 0,
                                     SHUTDOWN_RESTART | SHUTDOWN_FORCE_SELF
                                     | (installUpdates ? SHUTDOWN_INSTALL_UPDATES : 0),
                                     SHTDN_REASON_MAJOR_APPLICATION | SHTDN_REASON_FLAG_PLANNED);
        if (rc == ERROR_SUCCESS)
            return;
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "SystemProperties: InitiateShutdown(restart) failed (rc %lu); trying ExitWindowsEx", rc);
        if (ExitWindowsEx(EWX_REBOOT, SHTDN_REASON_MAJOR_OTHER))
            return;
        const QString shutdownExe = qEnvironmentVariable("SystemRoot", QStringLiteral("C:\\Windows"))
                                    + QStringLiteral("\\System32\\shutdown.exe");
        QProcess::startDetached(shutdownExe, { QStringLiteral("/r"), QStringLiteral("/t"), QStringLiteral("0") });
        return;
    }

    if (mode == QLatin1String("sleep")) {
        SYSTEM_POWER_CAPABILITIES caps = {};
        GetPwrCapabilities(&caps);
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "SystemProperties: S1 %d S2 %d S3 %d S4 %d hiberfile %d AoAc %d",
                    caps.SystemS1, caps.SystemS2, caps.SystemS3, caps.SystemS4,
                    caps.HiberFilePresent, caps.AoAc);

        // Classic suspend (S1-S3): SetSuspendState, wake events left on.
        if (caps.SystemS1 || caps.SystemS2 || caps.SystemS3) {
            if (SetSuspendState(FALSE, FALSE, FALSE))
                return;   // returns after the machine has resumed
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                        "SystemProperties: SetSuspendState(sleep) failed (err %lu)", GetLastError());
            if (!caps.AoAc)
                return;
        }

        // Modern Standby (S0 low-power idle) has no suspend call: the display goes off and Windows
        // enters standby behind it (Kernel-Power 506, reason "SC_MONITORPOWER").
        // ⚠️ Not the Sleep key: 8.4.0 tried VK_SLEEP through SendInput, and on the SER9 it did
        // nothing at all — "sent" twice in the log, no screen off in the service's (31/10/2026,
        // 11:13:50 and 11:13:59). And not SetSuspendState: with no S1-S3 it may hibernate.
        // The SER9 leaves this standby by itself on "Input Mouse" after 9-25 s, but so it does
        // when the Start menu puts it to sleep: that is not this call (see the inputwatch tool
        // in StreamLightService, docs/piano-streamlight-8.4.0-tv.md).
        // ⚠️ From a thread of its own: the broadcast waits for every top-level window in turn,
        // up to 2 s each, and on the SER9 it held the GUI for 30 s (03/11/2026) — the screen
        // was off at once, but the navigation sounds kept the audio output open meanwhile.
        if (caps.AoAc) {
            std::thread([]() {
                DWORD_PTR result = 0;
                SendMessageTimeoutW(HWND_BROADCAST, WM_SYSCOMMAND, SC_MONITORPOWER, 2,
                                    SMTO_ABORTIFHUNG, 2000, &result);
            }).detach();
            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "SystemProperties: Modern Standby, display turned off");
        }
        return;
    }

    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "SystemProperties: unknown power mode '%s'", qPrintable(mode));
#else
    Q_UNUSED(installUpdates);
    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                "SystemProperties: powerClient is only supported on Windows");
#endif
}
