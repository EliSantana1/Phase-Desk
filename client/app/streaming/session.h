#pragma once

#include <climits>
#include <QSize>

#include <atomic>

#include <QAtomicInt>
#include <QElapsedTimer>
#include <QMap>
#include <QSemaphore>
#include <QQuickWindow>
#include <QStringList>
#include <QTimer>

#include <Limelight.h>
#include <opus_multistream.h>
#include "backend/nvcomputer.h"
#include "settings/streamingpreferences.h"
#include "input/input.h"
#include "video/decoder.h"
#include "audio/renderers/renderer.h"
#include "video/overlaymanager.h"
#include "hostclipboard.h"
#include "launchcurtain.h"
#include "../backend/codectest.h"

class CodecTester;

class SupportedVideoFormatList : public QList<int>
{
public:
    operator int() const
    {
        int value = 0;

        for (const int v : *this) {
            value |= v;
        }

        return value;
    }

    void
    removeByMask(int mask)
    {
        int i = 0;
        while (i < this->length()) {
            if (this->value(i) & mask) {
                this->removeAt(i);
            }
            else {
                i++;
            }
        }
    }

    void
    deprioritizeByMask(int mask)
    {
        QList<int> deprioritizedList;

        int i = 0;
        while (i < this->length()) {
            if (this->value(i) & mask) {
                deprioritizedList.append(this->takeAt(i));
            }
            else {
                i++;
            }
        }

        this->append(std::move(deprioritizedList));
    }

    int maskByServerCodecModes(int serverCodecModes)
    {
        int mask = 0;

        const QMap<int, int> mapping = {
            {SCM_H264, VIDEO_FORMAT_H264},
            {SCM_H264_HIGH8_444, VIDEO_FORMAT_H264_HIGH8_444},
            {SCM_HEVC, VIDEO_FORMAT_H265},
            {SCM_HEVC_MAIN10, VIDEO_FORMAT_H265_MAIN10},
            {SCM_HEVC_REXT8_444, VIDEO_FORMAT_H265_REXT8_444},
            {SCM_HEVC_REXT10_444, VIDEO_FORMAT_H265_REXT10_444},
            {SCM_AV1_MAIN8, VIDEO_FORMAT_AV1_MAIN8},
            {SCM_AV1_MAIN10, VIDEO_FORMAT_AV1_MAIN10},
            {SCM_AV1_HIGH8_444, VIDEO_FORMAT_AV1_HIGH8_444},
            {SCM_AV1_HIGH10_444, VIDEO_FORMAT_AV1_HIGH10_444},
            {SCM_PYROWAVE, VIDEO_FORMAT_PYROWAVE},
            {SCM_PYROWAVE_444, VIDEO_FORMAT_PYROWAVE_444},
            {SCM_PYROWAVE_HDR10, VIDEO_FORMAT_PYROWAVE_HDR10},
            {SCM_PYROWAVE_HDR10_444, VIDEO_FORMAT_PYROWAVE_HDR10_444},
        };

        for (QMap<int, int>::const_iterator it = mapping.cbegin(); it != mapping.cend(); ++it) {
            if (serverCodecModes & it.key()) {
                mask |= it.value();
                serverCodecModes &= ~it.key();
            }
        }

        // Make sure nobody forgets to update this for new SCM values
        SDL_assert(serverCodecModes == 0);

        int val = *this;
        return val & mask;
    }
};

class Session : public QObject
{
    Q_OBJECT

    /**
     * Everything the launch curtain shows. QML binds to it for the whole launch: the stream
     * window stays hidden until the game is on screen, so there is only ever one curtain.
     */
    Q_PROPERTY(LaunchCurtain* curtain READ curtain CONSTANT)

    /**
     * The badges along the top of the launch curtain (7.0.0): the host, then what this stream
     * will be — resolution, frame rate, HDR, codec — in the Home card's wording. From the
     * EFFECTIVE preferences, so a host profile or a per-game override is in them; the stream
     * config itself is only filled in later, by initialize().
     */
    Q_PROPERTY(QString hostName READ hostName CONSTANT)
    Q_PROPERTY(QStringList streamBadges READ streamBadges CONSTANT)

