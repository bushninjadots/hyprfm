// Pure decisions behind the Zen layout. No Qt objects in here: QML passes
// plain values in, and tests/tst_zenlogic.cpp calls the same functions.

const URI_SCHEME = /^[a-z][a-z0-9+.-]*:\/\//i

// What the address bar does with its text: navigate to a path, run a
// search, or nothing at all.
export function addressInputKind(text) {
    const value = String(text ?? "").trim()
    if (value.length === 0)
        return "none"
    if (value.startsWith("/") || value.startsWith("~") || URI_SCHEME.test(value))
        return "path"
    return "search"
}

// Same XDG folder icons BookmarkModel uses for the standard folders.
const KNOWN_FOLDERS = {
    "Downloads": "folder-download",
    "Documents": "folder-documents",
    "Pictures": "folder-pictures",
    "Music": "folder-music",
    "Videos": "folder-videos",
    "Desktop": "user-desktop"
}

function stripTrailingSlash(path) {
    return path.length > 1 && path.endsWith("/") ? path.slice(0, -1) : path
}

// Tiles for the Essentials grid: blank, repeated and missing folders are
// left out, so a deleted folder never shows as a broken tile.
export function essentialTiles(paths, homePath, exists) {
    const home = stripTrailingSlash(String(homePath ?? ""))
    const seen = new Set()
    const tiles = []
    for (const raw of paths ?? []) {
        const path = stripTrailingSlash(String(raw ?? "").trim())
        if (path.length === 0 || seen.has(path))
            continue
        seen.add(path)
        if (!exists(path))
            continue
        if (path === home) {
            tiles.push({ path: path, name: "Home", icon: "go-home" })
            continue
        }
        const name = path.slice(path.lastIndexOf("/") + 1) || path
        const known = path === home + "/" + name ? KNOWN_FOLDERS[name] : undefined
        tiles.push({ path: path, name: name, icon: known ?? "folder" })
    }
    return tiles
}

// Width of the strip along the sidebar's window edge that brings the
// sidebar back in compact mode.
export const REVEAL_EDGE = 6

export function compactSidebarVisible(state) {
    if (!state.compact)
        return true
    if (state.keyboardReveal || state.hovered)
        return true
    const x = state.pointerX
    if (x < 0 || x > state.windowWidth)
        return false
    return state.onRight ? x >= state.windowWidth - REVEAL_EDGE
                         : x <= REVEAL_EDGE
}

// --- Colours (Boosts and borders) -------------------------------------

// "#rgb", "#rrggbb" or "#aarrggbb" (QML's colour strings) -> {r,g,b} 0..1.
function parseColor(text) {
    let s = String(text || "").trim().replace(/^#/, "")
    if (s.length === 3)
        s = s.split("").map(c => c + c).join("")
    if (s.length === 8)
        s = s.substring(2)
    if (!/^[0-9a-fA-F]{6}$/.test(s))
        return null
    return {
        r: parseInt(s.substring(0, 2), 16) / 255,
        g: parseInt(s.substring(2, 4), 16) / 255,
        b: parseInt(s.substring(4, 6), 16) / 255
    }
}

function toHex(c) {
    const h = v => Math.round(Math.max(0, Math.min(1, v)) * 255).toString(16).padStart(2, "0")
    return "#" + h(c.r) + h(c.g) + h(c.b)
}

function mix(a, b, t) {
    return { r: a.r + (b.r - a.r) * t, g: a.g + (b.g - a.g) * t, b: a.b + (b.b - a.b) * t }
}

function luminance(c) {
    const ch = v => v <= 0.03928 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4)
    return 0.2126 * ch(c.r) + 0.7152 * ch(c.g) + 0.0722 * ch(c.b)
}

function contrast(a, b) {
    const la = luminance(a), lb = luminance(b)
    return (Math.max(la, lb) + 0.05) / (Math.min(la, lb) + 0.05)
}

export const MIN_ACCENT_CONTRAST = 3.0

// The accent inside a Boosted folder: the theme accent moved towards the
// Boost tint by strength (0..1), then pushed away from the background until
// it is readable again (contrast >= 3 against base). Returns "#rrggbb".
export function tintedAccent(accent, tint, strength, base) {
    const a = parseColor(accent)
    const t = parseColor(tint)
    const bg = parseColor(base)
    if (!a)
        return String(accent)
    const s = Math.max(0, Math.min(1, Number(strength) || 0))
    if (!t || s === 0)
        return toHex(a)
    let c = mix(a, t, s)
    if (bg && contrast(c, bg) < MIN_ACCENT_CONTRAST) {
        // Push towards whichever end can be read against this background.
        const black = { r: 0, g: 0, b: 0 }, white = { r: 1, g: 1, b: 1 }
        const target = contrast(black, bg) >= contrast(white, bg) ? black : white
        for (let step = 1; step <= 20 && contrast(c, bg) < MIN_ACCENT_CONTRAST; ++step)
            c = mix(mix(a, t, s), target, step / 20)
    }
    return toHex(c)
}

// Border colour for cards, panels and tiles: a folder's Boost border wins,
// then the user's colour from Settings, else one derived from the theme
// (halfway between overlay and accent, so it follows Matugen).
export function borderColor(input) {
    const boost = parseColor(input && input.boost)
    if (boost)
        return toHex(boost)
    const custom = parseColor(input && input.custom)
    if (custom)
        return toHex(custom)
    const overlay = parseColor(input && input.overlay) || { r: 0.3, g: 0.3, b: 0.3 }
    const accent = parseColor(input && input.accent) || overlay
    return toHex(mix(overlay, accent, 0.5))
}

// A Boost colour is fixed ("#rrggbb") or a theme slot ("@label0".."@label7")
// that follows the theme, so Matugen recolours the folder with the wallpaper.
// labels: the theme's eight label colours. "" when unset or unknown.
export function resolveBoostColour(value, labels) {
    if (!value)
        return ""
    const s = String(value)
    if (s.charAt(0) !== "@")
        return s
    const m = /^@label([0-7])$/.exec(s)
    const list = labels || []
    if (!m || Number(m[1]) >= list.length)
        return ""
    const c = list[Number(m[1])]
    return c === undefined || c === null ? "" : String(c)
}
