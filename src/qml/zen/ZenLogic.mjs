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