    friend class SdlInputHandler;
    friend class SessionMenu;
    friend class CodecTester;
    friend class DeferredSessionCleanupTask;
    friend class AsyncConnectionStartThread;

public:
    LaunchCurtain* curtain() { return &m_Curtain; }
    QString hostName() const;
    QStringList streamBadges() const;

    // 7.0.2: the stream ended with Quit, the host accepted it, and the game is still running
    // there (quitApp()'s 599). Read by the launch screen in sessionFinished(), after it is set.
    Q_INVOKABLE bool hostAppStillRunning() const { return m_HostAppStillRunning; }
    // 7.0.2: the stream ended by quitting the app on the host (Quit session, or the
    // preference), not by pausing or a disconnect — the case worth asking GAMEALIVE about.
    Q_INVOKABLE bool endedWithQuit() const { return m_EndedWithQuit; }
    Q_INVOKABLE QString hostUuid() const { return m_Computer ? m_Computer->uuid : QString(); }

    explicit Session(QSharedPointer<NvComputer> computer, NvApp& app, StreamingPreferences *preferences = nullptr);
    virtual ~Session();

    Q_INVOKABLE bool initialize(QQuickWindow* qtWindow);
    Q_INVOKABLE void start();
    Q_INVOKABLE void interrupt();

    // Give up on a launch that has not produced a picture yet — X behind the launch screen.
    // Same teardown as interrupt(), plus a mark so the segue knows the end that follows was
    // asked for and shows no error over it. Safe at any point: LiInterruptConnection() aborts
    // a handshake in progress, and a session that never started simply never runs.
    Q_INVOKABLE void cancelLaunch();
    // Phase Desk: ask the host for its existing display (mode 0) or a virtual display that
    // matches this screen (mode 1). For a virtual display the scaling it is asked for comes
    // from the Host scaling setting (StreamingPreferences::hostScale), worked out when the
    // session starts. Hosts that do not know these launch parameters ignore them.
    Q_INVOKABLE void setVirtualDisplayRequest(int mode) { m_PdVirtualDisplay = mode; }
    // The session shows a display the host makes for it: its own virtual display, or a Remote
    // Monitor. The Host scaling setting applies to such a display.
    bool usesHostMadeDisplay() const {
        // The host's own "Virtual Display" entry makes one too: without it that session kept the
        // scaling of an earlier one.
        const HostControl kind = hostControlKind(m_App.id, m_App.uuid, m_App.name);
        return m_PdVirtualDisplay == 1 || kind == HostControl::RemoteMonitor || kind == HostControl::VirtualDisplay;
    }
    // Started from a command line or shortcut that names no display: the host decides, and may
    // make one. It is told the scaling then too (without it, it takes an earlier session's).
    bool mayGetHostMadeDisplay() const {
        return usesHostMadeDisplay() ||
               (m_PdVirtualDisplay < 0 && hostControlKind(m_App.id, m_App.uuid, m_App.name) == HostControl::None);
    }
    // The codecs the host can stream for this session (ServerCodecModeSupport bits). A Desktop
    // session on a host with two GPUs is encoded by the GPU of the host's screen, which the
    // host may list on its own (NvComputer::desktopCodecModeSupport).
    int serverCodecModes() const;
    // The same list exactly as the host sent it, for the network library only.
    int rawServerCodecModes() const;
    // The main window's card said Resume: rejoin what the host runs (/resume), even when this
    // process's first look at the host did not see it running yet.
    Q_INVOKABLE void setForceResume(bool on) { m_ForceResume = on; }

    Q_PROPERTY(QStringList launchWarnings MEMBER m_LaunchWarnings NOTIFY launchWarningsChanged);

    static
    void getDecoderInfo(SDL_Window* window,
                        bool& isHardwareAccelerated, bool& isFullScreenOnly,
                        bool& isHdrSupported, QSize& maxResolution);

