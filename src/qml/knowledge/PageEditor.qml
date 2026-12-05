import QtQuick
import QtQuick.Layouts
import HyprFM
import Quill as Q

// Per-file Markdown page, stored in the knowledge database (no sidecar file).
// Edit / Preview / Split (Ctrl+Shift+M). Monospace, soft-wrapped editor with
// list continuation on Enter, Tab / Shift+Tab indent and scoped Ctrl+B / I / K.
// Autosave runs after the last keystroke, using the [knowledge]
// page_autosave_ms delay (500 ms by default). Every write is conditional
// (savePage with the version this editor last saw, R23a): the store checks
// and writes in one transaction, so if the page moved on - another editor,
// the Quick Preview Page tab, another process - nothing is written and the
// conflict banner offers Keep mine / Load theirs / Show diff. Saves are queued
// per path with one in flight, so switching files flushes the old page's
// latest text instead of dropping it. Read-only pages are never loaded (R23b).
FocusScope {
    id: root
    objectName: "pageEditor"

    property string path: ""
    property var service: null
    property bool readOnly: false
    property string readOnlyReason: ""
    property string mode: "edit"            // "edit" | "preview" | "split"
    property var linkCandidates: []         // names in the page file's folder, for [[name]]
    property bool showClose: true
    // Kept in config.toml ([knowledge] page_autosave_ms, 200-3000 ms).
    property int autosaveMs: (typeof config !== "undefined" && config)
        ? config.pageAutosaveMs : 500

    signal closeRequested()
    signal fileLinkActivated(string path)

    readonly property alias text: editor.text
    readonly property bool serviceReady: !!root.service && root.service.ready === true
    readonly property bool editable: serviceReady && !readOnly && path !== ""
    property double baseVersion: 0
    property bool exists: false
    property bool loaded: false
    property bool dirty: false
    readonly property bool saving: _inflight !== null || _queue.length > 0
    property var conflict: null             // {markdown, updated_ms}
    property bool showDiff: false
    property string statusText: ""
    property bool statusIsError: false
    readonly property string fileName: _baseName(root.path)

    property int _loadRequest: -1
    property var _inflight: null            // {id, path, text}
    property var _queue: []                 // [{path, text}], latest text per path
    property var _versions: ({})            // path -> last known updated_ms
    property string _loadedPath: ""         // the path editor.text belongs to
    property bool _loadedEditable: false
    property bool _settingText: false
    property bool _closeAfterSave: false
    property int _suggestion: 0

    Accessible.role: Accessible.Pane
    Accessible.name: qsTr("Page for %1").arg(root.fileName)

    // ── Helpers ─────────────────────────────────────────────────────────────
    function _baseName(p) {
        const s = String(p || "")
        const t = s.length > 1 && s.endsWith("/") ? s.slice(0, -1) : s
        return t.split("/").pop() || t
    }
    function _dir(p) {
        const s = String(p || "")
        return s.substring(0, s.lastIndexOf("/"))
    }
    // Same base as QuickPreview.markdownBaseUrl: the file's folder, each
    // segment encoded, so relative images in the page resolve beside the file.
    readonly property url baseUrl: root.path === "" ? ""
        : "file://" + root._dir(root.path).split("/").map(encodeURIComponent).join("/") + "/"
    function _escape(s) {
        return String(s).replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;")
    }
    function _now() { return Qt.formatTime(new Date(), "hh:mm") }
    function _setText(t) {
        root._settingText = true
        editor.text = t
        root._settingText = false
    }

    // Remote images are never fetched (same rule as the file preview); [[name]]
    // becomes a link that opens the file in the file view.
    function previewMarkdown(md) {
        return String(md || "")
            .replace(/!\[([^\]]*)\]\(\s*(https?:|\/\/)[^)]*\)/g,
                     (all, alt) => "*" + (alt ? qsTr("[remote image: %1]").arg(alt) : qsTr("[remote image]")) + "*")
            .replace(/<img\b[^>]*\bsrc\s*=\s*["']?(https?:|\/\/)[^>]*>/gi, "*" + qsTr("[remote image]") + "*")
            .replace(/\[\[([^\]\n|]+)\]\]/g, (all, name) => "[" + name + "](hyprfm-file:" + encodeURIComponent(name) + ")")
    }

    // Line diff of the stored page against this editor's text (LCS).
    function lineDiff(theirs, mine) {
        const a = String(theirs).split("\n"), b = String(mine).split("\n")
        if (a.length * b.length > 4000000)
            return a.map(l => "- " + l).concat(b.map(l => "+ " + l))
        const n = a.length, m = b.length
        const dp = []
        for (let i = 0; i <= n; ++i) { dp.push(new Array(m + 1).fill(0)) }
        for (let i = n - 1; i >= 0; --i)
            for (let j = m - 1; j >= 0; --j)
                dp[i][j] = a[i] === b[j] ? dp[i + 1][j + 1] + 1 : Math.max(dp[i + 1][j], dp[i][j + 1])
        const out = []
        let i = 0, j = 0
        while (i < n && j < m) {
            if (a[i] === b[j]) { out.push("  " + a[i]); ++i; ++j }
            else if (dp[i + 1][j] >= dp[i][j + 1]) { out.push("- " + a[i]); ++i }
            else { out.push("+ " + b[j]); ++j }
        }
        while (i < n) out.push("- " + a[i++])
        while (j < m) out.push("+ " + b[j++])
        return out
    }

    // ── Load / save ─────────────────────────────────────────────────────────
    function load() {
        root.loaded = false
        root.conflict = null
        root.showDiff = false
        root.statusText = ""
        root.statusIsError = false
        root.dirty = false
        root.exists = false
        root.baseVersion = 0
        root._loadRequest = -1
        root._setText("")
        root._loadedPath = root.path
        // computed here: inside onPathChanged the editable binding may not have re-run yet
        root._loadedEditable = root.serviceReady && !root.readOnly && root.path !== ""
        if (!root.serviceReady || root.path === "")
            return
        if (root.readOnly) {                // R23b: no lookup for remote/trash/picker paths
            root.loaded = true
            return
        }
        root._loadRequest = root.service.requestPage(root.path)
    }

    function _setVersion(path, v) {
        const next = Object.assign({}, root._versions)
        next[path] = v
        root._versions = next
        if (path === root.path)
            root.baseVersion = v
    }

    // Queue the latest text for a path; a queued entry for the same path is replaced.
    function queueSave(path, text) {
        root._queue = root._queue.filter(e => e.path !== path).concat([{ path: path, text: text }])
        root._pump()
    }

    function _pump() {
        if (root._inflight !== null || root._queue.length === 0 || !root.serviceReady)
            return
        const e = root._queue[0]
        root._queue = root._queue.slice(1)
        const base = root._versions[e.path] !== undefined ? root._versions[e.path] : 0
        if (e.path === root.path) {
            root.statusIsError = false
            root.statusText = qsTr("Saving…")
        }
        root._inflight = { id: -1, path: e.path, text: e.text }
        const id = root.service.savePage(e.path, e.text, base)
        root._inflight = { id: id, path: e.path, text: e.text }
    }

    function _checkClose() {
        if (root._closeAfterSave && !root.saving && !root.dirty && !root.conflict) {
            root._closeAfterSave = false
            root.closeRequested()
        }
    }

    function startSave() {
        if (!root.editable || !root.dirty || root.conflict || root._loadedPath !== root.path)
            return
        root.dirty = false
        if (!root.exists && editor.text === "" && root._versions[root.path] === undefined)
            return
        root.queueSave(root.path, editor.text)
    }

    function requestClose() {
        saveTimer.stop()
        if (root.dirty && root.editable && !root.conflict)
            root.startSave()
        if (root.saving && !root.conflict) {
            root._closeAfterSave = true
            return
        }
        root.closeRequested()
    }

    function keepMine() {
        if (!root.conflict)
            return
        root._setVersion(root.path, root.conflict.updated_ms)
        root.conflict = null
        root.showDiff = false
        root.dirty = false
        root.queueSave(root.path, editor.text)
    }

    function loadTheirs() {
        if (!root.conflict)
            return
        root._setText(root.conflict.markdown)
        root._setVersion(root.path, root.conflict.updated_ms)
        root.exists = root.conflict.updated_ms > 0
        root.conflict = null
        root.showDiff = false
        root.dirty = false
        root._closeAfterSave = false
        root.statusIsError = false
        root.statusText = qsTr("Loaded the stored version")
    }

    function focusEditor() {
        if (root.mode === "preview")
            previewFlick.forceActiveFocus()
        else
            editor.forceActiveFocus()
    }

    function cycleMode() {
        root.mode = root.mode === "edit" ? "preview" : root.mode === "preview" ? "split" : "edit"
        Qt.callLater(root.focusEditor)
    }

    onPathChanged: {
        // The previous file's unsaved text joins the queue (behind any save in
        // flight for it) before the new page loads; nothing is dropped.
        saveTimer.stop()
        if (root.dirty && root.loaded && root._loadedEditable && root._loadedPath !== "" && !root.conflict)
            root.queueSave(root._loadedPath, editor.text)
        root.load()
    }
    onServiceReadyChanged: root.load()
    Component.onCompleted: root.load()

    Timer {
        id: saveTimer
        interval: root.autosaveMs
        onTriggered: root.startSave()
    }

    Connections {
        target: root.service
        ignoreUnknownSignals: true

        function onPageReady(requestId, page) {
            if (requestId !== root._loadRequest)
                return
            root._loadRequest = -1
            root._setText(page.markdown || "")
            root._setVersion(root.path, Number(page.updated_ms) || 0)
            root.exists = page.exists === true
            root.dirty = false
            root.loaded = true
        }

        function onPageSaved(requestId, result) {
            const job = root._inflight
            if (!job || requestId !== job.id)
                return
            root._inflight = null
            const current = job.path === root.path
            if (result.status === "saved") {
                root._setVersion(job.path, Number(result.updated_ms) || 0)
                if (current) {
                    root.exists = true
                    if (!root.saving || !root._queue.some(e => e.path === job.path)) {
                        root.statusIsError = false
                        root.statusText = qsTr("Saved %1").arg(root._now())
                    }
                }
            } else if (result.status === "conflict") {
                // Later queued text for that path would fail the same check; drop it.
                root._queue = root._queue.filter(e => e.path !== job.path)
                root._closeAfterSave = false
                root.statusIsError = true
                if (current) {
                    root.conflict = { markdown: result.markdown || "", updated_ms: Number(result.updated_ms) || 0 }
                    root.statusText = qsTr("[!] Not saved: this page changed elsewhere")
                } else {
                    root.statusText = qsTr("[!] The page for %1 changed elsewhere; your edit to it was not saved")
                        .arg(root._baseName(job.path))
                }
            } else {
                root._closeAfterSave = false
                root.statusIsError = true
                root.statusText = qsTr("[!] Couldn't save the page: %1").arg(result.error || qsTr("unknown error"))
            }
            root._pump()
            root._checkClose()
        }

        function onFileKnowledgeChanged(pathKey) {
            const mine = String(root.path).replace(/\/+$/, "")
            if (pathKey !== mine || root.dirty || root.saving || root.conflict || root.readOnly || !root.loaded)
                return
            // No local edits, so taking the stored text is not a merge.
            root._loadRequest = root.service.requestPage(root.path)
        }
    }

    // ── Editing helpers ─────────────────────────────────────────────────────
    function _lineStart(pos) { return editor.text.lastIndexOf("\n", pos - 1) + 1 }

    function continueList() {
        const pos = editor.cursorPosition
        const start = root._lineStart(pos)
        const line = editor.text.slice(start, pos)
        const m = /^(\s*)([-*+]|(\d+)([.)]))(\s+)(\[[ xX]\]\s+)?/.exec(line)
        if (!m)
            return false
        if (line.length === m[0].length) {           // empty item ends the list
            editor.remove(start, pos)
            editor.cursorPosition = start
            return true
        }
        const marker = m[3] !== undefined ? (Number(m[3]) + 1) + m[4] : m[2]
        const insert = "\n" + m[1] + marker + m[5] + (m[6] ? "[ ] " : "")
        editor.insert(pos, insert)
        editor.cursorPosition = pos + insert.length
        return true
    }

    function indent(direction) {
        const selStart = editor.selectionStart, selEnd = editor.selectionEnd
        const from = root._lineStart(selStart)
        let to = editor.text.indexOf("\n", Math.max(selEnd - (selEnd > selStart ? 1 : 0), selStart))
        if (to < 0) to = editor.text.length
        const lines = editor.text.slice(from, to).split("\n")
        let firstDelta = 0, total = 0
        const changed = lines.map((l, i) => {
            let out = l
            if (direction > 0) out = "  " + l
            else if (l.startsWith("  ")) out = l.slice(2)
            else if (l.startsWith(" ") || l.startsWith("\t")) out = l.slice(1)
            if (i === 0) firstDelta = out.length - l.length
            total += out.length - l.length
            return out
        }).join("\n")
        editor.remove(from, to)
        editor.insert(from, changed)
        if (selEnd > selStart)
            editor.select(Math.max(from, selStart + firstDelta), selEnd + total)
        else
            editor.cursorPosition = Math.max(from, selStart + firstDelta)
    }

    function wrapSelection(mark) {
        const s = editor.selectionStart, e = editor.selectionEnd
        const sel = editor.selectedText
        editor.remove(s, e)
        editor.insert(s, mark + sel + mark)
        if (sel === "")
            editor.cursorPosition = s + mark.length
        else
            editor.select(s + mark.length, s + mark.length + sel.length)
    }

    function insertLink() {
        const s = editor.selectionStart, e = editor.selectionEnd
        const sel = editor.selectedText
        const label = sel === "" ? qsTr("link") : sel
        editor.remove(s, e)
        editor.insert(s, "[" + label + "](url)")
        const urlStart = s + label.length + 3
        editor.select(urlStart, urlStart + 3)
    }

    // [[name]] completion: the text before the cursor ends in "[[partial".
    readonly property var _linkQuery: {
        if (!editor.activeFocus)
            return null
        const before = editor.text.slice(Math.max(0, editor.cursorPosition - 80), editor.cursorPosition)
        const m = /\[\[([^\]\n]*)$/.exec(before)
        return m ? m[1] : null
    }
    readonly property var linkMatches: {
        if (root._linkQuery === null)
            return []
        const q = root._linkQuery.toLowerCase()
        const own = root.fileName
        return root.linkCandidates.filter(n => n !== own && String(n).toLowerCase().indexOf(q) >= 0).slice(0, 8)
    }
    onLinkMatchesChanged: root._suggestion = 0

    function acceptLink() {
        if (!root.linkMatches.length || root._linkQuery === null)
            return false
        const name = root.linkMatches[Math.min(root._suggestion, root.linkMatches.length - 1)]
        const pos = editor.cursorPosition
        const start = pos - root._linkQuery.length
        const after = editor.text.slice(pos, pos + 2) === "]]" ? 2 : 0
        editor.remove(start, pos + after)
        editor.insert(start, name + "]]")
        editor.cursorPosition = start + name.length + 2
        return true
    }

    function _isEditorShortcut(event) {
        const ctrl = (event.modifiers & Qt.ControlModifier) && !(event.modifiers & Qt.AltModifier)
        if (!ctrl)
            return event.key === Qt.Key_Escape || event.key === Qt.Key_Tab || event.key === Qt.Key_Backtab
        if (event.modifiers & Qt.ShiftModifier)
            return event.key === Qt.Key_M
        return event.key === Qt.Key_B || event.key === Qt.Key_I || event.key === Qt.Key_K
    }

    // Ctrl+Shift+M and Esc also work while the preview has focus.
    Keys.onShortcutOverride: (event) => {
        if ((event.key === Qt.Key_M && (event.modifiers & Qt.ControlModifier) && (event.modifiers & Qt.ShiftModifier))
                || event.key === Qt.Key_Escape)
            event.accepted = true
    }
    Keys.onPressed: (event) => {
        if (event.key === Qt.Key_M && (event.modifiers & Qt.ControlModifier) && (event.modifiers & Qt.ShiftModifier)) {
            root.cycleMode()
            event.accepted = true
        } else if (event.key === Qt.Key_Escape) {
            root.requestClose()
            event.accepted = true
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

    component Banner: Rectangle {
        property alias message: bannerText.text
        property color accentColor: Theme.warning
        default property alias actions: actionRow.data
        Layout.fillWidth: true
        Layout.preferredHeight: bannerColumn.implicitHeight + Theme.spacing * 1.5
        color: Theme.surface
        Rectangle { width: 3; height: parent.height; color: parent.accentColor }
        ColumnLayout {
            id: bannerColumn
            anchors.fill: parent
            anchors.leftMargin: Theme.spacing * 1.5
            anchors.rightMargin: Theme.spacing
            anchors.topMargin: Theme.spacing * 0.75
            spacing: Theme.spacing / 2
            Text {
                id: bannerText
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                color: Theme.text
                font.pointSize: Theme.fontSmall
                Accessible.role: Accessible.StaticText
                Accessible.name: text
            }
            RowLayout { id: actionRow; spacing: Theme.spacing / 2 }
        }
    }

    // ── Layout ──────────────────────────────────────────────────────────────
    Rectangle {
        anchors.fill: parent
        color: Theme.editorBg
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.margins: Theme.spacing
            spacing: Theme.spacing

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 0
                Text {
                    objectName: "pageTitle"
                    Layout.fillWidth: true
                    text: qsTr("Page · %1").arg(root.fileName)
                    color: Theme.text
                    font.pointSize: Theme.fontNormal
                    font.bold: true
                    elide: Text.ElideMiddle
                }
                Text {
                    objectName: "pageStatus"
                    Layout.fillWidth: true
                    text: root.statusText
                    visible: text !== ""
                    color: root.statusIsError ? Theme.error : Theme.subtext
                    font.pointSize: Theme.fontSmall
                    elide: Text.ElideRight
                    Accessible.role: Accessible.StaticText
                    Accessible.name: text
                }
            }

            Q.Tabs {
                objectName: "pageModeTabs"
                Layout.fillWidth: false
                model: [qsTr("Edit"), qsTr("Preview"), qsTr("Split")]
                currentIndex: root.mode === "edit" ? 0 : root.mode === "preview" ? 1 : 2
                onTabChanged: (index) => root.mode = ["edit", "preview", "split"][index]
                Accessible.name: qsTr("Page view: Edit, Preview or Split (Ctrl+Shift+M)")
            }

            ActionButton {
                objectName: "pageClose"
                visible: root.showClose
                text: "×"
                Accessible.name: qsTr("Close page")
                onClicked: root.requestClose()
            }
        }

        Banner {
            objectName: "pageReadOnlyBanner"
            visible: root.readOnly || !root.serviceReady
            message: !root.serviceReady
                ? qsTr("[!] Knowledge store unavailable%1").arg(root.service && root.service.error ? ": " + root.service.error : "")
                : qsTr("[!] Read-only: %1").arg(root.readOnlyReason || qsTr("this location can't store pages"))
        }

        Banner {
            objectName: "pageConflictBanner"
            visible: root.conflict !== null
            message: qsTr("[!] This page was changed elsewhere after you opened it. Your text is not saved yet.")
            ActionButton { objectName: "pageKeepMine"; text: qsTr("Keep mine"); onClicked: root.keepMine() }
            ActionButton { objectName: "pageLoadTheirs"; text: qsTr("Load theirs"); onClicked: root.loadTheirs() }
            ActionButton {
                objectName: "pageShowDiff"
                text: root.showDiff ? qsTr("Hide diff") : qsTr("Show diff")
                onClicked: root.showDiff = !root.showDiff
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(diffText.implicitHeight + Theme.spacing, root.height * 0.4)
            visible: root.showDiff && root.conflict !== null
            color: Theme.codeBg
            Flickable {
                anchors.fill: parent
                anchors.margins: Theme.spacing / 2
                clip: true
                contentHeight: diffText.implicitHeight
                Text {
                    id: diffText
                    objectName: "pageDiff"
                    width: parent.width
                    text: root.conflict ? qsTr("- stored version   + your text") + "\n"
                        + root.lineDiff(root.conflict.markdown, editor.text).join("\n") : ""
                    textFormat: Text.PlainText
                    wrapMode: Text.WrapAnywhere
                    font.family: "monospace"
                    font.pointSize: Theme.fontSmall
                    color: Theme.text
                    Accessible.role: Accessible.StaticText
                    Accessible.name: qsTr("Differences between the stored page and your text")
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            // Editor
            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true
                visible: root.mode !== "preview"

                Flickable {
                    id: editorFlick
                    anchors.fill: parent
                    anchors.margins: Theme.spacing
                    clip: true
                    contentWidth: width
                    contentHeight: Math.max(height, editor.implicitHeight)
                    boundsBehavior: Flickable.StopAtBounds

                    TextEdit {
                        id: editor
                        objectName: "pageTextEditor"
                        width: editorFlick.width
                        height: Math.max(implicitHeight, editorFlick.height)
                        wrapMode: TextEdit.Wrap
                        textFormat: TextEdit.PlainText
                        font.family: "monospace"
                        font.pointSize: Theme.fontNormal
                        color: Theme.text
                        selectionColor: Theme.selection
                        selectedTextColor: Theme.text
                        selectByMouse: true
                        readOnly: !root.editable
                        focus: true
                        Accessible.role: Accessible.EditableText
                        Accessible.name: qsTr("Page text for %1").arg(root.fileName)
                        Accessible.description: root.readOnly ? qsTr("Read-only") : ""

                        onTextChanged: {
                            if (root._settingText || !root.loaded || !root.editable)
                                return
                            root.dirty = true
                            saveTimer.restart()
                        }

                        onCursorRectangleChanged: {
                            const r = cursorRectangle
                            if (r.y < editorFlick.contentY)
                                editorFlick.contentY = r.y
                            else if (r.y + r.height > editorFlick.contentY + editorFlick.height)
                                editorFlick.contentY = r.y + r.height - editorFlick.height
                        }

                        Keys.onShortcutOverride: (event) => {
                            if (root._isEditorShortcut(event))
                                event.accepted = true
                        }
                        Keys.onPressed: (event) => {
                            const ctrl = (event.modifiers & Qt.ControlModifier) && !(event.modifiers & Qt.AltModifier)
                            const shift = event.modifiers & Qt.ShiftModifier
                            if (root.linkMatches.length) {
                                if (event.key === Qt.Key_Down) { root._suggestion = Math.min(root._suggestion + 1, root.linkMatches.length - 1); event.accepted = true; return }
                                if (event.key === Qt.Key_Up) { root._suggestion = Math.max(root._suggestion - 1, 0); event.accepted = true; return }
                                if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter || event.key === Qt.Key_Tab) && root.acceptLink()) { event.accepted = true; return }
                            }
                            if (editor.readOnly) {
                                if (event.key === Qt.Key_Escape) { root.requestClose(); event.accepted = true }
                                return
                            }
                            if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter) && !shift && !ctrl) {
                                if (root.continueList())
                                    event.accepted = true
                            } else if (event.key === Qt.Key_Tab && !ctrl) {
                                root.indent(1); event.accepted = true
                            } else if (event.key === Qt.Key_Backtab || (event.key === Qt.Key_Tab && shift)) {
                                root.indent(-1); event.accepted = true
                            } else if (ctrl && !shift && event.key === Qt.Key_B) {
                                root.wrapSelection("**"); event.accepted = true
                            } else if (ctrl && !shift && event.key === Qt.Key_I) {
                                root.wrapSelection("*"); event.accepted = true
                            } else if (ctrl && !shift && event.key === Qt.Key_K) {
                                root.insertLink(); event.accepted = true
                            } else if (event.key === Qt.Key_Escape) {
                                root.requestClose(); event.accepted = true
                            }
                        }
                    }

                    Text {
                        objectName: "pageEmptyState"
                        width: editorFlick.width
                        visible: root.loaded && !root.exists && editor.text === ""
                        text: root.editable
                            ? qsTr("No page for <i>%1</i> yet. Start typing — it saves as you go.").arg(root._escape(root.fileName))
                            : qsTr("No page for <i>%1</i>.").arg(root._escape(root.fileName))
                        textFormat: Text.StyledText
                        wrapMode: Text.Wrap
                        color: Theme.muted
                        font.pointSize: Theme.fontNormal
                        Accessible.ignored: true
                    }
                    Text {
                        visible: !root.loaded && root.serviceReady && root.path !== ""
                        text: qsTr("Loading…")
                        color: Theme.muted
                        font.pointSize: Theme.fontSmall
                    }
                }

                Rectangle {
                    anchors.fill: editorFlick
                    anchors.margins: -Theme.spacing / 2
                    radius: Theme.radiusSmall
                    color: "transparent"
                    border.width: 2
                    border.color: Theme.focusRing
                    visible: editor.activeFocus
                }

                // [[name]] suggestions under the cursor.
                Rectangle {
                    objectName: "pageLinkSuggestions"
                    visible: root.linkMatches.length > 0
                    readonly property point at: editor.mapToItem(parent, editor.cursorRectangle.x, editor.cursorRectangle.y + editor.cursorRectangle.height)
                    x: Math.min(at.x, parent.width - width)
                    y: at.y + 2
                    z: 10
                    width: Math.round(220 * Theme.uiScale)
                    height: suggestionColumn.implicitHeight + 4
                    radius: Theme.radiusSmall
                    color: Theme.surface
                    border.width: 1
                    border.color: Theme.overlay
                    Accessible.role: Accessible.List
                    Accessible.name: qsTr("Link suggestions")
                    Column {
                        id: suggestionColumn
                        x: 2; y: 2
                        width: parent.width - 4
                        Repeater {
                            model: root.linkMatches
                            Rectangle {
                                required property var modelData
                                required property int index
                                width: suggestionColumn.width
                                height: Theme.compactControlSize
                                radius: Theme.radiusSmall
                                color: index === root._suggestion ? Theme.selection : "transparent"
                                Accessible.role: Accessible.ListItem
                                Accessible.name: modelData
                                Text {
                                    anchors.fill: parent
                                    anchors.leftMargin: Theme.spacing / 2
                                    verticalAlignment: Text.AlignVCenter
                                    text: parent.modelData
                                    color: Theme.text
                                    font.pointSize: Theme.fontSmall
                                    elide: Text.ElideRight
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    onClicked: { root._suggestion = parent.index; root.acceptLink(); editor.forceActiveFocus() }
                                }
                            }
                        }
                    }
                }
            }

            Rectangle {
                Layout.fillHeight: true
                Layout.preferredWidth: 1
                visible: root.mode === "split"
                color: Theme.overlay
            }

            // Preview: Qt's Markdown renderer, relative images against the
            // file's folder, remote images not fetched, 80ch line cap.
            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true
                visible: root.mode !== "edit"

                FontMetrics { id: previewMetrics; font: previewText.font }

                Flickable {
                    id: previewFlick
                    objectName: "pagePreview"
                    anchors.fill: parent
                    anchors.margins: Theme.spacing
                    clip: true
                    contentWidth: width
                    contentHeight: previewText.implicitHeight
                    boundsBehavior: Flickable.StopAtBounds
                    activeFocusOnTab: true
                    Accessible.role: Accessible.Document
                    Accessible.name: qsTr("Page preview for %1").arg(root.fileName)
                    Keys.onUpPressed: contentY = Math.max(0, contentY - previewMetrics.height * 3)
                    Keys.onDownPressed: contentY = Math.min(Math.max(0, contentHeight - height), contentY + previewMetrics.height * 3)

                    Text {
                        id: previewText
                        objectName: "pagePreviewText"
                        width: Math.min(previewFlick.width, previewMetrics.averageCharacterWidth * 80)
                        text: root.previewMarkdown(editor.text)
                        textFormat: Text.MarkdownText
                        baseUrl: root.baseUrl
                        wrapMode: Text.Wrap
                        color: Theme.text
                        linkColor: Theme.link
                        font.pointSize: Theme.fontNormal
                        onLinkActivated: (link) => {
                            if (link.indexOf("hyprfm-file:") === 0)
                                root.fileLinkActivated(root._dir(root.path) + "/" + decodeURIComponent(link.slice(12)))
                            else if (/^(https?|mailto):/i.test(link))
                                Qt.openUrlExternally(link)
                        }
                    }
                }

                Rectangle {
                    anchors.fill: previewFlick
                    anchors.margins: -Theme.spacing / 2
                    radius: Theme.radiusSmall
                    color: "transparent"
                    border.width: 2
                    border.color: Theme.focusRing
                    visible: previewFlick.activeFocus
                }
            }
        }
    }
}
