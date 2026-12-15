import QtQuick
import HyprFM
import "ZenLogic.mjs" as ZenLogic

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
    // "@labelN" colours resolve through the theme, so they change with it.
    readonly property string _tint: ZenLogic.resolveBoostColour(effective.tint, Theme.swatchPalette)
    readonly property string _border: ZenLogic.resolveBoostColour(effective.borderColor, Theme.swatchPalette)
    readonly property real _strength: _tint
        ? (effective.tintStrength !== undefined ? effective.tintStrength : 0.6) : 0
    Binding { target: Theme; property: "boostTint"; value: ctl._tint || "transparent" }
    Binding { target: Theme; property: "boostTintStrength"; value: ctl._strength }
    Binding { target: Theme; property: "boostBorder"; value: ctl._border }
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
    // "show" in the status bar reveals zapped files in search results too.
    Binding {
        target: ctl.searchResults
        property: "zapRevealed"
        value: ctl.listing ? ctl.listing.zapRevealed : false
        when: ctl.searchResults !== null
    }

    // ── Font, layout and Focus: remembered on entering, restored on leaving ──
    property string _appliedKey: ""
    property var _savedLayout: null
    property QtObject _savedLayoutTab: null
    property var _savedCompact: null
    // The tab's layout when it entered the Boosted folder, so "Keep this
    // folder's current view" can still restore it on leaving.
    property var _entryLayout: null
    property QtObject _entryTab: null

    onEffectiveChanged: Qt.callLater(ctl._apply)
    // Another tab under the same Boost still needs it applied to that tab.
    onTabChanged: {
        _appliedKey = ""
        Qt.callLater(ctl._apply)
    }
    // A new folder starts with its zapped files hidden again.
    onPathChanged: if (listing) listing.zapRevealed = false

    function _apply() {
        const e = effective || ({})
        const key = JSON.stringify(e)
        if (key === _appliedKey)
            return
        _appliedKey = key
        if (!boosted) {
            _entryLayout = null
            _entryTab = null
        } else if (tab && (_entryLayout === null || _entryTab !== tab)) {
            _entryLayout = _savedLayout !== null && _savedLayoutTab === tab ? _savedLayout : _layoutOf(tab)
            _entryTab = tab
        }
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
            _savedLayout = _entryTab === tab && _entryLayout !== null ? _entryLayout : _layoutOf(tab)
            _savedLayoutTab = tab
            _publishSaved(tab, _savedLayout)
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

    function _layoutOf(t) {
        return {
            viewMode: t.viewMode,
            sortBy: t.sortBy,
            sortAscending: t.sortAscending,
            gridColumns: typeof sessionState !== "undefined" && sessionState ? sessionState.gridColumns : 0
        }
    }

    function _restoreLayout() {
        if (_savedLayout === null)
            return
        const saved = _savedLayout
        const t = _savedLayoutTab
        _savedLayout = null
        _savedLayoutTab = null
        _publishSaved(t, null)
        if (t) {
            t.viewMode = saved.viewMode
            t.sortBy = saved.sortBy
            t.sortAscending = saved.sortAscending
        }
        if (typeof sessionState !== "undefined" && sessionState)
            sessionState.gridColumns = saved.gridColumns
    }

    // The session saves the tab's own layout, not the Boost's, so quitting in
    // a Boosted folder doesn't make the Boost's view the normal one.
    function _publishSaved(t, layout) {
        if (t)
            t.sessionLayout = layout ? {
                viewMode: layout.viewMode,
                sortBy: layout.sortBy,
                sortAscending: layout.sortAscending
            } : ({})
        if (typeof sessionState !== "undefined" && sessionState)
            sessionState.savedGridColumns = layout ? layout.gridColumns : -1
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

    // ── Editing (Boost panel, zap mode) ──
    // The folder's own Boost, or {} when it has none (it may still inherit).
    readonly property var ownBoost: active && path !== "" && _haveStore ? _own(path, boosts.revision) : ({})
    // Boosted here only through a parent folder's Boost.
    readonly property bool inherited: boosted && Object.keys(ownBoost).length === 0
    function _own(p, revision) { return boosts.hasBoost(p) ? boosts.boostFor(p) : ({}) }

    // The folder's own Boost to edit: its existing one, or a copy of the
    // inherited one (editing an inherited Boost gives the folder its own).
    function _editable() {
        if (boosts.hasBoost(path))
            return Object.assign({}, boosts.boostFor(path))
        const copy = Object.assign({}, effective)
        delete copy.source
        delete copy.zapPaths
        delete copy.thisFolderOnly
        return copy
    }

    // changes: {key: value}; null or undefined removes the key.
    function update(changes) {
        if (!active || path === "")
            return
        const next = _editable()
        for (const key in changes) {
            if (changes[key] === null || changes[key] === undefined)
                delete next[key]
            else
                next[key] = changes[key]
        }
        boosts.setBoost(path, next)
    }

    function resetSection(section) {
        if (!active || path === "")
            return
        if (!boosts.hasBoost(path))
            boosts.setBoost(path, _editable())
        boosts.resetSection(path, section)
    }

    // Removes the Boost in effect here (the folder's own, or the parent's it
    // inherits); everything it changed is put back by the Bindings above.
    function removeBoost() {
        if (boosted)
            boosts.removeBoost(sourcePath)
    }

    function zapPaths(paths) {
        if (!paths || paths.length === 0)
            return
        const current = (_editable().zapPaths || []).slice()
        for (let i = 0; i < paths.length; ++i)
            if (current.indexOf(paths[i]) < 0)
                current.push(paths[i])
        update({ zapPaths: current })
    }

    function unzapPath(p) {
        const current = (ownBoost.zapPaths || []).filter(x => x !== p)
        update({ zapPaths: current.length > 0 ? current : null })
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
        // Leaving restores the view from before the folder was entered.
        if (_savedLayout === null && _entryLayout !== null && _entryTab === tab) {
            _savedLayout = _entryLayout
            _savedLayoutTab = tab
            _publishSaved(tab, _savedLayout)
        }
        boosts.setBoost(sourcePath, next)
    }
}
