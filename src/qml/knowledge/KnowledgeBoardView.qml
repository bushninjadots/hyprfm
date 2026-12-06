import QtQuick
import QtQuick.Controls
import HyprFM

// Board view over a KnowledgeQueryModel (Ctrl+4, UX §2.5). One column per
// option of the group-by enum ("status", else the first enum property), with
// "No status" first. Cards are fixed height. Moving cards (drag, or
// Alt+Shift+Left/Right) writes one setValue per card and reports once; it is
// not an undo step (R28). Left/Right/Up/Down move focus, Return opens,
// Space previews.
FocusScope {
    id: root
    objectName: "knowledgeBoardView"

    property var queryModel: null
    property var service: null
    // Non-empty for remote/trash/picker contexts: cards show, nothing moves.
    property string readOnlyReason: ""
    // [knowledge] board_group_property; empty keeps the automatic choice.
    property string groupByProperty: ""
    property bool active: visible
    readonly property bool editable: readOnlyReason === "" && !!service && service.ready === true
    readonly property bool motionOn: visible && active && !Theme.reducedMotion

    signal fileActivated(string path, bool isDirectory)
    signal previewRequested(string path, var orderedPaths)
    signal createPropertyRequested(string key, string valueType)

    property var definitions: []
    property bool definitionsLoaded: false
    property var rows: []
    property var pending: ({})          // path -> value written but not yet in the model
    property string focusedPath: ""
    property var selectedPaths: ({})    // path -> true
    property string status: ""
    property var justMoved: ({})        // path -> true, for the settle fade
    property int _definitionsRequest: -1
    property var _requestBatch: ({})    // request id -> batch id
    property var _batches: ({})         // batch id -> {total, done, failed, error, label}
    property int _batchSeq: 0
    property int _emptyFocusCol: -1

    readonly property int cardHeight: 76
    readonly property int columnWidth: 248

    // Roles of KnowledgeQueryModel (Qt::UserRole + n, see knowledgequerymodel.h).
    readonly property var _role: ({ path: 258, name: 260, rating: 261, tags: 262, values: 264,
                                    missing: 266, mime: 267, isDir: 270 })

    readonly property var groupDef: {
        if (root.groupByProperty !== "") {
            for (let i = 0; i < definitions.length; ++i) {
                const d = definitions[i]
                if (d.value_type === "enum" && d.key === root.groupByProperty)
                    return d
            }
        }
        let first = null
        for (let i = 0; i < definitions.length; ++i) {
            const d = definitions[i]
            if (d.value_type !== "enum")
                continue
            if (d.key === "status")
                return d
            if (!first)
                first = d
        }
        return first
    }
    readonly property string groupKey: groupDef ? groupDef.key : ""
    readonly property string groupLabel: groupDef ? (groupDef.label || groupDef.key) : ""
    readonly property var dateDef: {
        for (let i = 0; i < definitions.length; ++i)
            if (definitions[i].value_type === "date")
                return definitions[i]
        return null
    }

    function valueOf(row) {
        if (root.pending[row.path] !== undefined)
            return root.pending[row.path]
        const v = (row.values || {})[root.groupKey]
        return v === undefined || v === "" ? null : v
    }

    readonly property var columns: {
        if (!groupDef)
            return []
        const options = groupDef.options || []
        const cols = [{ value: null, label: qsTr("No %1").arg(groupLabel.toLowerCase()), slot: -1, cards: [] }]
        const byValue = {}
        for (let i = 0; i < options.length; ++i) {
            const o = options[i]
            const value = o.value !== undefined ? o.value : o
            const col = { value: value, label: o.label || String(value), slot: o.slot !== undefined ? o.slot : i, cards: [] }
            byValue[String(value)] = col
            cols.push(col)
        }
        for (let r = 0; r < rows.length; ++r) {
            const v = valueOf(rows[r])
            if (v === null) {
                cols[0].cards.push(rows[r])
                continue
            }
            let col = byValue[String(v)]
            if (!col) {         // a value outside the options keeps its own column
                col = { value: v, label: String(v), slot: -1, cards: [] }
                byValue[String(v)] = col
                cols.push(col)
            }
            col.cards.push(rows[r])
        }
        return cols
    }

    readonly property var orderedPaths: {
        const out = []
        for (let c = 0; c < columns.length; ++c)
            for (let i = 0; i < columns[c].cards.length; ++i)
                out.push(columns[c].cards[i].path)
        return out
    }

    function locate(path) {
        for (let c = 0; c < columns.length; ++c)
            for (let i = 0; i < columns[c].cards.length; ++i)
                if (columns[c].cards[i].path === path)
                    return { col: c, row: i }
        return null
    }

    readonly property var focusedSpot: locate(focusedPath)
    readonly property int focusColumn: focusedSpot ? focusedSpot.col : _emptyFocusCol

    readonly property string stateText: {
        if (!root.queryModel)
            return qsTr("[!] Knowledge store unavailable")
        if (root.queryModel.error)
            return qsTr("[!] Couldn't load the board: %1").arg(root.queryModel.error)
        if (!root.definitionsLoaded || (root.queryModel.loading && root.rows.length === 0))
            return qsTr("Loading…")
        if (!root.groupDef)
            return qsTr("Group files by a status. Create one?")
        if (root.rows.length === 0 && root.readOnlyReason !== "")
            return qsTr("No knowledge here: %1.").arg(root.readOnlyReason)
        if (root.rows.length === 0)
            return qsTr("Nothing here yet. Files appear once they have tags, a rating or properties.")
        return ""
    }

    // ── Paging: the model loads 200 rows a page. Keep loading until every row
    // is here, up to maxRows; past that, say how many are not shown.
    property int maxRows: 5000
    readonly property int totalRows: root.queryModel ? Math.max(Number(root.queryModel.count) || 0, root.rows.length) : 0
    readonly property bool partial: root.rows.length < root.totalRows
    readonly property bool capped: root.partial && root.rows.length >= root.maxRows
    readonly property string coverageText: !root.partial ? ""
        : root.capped ? qsTr("[!] Showing the first %1 of %2 files. Narrow the folder to see the rest.").arg(root.rows.length).arg(root.totalRows)
        : qsTr("Loading %1 of %2 files…").arg(root.rows.length).arg(root.totalRows)
    function fetchRest() {
        const m = root.queryModel
        if (!m || m.loading || m.error || !root.partial || root.capped || typeof m.loadMore !== "function")
            return
        m.loadMore()
    }

    // ── Data ──────────────────────────────────────────────────────────────
    function readRows() {
        const m = root.queryModel
        if (!m || typeof m.rowCount !== "function")
            return []
        const out = []
        const n = m.rowCount()
        for (let i = 0; i < n; ++i) {
            const idx = m.index(i, 0)
            out.push({ path: String(m.data(idx, _role.path)), name: String(m.data(idx, _role.name)),
                       rating: Number(m.data(idx, _role.rating)) || 0, tags: m.data(idx, _role.tags) || [],
                       values: m.data(idx, _role.values) || ({}), missing: !!m.data(idx, _role.missing),
                       isDir: !!m.data(idx, _role.isDir),
                       mime: String(m.data(idx, _role.mime) || "") })
        }
        return out
    }
    function rebuild() {
        Qt.callLater(root.fetchRest)
        const next = readRows()
        // Drop optimistic values the model now reflects.
        const pend = Object.assign({}, root.pending)
        for (let i = 0; i < next.length; ++i) {
            const p = next[i].path
            if (pend[p] === undefined)
                continue
            const v = (next[i].values || {})[root.groupKey]
            if ((v === undefined || v === "" ? null : v) === pend[p])
                delete pend[p]
        }
        root.pending = pend
        root.rows = next
        if (root.focusedPath === "" || !root.locate(root.focusedPath))
            root.focusedPath = root.orderedPaths.length ? root.orderedPaths[0] : ""
    }
    function refreshDefinitions() {
        if (root.service && typeof root.service.requestPropertyDefinitions === "function")
            root._definitionsRequest = root.service.requestPropertyDefinitions()
    }

    onQueryModelChanged: Qt.callLater(root.rebuild)
    onServiceChanged: refreshDefinitions()
    Component.onCompleted: { refreshDefinitions(); rebuild() }

    Connections {
        target: root.queryModel
        ignoreUnknownSignals: true
        function onModelReset() { Qt.callLater(root.rebuild) }
        function onCountChanged() { Qt.callLater(root.fetchRest) }
        function onLoadingChanged() { Qt.callLater(root.fetchRest) }
        function onRowsInserted() { Qt.callLater(root.rebuild) }
        function onRowsRemoved() { Qt.callLater(root.rebuild) }
        function onDataChanged() { Qt.callLater(root.rebuild) }
        function onLayoutChanged() { Qt.callLater(root.rebuild) }
    }
    Connections {
        target: root.service
        ignoreUnknownSignals: true
        function onDefinitionsReady(requestId, list) {
            if (requestId !== root._definitionsRequest)
                return
            root.definitions = list
            root.definitionsLoaded = true
            Qt.callLater(root.rebuild)
        }
        function onPropertyDefinitionsChanged() { root.refreshDefinitions() }
        function onOperationFinished(requestId, ok, error) {
            const batchId = root._requestBatch[requestId]
            if (batchId === undefined)
                return
            const map = Object.assign({}, root._requestBatch)
            delete map[requestId]
            root._requestBatch = map
            const batches = Object.assign({}, root._batches)
            const b = batches[batchId]
            b.done += 1
            if (!ok) {
                b.failed.push(b.paths[b.ids.indexOf(requestId)])
                b.error = error
            }
            if (b.done === b.total) {
                delete batches[batchId]
                if (b.failed.length) {
                    const pend = Object.assign({}, root.pending)
                    for (let i = 0; i < b.failed.length; ++i)
                        delete pend[b.failed[i]]
                    root.pending = pend
                    root.status = qsTr("[!] Couldn't move %1 of %2 files: %3").arg(b.failed.length).arg(b.total).arg(b.error)
                } else {
                    root.status = b.total === 1 ? qsTr("%1 applied to 1 file").arg(b.label)
                                                : qsTr("%1 applied to %2 files").arg(b.label).arg(b.total)
                }
            }
            root._batches = batches
        }
    }

    // ── Moving cards ──────────────────────────────────────────────────────
    function selectionOrFocus() {
        const out = []
        for (const p in root.selectedPaths)
            if (root.selectedPaths[p])
                out.push(p)
        if (out.indexOf(root.focusedPath) < 0 && root.focusedPath !== "")
            return [root.focusedPath]
        return out
    }

    // Writes the column's value to every path that is not already in it.
    // Returns the number of writes; 0 when refused or nothing to do.
    function moveTo(paths, colIndex) {
        if (!root.editable) {
            root.status = root.readOnlyReason !== ""
                ? qsTr("[!] Read-only: %1").arg(root.readOnlyReason)
                : qsTr("[!] Knowledge store unavailable")
            return 0
        }
        const col = root.columns[colIndex]
        if (!col || root.groupKey === "")
            return 0
        const todo = []
        for (let i = 0; i < paths.length; ++i) {
            const spot = root.locate(paths[i])
            if (spot && spot.col !== colIndex)
                todo.push(paths[i])
        }
        if (!todo.length)
            return 0
        const batchId = ++root._batchSeq
        const b = { total: todo.length, done: 0, failed: [], error: "", paths: todo, ids: [],
                    label: col.value === null ? qsTr("No %1").arg(root.groupLabel.toLowerCase())
                                              : qsTr("%1 %2").arg(root.groupLabel).arg(col.label) }
        const pend = Object.assign({}, root.pending)
        const moved = {}
        const map = Object.assign({}, root._requestBatch)
        for (let i = 0; i < todo.length; ++i) {
            const id = root.service.setValue(todo[i], root.groupKey, col.value)
            b.ids.push(id)
            map[id] = batchId
            pend[todo[i]] = col.value
            moved[todo[i]] = true
        }
        const batches = Object.assign({}, root._batches)
        batches[batchId] = b
        root._batches = batches
        root._requestBatch = map
        root.justMoved = moved
        root.pending = pend
        return todo.length
    }

    function moveFocused(step) {
        const spot = root.focusedSpot
        if (!spot)
            return
        const target = spot.col + step
        if (target < 0 || target >= root.columns.length)
            return
        root.moveTo(root.selectionOrFocus(), target)
    }

    function focusAt(col, row) {
        if (col < 0 || col >= root.columns.length)
            return
        const cards = root.columns[col].cards
        root.selectedPaths = ({})
        if (!cards.length) {
            // An empty column takes focus itself so Left/Right can cross it.
            root.focusedPath = ""
            root._emptyFocusCol = col
            return
        }
        root._emptyFocusCol = -1
        root.focusedPath = cards[Math.max(0, Math.min(row, cards.length - 1))].path
    }

    function isDirOf(path) {
        for (let i = 0; i < root.rows.length; ++i)
            if (root.rows[i].path === path)
                return !!root.rows[i].isDir
        return false
    }

    // Claim the fast keys so a window-level Delete (trash) or Space (quick
    // preview) cannot act while the board has focus.
    Keys.priority: Keys.BeforeItem
    Keys.onShortcutOverride: (event) => {
        if (event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier))
            return
        if (event.key === Qt.Key_Space || event.key === Qt.Key_Delete)
            event.accepted = true
    }
    Keys.onPressed: (event) => {
        const mods = event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.ShiftModifier | Qt.MetaModifier)
        const spot = root.focusedSpot
        const col = root.focusColumn
        const row = spot ? spot.row : 0
        if ((event.key === Qt.Key_Left || event.key === Qt.Key_Right) && mods === (Qt.AltModifier | Qt.ShiftModifier)) {
            root.moveFocused(event.key === Qt.Key_Left ? -1 : 1)
        } else if (mods !== 0) {
            return
        } else if (event.key === Qt.Key_Left) {
            root.focusAt(Math.max(0, col - 1), row)
        } else if (event.key === Qt.Key_Right) {
            root.focusAt(Math.min(root.columns.length - 1, col + 1), row)
        } else if (event.key === Qt.Key_Up && spot) {
            root.focusAt(col, row - 1)
        } else if (event.key === Qt.Key_Down && spot) {
            root.focusAt(col, row + 1)
        } else if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter) && root.focusedPath !== "") {
            root.fileActivated(root.focusedPath, root.isDirOf(root.focusedPath))
        } else if (event.key === Qt.Key_Space && root.focusedPath !== "") {
            root.previewRequested(root.focusedPath, root.orderedPaths)
        } else {
            return
        }
        event.accepted = true
    }

    // The bits of the file-view API the window calls on the active view.
    function selectAll() {
        const all = {}
        for (let i = 0; i < root.orderedPaths.length; ++i)
            all[root.orderedPaths[i]] = true
        root.selectedPaths = all
    }
    function focusPath(path) {
        if (root.locate(path))
            root.focusedPath = path
    }

    Accessible.role: Accessible.Pane
    Accessible.name: root.groupDef ? qsTr("Board grouped by %1").arg(root.groupLabel) : qsTr("Board")

    // ── States ────────────────────────────────────────────────────────────
    Column {
        anchors.centerIn: parent
        width: Math.min(parent.width - 48, 420)
        spacing: 12
        visible: root.stateText !== ""

        Text {
            objectName: "boardStateText"
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            color: root.stateText.indexOf("[!]") === 0 ? Theme.error : Theme.subtext
            font.pointSize: Theme.fontNormal
            text: root.stateText
        }
        Button {
            objectName: "boardCreateStatus"
            anchors.horizontalCenter: parent.horizontalCenter
            visible: root.definitionsLoaded && !root.groupDef && !!root.queryModel && !root.queryModel.error
            enabled: root.editable
            text: qsTr("Create a Status property")
            Accessible.name: text
            onClicked: root.createPropertyRequested("status", "enum")
        }
    }

    Rectangle {
        id: banner
        objectName: "boardReadOnly"
        visible: root.readOnlyReason !== "" && root.groupDef !== null
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: visible ? bannerText.implicitHeight + 12 : 0
        color: Theme.surface
        Rectangle { width: 3; height: parent.height; color: Theme.warning }
        Text {
            id: bannerText
            anchors.verticalCenter: parent.verticalCenter
            x: 12
            width: parent.width - 24
            wrapMode: Text.WordWrap
            text: qsTr("[!] Read-only: %1. Cards can't be moved here.").arg(root.readOnlyReason)
            color: Theme.text
            font.pointSize: Theme.fontSmall
        }
    }

    // ── Columns ───────────────────────────────────────────────────────────
    ListView {
        id: columnList
        objectName: "boardColumns"
        visible: root.stateText === ""
        anchors.top: banner.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: statusLine.top
        anchors.margins: 8
        orientation: ListView.Horizontal
        spacing: 8
        clip: true
        model: root.columns
        currentIndex: Math.max(0, root.focusColumn)
        boundsBehavior: Flickable.StopAtBounds
        interactive: !root.dragging
        onCurrentIndexChanged: positionViewAtIndex(currentIndex, ListView.Contain)

        delegate: Rectangle {
            id: column
            required property var modelData
            required property int index
            readonly property bool dropTarget: dropArea.containsDrag && root.editable
            readonly property bool emptyFocused: root.focusColumn === index && root.focusedPath === "" && root.activeFocus
            objectName: "boardColumn" + index
            width: root.columnWidth
            height: columnList.height
            radius: Theme.radiusMedium
            color: Theme.boardColumn
            border.width: dropTarget || emptyFocused ? 2 : 1
            border.color: dropTarget ? Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.35)
                : emptyFocused ? Theme.focusRing : Theme.overlay
            Accessible.role: Accessible.List
            Accessible.name: qsTr("%1, %2 files").arg(modelData.label).arg(modelData.cards.length)

            Row {
                id: header
                x: 12
                y: 10
                spacing: 6
                Rectangle {
                    visible: column.modelData.slot >= 0
                    width: 8; height: 8; radius: 4
                    anchors.verticalCenter: parent.verticalCenter
                    color: Theme.labelFill(column.modelData.slot)
                    border.width: 1
                    border.color: Theme.labelText(column.modelData.slot)
                }
                Text {
                    text: column.modelData.label
                    color: Theme.subtext
                    font.pointSize: Theme.fontNormal
                    font.weight: Font.DemiBold
                    elide: Text.ElideRight
                    width: Math.min(implicitWidth, root.columnWidth - 64)
                }
                Text {
                    text: column.modelData.cards.length
                    color: Theme.muted
                    font.pointSize: Theme.fontSmall
                    anchors.verticalCenter: parent.verticalCenter
                }
            }

            DropArea {
                id: dropArea
                anchors.fill: parent
                keys: ["hyprfm-knowledge-cards"]
                onEntered: (drag) => { drag.accepted = root.editable }
                onDropped: (drop) => { drop.accepted = root.moveTo(root.dragPaths, column.index) > 0 }
            }

            ListView {
                id: cardList
                objectName: "boardCards" + column.index
                anchors.top: header.bottom
                anchors.topMargin: 10
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.margins: 8
                spacing: 6
                clip: true
                model: column.modelData.cards
                boundsBehavior: Flickable.StopAtBounds
                interactive: !root.dragging
                currentIndex: root.focusedSpot && root.focusedSpot.col === column.index ? root.focusedSpot.row : -1
                onCurrentIndexChanged: if (currentIndex >= 0) positionViewAtIndex(currentIndex, ListView.Contain)

                delegate: Rectangle {
                    id: card
                    required property var modelData
                    required property int index
                    readonly property bool focused: root.focusedPath === modelData.path
                    readonly property bool selected: !!root.selectedPaths[modelData.path] || focused
                    readonly property var dateValue: root.dateDef ? (modelData.values || {})[root.dateDef.key] : undefined
                    objectName: "boardCard:" + modelData.path
                    width: cardList.width
                    height: root.cardHeight
                    radius: Theme.radiusSmall
                    // R9: always a hairline border; a theme may make
                    // board_card equal to board_column.
                    color: selected ? Theme.selection : Theme.boardCard
                    border.width: focused && root.activeFocus ? 2 : 1
                    border.color: focused && root.activeFocus ? Theme.focusRing
                        : selected ? Theme.accent : Theme.overlay
                    opacity: modelData.missing ? 0.6 : 1
                    Accessible.role: Accessible.ListItem
                    Accessible.name: modelData.name + ", " + column.modelData.label
                        + (modelData.rating > 0 ? qsTr(", rated %1 of 5").arg(modelData.rating) : "")
                        + (modelData.tags.length ? qsTr(", tags %1").arg(modelData.tags.map(t => t.name).join(", ")) : "")
                    Accessible.selected: selected

                    // Settle where the card lands: a short fade always (under
                    // reduced motion too), a 6 px rise only when motion is on.
                    transform: Translate { id: settle; y: 0 }
                    ParallelAnimation {
                        id: arrive
                        NumberAnimation { target: card; property: "opacity"; from: 0.2; to: card.modelData.missing ? 0.6 : 1
                                          duration: Theme.motionMs(Theme.animDurationFast) }
                        NumberAnimation { target: settle; property: "y"; from: root.motionOn ? 6 : 0; to: 0
                                          duration: root.motionOn ? Theme.animDurationFast : 0; easing.type: Theme.animEasingEnter }
                    }
                    Component.onCompleted: if (root.justMoved[modelData.path] && root.visible) arrive.start()

                    Image {
                        id: icon
                        x: 10
                        anchors.verticalCenter: parent.verticalCenter
                        width: 32; height: 32
                        sourceSize: Qt.size(64, 64)
                        asynchronous: true
                        source: "image://icon/" + (card.modelData.mime ? card.modelData.mime.replace("/", "-") : "text-x-generic")
                            + (typeof config !== "undefined" && config ? "?theme=" + config.iconTheme : "")
                        Accessible.ignored: true
                    }
                    Column {
                        anchors.left: icon.right
                        anchors.leftMargin: 10
                        anchors.right: parent.right
                        anchors.rightMargin: 10
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 4
                        Text {
                            width: parent.width
                            text: card.modelData.name
                            color: Theme.text
                            font.pointSize: Theme.fontNormal
                            elide: Text.ElideMiddle
                        }
                        Row {
                            spacing: 4
                            height: 18
                            Repeater {
                                model: card.modelData.tags.slice(0, 3)
                                delegate: Rectangle {
                                    required property var modelData
                                    height: 18
                                    width: Math.min(tagText.implicitWidth + 12, 72)
                                    radius: 9
                                    color: Theme.labelFill(modelData.color_slot)
                                    Text {
                                        id: tagText
                                        anchors.centerIn: parent
                                        width: parent.width - 8
                                        horizontalAlignment: Text.AlignHCenter
                                        text: modelData.name
                                        color: Theme.labelText(modelData.color_slot)
                                        font.pointSize: Theme.fontSmall
                                        elide: Text.ElideRight
                                    }
                                }
                            }
                            Text {
                                visible: card.modelData.tags.length > 3
                                text: "+" + (card.modelData.tags.length - 3)
                                color: Theme.muted
                                font.pointSize: Theme.fontSmall
                                anchors.verticalCenter: parent.verticalCenter
                            }
                            Text {
                                visible: card.modelData.rating > 0
                                text: "★".repeat(card.modelData.rating)
                                color: Theme.rating
                                font.pointSize: Theme.fontSmall
                                anchors.verticalCenter: parent.verticalCenter
                                Accessible.ignored: true
                            }
                            Text {
                                visible: card.dateValue !== undefined && card.dateValue !== ""
                                text: card.dateValue || ""
                                color: Theme.subtext
                                font.pointSize: Theme.fontSmall
                                anchors.verticalCenter: parent.verticalCenter
                            }
                        }
                    }

                    TapHandler {
                        acceptedModifiers: Qt.NoModifier
                        onTapped: { root.forceActiveFocus(); root.selectedPaths = ({}); root.focusedPath = card.modelData.path }
                        onDoubleTapped: root.fileActivated(card.modelData.path, !!card.modelData.isDir)
                    }
                    TapHandler {
                        acceptedModifiers: Qt.ControlModifier
                        onTapped: {
                            root.forceActiveFocus()
                            const sel = Object.assign({}, root.selectedPaths)
                            if (root.focusedPath !== "" && Object.keys(sel).length === 0)
                                sel[root.focusedPath] = true
                            sel[card.modelData.path] = !sel[card.modelData.path]
                            root.selectedPaths = sel
                            root.focusedPath = card.modelData.path
                        }
                    }
                    DragHandler {
                        target: null
                        enabled: root.editable
                        onActiveChanged: {
                            if (active) {
                                if (!root.selectedPaths[card.modelData.path]) {
                                    root.selectedPaths = ({})
                                    root.focusedPath = card.modelData.path
                                }
                                root.beginDrag(root.selectionOrFocus(), card.modelData.name)
                            } else {
                                root.endDrag()
                            }
                        }
                        onCentroidChanged: if (active) root.moveDrag(centroid.scenePosition)
                    }
                    HoverHandler {
                        id: hoverTip
                        cursorShape: root.editable ? Qt.OpenHandCursor : Qt.ForbiddenCursor
                    }
                    ToolTip.visible: !root.editable && root.readOnlyReason !== "" && hoverTip.hovered
                    ToolTip.text: qsTr("Read-only: %1").arg(root.readOnlyReason)
                }
            }
        }
    }

    // ── Drag proxy ────────────────────────────────────────────────────────
    property bool dragging: false
    property var dragPaths: []
    function beginDrag(paths, label) {
        root.dragPaths = paths
        dragProxy.label = paths.length > 1 ? qsTr("%1 files").arg(paths.length) : label
        root.dragging = true
    }
    function moveDrag(scenePos) {
        const p = root.mapFromItem(null, scenePos.x, scenePos.y)
        dragProxy.x = p.x - dragProxy.width / 2
        dragProxy.y = p.y - dragProxy.height / 2
    }
    function endDrag() {
        if (root.dragging)
            dragProxy.Drag.drop()
        root.dragging = false
        root.dragPaths = []
    }

    Rectangle {
        id: dragProxy
        property string label: ""
        visible: root.dragging
        width: 180
        height: 36
        z: 100
        radius: Theme.radiusSmall
        color: Theme.boardCard
        border.width: 1
        border.color: Theme.accent
        Drag.active: root.dragging
        Drag.keys: ["hyprfm-knowledge-cards"]
        Drag.hotSpot.x: width / 2
        Drag.hotSpot.y: height / 2
        Accessible.ignored: true
        Text {
            anchors.centerIn: parent
            width: parent.width - 16
            text: dragProxy.label
            color: Theme.text
            font.pointSize: Theme.fontNormal
            elide: Text.ElideMiddle
            horizontalAlignment: Text.AlignHCenter
        }
    }

    FontMetrics {
        id: fontInfo
        font: statusLine.font
    }

    Text {
        id: coverage
        objectName: "boardCoverage"
        anchors.left: parent.left
        anchors.bottom: parent.bottom
        anchors.margins: 8
        width: Math.min(implicitWidth, parent.width * 0.6)
        height: text !== "" ? Math.ceil(fontInfo.height) : 0
        visible: text !== ""
        text: root.coverageText
        color: root.capped ? Theme.error : Theme.muted
        font.pointSize: Theme.fontSmall
        elide: Text.ElideRight
        Accessible.role: Accessible.StaticText
        Accessible.name: text
    }

    Text {
        id: statusLine
        objectName: "boardStatus"
        anchors.left: coverage.visible ? coverage.right : parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: 8
        // Fixed line height: binding to implicitHeight here loops through elide.
        height: text !== "" ? Math.ceil(fontInfo.height) : 0
        text: root.status
        color: root.status.indexOf("[!]") === 0 ? Theme.error : Theme.muted
        font.pointSize: Theme.fontSmall
        horizontalAlignment: Text.AlignRight
        elide: Text.ElideRight
        Accessible.role: Accessible.StaticText
        Accessible.name: text
    }
}