    static Session* get()
    {
        return s_ActiveSession;
    }

    Overlay::OverlayManager& getOverlayManager()
    {
        return m_OverlayManager;
    }

    // Host and app of this session — used by the live Stream Settings overlay to
    // resolve which profile layer (per-game / host profile / global) to save to.
    NvComputer* getComputer() const { return m_Computer.data(); }

    // The colour range this stream negotiated. PyroWave (6.4.0) carries none in its
    // bitstream, so its decoder stamps each frame with this one.
    int streamColorRange() const { return m_StreamConfig.colorRange; }

    // Whether THIS session runs VRR pacing — the snapshot, which the renderer can still
    // turn false by refusing it. The live Stream Settings overlay locks Frame pacing on it.
    bool isVrrActive() const { return m_PresentationSettings.enableVrr; }

    // Whether the user asked for VRR on this session, and — when it is not running — why
    // Session refused it or turned it off. The reason is a string literal behind an atomic
    // pointer: it can change mid-stream (display refresh changed) while the decoder thread
    // formats the overlay. nullptr when nothing was refused here.
    bool isVrrRequested() const { return m_VrrRequested; }
    const char* vrrInactiveReason() const { return m_VrrInactiveReason.load(); }
    const NvApp& getApp() const { return m_App; }

    // Show or hide the performance overlay — bound to the overlay hotkey
    // (Ctrl+Alt+Shift+S / Select+L1+R1+X).
    //
    // It used to cycle Off -> Minimal -> Default -> Full, because verbosity was the only
    // thing there was to choose. Since the content is picked line by line in Settings,
    // three levels would be three answers to a question the user has already answered, so
    // the key does the one thing left: shows it or hides it.
    void togglePerfOverlay()
    {
        const bool show = !m_Preferences->showPerfOverlay;
        // Apply to the live session preferences (which may be a per-game clone).
        m_Preferences->showPerfOverlay = show;
        // Persist on the GLOBAL singleton — not the session clone — so Settings >
        // Overlay stays in sync and we never write per-game overrides to the
        // global store.
        auto* global = StreamingPreferences::get();
        // This session's process read the settings when it started: read them again first,
        // or the save would undo what the main window changed since (see reload()). The
        // session button's place is this process's own, kept as it is.
        const double bx = global->sessionButtonX, by = global->sessionButtonY;
        global->reload();
        global->sessionButtonX = bx;
        global->sessionButtonY = by;
        global->showPerfOverlay = show;
        global->save();
        m_OverlayManager.setOverlayState(Overlay::OverlayDebug, show);
    }

    /** Accessors for thread-safe decoder stat reads (the codec test). */
    SDL_mutex*    decoderLock()  const { return m_DecoderLock;  }
    // True while Session is replacing the decoder after a renderer reset (6.0.0, §73.19).
    // Readers that can run inside a window-message pump on this thread — Qt timers — must
    // skip, because videoDecoder() is not a usable object for that whole stretch.
    bool          isReplacingVideoDecoder() const { return m_ReplacingVideoDecoder; }
    IVideoDecoder* videoDecoder() const { return m_VideoDecoder; }
    QString vrrCalibrationContext() const;

    void flushWindowEvents();

    void setShouldExit(bool quitHostApp = false);

    // The two ways out a user asks for from inside the stream (Quit session / Pause session
    // shortcuts): end the stream, and close the app on the host — or leave it running to be
    // resumed. Either answer overrides "Quit app on host after closing the stream", which is
    // left to decide every other way a stream ends (closing the window, a signal, a CLI
    // launch's default).
    void requestEnd(bool quitHostApp);
    // End the stream, then stop Phase Desk Host (the session menu's Stop Host).
    void requestStopHost();
    // The host is Phase Desk Host (it says its version in /serverinfo).
    bool hostIsPhaseDesk();
    // From any thread: bring the session window to the front, with the activation token the
    // main window was given ("Show Window"; empty off Wayland). Only pushes an SDL event.
    static void requestRaise(const QString& token);
    // The stream's size once the session is set up (0×0 before): for the main window's card.
    QSize streamSize() const { return QSize(m_StreamConfig.width, m_StreamConfig.height); }
    // Puts text on this computer's clipboard only: the shared clipboard does not send it on.
    void copyToLocalClipboard(const QString& text);

