import QtQuick
import QtQuick.Layouts
import HyprFM
import Quill as Q
import "../components" as Components

// The knowledge inspector: tags, rating, status, typed properties, page,
// metadata and file info for the selected file(s). Every edit goes through
// the async "knowledge" service, one request per selected path, and the pane
// shows one completion line for the batch. Edits are not UndoManager steps.
// Esc inside an editor reverts it; Esc on the pane emits dismissRequested()
// so the window can return focus to the file view.
FocusScope {
    id: root
    objectName: "knowledgeFilePane"

    property var paths: []
    property bool readOnly: false
    property string readOnlyReason: ""
    property var service: null
    // Expanded state for each collapsible section, restored from session.json.
    property var sectionState: root._readSectionState()
    // Visibility drives the open/close motion; the owner binds it.
    property bool shown: true
    property bool overlay: false
    property bool handleOnLeft: true

    signal editRequested(string path, string field, var value)
    signal openPageRequested(string path)
    signal dismissRequested()
    signal widthDragged(real delta)
    signal widthDragFinished()

    // Merged view of the rows for the current paths (see _merge()).
    readonly property var summary: _merge(rows)
    property var rows: []
    property var definitions: []
    property bool loading: false
    property string statusMessage: ""
    property bool statusIsError: false
    property var knownTags: []
    property var metadata: ({})
    property int _metadataRequest: -1
    readonly property bool metadataLoading: _metadataRequest >= 0

    readonly property bool serviceReady: !!root.service && root.service.ready === true
    readonly property bool editable: serviceReady && !readOnly && paths.length > 0
    readonly property bool single: paths.length === 1
    readonly property var statusDefinition: {
        for (let i = 0; i < root.definitions.length; ++i) {
            const d = root.definitions[i]
            if (d.key === "status" && d.value_type === "enum")
                return d
        }
        return null
    }
    readonly property var propertyDefinitions: root.definitions.filter(d => !(d.key === "status" && d.value_type === "enum"))
    readonly property var details: root.single && root._isLocal(root.paths[0]) && typeof fsModel !== "undefined" && fsModel
        ? fsModel.fileProperties(root.paths[0]) : ({})

    property int _knowledgeRequest: -1
    property int _definitionsRequest: -1
    property string _pathsKey: ""
    property var _pending: ({})        // request id -> batch id
    property var _batches: ({})        // batch id -> {label, total, done, failed, error}
    property var _afterOk: ({})        // request id -> function run on success
    property int _batchSeq: 0
    property string _focusKeyAfterDefinitions: ""

    Accessible.role: Accessible.Pane
    Accessible.name: root.single ? qsTr("Inspector: %1").arg(root._baseName(root.paths[0]))
        : qsTr("Inspector: %1 items").arg(root.paths.length)

    // ── Motion: translate + fade; fade only (≤150 ms) under reduced motion ──
    opacity: shown ? 1 : 0
    visible: opacity > 0
    transform: Translate {
        x: root.shown || Theme.reducedMotion ? 0 : (root.handleOnLeft ? 24 : -24)
        Behavior on x { enabled: !Theme.reducedMotion; NumberAnimation { duration: Theme.animDuration; easing.type: Theme.animEasingEnter; easing.bezierCurve: Theme.animBezierCurve } }
    }
    Behavior on opacity { NumberAnimation { duration: Theme.motionMs(Theme.animDuration); easing.type: Theme.animEasingEnter; easing.bezierCurve: Theme.animBezierCurve } }

    // ── Helpers ─────────────────────────────────────────────────────────────
    function _isLocal(path) { return !!path && String(path).indexOf("://") < 0 }
    function _baseName(path) {
        const s = String(path || "")
        const trimmed = s.length > 1 && s.endsWith("/") ? s.slice(0, -1) : s
        return trimmed.split("/").pop() || trimmed
    }
    function slug(text) {
        return String(text || "").trim().toLowerCase().replace(/[^a-z0-9_.-]+/g, "_").replace(/^_+|_+$/g, "").slice(0, 64)
    }
    function _same(a, b) {
        if (a === b)
            return true
        if (a === undefined || a === null || b === undefined || b === null)
            return false
        return String(a) === String(b)
    }

    function _readSectionState() {
        if (typeof sessionState === "undefined" || !sessionState
                || !sessionState.inspectorSections)
            return ({})
        try {
            const parsed = JSON.parse(sessionState.inspectorSections)
            return parsed && typeof parsed === "object" ? parsed : ({})
        } catch (e) {
            return ({})
        }
    }

    function _sectionExpanded(key, fallback) {
        const saved = root.sectionState ? root.sectionState[key] : undefined
        return typeof saved === "boolean" ? saved : fallback
    }

    function _saveSectionExpanded(key, expanded) {
        const next = ({})
        for (const k in root.sectionState)
            next[k] = root.sectionState[k]
        next[key] = expanded
        root.sectionState = next
        if (typeof sessionState !== "undefined" && sessionState
                && typeof sessionState.inspectorSections !== "undefined")
            sessionState.inspectorSections = JSON.stringify(next)
    }

    function _merge(list) {
        const n = list ? list.length : 0
        const out = { count: n, rating: 0, ratingMixed: false, tags: [], values: ({}), mixed: ({}), pageCount: 0, missing: false }
        if (!n)
            return out
        out.rating = Number(list[0].rating) || 0
        const tagMap = {}
        const order = []
        const keys = {}
        for (let i = 0; i < n; ++i) {
            const row = list[i] || {}
            if ((Number(row.rating) || 0) !== out.rating)
                out.ratingMixed = true
            if (row.missing)
                out.missing = true
            const tags = row.tags || []
            for (let t = 0; t < tags.length; ++t) {
                const name = String(tags[t].name)
                const k = name.toLowerCase()
                if (!tagMap[k]) {
                    tagMap[k] = { name: name, slot: Number(tags[t].color_slot) || 0, tagId: tags[t].tag_id, count: 0 }
                    order.push(k)
                }
                tagMap[k].count += 1
            }
            const values = row.values || {}
            for (const key in values)
                keys[key] = true
        }
        for (let o = 0; o < order.length; ++o)
            out.tags.push(tagMap[order[o]])
        for (const key in keys) {
            const first = (list[0].values || {})[key]
            let mixed = false
            for (let j = 1; j < n; ++j)
                if (!root._same((list[j].values || {})[key], first)) { mixed = true; break }
            if (mixed)
                out.mixed[key] = true
            else
                out.values[key] = first
        }
        out.pageCount = n === 1 ? (Number(list[0].pageCount) || 0) : 0
        return out
    }

    // ── Requests ────────────────────────────────────────────────────────────
    function refresh() {
        if (!root.serviceReady || root.paths.length === 0) {
            root.rows = []
            root.loading = false
            return
        }
        root.loading = root.rows.length === 0
        root._knowledgeRequest = root.service.requestKnowledge(root.paths)
    }
    function refreshDefinitions() {
        if (root.serviceReady)
            root._definitionsRequest = root.service.requestPropertyDefinitions()
    }

    onPathsChanged: {
        const key = (root.paths || []).join("\n")
        if (key === root._pathsKey)
            return
        root._pathsKey = key
        root.rows = []
        root.metadata = ({})
        root.statusMessage = ""
        Qt.callLater(root.refresh)
        Qt.callLater(root._loadMetadata)
    }
    onServiceReadyChanged: { root.refresh(); root.refreshDefinitions() }
    Component.onCompleted: { root.refresh(); root.refreshDefinitions() }

    Connections {
        target: root.service
        ignoreUnknownSignals: true

        function onKnowledgeBatchReady(requestId, rows) {
            if (requestId !== root._knowledgeRequest)
                return
            root.rows = rows
            root.loading = false
            const seen = root.knownTags.slice()
            for (let i = 0; i < rows.length; ++i) {
                const names = rows[i].tag_names || []
                for (let j = 0; j < names.length; ++j)
                    if (seen.indexOf(names[j]) < 0)
                        seen.push(names[j])
            }
            root.knownTags = seen
        }
        function onDefinitionsReady(requestId, rows) {
            if (requestId !== root._definitionsRequest)
                return
            root.definitions = rows
            if (root._focusKeyAfterDefinitions !== "")
                Qt.callLater(root._focusPendingProperty)
        }
        function onOperationFinished(requestId, ok, error) {
            root._finish(requestId, ok, error)
        }
        function onFileKnowledgeChanged(pathKey) {
            if (Object.keys(root._pending).length > 0)
                return
            for (let i = 0; i < root.rows.length; ++i)
                if (root.rows[i].pathKey === pathKey || root.rows[i].path === pathKey) {
                    Qt.callLater(root.refresh)
                    return
                }
        }
        function onPropertyDefinitionsChanged() { root.refreshDefinitions() }
    }

    function _beginBatch(label, ids) {
        const batchId = ++root._batchSeq
        const batches = Object.assign({}, root._batches)
        batches[batchId] = { label: label, total: ids.length, done: 0, failed: 0, error: "" }
        root._batches = batches
        const pending = Object.assign({}, root._pending)
        for (let i = 0; i < ids.length; ++i)
            pending[ids[i]] = batchId
        root._pending = pending
        return batchId
    }

    function _finish(requestId, ok, error) {
        if (!(requestId in root._pending))
            return
        const batchId = root._pending[requestId]
        const pending = Object.assign({}, root._pending)
        delete pending[requestId]
        root._pending = pending
        const after = root._afterOk[requestId]
        if (after) {
            const rest = Object.assign({}, root._afterOk)
            delete rest[requestId]
            root._afterOk = rest
            if (ok)
                after()
        }
        const batches = Object.assign({}, root._batches)
        const b = batches[batchId]
        if (!b)
            return
        b.done += 1
        if (!ok) {
            b.failed += 1
            b.error = error
        }
        if (b.done < b.total) {
            root._batches = batches
            return
        }
        delete batches[batchId]
        root._batches = batches
        if (b.failed === 0) {
            root.statusIsError = false
            root.statusMessage = b.total > 1 ? qsTr("%1 applied to %2 files").arg(b.label).arg(b.total)
                                             : qsTr("%1 saved").arg(b.label)
        } else {
            root.statusIsError = true
            root.statusMessage = b.total > 1
                ? qsTr("[!] Couldn't save %1 on %2 of %3 files: %4").arg(b.label.toLowerCase()).arg(b.failed).arg(b.total).arg(b.error)
                : qsTr("[!] Couldn't save %1: %2").arg(b.label.toLowerCase()).arg(b.error)
        }
        statusTimer.restart()
        root.refresh()
    }

    function _track(id, ids) {
        if (id !== undefined && id !== null && id >= 0)
            ids.push(id)
        return id
    }

    // One request per selected path; one completion line for the batch.
    function applyEdit(field, value) {
        if (!root.editable)
            return 0
        const ids = []
        const label = field === "rating" ? qsTr("Rating")
            : field === "tag.add" || field === "tag.remove" ? qsTr("Tag")
            : root._labelFor(field)
        for (let i = 0; i < root.paths.length; ++i) {
            const path = root.paths[i]
            if (field === "rating") {
                root._track(root.service.setRating(path, value), ids)
            } else if (field === "tag.add") {
                root._track(root.service.addTag(path, value, -1), ids)
            } else if (field === "tag.remove") {
                if (!root._rowHasTag(path, value))
                    continue
                root._track(root.service.removeTag(path, value), ids)
            } else {
                root._track(root.service.setValue(path, field, value), ids)
            }
            root.editRequested(path, field, value)
        }
        if (ids.length)
            root._beginBatch(label, ids)
        root._applyLocal(field, value)
        return ids.length
    }

    function _labelFor(key) {
        for (let i = 0; i < root.definitions.length; ++i)
            if (root.definitions[i].key === key)
                return root.definitions[i].label || key
        return key
    }

    function _rowHasTag(path, name) {
        const k = String(name).toLowerCase()
        for (let i = 0; i < root.rows.length; ++i) {
            const row = root.rows[i]
            if (row.path !== path && root.rows.length > 1)
                continue
            const names = row.tag_names || []
            for (let j = 0; j < names.length; ++j)
                if (String(names[j]).toLowerCase() === k)
                    return true
        }
        return root.rows.length === 0
    }

    // Optimistic update; the refresh after the batch replaces it with truth.
    function _applyLocal(field, value) {
        const next = []
        for (let i = 0; i < root.rows.length; ++i) {
            const row = Object.assign({}, root.rows[i])
            if (field === "rating") {
                row.rating = value
            } else if (field === "tag.add") {
                const tags = (row.tags || []).slice()
                if (!tags.some(t => String(t.name).toLowerCase() === String(value).toLowerCase()))
                    tags.push({ name: value, color_slot: root._slotGuess(value), tag_id: "" })
                row.tags = tags
                row.tag_names = tags.map(t => t.name)
            } else if (field === "tag.remove") {
                row.tags = (row.tags || []).filter(t => String(t.name).toLowerCase() !== String(value).toLowerCase())
                row.tag_names = row.tags.map(t => t.name)
            } else {
                const values = Object.assign({}, row.values || {})
                if (value === undefined)
                    delete values[field]
                else
                    values[field] = value
                row.values = values
            }
            next.push(row)
        }
        root.rows = next
    }

    function _slotGuess(name) {
        for (let i = 0; i < root.summary.tags.length; ++i)
            if (String(root.summary.tags[i].name).toLowerCase() === String(name).toLowerCase())
                return root.summary.tags[i].slot
        return 0
    }

    function cycleTagSlot(name) {
        if (!root.editable)
            return
        for (let i = 0; i < root.summary.tags.length; ++i) {
            const t = root.summary.tags[i]
            if (t.name === name && t.tagId) {
                const id = root.service.setTagColor(String(t.tagId), (t.slot + 1) % 8)
                const ids = []
                root._track(id, ids)
                if (ids.length)
                    root._beginBatch(qsTr("Tag colour"), ids)
                return
            }
        }
    }

    // Defining a property needs no selected file (board/calendar empty states).
    function defineAndThen(key, label, type, options, then) {
        if (!root.serviceReady || root.readOnly)
            return
        const id = root.service.defineProperty(key, label, type, options || [])
        const ids = []
        root._track(id, ids)
        if (!ids.length)
            return
        if (then) {
            const after = Object.assign({}, root._afterOk)
            after[id] = then
            root._afterOk = after
        }
        root._beginBatch(qsTr("Property %1").arg(label), ids)
    }

    function addProperty(name, type, optionsText) {
        const label = String(name || "").trim()
        const key = root.slug(label)
        if (key === "")
            return false
        for (let i = 0; i < root.definitions.length; ++i)
            if (root.definitions[i].key === key || String(root.definitions[i].label).toLowerCase() === label.toLowerCase()) {
                root._focusKeyAfterDefinitions = root.definitions[i].key
                Qt.callLater(root._focusPendingProperty)
                return true
            }
        let options = []
        if (type === "enum") {
            options = String(optionsText || "").split(",").map(s => s.trim()).filter(s => s !== "")
                .map(s => ({ value: root.slug(s) || s, label: s }))
            if (!options.length)
                return false
        }
        root._focusKeyAfterDefinitions = key
        root.defineAndThen(key, label, type, options, null)
        return true
    }

    function _focusPendingProperty() {
        const key = root._focusKeyAfterDefinitions
        for (let i = 0; i < propertyRepeater.count; ++i) {
            const row = propertyRepeater.itemAt(i)
            if (row && row.propertyKey === key) {
                root._focusKeyAfterDefinitions = ""
                row.forceActiveFocus()
                row.beginEdit()
                return
            }
        }
    }

    function addStatusOption(text) {
        const def = root.statusDefinition
        const label = String(text || "").trim()
        if (!def || label === "")
            return
        const value = root.slug(label) || label
        const options = (def.options || []).map(o => ({ value: o.value, label: o.label, slot: o.slot }))
        if (!options.some(o => o.value === value))
            options.push({ value: value, label: label })
        root.defineAndThen("status", def.label || qsTr("Status"), "enum", options, function() {
            root.applyEdit("status", value)
            root.refreshDefinitions()
        })
    }

    function createStatusProperty() {
        root.defineAndThen("status", qsTr("Status"), "enum", [
            { value: "todo", label: qsTr("To do") },
            { value: "doing", label: qsTr("Doing") },
            { value: "done", label: qsTr("Done") }
        ], function() { root.refreshDefinitions() })
    }

    function createDateProperty(key) {
        const k = root.slug(key || "due") || "due"
        const existing = root.definitions.find(d => d.key === k)
        if (existing)
            return
        root.defineAndThen(k, k === "due" ? qsTr("Due") : key, "date", [], function() { root.refreshDefinitions() })
    }

    function promote(metaKey, metaValue) {
        if (!root.editable)
            return
        const key = root.slug(metaKey)
        if (key === "")
            return
        const exif = /^(\d{4})[-:](\d{2})[-:](\d{2})/.exec(String(metaValue))
        const type = exif ? "date" : "text"
        const value = exif ? exif[1] + "-" + exif[2] + "-" + exif[3] : String(metaValue)
        const existing = root.definitions.find(d => d.key === key)
        if (existing) {
            root.applyEdit(key, existing.value_type === "date" && exif ? value : String(metaValue))
            return
        }
        root.defineAndThen(key, metaKey, type, [], function() {
            root.applyEdit(key, value)
            root.refreshDefinitions()
        })
    }

    // Async only: extract() blocks on exiftool/ffprobe, so the pane asks for
    // extractAsync() and renders metadataReady() for the latest request.
    readonly property var _extractor: typeof metadataExtractor !== "undefined" ? metadataExtractor : null
    function _loadMetadata() {
        root._metadataRequest = -1
        if (!metaSection.expanded || !root.single || !root._isLocal(root.paths[0])
                || !root._extractor || typeof root._extractor.extractAsync !== "function") {
            return
        }
        root._metadataRequest = root._extractor.extractAsync(root.paths[0])
    }

    Connections {
        target: root._extractor
        ignoreUnknownSignals: true
        function onMetadataReady(requestId, path, metadata) {
            if (requestId !== root._metadataRequest || !root.single || path !== root.paths[0])
                return
            root._metadataRequest = -1
            root.metadata = metadata || ({})
        }
    }

    function focusFirst() {
        // Not tagInput.visible: the pane may still be fading in from opacity 0.
        if (!tagInput.readOnly)
            tagInput.forceActiveFocus()
        else
            ratingControl.forceActiveFocus()
    }

    Keys.onEscapePressed: (event) => {
        root.dismissRequested()
        event.accepted = true
    }

    Timer {
        id: statusTimer
        interval: 5000
        running: false
        onTriggered: if (!root.statusIsError) root.statusMessage = ""
    }

    // Keep the focused control in view while Tab walks the pane.
    readonly property Item _focusItem: Window.activeFocusItem
    on_FocusItemChanged: {
        const it = root._focusItem
        if (!it || !scroller.contentItem)
            return
        let p = it
        while (p && p !== content)
            p = p.parent
        if (!p)
            return
        const pos = it.mapToItem(content, 0, 0)
        if (pos.y < scroller.contentY)
            scroller.contentY = Math.max(0, pos.y - Theme.spacing)
        else if (pos.y + it.height > scroller.contentY + scroller.height)
            scroller.contentY = Math.min(Math.max(0, content.implicitHeight - scroller.height),
                                         pos.y + it.height - scroller.height + Theme.spacing)
    }

    // ── Inline components ──────────────────────────────────────────────────
    // Quill's Collapsible header is pointer-only; this adds a focusable,
    // named header so the keyboard path can open and close each section.
    component Section: Q.Collapsible {
        id: section
        property string sectionKey: title
        property bool defaultExpanded: true
        property bool _ready: false
        expanded: defaultExpanded
        objectName: "inspectorSection:" + sectionKey
        Layout.fillWidth: true

        // Persisting through a Connections handler keeps the per-instance
        // onExpandedChanged used by the Metadata section working.
        Connections {
            target: section
            function onExpandedChanged() {
                if (section._ready)
                    root._saveSectionExpanded(section.sectionKey, section.expanded)
            }
        }

        Component.onCompleted: {
            // An unset session key must keep the section's own default (the
            // Metadata and File info sections are born collapsed), not the
            // component's generic true.
            section.expanded = root._sectionExpanded(section.sectionKey, section.expanded)
            section._ready = true
        }

        Item {
            parent: section.children.length ? section.children[0] : section
            anchors.fill: parent
            activeFocusOnTab: true
            Accessible.role: Accessible.Button
            Accessible.name: qsTr("%1, %2").arg(section.title).arg(section.expanded ? qsTr("expanded") : qsTr("collapsed"))
            Accessible.focusable: true
            Keys.priority: Keys.BeforeItem
            Keys.onShortcutOverride: (event) => {
                if (event.key === Qt.Key_Space || event.key === Qt.Key_Return || event.key === Qt.Key_Enter)
                    event.accepted = true
            }
            Keys.onPressed: (event) => {
                if (event.key === Qt.Key_Space || event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                    section.expanded = !section.expanded
                    event.accepted = true
                }
            }
            Rectangle {
                anchors.fill: parent
                radius: Theme.radiusSmall
                color: "transparent"
                border.width: 2
                border.color: Theme.focusRing
                visible: parent.activeFocus
            }
        }
    }

    component ActionButton: Q.Button {
        size: "small"
        variant: "secondary"
        activeFocusOnTab: enabled
        Accessible.role: Accessible.Button
        Accessible.name: text
        Accessible.focusable: true
        Keys.onPressed: (event) => {
            if (event.key === Qt.Key_Space || event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                clicked()
                event.accepted = true
            }
        }
        Rectangle {
            anchors.fill: parent
            anchors.margins: -2
            radius: Theme.radiusSmall
            color: "transparent"
            border.width: 2
            border.color: Theme.focusRing
            visible: parent.activeFocus
        }
    }

    component EmptyText: Text {
        Layout.fillWidth: true
        color: Theme.muted
        font.pointSize: Theme.fontSmall
        wrapMode: Text.Wrap
    }

    // ── Layout ──────────────────────────────────────────────────────────────
    Rectangle {
        anchors.fill: parent
        color: Theme.mantle
    }

    Rectangle {
        // Divider on the edge that faces the file view.
        width: 1
        height: parent.height
        x: root.handleOnLeft ? 0 : parent.width - 1
        color: Theme.overlay
    }

    MouseArea {
        objectName: "inspectorResizeHandle"
        visible: !root.overlay
        width: Math.round(6 * Theme.uiScale)
        height: parent.height
        x: root.handleOnLeft ? 0 : parent.width - width
        z: 10
        cursorShape: Qt.SizeHorCursor
        property real _lastX: 0
        onPressed: (mouse) => _lastX = mapToItem(root, mouse.x, 0).x
        onPositionChanged: (mouse) => {
            const nowX = mapToItem(root, mouse.x, 0).x
            root.widthDragged(root.handleOnLeft ? nowX - _lastX : _lastX - nowX)
            _lastX = nowX
        }
        onReleased: root.widthDragFinished()
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Header: name, kind and size, or "N items".
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: headerColumn.implicitHeight + Theme.spacing * 2
            color: Theme.base

            ColumnLayout {
                id: headerColumn
                anchors.fill: parent
                anchors.margins: Theme.spacing
                spacing: 2

                Text {
                    objectName: "inspectorTitle"
                    Layout.fillWidth: true
                    text: root.paths.length === 0 ? qsTr("Nothing selected")
                        : root.single ? (root.details.name || root._baseName(root.paths[0]))
                        : qsTr("%1 items").arg(root.paths.length)
                    color: Theme.text
                    font.pointSize: Theme.fontLarge
                    font.bold: true
                    elide: Text.ElideMiddle
                }
                Text {
                    Layout.fillWidth: true
                    visible: text !== ""
                    text: root.single
                        ? [root.details.mimeDescription || "", root.details.sizeText || ""].filter(s => s !== "").join(" · ")
                        : ""
                    color: Theme.subtext
                    font.pointSize: Theme.fontSmall
                    elide: Text.ElideRight
                }
            }
        }

        // Read-only / unavailable banner: warning colour, a bar and [!] text.
        Rectangle {
            objectName: "inspectorReadOnlyBanner"
            Layout.fillWidth: true
            visible: root.readOnly || !root.serviceReady
            Layout.preferredHeight: visible ? bannerText.implicitHeight + Theme.spacing * 1.5 : 0
            color: Theme.surface

            Rectangle {
                width: 3
                height: parent.height
                color: Theme.warning
            }
            Text {
                id: bannerText
                anchors.fill: parent
                anchors.leftMargin: Theme.spacing * 1.5
                anchors.rightMargin: Theme.spacing
                verticalAlignment: Text.AlignVCenter
                wrapMode: Text.Wrap
                text: !root.serviceReady
                    ? qsTr("[!] Knowledge store unavailable%1").arg(root.service && root.service.error ? ": " + root.service.error : "")
                    : qsTr("[!] Read-only: %1").arg(root.readOnlyReason || qsTr("this location can't store knowledge"))
                color: Theme.text
                font.pointSize: Theme.fontSmall
                Accessible.role: Accessible.StaticText
                Accessible.name: text
            }
        }

        Text {
            id: statusLine
            objectName: "inspectorStatus"
            Layout.fillWidth: true
            Layout.leftMargin: Theme.spacing
            Layout.rightMargin: Theme.spacing
            Layout.topMargin: visible ? Theme.spacing / 2 : 0
            visible: root.statusMessage !== ""
            text: root.statusMessage
            color: root.statusIsError ? Theme.error : Theme.subtext
            font.pointSize: Theme.fontSmall
            wrapMode: Text.Wrap
            Accessible.role: Accessible.StaticText
            Accessible.name: text
        }

        Flickable {
            id: scroller
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: width
            contentHeight: content.implicitHeight + Theme.spacing * 2
            boundsBehavior: Flickable.StopAtBounds

            ColumnLayout {
                id: content
                x: Theme.spacing
                y: Theme.spacing
                width: scroller.width - Theme.spacing * 2
                spacing: Theme.spacing / 2

                Text {
                    Layout.fillWidth: true
                    visible: root.loading
                    text: qsTr("Loading…")
                    color: Theme.muted
                    font.pointSize: Theme.fontSmall
                }

                Section {
                    title: qsTr("Tags")
                    Components.TagChipInput {
                        id: tagInput
                        objectName: "inspectorTags"
                        Layout.fillWidth: true
                        tags: root.summary.tags
                        total: Math.max(1, root.summary.count)
                        suggestions: root.knownTags
                        readOnly: !root.editable
                        onTagAdded: (name) => root.applyEdit("tag.add", name)
                        onTagRemoved: (name) => root.applyEdit("tag.remove", name)
                        onSlotCycled: (name) => root.cycleTagSlot(name)
                    }
                }

                Section {
                    title: qsTr("Rating")
                    Components.RatingControl {
                        id: ratingControl
                        objectName: "inspectorRating"
                        value: root.summary.rating
                        mixed: root.summary.ratingMixed
                        readOnly: !root.editable
                        onRatingChosen: (rating) => root.applyEdit("rating", rating)
                    }
                }

                Section {
                    title: qsTr("Status")
                    Components.PropertyRow {
                        id: statusRow
                        objectName: "inspectorStatusRow"
                        visible: !!root.statusDefinition
                        propertyKey: "status"
                        label: root.statusDefinition ? (root.statusDefinition.label || qsTr("Status")) : qsTr("Status")
                        type: "enum"
                        options: root.statusDefinition ? root.statusDefinition.options : []
                        value: root.summary.values["status"]
                        mixed: !!root.summary.mixed["status"]
                        readOnly: !root.editable
                        onCommitted: (v) => root.applyEdit("status", v)
                        onCleared: root.applyEdit("status", undefined)
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        visible: !!root.statusDefinition && root.editable
                        spacing: Theme.spacing / 2
                        Q.TextField {
                            id: newOption
                            objectName: "inspectorNewStatusOption"
                            visible: false
                            Layout.fillWidth: true
                            placeholder: qsTr("New option")
                            onSubmitted: (text) => { root.addStatusOption(text); newOption.text = ""; newOption.visible = false }
                            Keys.onEscapePressed: (event) => { newOption.text = ""; newOption.visible = false; newOptionButton.forceActiveFocus(); event.accepted = true }
                        }
                        ActionButton {
                            id: newOptionButton
                            visible: !newOption.visible
                            text: qsTr("New option…")
                            onClicked: { newOption.visible = true; newOption.inputItem.forceActiveFocus() }
                        }
                    }
                    EmptyText {
                        visible: !root.statusDefinition
                        text: qsTr("No Status property yet.")
                    }
                    ActionButton {
                        objectName: "inspectorCreateStatus"
                        visible: !root.statusDefinition
                        enabled: root.editable
                        text: qsTr("Add a Status property")
                        onClicked: root.createStatusProperty()
                    }
                }

                Section {
                    title: qsTr("Properties")

                    Repeater {
                        id: propertyRepeater
                        model: root.propertyDefinitions
                        Components.PropertyRow {
                            required property var modelData
                            objectName: "inspectorProperty_" + modelData.key
                            Layout.fillWidth: true
                            propertyKey: modelData.key
                            label: modelData.label || modelData.key
                            type: modelData.value_type
                            options: modelData.options || []
                            value: root.summary.values[modelData.key]
                            mixed: !!root.summary.mixed[modelData.key]
                            readOnly: !root.editable
                            onCommitted: (v) => root.applyEdit(modelData.key, v)
                            onCleared: root.applyEdit(modelData.key, undefined)
                        }
                    }

                    EmptyText {
                        visible: root.propertyDefinitions.length === 0 && !addForm.visible
                        text: root.editable ? qsTr("No properties yet — press + Property") : qsTr("No properties")
                    }

                    ColumnLayout {
                        id: addForm
                        objectName: "inspectorAddPropertyForm"
                        Layout.fillWidth: true
                        visible: false
                        spacing: Theme.spacing / 2
                        readonly property var types: ["text", "number", "boolean", "date", "enum"]
                        property int typeIndex: 0

                        function close() {
                            addForm.visible = false
                            propName.text = ""
                            propOptions.text = ""
                            addPropertyButton.forceActiveFocus()
                        }
                        function submit() {
                            if (root.addProperty(propName.text, addForm.types[addForm.typeIndex], propOptions.text)) {
                                addForm.visible = false
                                propName.text = ""
                                propOptions.text = ""
                            }
                        }

                        Keys.onEscapePressed: (event) => { addForm.close(); event.accepted = true }

                        Q.TextField {
                            id: propName
                            objectName: "inspectorNewPropertyName"
                            Layout.fillWidth: true
                            placeholder: qsTr("Property name")
                            onSubmitted: addForm.submit()
                        }
                        Text {
                            Layout.fillWidth: true
                            readonly property var match: {
                                const t = propName.text.trim().toLowerCase()
                                return t === "" ? null : root.definitions.find(d => String(d.label).toLowerCase() === t || d.key === root.slug(t)) || null
                            }
                            visible: !!match
                            text: match ? qsTr("“%1” already exists; Enter jumps to it").arg(match.label) : ""
                            color: Theme.subtext
                            font.pointSize: Theme.fontSmall
                            wrapMode: Text.Wrap
                        }
                        Q.Dropdown {
                            objectName: "inspectorNewPropertyType"
                            Layout.fillWidth: true
                            label: ""
                            Accessible.name: qsTr("Property type")
                            model: [qsTr("Text"), qsTr("Number"), qsTr("Yes / No"), qsTr("Date"), qsTr("Choice")]
                            currentIndex: addForm.typeIndex
                            onSelected: (index, value) => addForm.typeIndex = index
                        }
                        Q.TextField {
                            id: propOptions
                            visible: addForm.types[addForm.typeIndex] === "enum"
                            Layout.fillWidth: true
                            placeholder: qsTr("Choices, separated by commas")
                            onSubmitted: addForm.submit()
                        }
                        RowLayout {
                            spacing: Theme.spacing / 2
                            ActionButton { text: qsTr("Create"); variant: "primary"; onClicked: addForm.submit() }
                            ActionButton { text: qsTr("Cancel"); onClicked: addForm.close() }
                        }
                    }

                    ActionButton {
                        id: addPropertyButton
                        objectName: "inspectorAddProperty"
                        visible: !addForm.visible
                        enabled: root.editable
                        text: qsTr("+ Property")
                        onClicked: { addForm.visible = true; propName.inputItem.forceActiveFocus() }
                    }
                }

                Section {
                    title: qsTr("Page")
                    EmptyText {
                        text: !root.single ? qsTr("Select one file to see its page.")
                            : root.summary.pageCount > 0 ? qsTr("This file has a page.")
                            : qsTr("No page yet.")
                    }
                    ActionButton {
                        objectName: "inspectorOpenPage"
                        visible: root.single
                        enabled: root.single && (root.summary.pageCount > 0 || root.editable)
                        text: root.summary.pageCount > 0 ? qsTr("Open page") : qsTr("New page")
                        onClicked: root.openPageRequested(root.paths[0])
                    }
                }

                Section {
                    id: metaSection
                    objectName: "inspectorMetadataSection"
                    title: qsTr("Metadata")
                    defaultExpanded: false
                    expanded: false
                    onExpandedChanged: if (expanded) root._loadMetadata()

                    EmptyText {
                        visible: Object.keys(root.metadata).length === 0
                        text: root.metadataLoading ? qsTr("Reading metadata…")
                            : root.single ? qsTr("No metadata for this file.") : qsTr("Select one file to see its metadata.")
                    }
                    Repeater {
                        model: Object.keys(root.metadata)
                        RowLayout {
                            id: metaRow
                            required property var modelData
                            Layout.fillWidth: true
                            spacing: Theme.spacing / 2
                            Text {
                                Layout.preferredWidth: Math.round(content.width * 0.36)
                                text: metaRow.modelData
                                color: Theme.subtext
                                font.pointSize: Theme.fontSmall
                                elide: Text.ElideRight
                            }
                            TextEdit {
                                objectName: "inspectorMetaValue_" + metaRow.modelData
                                Layout.fillWidth: true
                                readOnly: true
                                selectByMouse: true
                                activeFocusOnTab: false
                                wrapMode: TextEdit.Wrap
                                text: String(root.metadata[metaRow.modelData])
                                color: Theme.text
                                selectionColor: Theme.selection
                                font.pointSize: Theme.fontSmall
                                Accessible.role: Accessible.StaticText
                                Accessible.name: metaRow.modelData + ": " + text
                            }
                            ActionButton {
                                visible: root.editable
                                text: qsTr("Promote")
                                Accessible.name: qsTr("Promote %1 to a property").arg(metaRow.modelData)
                                onClicked: root.promote(metaRow.modelData, root.metadata[metaRow.modelData])
                            }
                        }
                    }
                }

                Section {
                    title: qsTr("File info")
                    defaultExpanded: false
                    expanded: false
                    Repeater {
                        model: root.single ? [
                            { k: qsTr("Path"), v: root.details.path || root.paths[0] },
                            { k: qsTr("Modified"), v: root.details.modified ? String(root.details.modified) : "" },
                            { k: qsTr("Created"), v: root.details.created ? String(root.details.created) : "" },
                            { k: qsTr("Permissions"), v: root.details.permissions || "" },
                            { k: qsTr("Owner"), v: root.details.owner || "" }
                        ].filter(r => r.v !== "") : []
                        RowLayout {
                            id: infoRow
                            required property var modelData
                            Layout.fillWidth: true
                            Text {
                                Layout.preferredWidth: Math.round(content.width * 0.36)
                                text: infoRow.modelData.k
                                color: Theme.subtext
                                font.pointSize: Theme.fontSmall
                            }
                            TextEdit {
                                Layout.fillWidth: true
                                readOnly: true
                                selectByMouse: true
                                activeFocusOnTab: false
                                wrapMode: TextEdit.WrapAnywhere
                                text: infoRow.modelData.v
                                color: Theme.text
                                selectionColor: Theme.selection
                                font.pointSize: Theme.fontSmall
                                Accessible.role: Accessible.StaticText
                                Accessible.name: infoRow.modelData.k + ": " + text
                            }
                        }
                    }
                    EmptyText {
                        visible: !root.single
                        text: qsTr("Select one file to see its details.")
                    }
                }
            }
        }
    }
}
