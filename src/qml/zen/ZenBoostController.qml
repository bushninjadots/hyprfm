import QtQuick
import HyprFM

// Applies the Zen Boost of the open folder (or its nearest Boosted parent)
// and undoes it on leaving: colours through the Theme singleton, the font
// through uiFont, view/sort and Focus on the window and its active tab, and
// Zap on the folder listing and search results. Zen layout only.
Item {
    id: ctl
    visible: false

    required property var window
    property bool active: false
    property string path: ""
    property QtObject tab: null
    property QtObject listing: null
    property QtObject searchResults: null

    readonly property bool _haveStore: typeof boosts !== "undefined" && boosts !== null
    readonly property var effective: active && path !== "" && _haveStore
        ? _resolve(path, boosts.revision) : ({})
    readonly property string sourcePath: effective && effective.source ? effective.source : ""
    readonly property bool boosted: sourcePath !== ""

    function _resolve(p, revision) {
        const e = boosts.effectiveBoost(p)
        return e ? e : ({})
    }

    // ── Colours: Bindings put the Theme back when the Boost ends ──
    readonly property real _strength: effective.tint
        ? (effective.tintStrength !== undefined ? effective.tintStrength : 0.6) : 0
    Binding { target: Theme; property: "boostTint"; value: ctl.effective.tint || "transparent" }
    Binding { target: Theme; property: "boostTintStrength"; value: ctl._strength }
    Binding { target: Theme; property: "boostBorder"; value: ctl.effective.borderColor || "" }
    Binding {
        target: Theme
        property: "boostPalette"
        value: {
            const scheme = ctl.effective.scheme || ""
            if ((scheme !== "light" && scheme !== "dark") || typeof theme === "undefined" || !theme.paletteFor)
                return null
            const name = scheme === "light" ? config.lightTheme : config.darkTheme
            const palette = name ? theme.paletteFor(name) : null
            return palette && Object.keys(palette).length > 0 ? palette : null
        }
    }

    // ── Zap: hidden in the listing and in search results ──
    readonly property var _zapPatterns: effective.zapPatterns || []
    readonly property var _zapPaths: effective.zapPaths || []
    Binding { target: ctl.listing; property: "zapPatterns"; value: ctl._zapPatterns; when: ctl.listing !== null }
    Binding { target: ctl.listing; property: "zapPaths"; value: ctl._zapPaths; when: ctl.listing !== null }
    Binding { target: ctl.searchResults; property: "zapPatterns"; value: ctl._zapPatterns; when: ctl.searchResults !== null }
    Binding { target: ctl.searchResults; property: "zapPaths"; value: ctl._zapPaths; when: ctl.searchResults !== null }

    // ── Font, layout and Focus: remembered on entering, restored on leaving ──
    property string _appliedKey: ""
    property var _savedLayout: null
    property QtObject _savedLayoutTab: null
    property var _savedCompact: null

    onEffectiveChanged: Qt.callLater(ctl._apply)

    function _apply() {
        const e = effective || ({})
        const key = JSON.stringify(e)
        if (key === _appliedKey)
            return
        _appliedKey = key
        _applyFont(e)
        _applyLayout(e)
        _applyFocus(e)
    }

    function _applyFont(e) {
        if (typeof uiFont === "undefined" || !uiFont)
            return
        if (e.fontFamily || (e.textScale && e.textScale !== 1))
            uiFont.setOverride(e.fontFamily || "", e.textScale || 1)
        else
            uiFont.clearOverride()
    }

    function _hasLayout(e) {
        return !!e.viewMode || !!e.sortBy || e.sortAscending !== undefined || !!e.gridColumns
    }

    function _applyLayout(e) {
        if (!_hasLayout(e) || !tab) {
            _restoreLayout()
            return
        }
        if (_savedLayout === null || _savedLayoutTab !== tab) {
            _restoreLayout()
            _savedLayout = {
                viewMode: tab.viewMode,
                sortBy: tab.sortBy,
                sortAscending: tab.sortAscending,
                gridColumns: typeof sessionState !== "undefined" && sessionState ? sessionState.gridColumns : 0
            }
            _savedLayoutTab = tab
        }
        if (e.viewMode)
            tab.viewMode = e.viewMode
        if (e.sortBy)
            tab.sortBy = e.sortBy
        if (e.sortAscending !== undefined)
            tab.sortAscending = e.sortAscending
        if (e.gridColumns && typeof sessionState !== "undefined" && sessionState)
            sessionState.gridColumns = e.gridColumns
    }

    function _restoreLayout() {
        if (_savedLayout === null)
            return
        const saved = _savedLayout
        const t = _savedLayoutTab
        _savedLayout = null
        _savedLayoutTab = null
        if (t) {
            t.viewMode = saved.viewMode
            t.sortBy = saved.sortBy
            t.sortAscending = saved.sortAscending
        }
        if (typeof sessionState !== "undefined" && sessionState)
            sessionState.gridColumns = saved.gridColumns
    }

    function _applyFocus(e) {
        if (e.focus === true) {
            if (_savedCompact === null)
                _savedCompact = window.zenCompact
            window.zenCompact = true
            window.zenFocusMode = true
        } else if (_savedCompact !== null) {
            window.zenCompact = _savedCompact
            window.zenFocusMode = false
            _savedCompact = null
        }
    }

    // Writes the tab's current view and sort into the Boost that owns this
    // folder (the Boost panel's "Keep this layout").
    function saveCurrentLayout() {
        if (!boosted || !tab)
            return
        const own = boosts.boostFor(sourcePath) || ({})
        const next = Object.assign({}, own, {
            viewMode: tab.viewMode,
            sortBy: tab.sortBy,
            sortAscending: tab.sortAscending
        })
        if (typeof sessionState !== "undefined" && sessionState && sessionState.gridColumns > 0)
            next.gridColumns = sessionState.gridColumns
        // The saved layout is the Boost's now: leaving restores what came before.
        boosts.setBoost(sourcePath, next)
    }
}