    // True if the last connection terminated because no video traffic ever
    // arrived from the host (ML_ERROR_NO_VIDEO_TRAFFIC). This is usually a
    // transient host warm-up race (virtual display / HDR / AV1 encoder not yet
    // producing frames on a cold game-session start), so the UI auto-retries once.
    Q_INVOKABLE bool wasNoVideoTraffic() const { return m_NoVideoTraffic; }

    // The same failure, but with audio having arrived first. Audio and video travel the
    // same way — UDP from the host to us — so the media path demonstrably works and the
    // fault is at the far end. The single definition of that diagnosis: it picks the error
    // message in clConnectionTerminated and suppresses the network advice in StreamSegue.
    Q_INVOKABLE bool hostSideVideoFailure() const { return m_NoVideoTraffic && m_AudioSampleCount > 0; }

    // Build a fresh Session for the same host+app, used to auto-resume after a
    // transient no-video failure. The new session resumes since the game session
    // already exists on the host.
    Q_INVOKABLE Session* createRetrySession();

    // True when the host started this session but sent no picture in the codec it
    // agreed to (no video, or the stream ended before the first frame), and offers a
    // simpler one: YUV 4:4:4 drops to 4:2:0 in the same codec first, then AV1 falls back
    // to HEVC, HEVC to H.264.
    // Some hosts list a codec their encoder can't actually produce; the retry from
    // createRetrySession() then uses the lower codec.
    Q_INVOKABLE bool codecFallbackAvailable() const;

    // --- Live "Stream Settings" reconfigure (4.4.0) ---
    // Request applying new stream parameters mid-session. Since the bitrate /
    // resolution / fps / HDR are negotiated only in the start SDP, this is done
    // host-agnostically by ending the current session and resuming with new
    // preferences (a brief reconnect "blip"). The params are stored and the
    // current connection is interrupted; StreamSegue then resumes via
    // createReconfiguredSession(). Frame pacing alone is client-side and must NOT
    // come through here (it's applied live without a reconnect).
    // videoCodecConfig: a StreamingPreferences::VideoCodecConfig, or -1 to keep the codec.
    Q_INVOKABLE void requestReconfigure(int width, int height, int fps,
                                        int bitrateKbps, bool enableHdr, int framePacingMode,
                                        int videoCodecConfig = -1, int hostScale = INT_MIN);
    Q_INVOKABLE bool hasPendingReconfigure() const { return m_HasPendingReconfigure; }
    Q_INVOKABLE Session* createReconfiguredSession();

    /**
     * The launch begins: raises the curtain with the app's name and emits launchReady(), which
     * lets the launch screen start the connection. Every launch path — app grid, CLI, resume —
     * builds a Session and hands it to StreamSegue, which calls this before initialize()/start().
     */
    Q_INVOKABLE void beginLaunch();

    /**
     * Brings the stream window on screen. It is created hidden and stays that way for the
     * whole launch, so that the curtain covering the wait is the QML one and only that one —
     * there is no handover between two renderings of the same screen, and therefore nothing
     * to keep aligned across resolutions, DPI settings and scaling factors.
     *
     * <p>Safe to call from any thread and before the window exists: it only records the
     * request and hands it to the SDL loop, which does the work at the top of an iteration
     * rather than re-entrantly from inside a message dispatch.</p>
     */
    /// @param onDemand the user asked for it (B / Esc), so show the window whether or not any
    ///        picture has arrived. The automatic reveal waits for the first frame instead —
    ///        see revealWindowNow() — but "show me now" has to mean now, including when the
    ///        answer is a black screen, because that is exactly when it gets pressed.
    Q_INVOKABLE void revealStreamWindow(bool onDemand = false);

