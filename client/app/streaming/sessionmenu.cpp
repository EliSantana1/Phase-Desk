#include "sessionmenu.h"

#include "settings/appsettings.h"
#include "settings/streamingpreferences.h"
#include "settings/videooptions.h"
#include "streaming/input/input.h"
#include "streaming/session.h"
#include "backend/nvcomputer.h"
#include "backend/sessionlink.h"
#include "streaming/wayland/pdactivate.h"
#include "settings/shortcutmanager.h"

#include <QQuickWindow>
#include <Limelight.h>

#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QReadLocker>
#include <QSettings>
#include <algorithm>
#include <functional>

using namespace Overlay;

namespace {

// Windows virtual-key codes, as the host takes them.
const short VK_LCONTROL_ = 0xA2;
const short VK_LMENU_ = 0xA4;
const short VK_LSHIFT_ = 0xA0;
const short VK_LWIN_ = 0x5B;
const short VK_DELETE_ = 0x2E;
const short VK_TAB_ = 0x09;
const short VK_F4_ = 0x73;
const short VK_L_ = 0x4C;
const short VK_SNAPSHOT_ = 0x2C;

const int kBitratePresetsMbps[] = { 5, 10, 15, 20, 30, 40, 50, 60, 80, 100, 150, 200, 300, 400, 500,
                                    800, 1000, 1500, 2000, 3000 };
const int kButtonSizes[] = { 24, 32, 40, 48, 56, 64, 72 };

// The button's showing on every connect: faded in over this long, held, faded out.
const Uint64 kIntroInMs = 250, kIntroHoldMs = 2000, kIntroOutMs = 800;

// Since this session window connected: a reconnect (new settings) does not restart it.
QElapsedTimer s_SessionClock;

// 0..1 eased both ways, for the fades.
double ease(double t)
{
    t = qBound(0.0, t, 1.0);
    return t * t * (3 - 2 * t);
}

// The shortcut that opens the menu, as Settings → Shortcuts has it ("Ctrl+Alt+Shift+O"), and
// the controller's, when there is one.
QString menuShortcut()
{
    return ShortcutManager::shortcutText(ShortcutManager::KB_STREAM_SETTINGS);
}
QString menuPadShortcut()
{
    return ShortcutManager::padShortcutText(ShortcutManager::PAD_STREAM_SETTINGS);
}

QString codecName(int vcc)
{
    switch (vcc) {
    case StreamingPreferences::VCC_FORCE_H264:     return QObject::tr("H.264");
    case StreamingPreferences::VCC_FORCE_HEVC:     return QObject::tr("HEVC");
    case StreamingPreferences::VCC_FORCE_AV1:      return QObject::tr("AV1");
    case StreamingPreferences::VCC_FORCE_PYROWAVE: return QObject::tr("PyroWave");
    default:                                       return QObject::tr("Automatic");
    }
}

QString formatName(int videoFormat)
{
    if (videoFormat & (VIDEO_FORMAT_PYROWAVE | VIDEO_FORMAT_PYROWAVE_444 | VIDEO_FORMAT_PYROWAVE_HDR10)) return QStringLiteral("PyroWave");
    if (videoFormat & VIDEO_FORMAT_MASK_AV1) return QStringLiteral("AV1");
    if (videoFormat & VIDEO_FORMAT_MASK_H265) return QStringLiteral("HEVC");
    if (videoFormat & VIDEO_FORMAT_MASK_H264) return QStringLiteral("H.264");
    return QString();
}

QString mbps(int kbps) { return QObject::tr("%1 Mbps").arg(qRound(kbps / 1000.0)); }
QString res(int w, int h) { return QStringLiteral("%1 × %2").arg(w).arg(h); }
QStringList sizes3() { return { QObject::tr("Small"), QObject::tr("Medium"), QObject::tr("Large") }; }

bool compatibilityOn()
{
    // Settings → About → Compatibility Options.
    const QVariant v = QSettings().value(QStringLiteral("phasedesk/compat"), false);
    return v.toBool() || v.toString() == QLatin1String("true");
}

// Where this session's stream settings are kept: the app's own (per-game) settings when it has
// some, this computer's active connection profile, or the app's settings.
enum Target { T_GAME, T_HOST, T_GLOBAL };
Target targetFor(Session* s, int* slot)
{
    NvComputer* c = s->getComputer();
    if (c != nullptr) {
        if (AppSettingsManager::get()->hasOverride(c->uuid, s->getApp().id)) return T_GAME;
        const int a = HostProfileManager::get()->active(c->uuid);
        if (a >= 0) { if (slot) *slot = a; return T_HOST; }
    }
    return T_GLOBAL;
}

} // namespace

SessionMenu::SessionMenu(StreamingPreferences* prefs, SdlInputHandler* input)
    : m_Prefs(prefs), m_Input(input)
{
    if (!s_SessionClock.isValid()) {
        s_SessionClock.start();
    }
}

// ── Open and close ─────────────────────────────────────────────────────────────────────────

void SessionMenu::open(bool fromKeys)
{
    Session* session = Session::get();
    if (m_Open || session == nullptr) {
        return;
    }
    // What runs now: the values the menu starts from, and what "changed" is measured against.
    StreamingPreferences* sp = session->m_Preferences;
    int w, h, fps, kbps;
    sp->resolveForScreen(w, h, fps, kbps);
    m_W = m_BaseW = w;
    m_H = m_BaseH = h;
    m_Fps = m_BaseFps = fps;
    m_Kbps = m_BaseKbps = kbps;
    m_Codec = m_BaseCodec = int(sp->videoCodecConfig);
    m_Hdr = m_BaseHdr = sp->enableHdr;
    m_Pacing = m_BasePacing = int(sp->framePacingMode);
    m_HostScale = m_BaseHostScale = sp->hostScale;
    m_HostScaleValues = { StreamingPreferences::HS_MATCH };
    m_HostScaleValues += StreamingPreferences::hostScalePercentages();
    m_HostScaleValues.append(StreamingPreferences::HS_HOST);

    m_ResValues = VideoOptions::resolutions();
    if (!m_ResValues.contains(QSize(w, h))) m_ResValues.append(QSize(w, h));
    std::sort(m_ResValues.begin(), m_ResValues.end(), [](const QSize& a, const QSize& b) {
        return qint64(a.width()) * a.height() < qint64(b.width()) * b.height();
    });
    m_FpsValues = VideoOptions::frameRates();
    if (!m_FpsValues.contains(fps)) m_FpsValues.append(fps);
    std::sort(m_FpsValues.begin(), m_FpsValues.end());
    m_CodecValues = { StreamingPreferences::VCC_AUTO, StreamingPreferences::VCC_FORCE_H264,
                      StreamingPreferences::VCC_FORCE_HEVC, StreamingPreferences::VCC_FORCE_AV1 };
#if defined(HAVE_PYROWAVE)
    m_CodecValues.append(StreamingPreferences::VCC_FORCE_PYROWAVE);
#endif
    if (!m_CodecValues.contains(m_Codec)) m_CodecValues.append(m_Codec);
    refreshBitrates();

    // The pointer is the user's while the menu is open: in remote desktop mouse mode the
    // capture stays and only the cursor shows; otherwise the capture is let go.
    m_HadCapture = m_Input->isCaptureActive();
    m_CursorBefore = SDL_ShowCursor(SDL_QUERY);
    if (SDL_GetRelativeMouseMode()) {
        m_Input->setCaptureActive(false);
    }
    SDL_ShowCursor(SDL_ENABLE);
    // Keys held as the menu opened must not stay down on the host.
    m_Input->raiseAllKeys();

    m_Open = true;
    m_ShowFocus = fromKeys;
    m_Column = 0;
    m_Focus = selectableColumn(0).value(0, -1);
    m_Hover = m_Choice = m_ChoiceFocus = m_ChoiceHover = -1;
    m_Confirm = C_NONE;
    session->getOverlayManager().setOverlayState(OverlaySessionMenu, true);
    render();
    showButton();
}

void SessionMenu::close()
{
    if (!m_Open) {
        return;
    }
    Session* session = Session::get();
    m_Open = false;
    m_Choice = -1;
    m_Confirm = C_NONE;
    if (session != nullptr) {
        session->getOverlayManager().setOverlayState(OverlaySessionMenu, false);
    }

    // The pointer back as it was.
    if (m_HadCapture && !m_Input->isCaptureActive()) {
        m_Input->setCaptureActive(true);
    }
    if (!SDL_GetRelativeMouseMode()) {
        SDL_ShowCursor(m_CursorBefore);
    }
    showButton();

    // The stream settings changed here, in one reconnect.
    if (session != nullptr && streamChangeCount() > 0) {
        session->requestReconfigure(m_W, m_H, m_Fps, m_Kbps, m_Hdr, m_Pacing,
                                    m_Codec != m_BaseCodec ? m_Codec : -1,
                                    m_HostScale != m_BaseHostScale ? m_HostScale : INT_MIN);
    }
}

