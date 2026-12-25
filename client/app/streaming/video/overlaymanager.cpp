#include "overlaymanager.h"
#include "settings/streamingpreferences.h"
#include "settings/theme.h"

#include <QFont>
#include <QFontMetricsF>
#include <QImage>
#include <QMutexLocker>
#include <QPainter>
#include <QPainterPath>
#include <QStringList>
#include <QSvgRenderer>
#include <QtMath>
#include <atomic>

#include <QString>

#include <string.h>

using namespace Overlay;

/*
 * The overlays, as redesigned in 8.3.0 (issue #47, mockup in docs/mockups/overlay-redesign,
 * direction A for the card and the bar, B's row of tiles in A's surfaces for the panel).
 *
 * Painted with QPainter on a QImage and handed to the renderers as an ARGB8888 SDL_Surface,
 * as before. QPainter gives the app's own fonts (IBM Plex Sans,
 * IBM Plex Mono, registered by main.qml's FontLoaders), anti-aliased shapes and SVG glyphs
 * in one pass, on whichever thread builds the surface.
 *
 * ⚠️ Every measure is a fraction of the viewport's HEIGHT: 1 unit = 1 px at 1080p. Until 8.2.0
 * the sizes were pixels, so a 25 px line took a fortieth of a 1080p screen and an eightieth of
 * a 4K one — the "too small at 4K, even at the largest size" of the first 8.3.0 test.
 *
 * Colours are the theme's stage palette (theme.h, stage*): the dark values, always, because
 * the overlays sit on video in either theme. The accent is the user's, as it is in Dark.
 */

namespace {

// Phase Desk's dark palette (gui/PdC.qml), always the dark values: the overlays sit on video in
// either theme.
const QColor kCard(0x20, 0x20, 0x1e);        // the app's card; boxes take it with their own alpha
const QColor kTile(0x2b, 0x2b, 0x28);        // lineSoft: tiles and dimmed pills
const QColor kText(0xed, 0xeb, 0xe5);
const QColor kText2(0xc2, 0xc0, 0xb8);
const QColor kText3(0x9d, 0x9b, 0x93);
const QColor kOnline(0x4c, 0xc3, 0x8a);
const QColor kWarning(0xd9, 0xa4, 0x41);
const QColor kDanger(0xf0, 0x80, 0x70);
const QColor kLine(0x36, 0x35, 0x31);
const QColor kOffline(0x77, 0x75, 0x6e);     // unavailable        // dividers, tile edges, the gauge's track
// The box's edge and chip outlines (popupLine): holds over a bright and a dark scene alike.
const QColor kFrame(0x45, 0x44, 0x3f);

std::atomic<int> s_ViewportWidth{0};
std::atomic<int> s_BarBottom{0};      // the statistics bar's bottom edge while it is shown, else 0
std::atomic<int> s_ViewportHeight{0};
std::atomic<int> s_DisplayScaleMilli{0};  // the display's scale × 1000, 0 while unknown

double unitFor(double sizeFactor)
{
    const int h = s_ViewportHeight > 0 ? s_ViewportHeight.load() : 1080;
    return h / 1080.0 * sizeFactor;
}

// The session menu's unit: a floor tied to the display's scale (a little under the app's own
// text, as menus are), so a small window gets a scrolling, one-column menu instead of small
// text. Otherwise the picture-relative unit the other overlays use, so a full-screen session
// shows the whole menu at once and a large screen at 100% grows it with them.
double menuUnit()
{
    const double scale = s_DisplayScaleMilli > 0 ? s_DisplayScaleMilli / 1000.0 : 0.0;
    return qMax(unitFor(1.0), 0.85 * scale);
}

int viewportWidth()
{
    return s_ViewportWidth > 0 ? s_ViewportWidth.load() : 1920;
}

QFont sansFont(double px, QFont::Weight weight = QFont::Normal)
{
    QFont f(QStringLiteral("IBM Plex Sans"));
    f.setPixelSize(qMax(1, qRound(px)));
    f.setWeight(weight);
    f.setStyleStrategy(QFont::PreferAntialias);
    return f;
}

QFont monoFont(double px, QFont::Weight weight = QFont::Medium)
{
    QFont f(QStringLiteral("IBM Plex Mono"));
    f.setPixelSize(qMax(1, qRound(px)));
    f.setWeight(weight);
    f.setStyleStrategy(QFont::PreferAntialias);
    return f;
}

// Small capitals with tracking: the section labels of Settings.
QFont capsFont(double px, double u)
{
    QFont f = sansFont(px, QFont::DemiBold);
    f.setCapitalization(QFont::AllUppercase);
    f.setLetterSpacing(QFont::AbsoluteSpacing, 1.4 * u);
    return f;
}

double textWidth(const QFont& f, const QString& s)
{
    return QFontMetricsF(f).horizontalAdvance(s);
}

QImage newCanvas(int w, int h)
{
    QImage img(qMax(1, w), qMax(1, h), QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    return img;
}

// The renderers take straight (not premultiplied) ARGB8888, which is QImage's ARGB32 byte for
// byte on little-endian.
SDL_Surface* toSurface(const QImage& canvas)
{
    const QImage img = canvas.convertToFormat(QImage::Format_ARGB32);
    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, img.width(), img.height(), 32, SDL_PIXELFORMAT_ARGB8888);
    if (s == nullptr) {
        return nullptr;
    }
    for (int row = 0; row < img.height(); row++) {
        memcpy((Uint8*)s->pixels + row * s->pitch, img.constScanLine(row), img.width() * 4);
    }
    return s;
}

void beginPaint(QImage& img, QPainter& p)
{
    p.begin(&img);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
}

// The card every overlay sits on: the app's card colour, a light edge, round corners.
void drawBox(QPainter& p, const QRectF& r, double radius, const QColor& fill, double u)
{
    const double pen = qMax(1.0, 1.25 * u);
    p.setPen(QPen(kFrame, pen));
    p.setBrush(fill);
    const double h = pen / 2;
    p.drawRoundedRect(r.adjusted(h, h, -h, -h), radius, radius);
}

void drawDot(QPainter& p, const QPointF& centre, double d, const QColor& c)
{
    p.setPen(Qt::NoPen);
    p.setBrush(c);
    p.drawEllipse(centre, d / 2, d / 2);
}

// Text whose left edge is x and whose baseline is y.
// Breaks text into lines no wider than maxWidth: at spaces where possible,
// inside a word only when a single word is wider than the line.
QStringList wrapText(const QFont& f, const QString& text, double maxWidth)
{
    const QFontMetricsF fm(f);
    if (text.isEmpty()) return { QString() };
    if (maxWidth <= 1 || fm.horizontalAdvance(text) <= maxWidth) return { text };
    QStringList lines;
    QString line;
    for (const QString& word : text.split(QLatin1Char(' '))) {
        const QString candidate = line.isEmpty() ? word : line + QLatin1Char(' ') + word;
        if (fm.horizontalAdvance(candidate) <= maxWidth) {
            line = candidate;
            continue;
        }
        if (!line.isEmpty()) lines << line;
        line = word;
        while (line.size() > 1 && fm.horizontalAdvance(line) > maxWidth) {
            int n = line.size() - 1;
            while (n > 1 && fm.horizontalAdvance(line.left(n)) > maxWidth) n--;
            lines << line.left(n);
            line = line.mid(n);
        }
    }
    if (!line.isEmpty()) lines << line;
    return lines;
}

void drawText(QPainter& p, const QFont& f, const QColor& c, double x, double baseline, const QString& s)
{
    p.setFont(f);
    p.setPen(c);
    p.drawText(QPointF(x, baseline), s);
}

// The baseline that centres a line of font f in a band from top to top + height.
double centredBaseline(const QFont& f, double top, double height)
{
    const QFontMetricsF fm(f);
    return top + (height + fm.ascent() - fm.descent()) / 2;
}

void drawSvg(QPainter& p, const QString& path, const QRectF& r)
{
    if (path.isEmpty()) {
        return;
    }
    QSvgRenderer renderer(path);
    if (renderer.isValid()) {
        renderer.render(&p, r);
    }
}

// The card and bar box: the user's transparency (Settings > Overlay) on the app's card colour.
QColor statsFill()
{
    return StreamingPreferences::get()->overlayBoxColorValue();
}

double statsSizeFactor()
{
    return StreamingPreferences::get()->overlaySizeFactor();
}

} // namespace

