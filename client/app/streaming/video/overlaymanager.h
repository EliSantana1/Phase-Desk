#pragma once

#include <QColor>
#include <QSize>
#include <QHash>
#include <QMutex>
#include <QRect>
#include <QStringList>
#include <QString>
#include <QVector>
#include <QByteArray>
#include <QReadWriteLock>

#include "SDL_compat.h"

namespace Overlay {

enum OverlayType {
    OverlayDebug,
    OverlayStatusUpdate,
    // Drawn last, so they sit over everything else: the session button, then its menu.
    OverlaySessionButton,
    OverlaySessionMenu,
    OverlayMax
};

// One figure of the bar (8.3.0, issue #47): a label, its value and its unit. `key` names the
// value's slot so the bar keeps its width from one second to the next (see buildBarSurface).
// `warn` draws it in red.
struct OverlayBarPart {
    int key = 0;
    QString label;
    QString value;
    QString unit;
    bool warn = false;
};

// One entry between the bar's dividers. Usually one part; the host metrics have two (GPU, CPU).
// An entry is never split across lines.
struct OverlayBarEntry {
    QVector<OverlayBarPart> parts;
};

struct OverlayBar {
    QVector<OverlayBarEntry> entries;
};

// The card (8.3.0): the figures in sections, a label and a value per row.
struct OverlayCardRow {
    QString label;
    QString value;
    bool warn = false;
};

struct OverlayCardSection {
    QString title;
    QVector<OverlayCardRow> rows;
};

struct OverlayCard {
    QVector<OverlayCardSection> sections;
};

// The session menu (OverlaySessionMenu): two columns of sections, a dropdown when a choice is
// open, and a confirmation over it when an action asks first.
struct OverlayMenuItem {
    enum Kind { Action, Toggle, Choice, Info, Button };
    int id = 0;
    int kind = Action;
    QString label;
    QString value;                             // a choice's current value
    QString hint;                              // dim text at the right, e.g. a key combination
    bool on = false;                           // a toggle's state
    bool danger = false;                       // drawn in red (Quit Stream)
    bool dimmed = false;                       // unavailable now
    bool focused = false;                      // the keyboard / controller selection
    bool hovered = false;                      // under the pointer
};

struct OverlayMenuSection {
    QString title;
    QString tag;                               // amber text beside the title ("quick reconnect")
    QVector<OverlayMenuItem> items;
};

struct OverlayMenu {
    QString title;
    QString subtitle;
    QVector<OverlayMenuSection> columns[2];
    QString footer;
    // An open choice: its options drawn as a list under the item.
    int choiceItem = -1;
    QStringList choiceOptions;
    int choiceCurrent = -1;
    int choiceFocused = -1;
    int choiceHovered = -1;
    // A confirmation over the menu.
    bool confirm = false;
    QString confirmTitle;
    QString confirmBody;
    QStringList confirmButtons;                // left to right; the last one is the action
    bool confirmDanger = false;                // the action in red (Quit Stream), else the accent
    int confirmFocused = -1;
    int confirmHovered = -1;
    double textScale = 1.0;                    // the user's menu text size
    bool ensureFocusVisible = false;           // scroll so the focused row shows (keys moved it)
};

// What is where on the menu's surface, for the pointer: filled when the surface is built.
struct OverlayMenuHit {
    enum Kind { Item, Option, ConfirmButton, Panel };
    int kind = Item;
    int id = 0;                                // the item's id, the option's or the button's index
    QRect rect;                                // in the surface's pixels
};

class IOverlayRenderer
{
public:
    virtual ~IOverlayRenderer() = default;

    virtual void notifyOverlayUpdated(OverlayType type) = 0;
};

class OverlayManager
{
public:
    OverlayManager();
    ~OverlayManager();