void SessionMenu::refreshBitrates()
{
    // The presets the codec allows, and the values that run and are chosen, wherever they are.
    const int max = StreamingPreferences::getMaxBitrate(m_Codec);
    m_BitrateValues.clear();
    for (int m : kBitratePresetsMbps) if (m * 1000 <= max) m_BitrateValues.append(m * 1000);
    if (!m_BitrateValues.contains(m_BaseKbps) && m_BaseKbps <= max) m_BitrateValues.append(m_BaseKbps);
    if (!m_BitrateValues.contains(m_Kbps)) m_BitrateValues.append(m_Kbps);
    std::sort(m_BitrateValues.begin(), m_BitrateValues.end());
}

int SessionMenu::streamChangeCount() const
{
    return (m_W != m_BaseW || m_H != m_BaseH) + (m_Fps != m_BaseFps) + (m_Kbps != m_BaseKbps)
            + (m_Codec != m_BaseCodec) + (m_Hdr != m_BaseHdr) + (m_Pacing != m_BasePacing)
            + (m_HostScale != m_BaseHostScale);
}

bool SessionMenu::pacingLocked() const
{
    // Frame pacing does nothing without V-Sync, and VRR paces on its own.
    Session* s = Session::get();
    return s == nullptr || !s->m_Preferences->enableVsync || s->isVrrActive();
}

// ── The button ──────────────────────────────────────────────────────────────────────────────

void SessionMenu::showButton()
{
    Session* session = Session::get();
    if (session == nullptr) {
        return;
    }
    OverlayManager& om = session->getOverlayManager();
    const bool intro = m_IntroOpacity >= 0 && m_Prefs->sessionButtonShow == StreamingPreferences::SBS_HOVER;
    const bool visible = m_Prefs->sessionButton && !OverlayManager::viewportSize().isEmpty() &&
            (m_Prefs->sessionButtonShow == StreamingPreferences::SBS_ALWAYS || m_ButtonHover || m_Dragging || m_Open || intro);
    om.setOverlayState(OverlaySessionButton, visible);
    if (visible) {
        const bool lit = m_ButtonHover || m_Dragging || m_Open;
        om.updateSessionButton(lit, lit ? -1 : intro ? m_IntroOpacity : -1);
    }
}

// The display's scale: its mode in pixels over its bounds, which SDL gives in the desktop's
// (scaled) coordinates on Wayland, so 2304 px over 1355 is 170%. Where bounds are in pixels
// (X11, Windows), the system DPI says it. 0 when neither is known.
static double displayScale(int display)
{
    if (display < 0) return 0;
    SDL_DisplayMode mode;
    SDL_Rect bounds;
    if (SDL_GetDesktopDisplayMode(display, &mode) == 0 && SDL_GetDisplayBounds(display, &bounds) == 0
            && bounds.w > 0 && mode.w > bounds.w) {
        return double(mode.w) / bounds.w;
    }
    float ddpi = 0;
    if (SDL_GetDisplayDPI(display, &ddpi, nullptr, nullptr) == 0 && ddpi > 0) {
#ifdef Q_OS_DARWIN
        return ddpi / 72.0;
#else
        return ddpi / 96.0;
#endif
    }
    return 0;
}

void SessionMenu::tick()
{
    const QSize vp = OverlayManager::viewportSize();
    const int bar = OverlayManager::statsBarBottom();
    const int display = Session::get() && Session::get()->m_Window
            ? SDL_GetWindowDisplayIndex(Session::get()->m_Window) : -1;
    bool redraw = false;
    if (display != m_LastDisplay) {
        m_LastDisplay = display;
        OverlayManager::setDisplayScale(displayScale(display));
        redraw = !vp.isEmpty();
    }
    if (vp != m_LastViewport || bar != m_LastBarBottom) {
        m_LastViewport = vp;
        m_LastBarBottom = bar;
        redraw = !vp.isEmpty();
    }

    // The button's showing on every connect (the first and every reconnect after new
    // settings): once the picture is up it fades in, stays a moment and fades out, so the user
    // sees where a button that only shows under the pointer is. Drawn every few ms while it
    // runs (animating() wakes the session loop for it).
    Session* session = Session::get();
    if (!m_IntroDone && session != nullptr && session->m_WindowRevealed && !vp.isEmpty()) {
        const Uint64 now = SDL_GetTicks64();
        if (!m_Prefs->sessionButton || m_Prefs->sessionButtonShow != StreamingPreferences::SBS_HOVER) {
            m_IntroDone = true;
        }
        else {
            if (m_IntroStart == 0) m_IntroStart = now;
            const Uint64 e = now - m_IntroStart;
            if (e >= kIntroInMs + kIntroHoldMs + kIntroOutMs) {
                m_IntroOpacity = -1;
                m_IntroDone = true;
            }
            else if (e < kIntroInMs) {
                m_IntroOpacity = ease(double(e) / kIntroInMs);
            }
            else if (e < kIntroInMs + kIntroHoldMs) {
                m_IntroOpacity = 1.0;
            }
            else {
                m_IntroOpacity = 1.0 - ease(double(e - kIntroInMs - kIntroHoldMs) / kIntroOutMs);
            }
            // The hold needs no redraw after its first frame.
            if (m_IntroOpacity != m_IntroDrawn) {
                m_IntroDrawn = m_IntroOpacity;
                redraw = true;
            }
        }
    }

    if (redraw) {
        showButton();
        if (m_Open) render();
    }
}

bool SessionMenu::animating() const
{
    // Until it has run: before the picture is up there is nothing to draw, but the loop must
    // not sleep a whole second past the moment it is.
    return !m_IntroDone && m_Prefs->sessionButton && m_Prefs->sessionButtonShow == StreamingPreferences::SBS_HOVER;
}

void SessionMenu::setButtonHover(bool hover)
{
    if (hover == m_ButtonHover) {
        return;
    }
    m_ButtonHover = hover;
    // Over the button the local pointer shows, so it can be aimed; the host's cursor is
    // under it, in the video.
    if (!m_Open && !SDL_GetRelativeMouseMode()) {
        if (hover) {
            m_CursorBefore = SDL_ShowCursor(SDL_QUERY);
            SDL_ShowCursor(SDL_ENABLE);
        }
        else {
            SDL_ShowCursor(m_CursorBefore);
        }
    }
    showButton();
}

QPoint SessionMenu::toViewport(int x, int y) const
{
    int winW = 0, winH = 0;
    SDL_GetWindowSize(m_Input->m_Window, &winW, &winH);
    const QSize vp = OverlayManager::viewportSize();
    if (winW <= 0 || winH <= 0 || vp.isEmpty()) {
        return QPoint(x, y);
    }
    return QPoint(qRound(double(x) * vp.width() / winW), qRound(double(y) * vp.height() / winH));
}

void SessionMenu::moveButtonTo(const QPoint& pointer)
{
    const QSize vp = OverlayManager::viewportSize();
    if (vp.isEmpty()) {
        return;
    }
    const QPoint c = pointer + m_PressOffset;
    m_Prefs->sessionButtonX = qBound(0.0, double(c.x()) / vp.width(), 1.0);
    m_Prefs->sessionButtonY = qBound(0.0, double(c.y()) / vp.height(), 1.0);
    showButton();
    if (m_Open) render();       // the menu follows the button
}

bool SessionMenu::overButton(const QPoint& p) const
{
    if (!m_Prefs->sessionButton) {
        return false;
    }
    const QSize vp = OverlayManager::viewportSize();
    if (vp.isEmpty()) {
        return false;
    }
    const SDL_Rect r = OverlayManager::sessionButtonRect(vp.width(), vp.height());
    return QRect(r.x, r.y, r.w, r.h).contains(p);
}

const OverlayMenuHit* SessionMenu::hitAt(const QPoint& p, QVector<OverlayMenuHit>& hits) const
{
    Session* session = Session::get();
    if (session == nullptr) {
        return nullptr;
    }
    hits = session->getOverlayManager().menuHits();
    // The last drawn is on top (an open list over the rows); the panel itself only last.
    for (int i = hits.size() - 1; i >= 0; i--) {
        if (hits[i].kind != OverlayMenuHit::Panel && hits[i].rect.contains(p)) return &hits[i];
    }
    for (const OverlayMenuHit& h : hits) {
        if (h.kind == OverlayMenuHit::Panel && h.rect.contains(p)) return &h;
    }
    return nullptr;
}