    /// Called by whichever decoder path is live when the first frame of a session arrives.
    /// ⚠️ There are two, and both must call it: a pull renderer (the FFmpeg decoder, i.e. the
    /// normal path on Windows) never goes through Session::drSubmitDecodeUnit at all.
    static void notifyFirstFrame();

signals:
    /**
     * The stream window is now on screen, so whoever is still showing the curtain should
     * stop. Emitted on the SDL/main thread, after the window is up — never before, or the
     * desktop would show through in between.
     */
    void streamWindowRevealed();

    /** beginLaunch() is done: the launch screen may start the connection. */
    void launchReady();

    void stageStarting(QString stage);

    void stageFailed(QString stage, int errorCode, QString failingPorts);

    void connectionStarted();

    void displayLaunchError(QString text);

    // 5.9.0. The host answered the launch with HTTP 410: not a failure but a finished action
    // (Terminate, Disconnect) or a request to confirm by launching the same entry again. Apollo
    // established the convention and Vibeshine / Vibepollo 2.0 use it for their host controls.
    void launchNotice(QString text, bool needsConfirmation);

    void quitStarting();

    void sessionFinished(int portTestResult);

    void launchWarningsChanged();

private:
    void exec();

    void handleConnectionTerminated(int errorCode);

    void dispatchDeferredCleanup();

    bool startConnectionAsync();

    bool validateLaunch(SDL_Window* testWindow);

    void refreshHostCapabilities();

    void emitLaunchWarning(QString text);

    bool populateDecoderProperties(SDL_Window* window);

    void snapshotPresentationSettings(SDL_Window* window);

    IAudioRenderer* createAudioRenderer(const POPUS_MULTISTREAM_CONFIGURATION opusConfig);

    bool initializeAudioRenderer();

    bool testAudio(int audioConfiguration);

    int getAudioRendererCapabilities(int audioConfiguration);

    // How many of the stream window's pixels at its right and bottom the pointer can't get past

    // (the screen's scale): the input handler counts them as the edge.

    void updatePointerEdgeBand();


    void getWindowDimensions(int desiredWidth, int desiredHeight, bool onlyPixelPerfect,
                             int& x, int& y,
                             int& width, int& height);

    void toggleFullscreen();

    /** Does the actual reveal. SDL loop only — never call it from a Qt callback. */
    void revealWindowNow();

    void notifyMouseEmulationMode(bool enabled);

    void updateOptimalWindowDisplayMode();

    enum class DecoderAvailability {
        None,
        Software,
        Hardware
    };

    static
    DecoderAvailability getDecoderAvailability(SDL_Window* window,
                                               StreamingPreferences::VideoDecoderSelection vds,
                                               int videoFormat, int width, int height, int frameRate);

    static
    bool chooseDecoder(StreamingPreferences::VideoDecoderSelection vds,
                       SDL_Window* window, int videoFormat, int width, int height,
                       int frameRate, bool enableVsync, bool enableFramePacing,
                       bool testOnly,
                       IVideoDecoder*& chosenDecoder,
                       int framePacingMode = 0,
                       bool fractionalVsync = false,
                       // VRR (6.0.0): enableVrr is the request, effectiveVrr the answer —
                       // the renderer can still refuse it. vrrDisplayRefreshHz is strict:
                       // zero means the session was never qualified for VRR.
                       bool enableVrr = false, int vrrDisplayRefreshHz = 0,
                       bool* effectiveVrr = nullptr, bool smoothVrrFrameTiming = true,
                       int vrrLatencyMode = 0);

    static
    void clStageStarting(int stage);

    static
    void clStageFailed(int stage, int errorCode);

    static
    void clConnectionTerminated(int errorCode);

    static
    void clRumble(unsigned short controllerNumber, unsigned short lowFreqMotor, unsigned short highFreqMotor);

    static
    void clConnectionStatusUpdate(int connectionStatus);

    static
    void clSetHdrMode(bool enabled);

    static
    void clRumbleTriggers(uint16_t controllerNumber, uint16_t leftTrigger, uint16_t rightTrigger);