    bool isOverlayEnabled(OverlayType type);
    // Plain lines on a small card: the in-stream notices (OverlayStatusUpdate).
    void updateOverlayText(OverlayType type, const char* text);
    // The performance overlay as a bar (Settings > Overlay > Layout = Bar) or as the card.
    void updateOverlayBar(OverlayType type, const OverlayBar& bar);
    void updateOverlayCard(OverlayType type, const OverlayCard& card);
    // The session menu, and the session button (hovered: drawn whole, with the accent ring).
    void updateOverlayMenu(const OverlayMenu& menu);
    // opacity: 0..1 overrides the user's transparency (the fade after connecting); < 0 = none.
    void updateSessionButton(bool hovered, double opacity = -1);
    // Scrolls the menu by steps of a row's height (negative: up), when it is taller than room.
    void scrollMenu(int steps);
    // The menu's hit areas from its last build, in viewport pixels; empty when it is not shown.
    QVector<OverlayMenuHit> menuHits() const;
    // The button's place in a viewport of this size (also where the menu opens from).
    static SDL_Rect sessionButtonRect(int viewportWidth, int viewportHeight);
    // The viewport the overlays are drawn into (0 × 0 until the renderer has said).
    static QSize viewportSize();
    // The statistics bar's bottom edge while it is shown at the top centre, else 0.
    static int statsBarBottom();
    void setOverlayTextUpdated(OverlayType type);
    void setOverlayState(OverlayType type, bool enabled);
    SDL_Surface* getUpdatedOverlaySurface(OverlayType type);

    void setOverlayRenderer(IOverlayRenderer* renderer);

    // The host's name on the card's chip, set once by the Session as it is built.
    void setHostName(const QString& name) { m_HostName = name; }

    /**
     * Where an overlay of @p surfaceWidth × @p surfaceHeight goes in a viewport of
     * @p viewportWidth × @p viewportHeight, as a top-left corner with y growing downwards —
     * renderers whose y grows upwards flip it. One answer for all of them (8.3.0):
     *  - the card: the top corner the user chose (Settings > Overlay > Position);
     *  - the bar: the top centre;
     *  - the Stream Settings panel: always the bottom centre, so it never meets either;
     *  - the notices: the bottom left.
     * The margin follows the viewport's height, like every other measure of the overlays.
     */
    static SDL_Rect overlayRect(OverlayType type, int viewportWidth, int viewportHeight,
                                int surfaceWidth, int surfaceHeight);

    /**
     * The size the overlays are drawn into, from the renderer. Every measure of the overlays
     * is a fraction of the height (1 unit = 1 px at 1080p), so they keep their proportions at
     * any resolution; the bar wraps between entries past 85% of the width. Renderers call it
     * whenever their output size is known or changes.
     */
    static void setViewportSize(int width, int height);
    // The scale of the display the session window is on (1.0 = 96 dpi, 1.7 at 170%), so the
    // session menu keeps the size of the app's own text whatever the window's size.
    static void setDisplayScale(double scale);

private:
    void notifyOverlayUpdated(OverlayType type);
    SDL_Surface* buildTextSurface(OverlayType type);
    SDL_Surface* buildBarSurface(OverlayType type);
    SDL_Surface* buildCardSurface(OverlayType type);
    SDL_Surface* buildMenuSurface();
    SDL_Surface* buildButtonSurface();

    enum Kind { KindText, KindBar, KindCard, KindMenu, KindButton };

    // POD only — this array is memset-zeroed in the constructor. The structured content lives
    // in the arrays below.
    struct {
        bool enabled;
        int kind;
        // 2048 since 6.0.0, when this held the whole performance overlay; it holds only the
        // notices now, which are a line or two.
        char text[2048];
        SDL_Surface* surface;
    } m_Overlays[OverlayMax];
    // ⚠️ Bars and cards under m_ContentLock: the decoder thread writes them every second, and
    // the overlay hotkey rebuilds the surface from the main thread when it switches the
    // overlay back on.
    OverlayBar m_Bars[OverlayMax];
    OverlayCard m_Cards[OverlayMax];
    QMutex m_ContentLock;
    // Widest value each slot has shown in this session — bar parts by key, card rows by label.
    // The bar is centred and the card can sit in the right corner, so a width that followed
    // the digits would move an edge every second; a slot only grows, and only until the figure
    // has been at its widest once. Cleared when the unit changes (size or window).
    QHash<int, int> m_BarSlotWidths;
    QHash<QString, int> m_CardSlotWidths;
    double m_SlotUnit = 0;
    // The app's accent as it is in the dark theme — the overlays always sit on video —,
    // and what reads on it. Taken when the stream starts, on the thread the theme lives on.
    QColor m_Accent;
    QColor m_OnAccent;
    QString m_HostName;
    OverlayMenu m_Menu;
    QVector<OverlayMenuHit> m_MenuHits;        // surface pixels
    QSize m_MenuSize;
    bool m_ButtonHovered = false;
    double m_ButtonOpacity = -1;
    int m_MenuScroll = 0;       // pixels from the top of the menu's content
    IOverlayRenderer* m_Renderer;
    QReadWriteLock m_OverlayRendererLock;
};

}