bool SessionMenu::pointerMotion(int x, int y)
{
    if (SDL_GetRelativeMouseMode() && !m_Open) {
        return false;       // a locked pointer has no place: the shortcut opens the menu then
    }
    const QPoint p = toViewport(x, y);

    if (m_ButtonPressed) {
        const int threshold = qMax(4, qRound(OverlayManager::viewportSize().height() / 1080.0 * 6));
        if (!m_Dragging && (p - m_PressAt).manhattanLength() > threshold) {
            m_Dragging = true;
        }
        if (m_Dragging) {
            moveButtonTo(p);
        }
        return true;
    }

    if (m_Open) {
        QVector<OverlayMenuHit> hits;
        const OverlayMenuHit* h = hitAt(p, hits);
        int hover = -1, choiceHover = -1, confirmHover = -1;
        if (h != nullptr) {
            if (h->kind == OverlayMenuHit::Item) hover = h->id;
            else if (h->kind == OverlayMenuHit::Option) choiceHover = h->id;
            else if (h->kind == OverlayMenuHit::ConfirmButton) confirmHover = h->id;
        }
        if (hover != m_Hover || choiceHover != m_ChoiceHover || confirmHover != m_ConfirmHover) {
            m_Hover = hover;
            m_ChoiceHover = choiceHover;
            m_ConfirmHover = confirmHover;
            render();
        }
        setButtonHover(overButton(p));
        return true;
    }

    setButtonHover(overButton(p));
    return false;
}

bool SessionMenu::pointerButton(int x, int y, bool down)
{
    if (SDL_GetRelativeMouseMode() && !m_Open) {
        return false;
    }
    return press(toViewport(x, y), down);
}

bool SessionMenu::press(const QPoint& p, bool down)
{
    if (!down && m_ButtonPressed) {
        m_ButtonPressed = false;
        if (m_Dragging) {
            // The new place becomes the button's place.
            m_Dragging = false;
            m_Prefs->saveSessionButtonPosition();
            showButton();
        }
        else if (m_Open) {
            close();
        }
        else {
            open(false);
        }
        return true;
    }

    if (down && overButton(p)) {
        const QSize vp = OverlayManager::viewportSize();
        const SDL_Rect r = OverlayManager::sessionButtonRect(vp.width(), vp.height());
        m_ButtonPressed = true;
        m_Dragging = false;
        m_PressAt = p;
        m_PressOffset = QPoint(r.x + r.w / 2, r.y + r.h / 2) - p;
        return true;
    }

    if (!m_Open) {
        return false;
    }
    if (!down) {
        return true;        // the release of a click the menu took
    }

    QVector<OverlayMenuHit> hits;
    const OverlayMenuHit* h = hitAt(p, hits);
    if (h == nullptr) {
        // Outside: closes what is open, the menu last.
        if (m_Confirm != C_NONE) { m_Confirm = C_NONE; render(); }
        else if (m_Choice >= 0) { m_Choice = -1; render(); }
        else close();
        return true;
    }
    switch (h->kind) {
    case OverlayMenuHit::ConfirmButton: runConfirmed(h->id); break;
    case OverlayMenuHit::Option:        pickOption(h->id);   break;
    case OverlayMenuHit::Item:
        if (m_Choice >= 0 && m_Choice != h->id) { m_Choice = -1; }
        runItem(h->id);
        break;
    default:
        if (m_Choice >= 0) { m_Choice = -1; render(); }
        break;
    }
    return true;
}

bool SessionMenu::touch(float nx, float ny, bool down, bool motion)
{
    // Touch has no hover: a finger on the button (a tap opens the menu, a press-and-move
    // drags it) or on the open menu.
    const QSize vp = OverlayManager::viewportSize();
    if (vp.isEmpty()) {
        return false;
    }
    const QPoint p(qRound(nx * vp.width()), qRound(ny * vp.height()));
    if (motion) {
        if (m_ButtonPressed) {
            const int threshold = qMax(6, qRound(vp.height() / 1080.0 * 12));
            if (!m_Dragging && (p - m_PressAt).manhattanLength() > threshold) m_Dragging = true;
            if (m_Dragging) moveButtonTo(p);
            return true;
        }
        return m_Open;
    }
    if (down) {
        if (m_Open || overButton(p)) {
            m_TouchOwned = true;
            return press(p, true);
        }
        return false;
    }
    if (!m_TouchOwned) {
        return false;
    }
    m_TouchOwned = false;
    return press(p, false);
}

// ── Keyboard and controller ─────────────────────────────────────────────────────────────────

QVector<int> SessionMenu::selectableColumn(int column) const
{
    QVector<int> ids;
    const OverlayMenu m = buildModel();
    for (const OverlayMenuSection& sec : m.columns[column]) {
        for (const OverlayMenuItem& it : sec.items) {
            if (it.kind != OverlayMenuItem::Info && !it.dimmed) ids.append(it.id);
        }
    }
    return ids;
}

void SessionMenu::navUp()
{
    if (m_Confirm != C_NONE) return;
    if (!m_ShowFocus && m_Choice < 0) { m_ShowFocus = true; render(true); return; }
    if (m_Choice >= 0) {
        m_ChoiceFocus = qMax(0, m_ChoiceFocus - 1);
        render();
        return;
    }
    const QVector<int> ids = selectableColumn(m_Column);
    const int i = ids.indexOf(m_Focus);
    m_Focus = ids.value(qMax(0, i - 1), m_Focus);
    render(true);
}

void SessionMenu::navDown()
{
    if (m_Confirm != C_NONE) return;
    if (!m_ShowFocus && m_Choice < 0) { m_ShowFocus = true; render(true); return; }
    if (m_Choice >= 0) {
        int current = -1;
        const int n = optionsFor(m_Choice, &current).size();
        m_ChoiceFocus = qMin(n - 1, m_ChoiceFocus + 1);
        render();
        return;
    }
    const QVector<int> ids = selectableColumn(m_Column);
    const int i = ids.indexOf(m_Focus);
    m_Focus = ids.value(qMin(ids.size() - 1, i + 1), m_Focus);
    render(true);
}

void SessionMenu::navLeft()
{
    if (m_Confirm != C_NONE) {
        m_ConfirmFocus = qMax(0, m_ConfirmFocus - 1);
        render();
        return;
    }
    if (!m_ShowFocus && m_Choice < 0) { m_ShowFocus = true; render(true); return; }
    if (m_Choice >= 0 || m_Column == 0) return;
    const int at = selectableColumn(1).indexOf(m_Focus);
    m_Column = 0;
    const QVector<int> ids = selectableColumn(0);
    m_Focus = ids.value(qBound(0, at, ids.size() - 1), -1);
    render(true);
}

void SessionMenu::navRight()
{
    if (m_Confirm != C_NONE) {
        const int n = buildModel().confirmButtons.size();
        m_ConfirmFocus = qMin(n - 1, m_ConfirmFocus + 1);
        render();
        return;
    }
    if (!m_ShowFocus && m_Choice < 0) { m_ShowFocus = true; render(true); return; }
    if (m_Choice >= 0 || m_Column == 1) return;
    const int at = selectableColumn(0).indexOf(m_Focus);
    m_Column = 1;
    const QVector<int> ids = selectableColumn(1);
    m_Focus = ids.value(qBound(0, at, ids.size() - 1), -1);
    render(true);
}

void SessionMenu::activate()
{
    if (m_Confirm != C_NONE) {
        runConfirmed(m_ConfirmFocus);
    }
    else if (m_Choice >= 0) {
        pickOption(m_ChoiceFocus);
    }
    else if (!m_ShowFocus) {
        m_ShowFocus = true;
        render(true);
    }
    else if (m_Focus >= 0) {
        runItem(m_Focus);
    }
}

void SessionMenu::back()
{
    if (m_Confirm != C_NONE) { m_Confirm = C_NONE; render(); }
    else if (m_Choice >= 0) { m_Choice = -1; render(); }
    else close();
}

void SessionMenu::scroll(int steps)
{
    Session* session = Session::get();
    if (m_Open && session != nullptr) {
        session->getOverlayManager().scrollMenu(steps);
    }
}

// ── Keys ────────────────────────────────────────────────────────────────────────────────────

void SessionMenu::sendChord(const QVector<short>& vks)
{
    // Down in order with the modifiers held so far, up in reverse.
    m_Input->raiseAllKeys();
    char mods = 0;
    auto modFor = [](short vk) -> char {
        if (vk == VK_LCONTROL_) return MODIFIER_CTRL;
        if (vk == VK_LMENU_) return MODIFIER_ALT;
        if (vk == VK_LSHIFT_) return MODIFIER_SHIFT;
        if (vk == VK_LWIN_) return MODIFIER_META;
        return 0;
    };
    auto ext = [](short vk) -> char { return vk == VK_DELETE_ ? MODIFIER_EXTENDED : 0; };
    for (short vk : vks) {
        mods |= modFor(vk);
        LiSendKeyboardEvent2(vk, KEY_ACTION_DOWN, mods | ext(vk), 0);
    }
    for (int i = vks.size() - 1; i >= 0; i--) {
        LiSendKeyboardEvent2(vks[i], KEY_ACTION_UP, mods | ext(vks[i]), 0);
        mods &= ~modFor(vks[i]);
    }
}