OverlayManager::OverlayManager() :
    m_Renderer(nullptr)
{
    memset(m_Overlays, 0, sizeof(m_Overlays));

    // A new stream: its renderer will say how big it is.
    s_ViewportWidth = 0;
    s_ViewportHeight = 0;

    // The accent as the dark theme has it, read here because the Session — and so this — is
    // built on the thread the theme lives on; the surfaces are built on others.
    Theme* theme = Theme::get();
    m_Accent = theme != nullptr ? theme->darkAccent() : QColor(0x1e, 0x7a, 0x71);   // Phase Desk teal
    m_OnAccent = theme != nullptr ? theme->onColor(m_Accent) : QColor(0xff, 0xff, 0xff);
}

OverlayManager::~OverlayManager()
{
    for (int i = 0; i < OverlayType::OverlayMax; i++) {
        if (m_Overlays[i].surface != nullptr) {
            SDL_FreeSurface(m_Overlays[i].surface);
        }
    }
}

bool OverlayManager::isOverlayEnabled(OverlayType type)
{
    return m_Overlays[type].enabled;
}

void OverlayManager::updateOverlayText(OverlayType type, const char* text)
{
    m_Overlays[type].kind = KindText;
    SDL_utf8strlcpy(m_Overlays[type].text, text, sizeof(m_Overlays[0].text));

    setOverlayTextUpdated(type);
}

void OverlayManager::updateOverlayBar(OverlayType type, const OverlayBar& bar)
{
    {
        QMutexLocker lock(&m_ContentLock);
        m_Bars[type] = bar;
    }
    m_Overlays[type].kind = KindBar;

    setOverlayTextUpdated(type);
}

void OverlayManager::updateOverlayCard(OverlayType type, const OverlayCard& card)
{
    {
        QMutexLocker lock(&m_ContentLock);
        m_Cards[type] = card;
    }
    m_Overlays[type].kind = KindCard;

    setOverlayTextUpdated(type);
}

void OverlayManager::updateOverlayMenu(const OverlayMenu& menu)
{
    if (!m_Overlays[OverlaySessionMenu].enabled) {
        m_MenuScroll = 0;       // opens at the top
    }
    m_Menu = menu;
    m_Overlays[OverlaySessionMenu].kind = KindMenu;
    setOverlayTextUpdated(OverlaySessionMenu);
}

void OverlayManager::updateSessionButton(bool hovered, double opacity)
{
    m_ButtonHovered = hovered;
    m_ButtonOpacity = opacity;
    m_Overlays[OverlaySessionButton].kind = KindButton;
    setOverlayTextUpdated(OverlaySessionButton);
}

void OverlayManager::scrollMenu(int steps)
{
    m_MenuScroll += steps * qRound(menuUnit() * 40);
    m_MenuScroll = qMax(0, m_MenuScroll);       // the far end is clamped when it is drawn
    setOverlayTextUpdated(OverlaySessionMenu);
}

int OverlayManager::statsBarBottom()
{
    return s_BarBottom.load();
}

QSize OverlayManager::viewportSize()
{
    return QSize(s_ViewportWidth.load(), s_ViewportHeight.load());
}

SDL_Rect OverlayManager::sessionButtonRect(int viewportWidth, int viewportHeight)
{
    const StreamingPreferences* prefs = StreamingPreferences::get();
    const double u = viewportHeight / 1080.0;
    const int side = qRound(qBound(24, prefs->sessionButtonSize, 72) * u) + 2 * qRound(5 * u);
    const int margin = qRound(24 * u);
    // Default: the top centre, a little below the edge (where a laptop's camera is), or under
    // the statistics bar when that is shown there.
    Q_UNUSED(margin);
    SDL_Rect r = { (viewportWidth - side) / 2, qRound(8 * u), side, side };
    if (s_BarBottom > 0) {
        r.y = s_BarBottom + qRound(6 * u);
    }
    if (prefs->sessionButtonMoved()) {
        r.x = qRound(prefs->sessionButtonX * viewportWidth - side / 2.0);
        r.y = qRound(prefs->sessionButtonY * viewportHeight - side / 2.0);
    }
    r.x = qBound(0, r.x, qMax(0, viewportWidth - side));
    r.y = qBound(0, r.y, qMax(0, viewportHeight - side));
    return r;
}

QVector<OverlayMenuHit> OverlayManager::menuHits() const
{
    QVector<OverlayMenuHit> hits;
    const QSize vp = viewportSize();
    if (!m_Overlays[OverlaySessionMenu].enabled || vp.isEmpty() || m_MenuSize.isEmpty()) {
        return hits;
    }
    const SDL_Rect at = overlayRect(OverlaySessionMenu, vp.width(), vp.height(), m_MenuSize.width(), m_MenuSize.height());
    for (OverlayMenuHit h : m_MenuHits) {
        h.rect.translate(at.x, at.y);
        hits.append(h);
    }
    return hits;
}

void OverlayManager::setOverlayTextUpdated(OverlayType type)
{
    // Only update the overlay state if it's enabled. If it's not enabled,
    // the renderer has already been notified by setOverlayState().
    if (m_Overlays[type].enabled) {
        notifyOverlayUpdated(type);
    }
}