    static
    void clSetMotionEventState(uint16_t controllerNumber, uint8_t motionType, uint16_t reportRateHz);

    static
    void clSetControllerLED(uint16_t controllerNumber, uint8_t r, uint8_t g, uint8_t b);

    static
    void clSetAdaptiveTriggers(uint16_t controllerNumber, uint8_t eventFlags, uint8_t typeLeft, uint8_t typeRight, uint8_t *left, uint8_t *right);

    static
    void clPointerState(bool hidden, int x, int y, int refWidth, int refHeight);

    static
    int arInit(int audioConfiguration,
               const POPUS_MULTISTREAM_CONFIGURATION opusConfig,
               void* arContext, int arFlags);

    static
    void arCleanup();

    static
    void arDecodeAndPlaySample(char* sampleData, int sampleLength);

    static
    int drSetup(int videoFormat, int width, int height, int frameRate, void*, int);

    static
    void drCleanup();

    static
    int drSubmitDecodeUnit(PDECODE_UNIT du);

    struct PresentationSettings {
        bool effectiveVsync = false;
        bool enableFramePacing = false;
        bool enableVrr = false;
        int vrrLatencyMode = 0;
        bool smoothVrrFrameTiming = true;
        // Resolved in snapshotPresentationSettings(): the §64 cascade, and off whenever
        // VRR is on — the two are mutually exclusive.
        bool fractionalVsync = false;
        int refreshRate = 0;
        StreamingPreferences::WindowMode effectiveWindowMode = StreamingPreferences::WM_WINDOWED;
        StreamingPreferences::VideoDecoderSelection decoderSelection = StreamingPreferences::VDS_AUTO;
    };

    StreamingPreferences* m_Preferences;
    PresentationSettings m_PresentationSettings;
    bool m_VrrRequested = false;
    std::atomic<const char*> m_VrrInactiveReason{nullptr};
    // Main thread only, like its one reader (SessionTelemetrySampler): the re-entrancy it
    // guards against is on the same thread, so there is nothing to synchronise.
    bool m_ReplacingVideoDecoder = false;
    bool m_IsFullScreen;
    SupportedVideoFormatList m_SupportedVideoFormats; // Sorted in order of descending priority
    STREAM_CONFIGURATION m_StreamConfig;
    DECODER_RENDERER_CALLBACKS m_VideoCallbacks;
    AUDIO_RENDERER_CALLBACKS m_AudioCallbacks;
    QSharedPointer<NvComputer> m_Computer;
    NvApp m_App;
    SDL_Window* m_Window;

    // The window is created hidden and revealed when the launch is over. Both flags belong
    // to the SDL loop and are only touched there; m_RevealRequested is the one crossing over
    // from the Qt side, so it is the only one that has to be atomic.
    QAtomicInt m_RevealRequested { 0 };
    // Set by the decode thread on the first unit in, read by the SDL loop.
    QAtomicInt m_FirstFrameSeen { 0 };
    // The user pressed B/Esc, so the wait for a first frame no longer applies.
    bool m_RevealOnDemand = false;
    bool m_WindowRevealed = false;
    bool m_CaptureOnReveal = false;

    IVideoDecoder* m_VideoDecoder;
    SDL_mutex* m_DecoderLock;
    bool m_AudioMuted;
    Uint32 m_FullScreenFlag;
    QQuickWindow* m_QtWindow;
    bool m_UnexpectedTermination;
    bool m_NoVideoTraffic = false;
    // The ports named in the "no video" message, kept until the connectivity test has run.
    QString m_NoVideoPorts;
    // The host started the session but ended it, or sent nothing, before a single picture.
    bool m_HostSentNoPicture = false;
    // Set from the launch/resume response: the host is capturing a virtual display.
    // Only used to name the right suspect when no video ever arrives.
    bool m_HostVirtualDisplay = false;
    int m_PdVirtualDisplay = -1;
    int m_PdDisplayScale = 0;
    bool m_ForceResume = false;
    // Pending live-reconfigure request (4.4.0). Applied via a resume reconnect.
    bool m_HasPendingReconfigure = false;
    int m_RcWidth = 0, m_RcHeight = 0, m_RcFps = 0, m_RcBitrateKbps = 0, m_RcFramePacing = 0;
    int m_RcVideoCodec = -1;
    int m_RcHostScale = INT_MIN;   // INT_MIN: unchanged
    bool m_RcEnableHdr = false;
    int m_TerminationErrorCode;
    SdlInputHandler* m_InputHandler;
    int m_MouseEmulationRefCount;
    int m_FlushingWindowEventsRef;
    QStringList m_LaunchWarnings;
    bool m_ShouldExit;