// ── Keeping what was changed ────────────────────────────────────────────────────────────────

void SessionMenu::saveGlobal(const std::function<void(StreamingPreferences*)>& change)
{
    // This session's process read the settings when it started: read them again first, or the
    // save would undo what the main window changed since (see reload()). The button's place is
    // this process's own.
    StreamingPreferences* g = StreamingPreferences::get();
    const double bx = g->sessionButtonX, by = g->sessionButtonY;
    g->reload();
    g->sessionButtonX = bx;
    g->sessionButtonY = by;
    change(g);
    g->save();
}

void SessionMenu::windowModeChanged(bool fullScreen)
{
    // The window mode this session ends in is the one the next starts in, kept where this
    // session's settings come from (as the display mode in a profile or a game's settings).
    Session* session = Session::get();
    if (session == nullptr) return;
    const auto eff = session->m_Preferences->windowMode;
    const auto mode = fullScreen
            ? (eff == StreamingPreferences::WM_WINDOWED ? StreamingPreferences::WM_FULLSCREEN_DESKTOP : eff)
            : StreamingPreferences::WM_WINDOWED;
    session->m_Preferences->windowMode = mode;
    int slot = -1;
    const Target t = targetFor(session, &slot);
    if (t == T_GLOBAL) {
        saveGlobal([mode](StreamingPreferences* g) { g->windowMode = mode; });
    }
    else {
        NvComputer* c = session->getComputer();
        AppOverride ov = t == T_GAME ? AppSettingsManager::get()->getOverride(c->uuid, session->getApp().id)
                                     : HostProfileManager::get()->settings(c->uuid, slot);
        ov.hasDisplayMode = true;
        ov.windowMode = int(mode);
        if (t == T_GAME) AppSettingsManager::get()->setOverride(c->uuid, session->getApp().id, ov);
        else HostProfileManager::get()->setSettings(c->uuid, slot, ov);
    }
    if (m_Open) render();
}

void SessionMenu::applyPointerLock(int mode)
{
    // In full screen: decided by the window again, as at the start of a session.
    m_Input->m_PointerRegionLockToggledByUser = mode != StreamingPreferences::PLM_AUTO;
    if (mode != StreamingPreferences::PLM_AUTO) {
        m_Input->m_PointerRegionLockActive = mode == StreamingPreferences::PLM_ALWAYS;
    }
    m_Input->updatePointerRegionLock();
    pointerLockChanged(mode);
}

void SessionMenu::pointerLockChanged(int mode)
{
    Session* session = Session::get();
    if (session != nullptr) session->m_Preferences->pointerLockMode = mode;
    saveGlobal([mode](StreamingPreferences* g) { g->pointerLockMode = mode; });
    if (m_Open) render();
}

QString SessionMenu::targetName() const
{
    Session* s = Session::get();
    if (s == nullptr) return QString();
    int slot = -1;
    switch (targetFor(s, &slot)) {
    case T_GAME: return QObject::tr("Saved for %1").arg(s->getApp().name);
    case T_HOST: return QObject::tr("Saved in profile “%1”").arg(HostProfileManager::get()->name(s->getComputer()->uuid, slot));
    default:     return QObject::tr("Saved in Settings");
    }
}

void SessionMenu::saveStream()
{
    // Each stream setting the user changed here, kept where this session's settings come
    // from; the ones not touched are left as they are there.
    Session* s = Session::get();
    if (s == nullptr) return;
    int slot = -1;
    const Target t = targetFor(s, &slot);
    const QSize native = StreamingPreferences::screenNativeSize();
    const int nativeFps = StreamingPreferences::screenMaxRefresh();
    const bool resChanged = m_W != m_BaseW || m_H != m_BaseH;

    if (t == T_GLOBAL) {
        saveGlobal([&](StreamingPreferences* g) {
            if (m_Codec != int(g->videoCodecConfig)) {
                // Its own bandwidth goes with the old codec (save() keeps it), the new one's comes back.
                g->save();
                g->videoCodecConfig = StreamingPreferences::VideoCodecConfig(m_Codec);
                g->restoreCodecBitrate(m_Codec);
            }
            if (resChanged) {
                // The screen's own size is kept as "match this screen", so it follows another one.
                g->matchScreenResolution = QSize(m_W, m_H) == native;
                if (!g->matchScreenResolution) { g->width = m_W; g->height = m_H; }
            }
            if (m_Fps != m_BaseFps) {
                g->matchScreenRefresh = m_Fps == nativeFps;
                if (!g->matchScreenRefresh) g->fps = m_Fps;
            }
            if (m_Kbps != m_BaseKbps) {
                g->bitrateKbps = m_Kbps;
                g->autoAdjustBitrate = false;
            }
            if (m_Hdr != m_BaseHdr) g->enableHdr = m_Hdr;
            if (m_Pacing != m_BasePacing) g->framePacingMode = StreamingPreferences::FramePacingMode(m_Pacing);
            if (m_HostScale != m_BaseHostScale) g->hostScale = m_HostScale;
        });
        return;
    }

    NvComputer* c = s->getComputer();
    AppOverride ov = t == T_GAME ? AppSettingsManager::get()->getOverride(c->uuid, s->getApp().id)
                                 : HostProfileManager::get()->settings(c->uuid, slot);
    const StreamingPreferences* g = StreamingPreferences::get();
    const int eff = ov.hasCodec ? ov.videoCodecConfig : int(g->videoCodecConfig);
    if (m_Codec != eff) {
        // As in the profile editor: the bandwidth goes with the old codec, the new one's comes back.
        if (ov.hasBitrate) ov.codecBitrates.insert(eff, ov.bitrateKbps);
        else ov.codecBitrates.remove(eff);
        ov.hasCodec = true;
        ov.videoCodecConfig = m_Codec;
        ov.hasBitrate = ov.codecBitrates.contains(m_Codec);
        if (ov.hasBitrate) ov.bitrateKbps = ov.codecBitrates.value(m_Codec);
    }
    if (resChanged) {
        // The screen's own size, where Settings matches the screen, is left to Settings.
        if (QSize(m_W, m_H) == native && g->matchScreenResolution) ov.hasResolution = false;
        else { ov.hasResolution = true; ov.width = m_W; ov.height = m_H; }
    }
    if (m_Fps != m_BaseFps) {
        if (m_Fps == nativeFps && g->matchScreenRefresh) ov.hasFps = false;
        else { ov.hasFps = true; ov.fps = m_Fps; }
    }
    if (m_Kbps != m_BaseKbps) {
        ov.hasBitrate = true;
        ov.bitrateKbps = m_Kbps;
        ov.codecBitrates.insert(m_Codec, m_Kbps);
    }
    if (m_Hdr != m_BaseHdr) { ov.hasHdr = true; ov.enableHdr = m_Hdr; }
    if (m_Pacing != m_BasePacing) { ov.hasFramePacing = true; ov.framePacingMode = m_Pacing; }
    if (m_HostScale != m_BaseHostScale) {
        // Settings' own value is left to Settings.
        ov.hasHostScale = m_HostScale != g->hostScale;
        ov.hostScale = m_HostScale;
    }
    if (t == T_GAME) AppSettingsManager::get()->setOverride(c->uuid, s->getApp().id, ov);
    else HostProfileManager::get()->setSettings(c->uuid, slot, ov);
}

// ── Actions ─────────────────────────────────────────────────────────────────────────────────

