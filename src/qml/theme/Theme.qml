pragma Singleton
import QtQuick
import "../zen/ZenLogic.mjs" as ZenLogic

QtObject {
    id: root

    // Zen Boosts (set by ZenBoostController; null / 0 / "" = no Boost). Order:
    // active theme -> Boost light/dark palette -> Boost tint on the accent.
    property var boostPalette: null
    property color boostTint: "transparent"
    property real boostTintStrength: 0
    property string boostBorder: ""
    function _boosted(name, fallback) {
        return boostPalette && boostPalette[name] !== undefined ? boostPalette[name] : fallback
    }

    property color base: _boosted("base", theme.base)
    property color mantle: _boosted("mantle", theme.mantle)
    property color crust: _boosted("crust", theme.crust)
    property color surface: _boosted("surface", theme.surface)
    property color overlay: _boosted("overlay", theme.overlay)
    property color text: _boosted("text", theme.text)
    // InkForm is one-colour line art: only tint non-folder icons when a monochrome theme is active.
    readonly property string iconInk: (typeof config !== "undefined" && config && String(config.iconTheme).toLowerCase() === "inkform")
        ? String(text).replace("#", "")
        : ""
    property color subtext: _boosted("subtext", theme.subtext)
    property color muted: _boosted("muted", theme.muted)
    readonly property color _paletteAccent: _boosted("accent", theme.accent)
    property color accent: boostTintStrength > 0
        ? ZenLogic.tintedAccent(String(_paletteAccent), String(boostTint), boostTintStrength, String(base))
        : _paletteAccent
    property color success: _boosted("success", theme.success)
    property color warning: _boosted("warning", theme.warning)
    property color error: _boosted("error", theme.error)

    // Zen borders around the card, panels and tiles: a Boost's colour, else
    // Settings' colour, else derived from the theme so it follows Matugen.
    readonly property color zenBorder: ZenLogic.borderColor({
        boost: boostBorder,
        custom: (typeof config !== "undefined" && config && config.zenBorderColor) ? config.zenBorderColor : "",
        accent: String(accent),
        overlay: String(overlay)
    })
    readonly property int zenBorderWidth: (typeof config !== "undefined" && config
                                           && config.zenBorderWidth !== undefined) ? config.zenBorderWidth : 1
    property var terminalPalette: theme.terminalPalette

    // Knowledge-layer roles. Any of these can be overridden under [colors] in a
    // theme; otherwise they derive from the base roles so a light theme stays
    // light. themeRevision is read so bindings re-evaluate on live reloads even
    // though hasColor()/color() are invokable calls QML cannot track by itself.
    readonly property int themeRevision: theme.themeRevision
    property color rating: _optionalRole("rating", accent)
    property color focusRing: _optionalRole("focus_ring", accent)
    property color selection: _optionalRole("selection", mix(base, accent, 0.30))
    property color calendarToday: _optionalRole("calendar_today", accent)
    property color calendarWeekend: _optionalRole("calendar_weekend", mantle)
    property color boardColumn: _optionalRole("board_column", mantle)
    property color boardCard: _optionalRole("board_card", surface)
    property color editorBg: _optionalRole("editor_bg", base)
    property color codeBg: _optionalRole("code_bg", mantle)
    property color link: _optionalRole("link", accent)
    // Folder-icon tint and selection highlight. Themes may map both from their
    // palette (Matugen uses tertiary/secondary); otherwise they follow accent
    // and folders keep the icon theme's own colours.
    property color folder: _optionalRole("folder", accent)
    property color highlight: _optionalRole("highlight", accent)
    readonly property bool hasFolderTint: {
        if (themeRevision < 0)
            return false
        return theme.hasColor("folder")
    }
    readonly property string folderTint: _hexChannel(folder.r) + _hexChannel(folder.g) + _hexChannel(folder.b)
    // Eight tag/status colours: the theme's [labels], else ANSI 1-6 then 9-10,
    // else eight OKLCH slots derived from the accent.
    readonly property var labelPalette: {
        if (theme.labelPalette.length === 8)
            return theme.labelPalette
        if (terminalPalette.length === 16) {
            const ansi = []
            const wanted = [1, 2, 3, 4, 5, 6, 9, 10]
            for (let i = 0; i < wanted.length; ++i)
                ansi.push(terminalPalette[wanted[i]])
            return ansi
        }
        return _derivedLabelPalette(root.accent)
    }
    // The same eight colours before any Boost tint: the Boost swatches, and
    // what "@labelN" Boost colours resolve to (from the tinted accent they
    // would feed back into the tint).
    readonly property var swatchPalette: theme.labelPalette.length === 8 || terminalPalette.length === 16
        ? labelPalette : _derivedLabelPalette(_paletteAccent)

    property int radiusSmall: config.radiusSmall
    property int radiusMedium: config.radiusMedium
    property int radiusLarge: config.radiusLarge
    readonly property real baseFontSize: {
        var pointSize = Qt.application.font.pointSize
        return pointSize > 0 ? pointSize : 10
    }
    // Icons of dotfiles are drawn at this opacity so they stand apart.
    readonly property real hiddenIconOpacity: 0.55
    readonly property real uiScale: Math.max(1.0, baseFontSize / 10.0)
    readonly property int spacing: Math.round(8 * uiScale)
    readonly property int fontSmall: Math.max(9, Math.round(baseFontSize - 1))
    readonly property int fontNormal: Math.max(10, Math.round(baseFontSize))
    readonly property int fontLarge: Math.max(12, Math.round(baseFontSize + 2))
    readonly property int controlSize: Math.round(32 * uiScale)
    readonly property int compactControlSize: Math.round(28 * uiScale)
    readonly property int titleBarHeight: Math.round(34 * uiScale)
    readonly property int toolbarRowHeight: Math.round(44 * uiScale)
    property bool transparencyEnabled: config.transparencyEnabled
    property real transparencyLevel: Math.max(0, Math.min(1, config.transparencyLevel))
    // What containerColor() applies. One animated value, so toggling transparency
    // fades the window in and out instead of snapping, and level changes ease too.
    property real transparencyStrength: transparencyEnabled ? transparencyLevel : 0
    property bool animationsEnabled: config.animationsEnabled

    readonly property int animDurationFast: animationsEnabled ? config.animDurationFast : 0
    readonly property int animDuration: animationsEnabled ? config.animDuration : 0
    readonly property int animDurationSlow: animationsEnabled ? config.animDurationSlow : 0
    // Tiered reduced motion (UX §3.4): reduce_motion keeps fades but drops
    // travel and scaling; animations_enabled = false (everything instant)
    // implies it. No config (some test harnesses) means full motion.
    readonly property bool reducedMotion: (typeof config !== "undefined" && config)
        ? (config.reduceMotion === true || config.animationsEnabled === false) : false
    // A duration for motion that survives reduced motion as a fade: capped at
    // 150 ms there, unchanged otherwise (0 stays 0 when animations are off).
    function motionMs(normalMs) {
        return reducedMotion ? Math.min(normalMs, 150) : normalMs
    }
    function _curveToEasing(name) {
        switch (name) {
        case "Linear":       return Easing.Linear
        case "InCubic":      return Easing.InCubic
        case "OutCubic":     return Easing.OutCubic
        case "InOutCubic":   return Easing.InOutCubic
        case "OutBack":      return Easing.OutBack
        case "InOutQuad":    return Easing.InOutQuad
        case "OutQuad":      return Easing.OutQuad
        case "OutExpo":      return Easing.OutExpo
        case "InOutExpo":    return Easing.InOutExpo
        case "Bezier":       return Easing.BezierSpline
        default:             return Easing.OutCubic
        }
    }

    readonly property int animEasingEnter: _curveToEasing(config.animCurveEnter)
    readonly property int animEasingExit: _curveToEasing(config.animCurveExit)
    readonly property int animEasingTransition: _curveToEasing(config.animCurveTransition)
    // Material-design standard easing curve. Used when any of the above
    // resolves to Easing.BezierSpline — every Behavior that consumes one
    // of the animEasing* properties also sets easing.bezierCurve to this.
    readonly property var animBezierCurve: [0.4, 0.0, 0.2, 1.0, 1.0, 1.0]

    // Optional [colors] role lookup. The revision read is the binding
    // dependency; hasColor() itself is not trackable by QML.
    function _optionalRole(name, fallback) {
        if (themeRevision < 0)
            return fallback
        // A Boost (tint or light/dark) recolours the base roles; the theme
        // file's own extras belong to the old palette, so derive them instead.
        if (boostPalette || boostTintStrength > 0)
            return fallback
        return theme.hasColor(name) ? theme.color(name) : fallback
    }

    // Opaque blend, the same recipe QuillThemeBinding uses for surface1.
    function mix(from, to, amount) {
        return Qt.rgba(from.r + (to.r - from.r) * amount,
                       from.g + (to.g - from.g) * amount,
                       from.b + (to.b - from.b) * amount, 1.0)
    }

    // Bare RRGGBB (no '#') for the icon provider's ?color= tint parameter.
    function _hexChannel(value) {
        var n = Math.round(Math.max(0, Math.min(1, value)) * 255).toString(16)
        return n.length < 2 ? "0" + n : n
    }

    function _linearChannel(value) {
        var v = Math.max(0, Math.min(1, value))
        return v <= 0.04045 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4)
    }

    function relativeLuminance(color) {
        return 0.2126 * _linearChannel(color.r)
             + 0.7152 * _linearChannel(color.g)
             + 0.0722 * _linearChannel(color.b)
    }

    function contrastRatio(a, b) {
        var la = relativeLuminance(a)
        var lb = relativeLuminance(b)
        return (Math.max(la, lb) + 0.05) / (Math.min(la, lb) + 0.05)
    }

    // WCAG-picked text for a single fill: whichever candidate is more readable.
    function contrastPick(a, b, background) {
        return contrastRatio(a, background) >= contrastRatio(b, background) ? a : b
    }

    // Slot chip background: the slot colour tints the theme background, unless
    // the theme overrides [colors].tag_fill for uniform chips.
    function labelFill(slot) {
        if (themeRevision < 0)
            return accent
        var s = Number(slot) || 0
        s = ((s % 8) + 8) % 8
        var slotColor = root.labelPalette.length === 8 ? root.labelPalette[s] : root.accent
        return theme.hasColor("tag_fill") ? theme.color("tag_fill") : mix(root.base, slotColor, 0.18)
    }

    function labelText(slot) {
        if (themeRevision < 0)
            return text
        if (theme.hasColor("tag_text"))
            return theme.color("tag_text")
        return contrastPick(root.text, root.base, root.labelFill(slot))
    }

    function _srgbToLinear(value) {
        return value <= 0.04045 ? value / 12.92 : Math.pow((value + 0.055) / 1.055, 2.4)
    }

    function _linearToSrgb(value) {
        if (value <= 0)
            return 0
        if (value >= 1)
            return 1
        return value <= 0.0031308 ? 12.92 * value : 1.055 * Math.pow(value, 1 / 2.4) - 0.055
    }

    // sRGB -> OKLab (Björn Ottosson's matrices).
    function _oklab(color) {
        var r = _srgbToLinear(color.r)
        var g = _srgbToLinear(color.g)
        var b = _srgbToLinear(color.b)
        var l = 0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b
        var m = 0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b
        var s = 0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b
        var l_ = Math.cbrt(l)
        var m_ = Math.cbrt(m)
        var s_ = Math.cbrt(s)
        return {
            L: 0.2104542553 * l_ + 0.7936177850 * m_ - 0.0040720468 * s_,
            a: 1.9779984951 * l_ - 2.4285922050 * m_ + 0.4505937099 * s_,
            b: 0.0259040371 * l_ + 0.7827717662 * m_ - 0.8086757660 * s_
        }
    }

    // OKLCH -> sRGB, clamped into gamut.
    function _oklch(lightness, chroma, hueDegrees) {
        var h = hueDegrees * Math.PI / 180
        var a = chroma * Math.cos(h)
        var b = chroma * Math.sin(h)
        var l_ = lightness + 0.3963377774 * a + 0.2158037573 * b
        var m_ = lightness - 0.1055613458 * a - 0.0638541728 * b
        var s_ = lightness - 0.0894841775 * a - 1.2914855480 * b
        var l = l_ * l_ * l_
        var m = m_ * m_ * m_
        var s = s_ * s_ * s_
        var r = 4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s
        var g = -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s
        var bl = -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s
        return Qt.rgba(_linearToSrgb(r), _linearToSrgb(g), _linearToSrgb(bl), 1.0)
    }

    function _derivedLabelPalette(fromAccent) {
        const lab = _oklab(fromAccent)
        const chroma = Math.sqrt(lab.a * lab.a + lab.b * lab.b)
        const hue = Math.atan2(lab.b, lab.a) * 180 / Math.PI
        const slots = [fromAccent, root.success, root.subtext]
        for (let i = 1; i <= 5; ++i)
            slots.push(_oklch(lab.L, chroma, hue + i * 45))
        return slots
    }

    Behavior on base {
        ColorAnimation { duration: root.animDurationSlow; easing.type: root.animEasingTransition; easing.bezierCurve: root.animBezierCurve }
    }

    Behavior on mantle {
        ColorAnimation { duration: root.animDurationSlow; easing.type: root.animEasingTransition; easing.bezierCurve: root.animBezierCurve }
    }

    Behavior on crust {
        ColorAnimation { duration: root.animDurationSlow; easing.type: root.animEasingTransition; easing.bezierCurve: root.animBezierCurve }
    }

    Behavior on surface {
        ColorAnimation { duration: root.animDurationSlow; easing.type: root.animEasingTransition; easing.bezierCurve: root.animBezierCurve }
    }

    Behavior on overlay {
        ColorAnimation { duration: root.animDurationSlow; easing.type: root.animEasingTransition; easing.bezierCurve: root.animBezierCurve }
    }

    Behavior on text {
        ColorAnimation { duration: root.animDurationSlow; easing.type: root.animEasingTransition; easing.bezierCurve: root.animBezierCurve }
    }

    Behavior on subtext {
        ColorAnimation { duration: root.animDurationSlow; easing.type: root.animEasingTransition; easing.bezierCurve: root.animBezierCurve }
    }

    Behavior on muted {
        ColorAnimation { duration: root.animDurationSlow; easing.type: root.animEasingTransition; easing.bezierCurve: root.animBezierCurve }
    }

    Behavior on accent {
        ColorAnimation { duration: root.animDurationSlow; easing.type: root.animEasingTransition; easing.bezierCurve: root.animBezierCurve }
    }

    Behavior on success {
        ColorAnimation { duration: root.animDurationSlow; easing.type: root.animEasingTransition; easing.bezierCurve: root.animBezierCurve }
    }

    Behavior on warning {
        ColorAnimation { duration: root.animDurationSlow; easing.type: root.animEasingTransition; easing.bezierCurve: root.animBezierCurve }
    }

    Behavior on error {
        ColorAnimation { duration: root.animDurationSlow; easing.type: root.animEasingTransition; easing.bezierCurve: root.animBezierCurve }
    }

    Behavior on rating {
        ColorAnimation { duration: root.animDurationSlow; easing.type: root.animEasingTransition; easing.bezierCurve: root.animBezierCurve }
    }

    Behavior on focusRing {
        ColorAnimation { duration: root.animDurationSlow; easing.type: root.animEasingTransition; easing.bezierCurve: root.animBezierCurve }
    }

    Behavior on selection {
        ColorAnimation { duration: root.animDurationSlow; easing.type: root.animEasingTransition; easing.bezierCurve: root.animBezierCurve }
    }

    Behavior on calendarToday {
        ColorAnimation { duration: root.animDurationSlow; easing.type: root.animEasingTransition; easing.bezierCurve: root.animBezierCurve }
    }

    Behavior on calendarWeekend {
        ColorAnimation { duration: root.animDurationSlow; easing.type: root.animEasingTransition; easing.bezierCurve: root.animBezierCurve }
    }

    Behavior on boardColumn {
        ColorAnimation { duration: root.animDurationSlow; easing.type: root.animEasingTransition; easing.bezierCurve: root.animBezierCurve }
    }

    Behavior on boardCard {
        ColorAnimation { duration: root.animDurationSlow; easing.type: root.animEasingTransition; easing.bezierCurve: root.animBezierCurve }
    }

    Behavior on editorBg {
        ColorAnimation { duration: root.animDurationSlow; easing.type: root.animEasingTransition; easing.bezierCurve: root.animBezierCurve }
    }

    Behavior on codeBg {
        ColorAnimation { duration: root.animDurationSlow; easing.type: root.animEasingTransition; easing.bezierCurve: root.animBezierCurve }
    }

    Behavior on link {
        ColorAnimation { duration: root.animDurationSlow; easing.type: root.animEasingTransition; easing.bezierCurve: root.animBezierCurve }
    }

    Behavior on folder {
        ColorAnimation { duration: root.animDurationSlow; easing.type: root.animEasingTransition; easing.bezierCurve: root.animBezierCurve }
    }

    Behavior on highlight {
        ColorAnimation { duration: root.animDurationSlow; easing.type: root.animEasingTransition; easing.bezierCurve: root.animBezierCurve }
    }

    Behavior on radiusSmall {
        NumberAnimation { duration: root.animDurationFast; easing.type: root.animEasingEnter; easing.bezierCurve: root.animBezierCurve }
    }

    Behavior on radiusMedium {
        NumberAnimation { duration: root.animDurationFast; easing.type: root.animEasingEnter; easing.bezierCurve: root.animBezierCurve }
    }

    Behavior on radiusLarge {
        NumberAnimation { duration: root.animDurationFast; easing.type: root.animEasingEnter; easing.bezierCurve: root.animBezierCurve }
    }

    Behavior on transparencyStrength {
        NumberAnimation { duration: root.animDurationSlow; easing.type: root.animEasingTransition; easing.bezierCurve: root.animBezierCurve }
    }

    // Mark up a file name for Text.StyledText with every case-insensitive
    // occurrence of query in accent + bold. The name is HTML-escaped, so
    // callers must switch to StyledText only when a query is set.
    // ponytail: glob queries (* ? [ ^ $) get no highlight; matching them
    // against the name needs the proxy's regex, which QML can't reach.
    function highlightMatch(name, query) {
        var esc = function(s) {
            return s.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;")
        }
        if (!query || /[*?\[]/.test(query) || query[0] === "^" || query[query.length - 1] === "$")
            return esc(name)
        var lower = name.toLowerCase()
        var q = query.toLowerCase()
        var out = ""
        var i = 0
        while (true) {
            var j = lower.indexOf(q, i)
            if (j < 0) break
            out += esc(name.substring(i, j))
                + '<font color="' + accent + '"><b>' + esc(name.substring(j, j + q.length)) + '</b></font>'
            i = j + q.length
        }
        return out + esc(name.substring(i))
    }

    function containerColor(color, defaultAlpha) {
        var alpha = 1 - transparencyStrength * (1 - defaultAlpha)
        return Qt.rgba(color.r, color.g, color.b, alpha)
    }
}