void OverlayManager::setOverlayState(OverlayType type, bool enabled)
{
    bool stateChanged = m_Overlays[type].enabled != enabled;

    m_Overlays[type].enabled = enabled;
    if (type == OverlayDebug && !enabled) {
        s_BarBottom = 0;
    }

    if (stateChanged) {
        if (!enabled) {
            // Empty the content on disable, so switching back on does not show a second-old
            // reading.
            m_Overlays[type].text[0] = 0;
            QMutexLocker lock(&m_ContentLock);
            m_Bars[type] = OverlayBar();
            m_Cards[type] = OverlayCard();
        }

        notifyOverlayUpdated(type);
    }
}

SDL_Surface* OverlayManager::getUpdatedOverlaySurface(OverlayType type)
{
    // If a new surface is available, return it. If not, return nullptr.
    // Caller must free the surface on success.
    return (SDL_Surface*)SDL_AtomicSetPtr((void**)&m_Overlays[type].surface, nullptr);
}

void OverlayManager::setOverlayRenderer(IOverlayRenderer* renderer)
{
    QWriteLocker lock(&m_OverlayRendererLock);
    m_Renderer = renderer;
}

SDL_Rect OverlayManager::overlayRect(OverlayType type, int viewportWidth, int viewportHeight,
                                     int surfaceWidth, int surfaceHeight)
{
    const int margin = qRound(24.0 * viewportHeight / 1080.0);
    SDL_Rect r = { 0, 0, surfaceWidth, surfaceHeight };

    switch (type) {
    case OverlayDebug:
        if (StreamingPreferences::get()->overlayLayout == StreamingPreferences::OVL_BAR) {
            r.x = (viewportWidth - surfaceWidth) / 2;
        }
        else {
            r.x = StreamingPreferences::get()->overlayPosition == StreamingPreferences::OVP_TOP_RIGHT
                    ? viewportWidth - surfaceWidth - margin : margin;
        }
        r.y = margin;
        // The bar's bottom, for the session button, which sits under it at the top centre.
        s_BarBottom = StreamingPreferences::get()->overlayLayout == StreamingPreferences::OVL_BAR ? r.y + surfaceHeight : 0;
        break;
    case OverlaySessionButton:
        return sessionButtonRect(viewportWidth, viewportHeight);
    case OverlaySessionMenu: {
        // Opens from the button, toward the middle of the screen, and stays on screen.
        const SDL_Rect b = sessionButtonRect(viewportWidth, viewportHeight);
        const int gap = qRound(8.0 * viewportHeight / 1080.0);
        const int bc = b.x + b.w / 2;
        // Centred under a button near the middle (its default place), else from its edge.
        if (qAbs(bc - viewportWidth / 2) < viewportWidth / 6) r.x = bc - surfaceWidth / 2;
        else r.x = (bc > viewportWidth / 2) ? b.x + b.w - surfaceWidth : b.x;
        r.y = (b.y + b.h / 2 < viewportHeight / 2) ? b.y + b.h + gap : b.y - gap - surfaceHeight;
        r.x = qBound(qMin(margin, viewportWidth - surfaceWidth), r.x, qMax(0, viewportWidth - surfaceWidth - margin));
        r.y = qBound(qMin(margin, viewportHeight - surfaceHeight), r.y, qMax(0, viewportHeight - surfaceHeight - margin));
        break;
    }
    case OverlayStatusUpdate:
    default:
        r.x = margin;
        r.y = viewportHeight - surfaceHeight - margin;
        break;
    }
    return r;
}

void OverlayManager::setDisplayScale(double scale)
{
    s_DisplayScaleMilli = scale > 0 ? qRound(scale * 1000) : 0;
}

void OverlayManager::setViewportSize(int width, int height)
{
    s_ViewportWidth = width;
    s_ViewportHeight = height;
}

void OverlayManager::notifyOverlayUpdated(OverlayType type)
{
    QReadLocker lock(&m_OverlayRendererLock);

    if (m_Renderer == nullptr) {
        return;
    }

    // Build the new surface.
    SDL_Surface* newSurface = nullptr;
    if (m_Overlays[type].enabled) {
        switch (m_Overlays[type].kind) {
        case KindBar:   newSurface = buildBarSurface(type);   break;
        case KindCard:  newSurface = buildCardSurface(type);  break;
        case KindMenu:  newSurface = buildMenuSurface();      break;
        case KindButton: newSurface = buildButtonSurface();   break;
        default:        newSurface = buildTextSurface(type);  break;
        }
    }

    // Exchange the old surface with the new one
    SDL_Surface* oldSurface = (SDL_Surface*)SDL_AtomicSetPtr(
        (void**)&m_Overlays[type].surface,
        newSurface);

    // Notify the renderer
    m_Renderer->notifyOverlayUpdated(type);

    // Free the old surface
    if (oldSurface != nullptr) {
        SDL_FreeSurface(oldSurface);
    }
}

// The in-stream notices ("Gamepad mouse mode active", the clipboard's): their lines on a small
// card, bottom left.
SDL_Surface* OverlayManager::buildTextSurface(OverlayType type)
{
    QStringList lines = QString::fromUtf8(m_Overlays[type].text).split(QLatin1Char('\n'));
    while (!lines.isEmpty() && lines.last().isEmpty()) {
        lines.removeLast();
    }
    if (lines.isEmpty()) {
        return nullptr;
    }

    const double u = unitFor(1.0);
    const QFont first = sansFont(17 * u, QFont::DemiBold);
    const QFont rest = sansFont(15 * u);
    const double padX = 18 * u, padY = 12 * u, lineH = 24 * u;

    double w = 0;
    for (int i = 0; i < lines.size(); i++) {
        w = qMax(w, textWidth(i == 0 ? first : rest, lines[i]));
    }

    QImage img = newCanvas(qCeil(w + padX * 2), qCeil(lineH * lines.size() + padY * 2));
    QPainter p;
    beginPaint(img, p);
    drawBox(p, QRectF(0, 0, img.width(), img.height()), 12 * u, QColor(kCard.red(), kCard.green(), kCard.blue(), 0xE6), u);
    for (int i = 0; i < lines.size(); i++) {
        const QFont& f = i == 0 ? first : rest;
        drawText(p, f, i == 0 ? kText : kText2, padX, centredBaseline(f, padY + i * lineH, lineH), lines[i]);
    }
    p.end();
    return toSurface(img);
}

/*
 * The card (8.3.0, direction A): the app's card, a header with the host's name beside the status
 * dot (green, red when any figure shown is past its threshold), then the sections — a rule, the
 * title in small capitals, a row per figure with its label left and its value right in mono.
 * A value past its threshold is red, with a red mark at the row's left edge.
 */