void SessionMenu::runItem(int id)
{
    Session* session = Session::get();
    if (session == nullptr) return;
    m_Focus = id;
    for (int c = 0; c < 2; c++) {
        if (selectableColumn(c).contains(id)) m_Column = c;
    }

    switch (id) {
    case I_KEY_CAD:   m_Confirm = C_CAD;   m_ConfirmFocus = 1; break;
    case I_KEY_LOCK:  m_Confirm = C_LOCK;  m_ConfirmFocus = 1; break;
    case I_KEY_ALTF4: m_Confirm = C_ALTF4; m_ConfirmFocus = 1; break;
    case I_S_QUIT:    m_Confirm = C_QUIT;  m_ConfirmFocus = 0; break;
    case I_S_STOPHOST: m_Confirm = C_STOPHOST; m_ConfirmFocus = 0; break;
    case I_KEY_WIN:    sendChord({ VK_LWIN_ }); break;
    case I_KEY_ALTTAB:   close(); sendChord({ VK_LMENU_, VK_TAB_ }); return;
    case I_KEY_TASKVIEW: close(); sendChord({ VK_LWIN_, VK_TAB_ }); return;
    case I_KEY_PRTSC:  sendChord({ VK_SNAPSHOT_ }); break;
    case I_KEY_TYPECLIP:
        close();
        m_Input->performSpecialKeyCombo(SdlInputHandler::KeyComboPasteText);
        return;

    case I_IN_MOUSEMODE: {
        // The capture is given back in the new mode when the menu closes.
        if (m_Input->isCaptureActive()) {
            m_Input->setCaptureActive(false);
            SDL_ShowCursor(SDL_ENABLE);
        }
        if (m_Input->toggleMouseModeByUser()) {
            const bool on = m_Input->m_AbsoluteMouseMode;
            session->m_Preferences->absoluteMouseMode = on;
            saveGlobal([on](StreamingPreferences* g) { g->absoluteMouseMode = on; });
        }
        break;
    }
    case I_IN_CURSOR: {
        // Applied when the menu closes: while it is open the cursor shows anyway.
        const bool on = m_Input->m_MouseCursorCapturedVisibilityState != SDL_ENABLE;
        m_Input->m_MouseCursorCapturedVisibilityState = on ? SDL_ENABLE : SDL_DISABLE;
        m_CursorBefore = m_Input->m_MouseCursorCapturedVisibilityState;
        session->m_Preferences->showLocalCursor = on;
        saveGlobal([on](StreamingPreferences* g) { g->showLocalCursor = on; });
        break;
    }
    case I_IN_SYSKEYS: {
        const auto mode = m_Input->m_CaptureSystemKeysMode != StreamingPreferences::CSK_OFF
                ? StreamingPreferences::CSK_OFF
                : (m_Prefs->captureSysKeysMode != StreamingPreferences::CSK_OFF ? m_Prefs->captureSysKeysMode
                                                                                 : StreamingPreferences::CSK_FULLSCREEN);
        m_Input->m_CaptureSystemKeysMode = mode;
        m_Input->updateKeyboardGrabState();
        session->m_Preferences->captureSysKeysMode = mode;
        saveGlobal([mode](StreamingPreferences* g) { g->captureSysKeysMode = mode; });
        break;
    }
    case I_SHORTCUTS:
        m_ShowShortcuts = !m_ShowShortcuts;
        break;
    case I_IN_AUTOCAPTURE: {
        const bool on = !m_Input->autoCaptureMouse();
        m_Input->setAutoCaptureMouse(on);
        session->m_Preferences->autoCaptureMouse = on;
        saveGlobal([on](StreamingPreferences* g) { g->autoCaptureMouse = on; });
        break;
    }
    case I_IN_PADMOUSE: {
        const bool on = !m_Input->m_GamepadMouse;
        m_Input->setGamepadMouse(on);
        session->m_Preferences->gamepadMouse = on;
        saveGlobal([on](StreamingPreferences* g) { g->gamepadMouse = on; });
        break;
    }
    case I_VIEW_FULLSCREEN:
        // Kept by windowModeChanged(), which the switch itself calls, as the shortcut does.
        if (!session->m_PresentationSettings.enableVrr) {
            m_Input->performSpecialKeyCombo(SdlInputHandler::KeyComboToggleFullScreen);
        }
        break;
    case I_ST_HDR:
        m_Hdr = !m_Hdr;
        saveStream();
        break;
    case I_ST_PACING:
        if (!pacingLocked()) {
            m_Pacing = m_Pacing == StreamingPreferences::FP_ON ? StreamingPreferences::FP_OFF : StreamingPreferences::FP_ON;
            saveStream();
        }
        break;
    case I_OV_BTNRESET:
        m_Prefs->resetSessionButtonPosition();
        showButton();
        break;

    case I_VIEW_TEXTSIZE:
    case I_IN_POINTERLOCK:
    case I_OV_STATS:
    case I_OV_STATSPOS:
    case I_OV_STATSSIZE:
    case I_OV_STATSTRANS:
    case I_OV_BTNSHOW:
    case I_OV_BTNSIZE:
    case I_OV_BTNTRANS:
    case I_ST_BITRATE:
    case I_ST_FPS:
    case I_ST_RES:
    case I_ST_CODEC:
    case I_ST_HOSTSCALE:
        if (m_Choice == id) { m_Choice = -1; break; }
        openChoice(id);
        return;

    case I_S_RECONNECT: {
        const bool changed = streamChangeCount() > 0;
        close();
        if (!changed) {
            session->requestReconfigure(m_BaseW, m_BaseH, m_BaseFps, m_BaseKbps, m_BaseHdr, m_BasePacing);
        }
        return;
    }
    case I_S_DISCONNECT:
        close();
        session->requestEnd(false);
        return;
    case I_COPY:
        session->copyToLocalClipboard(connectionDetails());
        break;
    case I_RM_OPEN:
        close();
        if (SessionLink* link = SessionLink::current())
            link->request(QStringLiteral("openMonitor"),
                          QString::fromStdString(PdActivate::requestTokenFor(m_Input->m_Window)));
        return;
    case I_RM_MAIN:
        close();
        if (SessionLink* link = SessionLink::current())
            link->request(QStringLiteral("showMain"),
                          QString::fromStdString(PdActivate::requestTokenFor(m_Input->m_Window)));
        return;
    case I_RM_END:
        close();
        // In the Remote Monitor window, ending is closing this window (the host removes its
        // display); in the desktop window, the main window ends the Remote Monitor's.
        if (SessionLink* link = SessionLink::current(); link && !link->isMonitorWindow())
            link->request(QStringLiteral("endMonitor"));
        else
            session->requestEnd(false);
        return;
    default:
        break;
    }
    render();
}

void SessionMenu::runConfirmed(int button)
{
    Session* session = Session::get();
    const Confirm c = m_Confirm;
    m_Confirm = C_NONE;
    if (session == nullptr || button < 0) { render(); return; }

    if (c == C_BTNOFF) {
        // Cancel · Turn Off
        if (button == 1) {
            saveGlobal([](StreamingPreferences* g) { g->sessionButton = false; });
            m_ButtonHover = false;
            showButton();
        }
        render();
        return;
    }
    if (c == C_STOPHOST) {
        // Cancel · Stop Host
        if (button != 1) { render(); return; }
        close();
        session->requestStopHost();
        return;
    }
    if (c == C_QUIT) {
        // Cancel · Disconnect · End Session
        if (button == 0) { render(); return; }
        close();
        session->requestEnd(button == 2);
        return;
    }
    if (button != 1) { render(); return; }   // Cancel · Send
    close();
    if (c == C_CAD) sendChord({ VK_LCONTROL_, VK_LMENU_, VK_DELETE_ });
    else if (c == C_LOCK) sendChord({ VK_LWIN_, VK_L_ });
    else if (c == C_ALTF4) sendChord({ VK_LMENU_, VK_F4_ });
}