    // What requestEnd() asked for: -1 = nothing (the preference decides), 0 = keep the host
    // app running, 1 = quit it. Written on the main thread before the SDL_QUIT that ends the
    // loop, read by the cleanup task that the loop's end starts.
    int m_HostAppOnEnd = -1;  // 2: keep the app, and stop Phase Desk Host after the stream

    bool m_AsyncConnectionSuccess;
    int m_PortTestResults;

    int m_ActiveVideoFormat = 0;  // 0 until the decoder is set up
    int m_ActiveVideoWidth;
    int m_ActiveVideoHeight;
    int m_ActiveVideoFrameRate;

    OpusMSDecoder* m_OpusDecoder;
    IAudioRenderer* m_AudioRenderer;
    OPUS_MULTISTREAM_CONFIGURATION m_ActiveAudioConfig;
    OPUS_MULTISTREAM_CONFIGURATION m_OriginalAudioConfig;
    int m_AudioSampleCount;
    Uint32 m_DropAudioEndTime;

    Overlay::OverlayManager m_OverlayManager;
    // True while the status corner shows a timed notice and nothing has written over it
    // since. Cleared from the connection-status callback (another thread), hence atomic.
    std::atomic<bool>        m_ClipboardNoticeShown{false};
    // The clipboard shared over the host's /actions/clipboard. Lives on the SDL loop's thread,
    // from the loop's start to its end; its notice is hidden by the loop, Qt being paused then.
    HostClipboard*           m_HostClipboard          = nullptr;
    Uint64                   m_HostClipNoticeUntil    = 0;
    void                     showTimedNotice(const QString& text);
    // This computer's battery, checked by the SDL loop: a notice at 20% and 10% on battery.
    Uint64                   m_BatteryNextCheck       = 0;
    int                      m_BatteryWarnedAt        = 101;
    bool                     m_EventLoopDone          = false;   // exec()'s loop has returned
    // Set by the cleanup task before it emits sessionFinished (see hostAppStillRunning()).
    bool                     m_HostAppStillRunning    = false;
    bool                     m_EndedWithQuit          = false;
    LaunchCurtain            m_Curtain;

    // ── The per-host codec test (backend/codectest.h) ────────────────────────────────────
    // Under Automatic: puts the codec this host's test chose (or the next one to try) first,
    // once validateLaunch() has left only what both sides can stream.
    void                     applyCodecTest();
    // From Automatic's decoder probe: a codec chosen while this PC decoded it in hardware is
    // tested again once it no longer does.
    bool                     m_AutoAv1Hardware        = false;
    bool                     m_AutoHevcHardware       = false;
    bool                     m_CodecTestOn            = false;   // a tester watches this stream
    CodecTest::Kind          m_CodecTestKind          = CodecTest::Kind::Desktop;
    CodecTest::Record        m_CodecTestRecord;
    CodecTest::Plan          m_CodecTestPlan;
    // Made when the SDL loop starts and ticked by it; deleted when the loop ends.
    CodecTester*             m_CodecTester            = nullptr;

    // The user pressed X behind the launch screen. Read by the segue when the session ends, so
    // a cancellation is not dressed up as a failure.
    bool m_LaunchCancelled = false;

    static CONNECTION_LISTENER_CALLBACKS k_ConnCallbacks;
    static Session* s_ActiveSession;
    static QSemaphore s_ActiveSessionSemaphore;
};