SDL_Surface* OverlayManager::buildCardSurface(OverlayType type)
{
    QMutexLocker lock(&m_ContentLock);
    const OverlayCard& card = m_Cards[type];
    if (card.sections.isEmpty()) {
        return nullptr;
    }

    const double u = unitFor(statsSizeFactor());
    if (u != m_SlotUnit) {
        m_BarSlotWidths.clear();
        m_CardSlotWidths.clear();
        m_SlotUnit = u;
    }

    const QFont caps = capsFont(11 * u, u);
    const QFont chipFont = [&]() { QFont f = sansFont(11.5 * u, QFont::DemiBold); f.setLetterSpacing(QFont::AbsoluteSpacing, 1.0 * u); return f; }();
    const QFont label = sansFont(15 * u);
    const QFont value = monoFont(15 * u);

    const double pad = 18 * u, headerH = 26 * u, rowH = 25 * u, titleH = 26 * u, gap = 10 * u;
    const double labelGap = 28 * u;

    // Width: the widest label + value, values in their grown slots; the header; a floor.
    bool alert = false;
    double contentW = 280 * u;
    double labelColW = 0, valueColW = 0;
    for (const OverlayCardSection& s : card.sections) {
        for (const OverlayCardRow& r : s.rows) {
            alert = alert || r.warn;
            const int vw = qCeil(textWidth(value, r.value));
            const int slot = qMax(vw, m_CardSlotWidths.value(r.label, 0));
            m_CardSlotWidths.insert(r.label, slot);
            labelColW = qMax(labelColW, textWidth(label, r.label));
            valueColW = qMax(valueColW, double(slot));
        }
    }
    const double chipW = textWidth(chipFont, m_HostName) + 7 * u + 6 * u + 18 * u;
    contentW = qMax(contentW, labelColW + labelGap + valueColW);
    contentW = qMax(contentW, textWidth(caps, QStringLiteral("Performance")) + 16 * u + chipW);

    double h = pad + headerH;
    for (const OverlayCardSection& s : card.sections) {
        h += gap + titleH + rowH * s.rows.size();
    }
    h += pad;

    QImage img = newCanvas(qCeil(contentW + pad * 2), qCeil(h));
    QPainter p;
    beginPaint(img, p);
    drawBox(p, QRectF(0, 0, img.width(), img.height()), 14 * u, statsFill(), u);

    // Header: PERFORMANCE, and the host's chip on the right.
    double y = pad;
    drawText(p, caps, kText2, pad, centredBaseline(caps, y, headerH), QStringLiteral("Performance"));
    {
        const double ch = 24 * u;
        const QRectF chip(pad + contentW - chipW, y + (headerH - ch) / 2, chipW, ch);
        p.setPen(QPen(kFrame, qMax(1.0, u)));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(chip, ch / 2, ch / 2);
        drawDot(p, QPointF(chip.left() + 9 * u + 3.5 * u, chip.center().y()), 7 * u, alert ? kDanger : kOnline);
        drawText(p, chipFont, kText, chip.left() + 9 * u + 7 * u + 6 * u, centredBaseline(chipFont, chip.top(), ch), m_HostName);
    }
    y += headerH;

    for (const OverlayCardSection& s : card.sections) {
        y += gap;
        p.setPen(QPen(kLine, qMax(1.0, u)));
        p.drawLine(QPointF(pad, y - gap / 2), QPointF(pad + contentW, y - gap / 2));
        drawText(p, caps, kText3, pad, centredBaseline(caps, y + 4 * u, titleH - 4 * u), s.title);
        y += titleH;
        for (const OverlayCardRow& r : s.rows) {
            if (r.warn) {
                p.setPen(Qt::NoPen);
                p.setBrush(kDanger);
                const double mh = rowH * 0.62;
                p.drawRoundedRect(QRectF(pad - 10 * u, y + (rowH - mh) / 2, 3 * u, mh), 1.5 * u, 1.5 * u);
            }
            drawText(p, label, kText2, pad, centredBaseline(label, y, rowH), r.label);
            const double vw = textWidth(value, r.value);
            drawText(p, value, r.warn ? kDanger : kText, pad + contentW - vw, centredBaseline(value, y, rowH), r.value);
            y += rowH;
        }
    }

    p.end();
    return toSurface(img);
}

/*
 * The bar (8.3.0, direction A): a pill at the top centre, the status dot first, then the entries
 * between thin dividers — each a label in small capitals, the value in mono and its unit. Past
 * 85% of the viewport's width it wraps, between entries only, each line centred.
 *
 * ⚠️ The width is kept steady on purpose. The bar is centred, so a width that followed the
 * digits would move both of its edges every second; instead each value has a slot as wide as
 * the widest that figure has been this session, and is right-aligned in it.
 */
SDL_Surface* OverlayManager::buildBarSurface(OverlayType type)
{
    QMutexLocker lock(&m_ContentLock);
    const OverlayBar& bar = m_Bars[type];
    if (bar.entries.isEmpty()) {
        return nullptr;
    }

    const double u = unitFor(statsSizeFactor());
    if (u != m_SlotUnit) {
        m_BarSlotWidths.clear();
        m_CardSlotWidths.clear();
        m_SlotUnit = u;
    }

    const QFont caps = capsFont(11 * u, u);
    const QFont value = monoFont(17 * u);
    const QFont unit = sansFont(12.5 * u);
    const double lineH = 44 * u, padX = 16 * u, dotD = 9 * u, space = 14 * u, inner = 7 * u;

    // Every entry's width, its values in their slots.
    struct PartLayout { double labelW; double slotW; double valueW; double unitW; };
    QVector<QVector<PartLayout>> layouts;
    QVector<double> entryW;
    bool alert = false;
    for (const OverlayBarEntry& e : bar.entries) {
        QVector<PartLayout> parts;
        double w = 0;
        for (int i = 0; i < e.parts.size(); i++) {
            const OverlayBarPart& part = e.parts[i];
            alert = alert || part.warn;
            PartLayout pl;
            pl.labelW = part.label.isEmpty() ? 0 : textWidth(caps, part.label);
            pl.valueW = textWidth(value, part.value);
            pl.slotW = qMax(pl.valueW, double(m_BarSlotWidths.value(part.key, 0)));
            m_BarSlotWidths.insert(part.key, qCeil(pl.slotW));
            pl.unitW = part.unit.isEmpty() ? 0 : textWidth(unit, part.unit);
            w += (i > 0 ? space : 0) + (pl.labelW > 0 ? pl.labelW + inner : 0) + pl.slotW + (pl.unitW > 0 ? inner * 0.7 + pl.unitW : 0);
            parts.append(pl);
        }
        layouts.append(parts);
        entryW.append(w);
    }

    // Whole entries per line; the first line also carries the dot.
    const double divider = space * 2 + qMax(1.0, u);
    const double maxLineW = viewportWidth() * 0.85 - padX * 2;
    QVector<QVector<int>> lines;
    QVector<double> lineW;
    {
        QVector<int> cur;
        double w = dotD + space;
        for (int e = 0; e < entryW.size(); e++) {
            const double add = cur.isEmpty() ? entryW[e] : divider + entryW[e];
            if (!cur.isEmpty() && w + add > maxLineW) {
                lines.append(cur);
                lineW.append(w);
                cur.clear();
                w = entryW[e];
            }
            else {
                w += add;
            }
            cur.append(e);
        }
        lines.append(cur);
        lineW.append(w);
    }
    double contentW = 0;
    for (double w : lineW) {
        contentW = qMax(contentW, w);
    }

    const double h = lineH * lines.size();
    QImage img = newCanvas(qCeil(contentW + padX * 2), qCeil(h));
    QPainter p;
    beginPaint(img, p);
    drawBox(p, QRectF(0, 0, img.width(), img.height()), lines.size() == 1 ? h / 2 : 18 * u, statsFill(), u);

    for (int l = 0; l < lines.size(); l++) {
        const double top = l * lineH;
        const double baseline = centredBaseline(value, top, lineH);
        double x = padX + (contentW - lineW[l]) / 2;
        if (l == 0) {
            drawDot(p, QPointF(x + dotD / 2, top + lineH / 2), dotD, alert ? kDanger : kOnline);
            x += dotD + space;
        }
        for (int n = 0; n < lines[l].size(); n++) {
            const int e = lines[l][n];
            if (n > 0) {
                x += space;
                p.setPen(QPen(kFrame, qMax(1.0, u)));
                p.drawLine(QPointF(x, top + lineH * 0.28), QPointF(x, top + lineH * 0.72));
                x += qMax(1.0, u) + space;
            }
            const OverlayBarEntry& entry = bar.entries[e];
            for (int i = 0; i < entry.parts.size(); i++) {
                const OverlayBarPart& part = entry.parts[i];
                const PartLayout& pl = layouts[e][i];
                if (i > 0) {
                    x += space;
                }
                if (pl.labelW > 0) {
                    drawText(p, caps, part.warn ? QColor(kDanger.red(), kDanger.green(), kDanger.blue(), 0xCC) : kText3, x, baseline, part.label);
                    x += pl.labelW + inner;
                }
                drawText(p, value, part.warn ? kDanger : kText, x + pl.slotW - pl.valueW, baseline, part.value);
                x += pl.slotW;
                if (pl.unitW > 0) {
                    x += inner * 0.7;
                    drawText(p, unit, kText2, x, baseline, part.unit);
                    x += pl.unitW;
                }
            }
        }
    }

    p.end();
    return toSurface(img);
}