QStringList SessionMenu::optionsFor(int id, int* current) const
{
    QStringList out;
    *current = -1;
    const StreamingPreferences* g = StreamingPreferences::get();
    Session* s = Session::get();
    switch (id) {
    case I_VIEW_TEXTSIZE:
        out = sizes3();
        *current = qBound(0, g->sessionMenuTextSize, 2);
        break;
    case I_OV_STATS: {
        out = { QObject::tr("Off"), QObject::tr("Card"), QObject::tr("Bar") };
        const bool on = s && s->getOverlayManager().isOverlayEnabled(OverlayDebug);
        *current = !on ? 0 : g->overlayLayout == StreamingPreferences::OVL_BAR ? 2 : 1;
        break;
    }
    case I_OV_STATSPOS:
        out = { QObject::tr("Top left"), QObject::tr("Top right") };
        *current = g->overlayPosition == StreamingPreferences::OVP_TOP_RIGHT ? 1 : 0;
        break;
    case I_OV_STATSSIZE:
        out = sizes3();
        *current = int(g->overlayFontSize);
        break;
    case I_OV_STATSTRANS:
        for (int t = 0; t <= 90; t += 10) out.append(QStringLiteral("%1%").arg(t));
        *current = qBound(0, (g->overlayTransparency + 5) / 10, 9);
        break;
    case I_OV_BTNSHOW:
        out = { QObject::tr("Always"), QObject::tr("On hover or touch"), QObject::tr("Off") };
        *current = !g->sessionButton ? 2 : qBound(0, g->sessionButtonShow, 1);
        break;
    case I_IN_POINTERLOCK:
        out = { QObject::tr("In full screen"), QObject::tr("Always"), QObject::tr("Never") };
        *current = qBound(0, g->pointerLockMode, 2);
        break;
    case I_OV_BTNSIZE:
        for (int v : kButtonSizes) out.append(QStringLiteral("%1 px").arg(v));
        *current = 0;
        for (int i = 0; i < int(sizeof(kButtonSizes) / sizeof(int)); i++) if (kButtonSizes[i] <= g->sessionButtonSize) *current = i;
        break;
    case I_OV_BTNTRANS:
        for (int t = 0; t <= 90; t += 10) out.append(QStringLiteral("%1%").arg(t));
        *current = qBound(0, (g->sessionButtonTransparency + 5) / 10, 9);
        break;
    case I_ST_BITRATE:
        for (int v : m_BitrateValues) out.append(mbps(v));
        *current = m_BitrateValues.indexOf(m_Kbps);
        break;
    case I_ST_FPS:
        for (int f : m_FpsValues) out.append(QString::number(f));
        *current = m_FpsValues.indexOf(m_Fps);
        break;
    case I_ST_RES:
        for (const QSize& sz : m_ResValues) out.append(res(sz.width(), sz.height()));
        *current = m_ResValues.indexOf(QSize(m_W, m_H));
        break;
    case I_ST_CODEC:
        for (int c : m_CodecValues) out.append(codecName(c));
        *current = m_CodecValues.indexOf(m_Codec);
        break;
    case I_ST_HOSTSCALE: {
        // The system's scaling for this screen, and the nearest scale Windows offers when it is
        // not one of them.
        const int screenPercent = StreamingPreferences::windowScalePercent(s != nullptr ? s->m_QtWindow : nullptr);
        const int matched = StreamingPreferences::nearestHostScale(screenPercent / 100.0);
        const QString match = matched == screenPercent
            ? QObject::tr("Match this screen (%1%)").arg(matched)
            : QObject::tr("Match this screen (%1% → %2%, not a Windows scale)").arg(screenPercent).arg(matched);
        for (int v : m_HostScaleValues) {
            out.append(v == StreamingPreferences::HS_MATCH ? match
                       : v == StreamingPreferences::HS_HOST ? QObject::tr("Host's own setting")
                       : QStringLiteral("%1%").arg(v));
        }
        *current = m_HostScaleValues.indexOf(m_HostScale);
        break;
    }
    default:
        break;
    }
    return out;
}

void SessionMenu::openChoice(int id)
{
    int current = -1;
    optionsFor(id, &current);
    m_Choice = id;
    m_ChoiceFocus = qMax(0, current);
    m_ChoiceHover = -1;
    render();
}

void SessionMenu::pickOption(int index)
{
    const int id = m_Choice;
    m_Choice = -1;
    int current = -1;
    const QStringList options = optionsFor(id, &current);
    Session* session = Session::get();
    if (index < 0 || index >= options.size() || session == nullptr) { render(); return; }
    OverlayManager& om = session->getOverlayManager();

    switch (id) {
    case I_VIEW_TEXTSIZE:
        saveGlobal([index](StreamingPreferences* g) { g->sessionMenuTextSize = index; });
        break;
    case I_OV_STATS: {
        const bool show = index > 0;
        saveGlobal([&](StreamingPreferences* g) {
            g->showPerfOverlay = show;
            if (show) g->overlayLayout = index == 2 ? StreamingPreferences::OVL_BAR : StreamingPreferences::OVL_CARD;
        });
        session->m_Preferences->showPerfOverlay = show;
        // Off and on again, so a change of layout is drawn the new way at once.
        om.setOverlayState(OverlayDebug, false);
        if (show) om.setOverlayState(OverlayDebug, true);
        break;
    }
    case I_OV_STATSPOS:
        saveGlobal([index](StreamingPreferences* g) { g->overlayPosition = index == 1 ? StreamingPreferences::OVP_TOP_RIGHT : StreamingPreferences::OVP_TOP_LEFT; });
        break;
    case I_OV_STATSSIZE:
        saveGlobal([index](StreamingPreferences* g) { g->overlayFontSize = StreamingPreferences::OverlayFontSize(index); });
        break;
    case I_OV_STATSTRANS:
        saveGlobal([index](StreamingPreferences* g) { g->overlayTransparency = index * 10; });
        break;
    case I_OV_BTNSHOW:
        if (index == 2) {
            // Asked first: with the button off, only the shortcut opens this menu.
            // Cancel is the one selected: Enter must not hide the way into this menu.
            if (m_Prefs->sessionButton) { m_Confirm = C_BTNOFF; m_ConfirmFocus = 0; }
            break;
        }
        saveGlobal([index](StreamingPreferences* g) { g->sessionButton = true; g->sessionButtonShow = index; });
        showButton();
        break;
    case I_IN_POINTERLOCK:
        applyPointerLock(index);
        break;
    case I_OV_BTNSIZE:
        saveGlobal([index](StreamingPreferences* g) { g->sessionButtonSize = kButtonSizes[index]; });
        showButton();
        break;
    case I_OV_BTNTRANS:
        saveGlobal([index](StreamingPreferences* g) { g->sessionButtonTransparency = index * 10; });
        showButton();
        break;

    case I_ST_BITRATE:
        m_Kbps = m_BitrateValues.value(index, m_Kbps);
        saveStream();
        break;
    case I_ST_FPS:
        m_Fps = m_FpsValues.value(index, m_Fps);
        saveStream();
        break;
    case I_ST_RES:
        m_W = m_ResValues.value(index).width();
        m_H = m_ResValues.value(index).height();
        saveStream();
        break;
    case I_ST_HOSTSCALE:
        m_HostScale = m_HostScaleValues.value(index, m_HostScale);
        saveStream();
        break;
    case I_ST_CODEC: {
        m_Codec = m_CodecValues.value(index, m_Codec);
        saveStream();
        // The new codec's own bandwidth, as Settings and the profile now hold it.
        int slot = -1;
        const Target t = targetFor(session, &slot);
        int kbps = -1;
        if (t != T_GLOBAL) {
            NvComputer* c = session->getComputer();
            const AppOverride ov = t == T_GAME ? AppSettingsManager::get()->getOverride(c->uuid, session->getApp().id)
                                               : HostProfileManager::get()->settings(c->uuid, slot);
            if (ov.hasBitrate) kbps = ov.bitrateKbps;
        }
        if (kbps < 0) {
            bool autoBitrate = true;
            if (!StreamingPreferences::savedCodecBitrate(m_Codec, kbps, autoBitrate) || autoBitrate) {
                kbps = m_Codec == StreamingPreferences::VCC_FORCE_PYROWAVE
                        ? StreamingPreferences::getDefaultPyroWaveBitrate(m_W, m_H, m_Fps, session->m_Preferences->enableYUV444, m_Hdr)
                        : StreamingPreferences::getDefaultBitrate(m_W, m_H, m_Fps, session->m_Preferences->enableYUV444);
            }
        }
        m_Kbps = qMin(kbps, StreamingPreferences::getMaxBitrate(m_Codec));
        refreshBitrates();
        break;
    }
    default: break;
    }
    render();
}

QString SessionMenu::connectionDetails() const
{
    Session* session = Session::get();
    if (session == nullptr) return QString();
    NvComputer* c = session->getComputer();
    QString name, address;
    if (c != nullptr) {
        QReadLocker lock(&c->lock);
        name = c->name;
        address = StreamingPreferences::shownAddress(c->activeAddress.toString());
    }
    const qint64 secs = s_SessionClock.elapsed() / 1000;
    const QString duration = QStringLiteral("%1:%2:%3").arg(secs / 3600, 2, 10, QLatin1Char('0'))
            .arg((secs / 60) % 60, 2, 10, QLatin1Char('0')).arg(secs % 60, 2, 10, QLatin1Char('0'));
    return QObject::tr("Computer: %1\nAddress: %2\nStream: %3 · %4 FPS · %5 · %6\nConnected for: %7\nClient: Phase Desk")
            .arg(name, address, res(session->m_ActiveVideoWidth, session->m_ActiveVideoHeight))
            .arg(session->m_ActiveVideoFrameRate)
            .arg(formatName(session->m_ActiveVideoFormat), mbps(session->m_StreamConfig.bitrate), duration);
}

// ── The model ───────────────────────────────────────────────────────────────────────────────

