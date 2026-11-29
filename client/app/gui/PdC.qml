pragma Singleton
import QtQuick 2.15
import Theme 1.0

// Phase Desk colours, light and dark. One shared instance for the whole app (a singleton, declared in qmldir). Follows Theme.light, so the Appearance setting
// (Light / Dark / System / Automatic) switches every Phase Desk screen at once.
QtObject {
    readonly property bool dark: !Theme.light
    readonly property color floor:      dark ? "#161615" : "#F4F3EF"
    readonly property color header:     dark ? "#1C1C1A" : "#FBFAF7"
    readonly property color card:       dark ? "#20201E" : "#FFFFFF"
    readonly property color line:       dark ? "#363531" : "#DEDCD5"
    readonly property color lineSoft:   dark ? "#2B2B28" : "#ECEAE4"
    readonly property color popupLine:  dark ? "#45443F" : "#C9C7BF"
    readonly property color control:    dark ? "#5C5B55" : "#B9B7AE"
    readonly property color controlHigh: dark ? "#8F8D85" : "#8A8880"
    readonly property color text:       dark ? "#EDEBE5" : "#1C1C1A"
    readonly property color text2:      dark ? "#C2C0B8" : "#4A4944"
    readonly property color text3:      dark ? "#9D9B93" : "#5F5E58"
    // Accent: the colour chosen in Settings → Appearance (Theme keeps a Light and a Dark
    // shade of it). Everything else accent-coloured is worked out from it here, held to
    // readable contrast whatever colour was chosen.
    readonly property color accent:      Theme.accent                                  // fills (buttons, switches)
    readonly property color accentHover: dark ? Qt.lighter(accent, 1.12) : Qt.darker(accent, 1.18)
    readonly property color accentSoft:  _mix(card, accent, dark ? 0.18 : 0.08)        // tinted backgrounds
    readonly property color accentLine:  _mix(card, accent, dark ? 0.45 : 0.30)        // their borders
    readonly property color accentText:  _readable(accent, accentSoft, 4.5)            // accent-coloured text
    readonly property color textOnAccent: _contrast("#FFFFFF", accent) >= _contrast("#161615", accent) ? "#FFFFFF" : "#161615"

    function _lum(col) {
        function ch(v) { return v <= 0.04045 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4) }
        return 0.2126 * ch(col.r) + 0.7152 * ch(col.g) + 0.0722 * ch(col.b)
    }
    function _contrast(a, b) {
        var la = _lum(Qt.color(a)), lb = _lum(Qt.color(b))
        return (Math.max(la, lb) + 0.05) / (Math.min(la, lb) + 0.05)
    }
    function _mix(a, b, t) {
        a = Qt.color(a); b = Qt.color(b)
        return Qt.rgba(a.r * (1 - t) + b.r * t, a.g * (1 - t) + b.g * t, a.b * (1 - t) + b.b * t, 1)
    }
    // The colour itself if it reads well enough on bg; otherwise moved toward white (dark
    // theme) or black (light theme) one step at a time until it does.
    function _readable(col, bg, ratio) {
        var c = Qt.color(col)
        for (var i = 0; i <= 20 && _contrast(c, bg) < ratio; ++i)
            c = _mix(col, dark ? "#FFFFFF" : "#000000", i / 20)
        return c
    }
    readonly property color online:     dark ? "#4CC38A" : "#16875A"
    readonly property color offline:    dark ? "#77756E" : "#9A988F"
    readonly property color danger:     dark ? "#F08070" : "#A32D22"
    readonly property color chip:       dark ? "#2E2E2B" : "#E7E5DE"
    readonly property color scrim:      dark ? "#99000000" : "#661C1C1A"
    readonly property string sans: "IBM Plex Sans"
    readonly property string mono: "IBM Plex Mono"
}