/*
 * The session button: the app icon, at the user's transparency until the pointer is on it,
 * then whole, with the accent ring. Its size is the user's, in the overlays' unit.
 */
SDL_Surface* OverlayManager::buildButtonSurface()
{
    const QSize vp = viewportSize();
    const int vpH = vp.height() > 0 ? vp.height() : 1080;
    const double u = vpH / 1080.0;
    const StreamingPreferences* prefs = StreamingPreferences::get();
    const int pad = qRound(5 * u);
    const int icon = qRound(qBound(24, prefs->sessionButtonSize, 72) * u);
    QImage img = newCanvas(icon + 2 * pad, icon + 2 * pad);
    QPainter p;
    beginPaint(img, p);
    if (m_ButtonOpacity >= 0) {
        p.setOpacity(qBound(0.0, m_ButtonOpacity, 1.0));      // the first-connect fade
    }
    else if (!m_ButtonHovered) {
        p.setOpacity((100 - qBound(0, prefs->sessionButtonTransparency, 90)) / 100.0);
    }
    drawSvg(p, QStringLiteral(":/res/local.phasedesk.PhaseDesk.svg"), QRectF(pad, pad, icon, icon));
    if (m_ButtonHovered) {
        const double w = qMax(1.5, 2 * u);
        p.setPen(QPen(m_Accent, w));
        p.setBrush(Qt::NoBrush);
        const QRectF ring(w / 2, w / 2, img.width() - w, img.height() - w);
        p.drawRoundedRect(ring, ring.width() * 0.26, ring.height() * 0.26);
    }
    p.end();
    return toSurface(img);
}

/*
 * The session menu (Phase Desk 8.7): sections in the app's card, two columns where the window
 * has room and one where it doesn't, the rows of each a label at the left and its state at the
 * right — a switch, a value with a chevron, a key combination. The focused row is washed in the
 * accent, the hovered one in the tile colour. A choice being changed lists its options under
 * it; a confirmation dims the menu and sits in its middle.
 *
 * Taller than the room under (or over) the button, it scrolls: the content is drawn whole, and
 * the part in view is what is shown, with a thin bar at the right edge. Every row, option and
 * button in view is recorded with its rectangle for the pointer (menuHits()).
 *
 * Its size is the user's (menu text size), on the overlays' unit, not the statistics' size.
 */