OverlayMenu SessionMenu::buildModel() const
{
    Session* session = Session::get();
    OverlayMenu m;
    if (session == nullptr) return m;
    const StreamingPreferences* g = StreamingPreferences::get();

    auto item = [&](int id, int kind, const QString& label) {
        OverlayMenuItem it;
        it.id = id;
        it.kind = kind;
        it.label = label;
        it.focused = m_Open && m_ShowFocus && m_Confirm == C_NONE && id == m_Focus;
        it.hovered = id == m_Hover;
        return it;
    };
    auto toggle = [&](int id, const QString& label, bool on, bool dimmed = false) {
        OverlayMenuItem it = item(id, OverlayMenuItem::Toggle, label);
        it.on = on;
        it.dimmed = dimmed;
        return it;
    };
    auto choice = [&](int id, const QString& label, bool dimmed = false) {
        OverlayMenuItem it = item(id, OverlayMenuItem::Choice, label);
        int current = -1;
        const QStringList options = optionsFor(id, &current);
        it.value = options.value(current);
        it.dimmed = dimmed;
        return it;
    };

    NvComputer* c = session->getComputer();
    QString name, address;
    if (c != nullptr) {
        QReadLocker lock(&c->lock);
        name = c->name;
        address = StreamingPreferences::shownAddress(c->activeAddress.address());
    }
    m.title = name;
    m.subtitle = QObject::tr("%1 · %2 FPS").arg(res(session->m_ActiveVideoWidth, session->m_ActiveVideoHeight))
            .arg(session->m_ActiveVideoFrameRate);
    m.textScale = StreamingPreferences::sessionMenuTextScale(g->sessionMenuTextSize);

    // Left: keys, input, view.
    OverlayMenuSection keys { QObject::tr("Keys"), QString(), {} };
    keys.items << item(I_KEY_CAD, OverlayMenuItem::Action, QObject::tr("Send Ctrl+Alt+Del"));
    OverlayMenuItem lock = item(I_KEY_LOCK, OverlayMenuItem::Action, QObject::tr("Lock the host's screen"));
    lock.hint = QStringLiteral("Win+L");
    OverlayMenuItem alttab = item(I_KEY_ALTTAB, OverlayMenuItem::Action, QObject::tr("Switch windows"));
    alttab.hint = QStringLiteral("Alt+Tab");
    OverlayMenuItem taskview = item(I_KEY_TASKVIEW, OverlayMenuItem::Action, QObject::tr("Task View"));
    taskview.hint = QStringLiteral("Win+Tab");
    keys.items << lock
               << item(I_KEY_WIN, OverlayMenuItem::Action, QObject::tr("Windows key"))
               << alttab
               << taskview
               << item(I_KEY_ALTF4, OverlayMenuItem::Action, QObject::tr("Alt+F4"))
               << item(I_KEY_PRTSC, OverlayMenuItem::Action, QObject::tr("Print Screen"))
               << item(I_KEY_TYPECLIP, OverlayMenuItem::Action, QObject::tr("Type the clipboard as keystrokes"));
    const bool absolute = m_Input->m_AbsoluteMouseMode;
    OverlayMenuSection input { QObject::tr("Input"), QString(), {} };
    OverlayMenuItem mouseMode = toggle(I_IN_MOUSEMODE, QObject::tr("Remote desktop mouse mode"), absolute);
    // Automatic capture switches it while an app has the pointer; the switch overrides that
    // until the next change.
    if (m_Input->autoMouseModeInControl()) mouseMode.hint = QObject::tr("Automatic");
    input.items << mouseMode
                << choice(I_IN_POINTERLOCK, QObject::tr("Keep pointer inside the window"))
                << toggle(I_IN_CURSOR, QObject::tr("Show this computer's cursor"),
                          absolute && m_Input->m_MouseCursorCapturedVisibilityState == SDL_ENABLE, !absolute)
                << toggle(I_IN_AUTOCAPTURE, QObject::tr("Capture the mouse when an app takes the pointer"),
                          m_Input->autoCaptureMouse())
                << toggle(I_IN_SYSKEYS, QObject::tr("Capture system shortcuts"),
                          m_Input->m_CaptureSystemKeysMode != StreamingPreferences::CSK_OFF);
    if (compatibilityOn()) {
        input.items << toggle(I_IN_PADMOUSE, QObject::tr("Use a controller as a mouse"), m_Input->m_GamepadMouse);
    }
    OverlayMenuSection view { QObject::tr("View"), QString(), {} };
    // A VRR session runs full screen: the switch says so rather than doing nothing.
    const bool vrr = session->m_PresentationSettings.enableVrr;
    OverlayMenuItem fullscreen = toggle(I_VIEW_FULLSCREEN, QObject::tr("Fullscreen"), session->m_IsFullScreen, vrr);
    if (vrr) fullscreen.hint = QObject::tr("VRR needs it");
    view.items << fullscreen
               << choice(I_VIEW_TEXTSIZE, QObject::tr("Menu text size"));
    // The session's keyboard shortcuts, as Settings > Shortcuts has them (read only).
    OverlayMenuSection shortcuts { QObject::tr("Shortcuts"), QString(), {} };
    shortcuts.items << toggle(I_SHORTCUTS, QObject::tr("Show keyboard shortcuts"), m_ShowShortcuts);
    if (m_ShowShortcuts) {
        // The same names as Settings > Shortcuts.
        static const QHash<QString, const char*> names = {
            { QStringLiteral("Quit session"), QT_TR_NOOP("End session") },
            { QStringLiteral("Pause session"), QT_TR_NOOP("Disconnect") },
            { QStringLiteral("Ungrab keyboard / mouse"), QT_TR_NOOP("Release mouse and keyboard") },
            { QStringLiteral("Toggle fullscreen"), QT_TR_NOOP("Full screen on or off") },
            { QStringLiteral("Toggle performance overlay"), QT_TR_NOOP("Statistics overlay") },
            { QStringLiteral("Toggle mouse mode"), QT_TR_NOOP("Switch mouse mode") },
            { QStringLiteral("Show / hide cursor"), QT_TR_NOOP("Show or hide the pointer") },
            { QStringLiteral("Minimize window"), QT_TR_NOOP("Minimize the session") },
            { QStringLiteral("Paste clipboard text to host"), QT_TR_NOOP("Type clipboard text on the host") },
            { QStringLiteral("Lock pointer to window region"), QT_TR_NOOP("Keep the pointer inside the window") },
            { QStringLiteral("Open stream settings"), QT_TR_NOOP("Session menu") },
        };
        const QVariantList rows = ShortcutManager::get()->keyboardModel();
        for (const QVariant& v : rows) {
            const QVariantMap row = v.toMap();
            const QString name = row.value(QStringLiteral("name")).toString();
            const char* wording = names.value(name, nullptr);
            OverlayMenuItem it = item(I_INFO, OverlayMenuItem::Info,
                                      wording ? QObject::tr(wording) : name);
            const QString keys = ShortcutManager::shortcutText(row.value(QStringLiteral("action")).toInt());
            it.hint = keys.isEmpty() ? QObject::tr("Off") : keys;
            shortcuts.items << it;
        }
    }
    m.columns[0] << keys << input << view << shortcuts;

    // Right: Remote Monitor (windows started from the main window only), session, stream,
    // overlays, info.
    // Not in a Virtual Display session: its Remote Monitor would be the same display again.
    SessionLink* link = session->m_PdVirtualDisplay == 1 ? nullptr : SessionLink::current();
    // A host that can't add a display offers no Remote Monitor; the section says why instead.
    NvComputer* computer = session->getComputer();
    const bool noDisplays = computer != nullptr && computer->virtualDisplayKnown && !computer->virtualDisplayCapable;
    if (link && noDisplays && !link->isMonitorWindow()) {
        OverlayMenuSection rm { QObject::tr("Remote Monitor"), QString(), {} };
        rm.items << item(I_INFO, OverlayMenuItem::Info,
                         computer->virtualDisplayUnavailable == QLatin1String("windows-arm64")
                             ? QObject::tr("Not available on an ARM64 host: Windows on ARM64 can't add a virtual display.")
                             : computer->virtualDisplayUnavailable == QLatin1String("linux-driver-not-built")
                                   ? QObject::tr("Not available: Phase Desk Host there has no display driver for its Linux kernel yet. Update Phase Desk Host on that computer.")
                                   : computer->virtualDisplayUnavailable == QLatin1String("linux-driver-not-loaded")
                                         ? QObject::tr("Not available: the display driver on that computer isn't running. Restart it.")
                                         : QObject::tr("Not available: this host can't add a virtual display."));
        m.columns[1] << rm;
    }
    else if (link) {
        OverlayMenuSection rm { QObject::tr("Remote Monitor"), QString(), {} };
        OverlayMenuItem end = item(I_RM_END, OverlayMenuItem::Action, QObject::tr("End Remote Monitor"));
        end.danger = true;
        if (link->isMonitorWindow()) {
            rm.items << item(I_RM_MAIN, OverlayMenuItem::Action,
                             link->mainOpen() ? QObject::tr("Show Main Display") : QObject::tr("Open Main Display"))
                     << end;
        }
        else if (link->monitorOpen()) {
            rm.items << item(I_RM_OPEN, OverlayMenuItem::Action, QObject::tr("Show Remote Monitor")) << end;
        }
        else {
            OverlayMenuItem open = item(I_RM_OPEN, OverlayMenuItem::Action, QObject::tr("Open Remote Monitor"));
            open.hint = QObject::tr("Adds a display");
            rm.items << open;
        }
        m.columns[1] << rm;
    }
    OverlayMenuSection sess { QObject::tr("Session"), QString(), {} };
    OverlayMenuItem quit = item(I_S_QUIT, OverlayMenuItem::Action, QObject::tr("End Session"));
    quit.danger = true;
    sess.items << item(I_S_RECONNECT, OverlayMenuItem::Action, QObject::tr("Reconnect"))
               << item(I_S_DISCONNECT, OverlayMenuItem::Action, QObject::tr("Disconnect"))
               << quit;
    if (session->hostIsPhaseDesk()) {
        OverlayMenuItem stop = item(I_S_STOPHOST, OverlayMenuItem::Action, QObject::tr("Stop Host"));
        stop.danger = true;
        sess.items << stop;
    }
    OverlayMenuSection stream { QObject::tr("Stream"), QObject::tr("Quick reconnect"), {} };
    OverlayMenuItem pacing = toggle(I_ST_PACING, QObject::tr("Frame pacing"), m_Pacing == StreamingPreferences::FP_ON, pacingLocked());
    if (pacingLocked()) {
        pacing.hint = session->isVrrActive() ? QObject::tr("VRR paces") : QObject::tr("V-Sync is off");
        pacing.on = session->isVrrActive();
    }
    stream.items << choice(I_ST_BITRATE, QObject::tr("Bandwidth"))
                 << choice(I_ST_FPS, QObject::tr("Frame rate"))
                 << choice(I_ST_RES, QObject::tr("Resolution"))
                 << choice(I_ST_CODEC, QObject::tr("Video codec"))
                 << toggle(I_ST_HDR, QObject::tr("HDR"), m_Hdr)
                 << pacing;
    // The scaling of the display the host makes for this session: only a session on a virtual
    // display or a Remote Monitor has one.
    if (session->usesHostMadeDisplay()) {
        stream.items << choice(I_ST_HOSTSCALE, QObject::tr("Host scaling"));
    }
    OverlayMenuSection overlays { QObject::tr("Overlays"), QString(), {} };
    const bool statsOn = session->getOverlayManager().isOverlayEnabled(OverlayDebug);
    const bool card = statsOn && g->overlayLayout != StreamingPreferences::OVL_BAR;
    OverlayMenuItem reset = item(I_OV_BTNRESET, OverlayMenuItem::Action, QObject::tr("Reset button position"));
    reset.dimmed = !g->sessionButtonMoved();
    overlays.items << choice(I_OV_STATS, QObject::tr("Statistics"))
                   << choice(I_OV_STATSPOS, QObject::tr("Statistics position"), !card)
                   << choice(I_OV_STATSSIZE, QObject::tr("Statistics size"), !statsOn)
                   << choice(I_OV_STATSTRANS, QObject::tr("Statistics transparency"), !statsOn)
                   << choice(I_OV_BTNSHOW, QObject::tr("Session button"))
                   << choice(I_OV_BTNSIZE, QObject::tr("Button size"))
                   << choice(I_OV_BTNTRANS, QObject::tr("Button transparency"))
                   << reset;
    OverlayMenuSection info { QObject::tr("Info"), QString(), {} };
    const qint64 secs = s_SessionClock.elapsed() / 1000;
    info.items << item(I_INFO, OverlayMenuItem::Info, QStringLiteral("%1 · %2").arg(name, address))
               << item(I_INFO, OverlayMenuItem::Info, QObject::tr("%1 · %2").arg(formatName(session->m_ActiveVideoFormat),
                                                                              mbps(session->m_StreamConfig.bitrate)))
               << item(I_INFO, OverlayMenuItem::Info,
                       secs < 60 ? QObject::tr("Connected under a minute ago")
                       : secs < 3600 ? QObject::tr("Connected for %1 min").arg(secs / 60)
                       : QObject::tr("Connected for %1 h %2 min").arg(secs / 3600).arg((secs / 60) % 60, 2, 10, QLatin1Char('0')))
               << item(I_COPY, OverlayMenuItem::Button, QObject::tr("Copy Connection Details"));
    m.columns[1] << sess << stream << overlays << info;

    const int changes = streamChangeCount();
    m.footer = changes > 0 ? QObject::tr("%1 · applied when the menu closes").arg(targetName())
                           : menuShortcut().isEmpty() ? QObject::tr("Esc closes")
                                                      : QObject::tr("Esc closes · %1").arg(menuShortcut());

    if (m_Choice >= 0) {
        int current = -1;
        m.choiceItem = m_Choice;
        m.choiceOptions = optionsFor(m_Choice, &current);
        m.choiceCurrent = current;
        m.choiceFocused = m_ChoiceFocus;
        m.choiceHovered = m_ChoiceHover;
    }

    if (m_Confirm != C_NONE) {
        m.confirm = true;
        m.confirmFocused = m_ConfirmFocus;
        m.confirmHovered = m_ConfirmHover;
        switch (m_Confirm) {
        case C_CAD:
            m.confirmTitle = QObject::tr("Send Ctrl+Alt+Del?");
            m.confirmBody = QObject::tr("%1 will show its security screen. The stream continues, but you may need to choose an option there to get back.").arg(name);
            m.confirmButtons = { QObject::tr("Cancel"), QObject::tr("Send") };
            break;
        case C_LOCK:
            m.confirmTitle = QObject::tr("Lock %1?").arg(name);
            m.confirmBody = QObject::tr("The host will lock. You'll need to sign in again from this session, and the picture may pause while it locks.");
            m.confirmButtons = { QObject::tr("Cancel"), QObject::tr("Lock") };
            break;
        case C_ALTF4:
            m.confirmTitle = QObject::tr("Send Alt+F4?");
            m.confirmBody = QObject::tr("This closes the window in front on %1. With nothing open, the host may show its shut-down dialog.").arg(name);
            m.confirmButtons = { QObject::tr("Cancel"), QObject::tr("Send") };
            break;
        case C_BTNOFF: {
            m.confirmTitle = QObject::tr("Hide the Session Button?");
            // A controller's combination only where controllers are used: with Compatibility
            // Options on and one connected. Otherwise it is the keyboard shortcut alone.
            const QString kb = menuShortcut();
            const QString pad = compatibilityOn() && m_Input->getAttachedGamepadMask() != 0 ? menuPadShortcut() : QString();
            m.confirmBody = kb.isEmpty() && pad.isEmpty()
                    ? QObject::tr("No shortcut opens this menu: set one in Settings → Shortcuts first, or keep the button.")
                    : pad.isEmpty() ? QObject::tr("Press %1 to open this menu again.").arg(kb)
                    : kb.isEmpty() ? QObject::tr("Press %1 on a controller to open this menu again.").arg(pad)
                    : QObject::tr("Press %1, or %2 on a controller, to open this menu again.").arg(kb, pad);
            m.confirmButtons = { QObject::tr("Cancel"), QObject::tr("Turn Off") };
            break;
        }
        case C_STOPHOST:
            m.confirmTitle = QObject::tr("Stop Phase Desk Host?");
            m.confirmBody = QObject::tr("This ends the stream and stops Phase Desk Host on %1. It can't be started again from here: on %1, open Phase Desk Host again (or restart that computer, if it's installed).")
                    .arg(name);
            m.confirmButtons = { QObject::tr("Cancel"), QObject::tr("Stop Host") };
            m.confirmDanger = true;
            break;
        case C_QUIT:
            m.confirmTitle = QObject::tr("End the Session?");
            // A desktop session closes nothing on the computer; an app started for it is closed.
            m.confirmBody = isSystemApp(session->getApp().name)
                    ? QObject::tr("This ends the session on %1. Your windows stay open there. Disconnect instead to come back to the session later.").arg(name)
                    : QObject::tr("This closes %1 on %2. Unsaved work in it may be lost. Disconnect instead to leave it running.")
                              .arg(session->getApp().name, name);
            m.confirmButtons = { QObject::tr("Cancel"), QObject::tr("Disconnect"), QObject::tr("End Session") };
            m.confirmDanger = true;
            break;
        default:
            break;
        }
    }
    return m;
}

void SessionMenu::render(bool ensureFocus)
{
    Session* session = Session::get();
    if (session == nullptr || !m_Open) return;
    OverlayMenu m = buildModel();
    m.ensureFocusVisible = ensureFocus;
    session->getOverlayManager().updateOverlayMenu(m);
}