SDL_Surface* OverlayManager::buildMenuSurface()
{
    const OverlayMenu& m = m_Menu;
    m_MenuHits.clear();
    const double u0 = unitFor(1.0);
    const double u = menuUnit() * qBound(0.7, m.textScale, 1.6);

    const QFont title = sansFont(19 * u, QFont::DemiBold);
    const QFont subtitle = sansFont(14 * u);
    const QFont caps = capsFont(12 * u, u);
    const QFont label = sansFont(16 * u);
    const QFont value = monoFont(14 * u);
    const QFont info = sansFont(14 * u);
    const QFont foot = sansFont(13 * u);

    const double pad = 18 * u, colGap = 24 * u;
    const double headerH = 34 * u, rowH = 34 * u, infoH = 24 * u, groupH = 34 * u, footH = 30 * u;
    const double labelGap = 16 * u, rowPadV = 6 * u;

    // The room: the viewport less its margins, and in height the side of the button it opens on.
    const QSize vp = viewportSize().isEmpty() ? QSize(1920, 1080) : viewportSize();
    const int margin = qRound(24 * u0);
    const SDL_Rect btn = sessionButtonRect(vp.width(), vp.height());
    const int gap = qRound(8 * u0);
    const int roomW = vp.width() - 2 * margin;
    const int roomH = qMax(qRound(200 * u0), (btn.y + btn.h / 2 < vp.height() / 2)
                           ? vp.height() - (btn.y + btn.h + gap) - margin
                           : btn.y - gap - margin);

    // What sits at the right of a row (switch, value and chevron, hint) and how wide it is.
    auto rightWidth = [&](const OverlayMenuItem& it) {
        double w = 0;
        if (it.kind == OverlayMenuItem::Toggle) w = 32 * u;
        else if (it.kind == OverlayMenuItem::Choice) w = 8 * u + 7 * u + textWidth(value, it.value);
        if (!it.hint.isEmpty() && it.kind != OverlayMenuItem::Choice)
            w += textWidth(value, it.hint) + (it.kind == OverlayMenuItem::Toggle ? 8 * u : 0);
        return w;
    };
    // The width a row needs to show everything on one line.
    auto neededWidth = [&](const OverlayMenuItem& it) {
        if (it.kind == OverlayMenuItem::Info)
            return 16 * u + textWidth(info, it.label) + (it.hint.isEmpty() ? 0 : labelGap + textWidth(value, it.hint));
        if (it.kind == OverlayMenuItem::Button) return 36 * u + textWidth(label, it.label);
        return 18 * u + textWidth(label, it.label) + labelGap + rightWidth(it);
    };
    auto sectionWidth = [&](const OverlayMenuSection& sec) {
        double w = textWidth(caps, sec.title) + (sec.tag.isEmpty() ? 0 : 9 * u + textWidth(caps, sec.tag));
        for (const OverlayMenuItem& it : sec.items) w = qMax(w, neededWidth(it));
        return w;
    };

    // Columns as wide as their longest row, two side by side when they fit, one when they don't;
    // never wider than the room (what is still too long wraps).
    QVector<OverlayMenuSection> cols[2] = { m.columns[0], m.columns[1] };
    double colW = 340 * u;
    for (int c = 0; c < 2; c++) {
        for (const OverlayMenuSection& sec : cols[c]) colW = qMax(colW, sectionWidth(sec));
    }
    int ncols = 2;
    if (pad * 2 + colW * 2 + colGap > roomW) {
        ncols = 1;
        cols[0] += cols[1];
        cols[1].clear();
    }
    colW = qMin(colW, (roomW - pad * 2 - (ncols - 1) * colGap) / double(ncols));

    // The header: the subtitle beside the title when both fit, under it when they don't.
    double width = pad * 2 + colW * ncols + colGap * (ncols - 1);
    const double headerLine = textWidth(title, m.title) + 24 * u + textWidth(subtitle, m.subtitle);
    if (pad * 2 + headerLine > width) width = qMin(double(roomW), pad * 2 + headerLine);
    const bool subtitleBelow = !m.subtitle.isEmpty() && pad * 2 + headerLine > width;
    const QStringList titleLines = wrapText(title, m.title, width - pad * 2);
    const QStringList subtitleLines = subtitleBelow ? wrapText(subtitle, m.subtitle, width - pad * 2) : QStringList();
    const double titleH = qMax(headerH, titleLines.size() * QFontMetricsF(title).lineSpacing() + 2 * rowPadV);
    const double headerTotal = titleH + subtitleLines.size() * QFontMetricsF(subtitle).lineSpacing()
                               + (subtitleBelow ? rowPadV : 0);

    // Each row's lines: the label, and a long choice value, wrap; the row grows to hold them.
    struct RowLines { QStringList label; QStringList right; double h = 0; };
    auto rowLines = [&](const OverlayMenuItem& it) {
        RowLines r;
        if (it.kind == OverlayMenuItem::Info) {
            const double hintW = it.hint.isEmpty() ? 0 : labelGap + textWidth(value, it.hint);
            r.label = wrapText(info, it.label, qMax(40 * u, colW - 16 * u - hintW));
            r.h = qMax(infoH, r.label.size() * QFontMetricsF(info).lineSpacing() + rowPadV);
            return r;
        }
        if (it.kind == OverlayMenuItem::Button) {
            r.label = wrapText(label, it.label, colW - 36 * u);
            r.h = qMax(rowH, r.label.size() * QFontMetricsF(label).lineSpacing() + 2 * rowPadV) + 8 * u;
            return r;
        }
        const double inner = colW - 18 * u;
        double rightW = rightWidth(it);
        if (it.kind == OverlayMenuItem::Choice) {
            const double valueMax = inner * 0.55 - 15 * u;
            r.right = wrapText(value, it.value, valueMax);
            double widest = 0;
            for (const QString& l : r.right) widest = qMax(widest, textWidth(value, l));
            rightW = widest + 15 * u;
        }
        r.label = wrapText(label, it.label, qMax(40 * u, inner - labelGap - rightW));
        const double labelH = r.label.size() * QFontMetricsF(label).lineSpacing();
        const double rightH = r.right.size() * QFontMetricsF(value).lineSpacing();
        r.h = qMax(rowH, qMax(labelH, rightH) + 2 * rowPadV);
        return r;
    };

    auto sectionHeight = [&](const OverlayMenuSection& sec) {
        double h = groupH;
        for (const OverlayMenuItem& it : sec.items) h += rowLines(it).h;
        return h;
    };
    double colH[2] = { 0, 0 };
    for (int c = 0; c < ncols; c++) {
        for (const OverlayMenuSection& sec : cols[c]) colH[c] += sectionHeight(sec);
    }
    const QStringList footLines = wrapText(foot, m.footer, width - pad * 2);
    const double footTotal = qMax(footH, footLines.size() * QFontMetricsF(foot).lineSpacing() + rowPadV);
    const double fullH = pad + headerTotal + qMax(colH[0], colH[1]) + footTotal + pad * 0.6;
    const int viewH = qMin(qCeil(fullH), roomH);

    QImage full = newCanvas(qCeil(width), qCeil(fullH));
    QPainter p;
    beginPaint(full, p);

    const QColor accentSoft(qRound(kCard.red() * 0.82 + m_Accent.red() * 0.18),
                            qRound(kCard.green() * 0.82 + m_Accent.green() * 0.18),
                            qRound(kCard.blue() * 0.82 + m_Accent.blue() * 0.18));

    // Lines as a block centred in [top, top + h): from x (left-aligned) or ending at x (right-aligned).
    auto drawLines = [&](const QFont& f, const QColor& c, double x, double top, double h,
                         const QStringList& lines, bool alignRight) {
        const QFontMetricsF fm(f);
        double lineTop = top + (h - lines.size() * fm.lineSpacing()) / 2;
        for (const QString& line : lines) {
            drawText(p, f, c, alignRight ? x - textWidth(f, line) : x, centredBaseline(f, lineTop, fm.lineSpacing()), line);
            lineTop += fm.lineSpacing();
        }
    };

    double y = pad;
    drawLines(title, kText, pad, y, titleH, titleLines, false);
    if (subtitleBelow) {
        drawLines(subtitle, kText3, pad, y + titleH - rowPadV / 2,
                  subtitleLines.size() * QFontMetricsF(subtitle).lineSpacing(), subtitleLines, false);
    }
    else {
        drawText(p, subtitle, kText3, width - pad - textWidth(subtitle, m.subtitle), centredBaseline(title, y, titleH), m.subtitle);
    }
    y += headerTotal;
    const double top = y;

    QVector<OverlayMenuHit> hits;
    QRectF choiceAnchor, focusRect;
    for (int c = 0; c < ncols; c++) {
        const double x = pad + c * (colW + colGap);
        double cy = top;
        for (const OverlayMenuSection& sec : cols[c]) {
            p.setPen(QPen(kLine, qMax(1.0, u0)));
            p.drawLine(QPointF(x, cy + 4 * u), QPointF(x + colW, cy + 4 * u));
            const double bl = centredBaseline(caps, cy + 6 * u, groupH - 6 * u);
            drawText(p, caps, kText3, x, bl, sec.title);
            if (!sec.tag.isEmpty()) {
                drawText(p, caps, kWarning, x + textWidth(caps, sec.title) + 9 * u, bl, sec.tag);
            }
            cy += groupH;
            for (const OverlayMenuItem& it : sec.items) {
                const RowLines rl = rowLines(it);
                if (it.kind == OverlayMenuItem::Info) {
                    drawLines(info, kText2, x + 8 * u, cy, rl.h, rl.label, false);
                    if (!it.hint.isEmpty()) {
                        drawLines(value, kText3, x + colW - 9 * u, cy, rl.h, QStringList { it.hint }, true);
                    }
                    cy += rl.h;
                    continue;
                }
                if (it.kind == OverlayMenuItem::Button) {
                    const QRectF b(x + 6 * u, cy + 4 * u, colW - 12 * u, rl.h - 8 * u);
                    p.setPen(QPen(it.focused ? m_Accent : kFrame, qMax(1.0, u0)));
                    p.setBrush(it.hovered || it.focused ? kTile : Qt::transparent);
                    p.drawRoundedRect(b, 8 * u, 8 * u);
                    const QFontMetricsF fm(label);
                    double lineTop = b.top() + (b.height() - rl.label.size() * fm.lineSpacing()) / 2;
                    for (const QString& line : rl.label) {
                        drawText(p, label, kText, b.center().x() - textWidth(label, line) / 2,
                                 centredBaseline(label, lineTop, fm.lineSpacing()), line);
                        lineTop += fm.lineSpacing();
                    }
                    hits.append({ OverlayMenuHit::Item, it.id, b.toAlignedRect() });
                    if (it.focused) focusRect = b;
                    cy += rl.h;
                    continue;
                }
                const QRectF row(x, cy, colW, rl.h);
                if (it.focused) focusRect = row;
                if (it.focused || it.hovered) {
                    p.setPen(Qt::NoPen);
                    p.setBrush(it.focused ? accentSoft : kTile);
                    p.drawRoundedRect(row.adjusted(0, 1 * u, 0, -1 * u), 7 * u, 7 * u);
                }
                const QColor lc = it.dimmed ? kOffline : it.danger ? kDanger : kText;
                drawLines(label, lc, x + 9 * u, cy, rl.h, rl.label, false);
                const double right = x + colW - 9 * u;
                if (it.kind == OverlayMenuItem::Toggle) {
                    const QRectF sw(right - 32 * u, cy + (rl.h - 18 * u) / 2, 32 * u, 18 * u);
                    p.setPen(Qt::NoPen);
                    p.setBrush(it.dimmed ? kTile : it.on ? m_Accent : QColor(0x5c, 0x5b, 0x55));
                    p.drawRoundedRect(sw, sw.height() / 2, sw.height() / 2);
                    p.setBrush(it.dimmed ? kOffline : QColor(Qt::white));
                    const double kd = 14 * u;
                    p.drawEllipse(QRectF(it.on ? sw.right() - 2 * u - kd : sw.left() + 2 * u, sw.top() + 2 * u, kd, kd));
                }
                else if (it.kind == OverlayMenuItem::Choice) {
                    const double chev = 8 * u;
                    drawLines(value, it.dimmed ? kOffline : kText2, right - chev - 7 * u, cy, rl.h, rl.right, true);
                    QPainterPath tri;
                    const double cx = right - chev / 2, ty = cy + rl.h / 2 - chev * 0.25;
                    tri.moveTo(cx - chev / 2, ty);
                    tri.lineTo(cx + chev / 2, ty);
                    tri.lineTo(cx, ty + chev * 0.55);
                    tri.closeSubpath();
                    p.setPen(Qt::NoPen);
                    p.setBrush(it.dimmed ? kOffline : kText3);
                    p.drawPath(tri);
                    if (it.id == m.choiceItem) choiceAnchor = row;
                }
                if (!it.hint.isEmpty() && it.kind != OverlayMenuItem::Choice) {
                    const double hx = right - (it.kind == OverlayMenuItem::Toggle ? 40 * u : 0);
                    drawLines(value, kText3, hx, cy, rl.h, QStringList { it.hint }, true);
                }
                if (!it.dimmed) {
                    hits.append({ OverlayMenuHit::Item, it.id, row.toAlignedRect() });
                }
                cy += rl.h;
            }
        }
    }

    p.setPen(QPen(kLine, qMax(1.0, u0)));
    p.drawLine(QPointF(pad, fullH - footTotal - pad * 0.4), QPointF(width - pad, fullH - footTotal - pad * 0.4));
    drawLines(foot, kText3, pad, fullH - footTotal - pad * 0.4, footTotal, footLines, false);
    p.end();

    // What is in view: the keys' selection kept on screen, the far end clamped.
    const int maxScroll = qMax(0, qCeil(fullH) - viewH);
    if (m.ensureFocusVisible && !focusRect.isNull()) {
        if (focusRect.top() - 6 * u < m_MenuScroll) m_MenuScroll = qRound(focusRect.top() - 6 * u);
        if (focusRect.bottom() + 6 * u > m_MenuScroll + viewH) m_MenuScroll = qRound(focusRect.bottom() + 6 * u - viewH);
    }
    m_MenuScroll = qBound(0, m_MenuScroll, maxScroll);
    const int sy = m_MenuScroll;

    QImage img = newCanvas(qCeil(width), viewH);
    m_MenuSize = img.size();
    beginPaint(img, p);
    drawBox(p, QRectF(0, 0, img.width(), img.height()), 14 * u, QColor(kCard.red(), kCard.green(), kCard.blue(), 0xF7), u0);
    p.save();
    QPainterPath clip;
    clip.addRoundedRect(QRectF(0, 0, img.width(), img.height()), 14 * u, 14 * u);
    p.setClipPath(clip);
    p.drawImage(QPointF(0, -sy), full);
    p.restore();
    const QRect inView(0, 0, img.width(), img.height());
    for (OverlayMenuHit h : hits) {
        h.rect.translate(0, -sy);
        if (inView.intersects(h.rect)) {
            h.rect = h.rect.intersected(inView);
            m_MenuHits.append(h);
        }
    }
    if (maxScroll > 0) {
        // Where the view is in the whole.
        const double trackH = img.height() - 28 * u;
        const double thumbH = qMax(24 * u, trackH * viewH / fullH);
        const double thumbY = 14 * u + (trackH - thumbH) * sy / maxScroll;
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0x9d, 0x9b, 0x93, 0x80));
        p.drawRoundedRect(QRectF(img.width() - 7 * u, thumbY, 3 * u, thumbH), 1.5 * u, 1.5 * u);
    }

    // An open choice: its options under (or, near the bottom, over) its row, in view.
    if (m.choiceItem >= 0 && !choiceAnchor.isNull() && !m.choiceOptions.isEmpty()) {
        const QRectF anchor = choiceAnchor.translated(0, -sy);
        const double optH = 30 * u;
        double listW = 230 * u;
        for (const QString& option : m.choiceOptions) listW = qMax(listW, textWidth(value, option) + 44 * u);
        listW = qMin(listW, double(img.width()) - 8 * u);
        const QFontMetricsF vfm(value);
        QVector<QStringList> optionLines;
        QVector<double> optionH;
        for (const QString& option : m.choiceOptions) {
            optionLines << wrapText(value, option, listW - 8 * u - 34 * u);
            optionH << qMax(optH, optionLines.last().size() * vfm.lineSpacing() + 10 * u);
        }
        // From the focused option back while they fit, then forward while they fit.
        const int count = int(m.choiceOptions.size());
        const double avail = qMax(optH, img.height() - 16 * u);
        int last = qBound(0, m.choiceFocused, count - 1);
        int first = last;
        double used = optionH[first];
        while (first > 0 && used + optionH[first - 1] <= avail) used += optionH[--first];
        while (last + 1 < count && used + optionH[last + 1] <= avail) used += optionH[++last];
        const double listH = used + 8 * u;
        double ly = anchor.bottom() + 2 * u;
        if (ly + listH > img.height() - 4 * u) ly = anchor.top() - 2 * u - listH;
        ly = qBound(4 * u, ly, qMax(4 * u, img.height() - 4 * u - listH));
        const QRectF list(qMax(4 * u, anchor.right() - listW), ly, listW, listH);
        p.setPen(QPen(kFrame, qMax(1.0, u0)));
        p.setBrush(QColor(0x2b, 0x2b, 0x28));
        p.drawRoundedRect(list, 9 * u, 9 * u);
        double oy = list.top() + 4 * u;
        for (int idx = first; idx <= last; idx++) {
            const QRectF o(list.left() + 4 * u, oy, listW - 8 * u, optionH[idx]);
            oy += optionH[idx];
            if (idx == m.choiceFocused || idx == m.choiceHovered) {
                p.setPen(Qt::NoPen);
                p.setBrush(idx == m.choiceFocused ? accentSoft : QColor(0x36, 0x35, 0x31));
                p.drawRoundedRect(o, 6 * u, 6 * u);
            }
            double lineTop = o.top() + (o.height() - optionLines[idx].size() * vfm.lineSpacing()) / 2;
            for (const QString& line : optionLines[idx]) {
                drawText(p, value, idx == m.choiceCurrent ? kText : kText2, o.left() + 10 * u,
                         centredBaseline(value, lineTop, vfm.lineSpacing()), line);
                lineTop += vfm.lineSpacing();
            }
            if (idx == m.choiceCurrent) {
                drawDot(p, QPointF(o.right() - 10 * u, o.center().y()), 7 * u, m_Accent);
            }
            m_MenuHits.append({ OverlayMenuHit::Option, idx, o.toAlignedRect() });
        }
    }

    // A confirmation: the menu dimmed, the question in the middle of the view. Only its
    // buttons answer.
    if (m.confirm) {
        m_MenuHits.clear();
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0x10, 0x10, 0x0f, 0xB8));
        p.drawRoundedRect(QRectF(0, 0, img.width(), img.height()), 14 * u, 14 * u);
        const QFont dTitle = sansFont(18 * u, QFont::DemiBold);
        const QFont body = sansFont(15 * u);
        const QFont btnF = sansFont(15 * u, QFont::DemiBold);
        const double dw = qMin(460 * u, width - 2 * pad), dp = 20 * u;
        const QRectF bodyBox = QFontMetricsF(body).boundingRect(QRectF(0, 0, dw - 2 * dp, 2000 * u), Qt::TextWordWrap, m.confirmBody);
        const double btnH = 36 * u, btnGap = 8 * u;
        const QStringList dTitleLines = wrapText(dTitle, m.confirmTitle, dw - 2 * dp);
        const double dTitleH = qMax(26 * u, dTitleLines.size() * QFontMetricsF(dTitle).lineSpacing());
        double buttonsW = 0;
        for (const QString& t : m.confirmButtons) buttonsW += textWidth(btnF, t) + 30 * u + btnGap;
        const bool stacked = buttonsW - btnGap > dw - 2 * dp;
        const int nButtons = int(m.confirmButtons.size());
        const double buttonsH = stacked ? nButtons * btnH + qMax(0, nButtons - 1) * btnGap : btnH;
        const double dh = dp + dTitleH + 10 * u + bodyBox.height() + 20 * u + buttonsH + dp;
        const QRectF d((width - dw) / 2, qMax(8 * u, (img.height() - dh) / 2), dw, dh);
        drawBox(p, d, 14 * u, kCard, u0);
        {
            const QFontMetricsF fm(dTitle);
            double lineTop = d.top() + dp + (dTitleH - dTitleLines.size() * fm.lineSpacing()) / 2;
            for (const QString& line : dTitleLines) {
                drawText(p, dTitle, kText, d.left() + dp, centredBaseline(dTitle, lineTop, fm.lineSpacing()), line);
                lineTop += fm.lineSpacing();
            }
        }
        p.setFont(body);
        p.setPen(kText2);
        p.drawText(QRectF(d.left() + dp, d.top() + dp + dTitleH + 10 * u, dw - 2 * dp, bodyBox.height() + 4 * u), Qt::TextWordWrap, m.confirmBody);
        double bx = d.right() - dp;
        double byStack = d.bottom() - dp - btnH;
        for (int i = m.confirmButtons.size() - 1; i >= 0; i--) {
            const QString& t = m.confirmButtons[i];
            const double bw = stacked ? dw - 2 * dp : textWidth(btnF, t) + 30 * u;
            const QRectF b(stacked ? d.left() + dp : bx - bw, stacked ? byStack : d.bottom() - dp - btnH, bw, btnH);
            byStack -= btnH + btnGap;
            const bool primary = i == m.confirmButtons.size() - 1;
            const bool focus = i == m.confirmFocused, hover = i == m.confirmHovered;
            if (primary) {
                p.setPen(focus ? QPen(kText, qMax(1.5, 2 * u)) : Qt::NoPen);
                const QColor f = m.confirmDanger ? QColor(0xb5, 0x46, 0x3a) : m_Accent;
                p.setBrush(hover ? f.lighter(112) : f);
            }
            else {
                p.setPen(QPen(focus ? m_Accent : QColor(0x5c, 0x5b, 0x55), focus ? qMax(1.5, 2 * u) : qMax(1.0, u0)));
                p.setBrush(hover ? kTile : Qt::transparent);
            }
            p.drawRoundedRect(b, 8 * u, 8 * u);
            drawText(p, btnF, primary ? (m.confirmDanger ? QColor(Qt::white) : m_OnAccent) : kText,
                     stacked ? b.center().x() - textWidth(btnF, t) / 2 : b.left() + 15 * u,
                     centredBaseline(btnF, b.top(), b.height()), t);
            m_MenuHits.append({ OverlayMenuHit::ConfirmButton, i, b.toAlignedRect() });
            bx = b.left() - 8 * u;
        }
    }
    m_MenuHits.append({ OverlayMenuHit::Panel, 0, QRect(0, 0, img.width(), img.height()) });

    p.end();
    return toSurface(img);
}
