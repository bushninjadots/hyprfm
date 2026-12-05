import QtQuick
import QtQuick.Controls
import HyprFM

// Month calendar over a KnowledgeQueryModel (Ctrl+5, UX §2.6), keyed on one
// date property (the first date-type property by default). Dates are
// date-only "YYYY-MM-DD" strings in local time; nothing goes through UTC.
// Arrows move by a day, PageUp/PageDown by a month, Home or T jump to today,
// Return lists the day, Space previews. Dropping a file on a day sets the
// date; the read-only Modified source refuses with a reason.
FocusScope {
    id: root
    objectName: "knowledgeCalendarView"

    property var queryModel: null
    property var service: null
    property string readOnlyReason: ""
    property bool active: visible

    signal fileActivated(string path, bool isDirectory)
    signal previewRequested(string path, var orderedPaths)
    signal createPropertyRequested(string key, string valueType)

    property var definitions: []
    property bool definitionsLoaded: false
    property var rows: []
    property var pending: ({})          // path -> date written but not yet in the model
    property string status: ""
    // "" = the first date property; "mtime" = file modified time (read-only).
    property string sourceKey: ""
    // [knowledge] calendar_date_property used while sourceKey is still "".
    property string defaultDateProperty: ""
    property int year: new Date().getFullYear()
    property int month: new Date().getMonth()      // 0-based
    property string today: root.fmt(new Date())
    property string focusedDate: root.today
    property int _definitionsRequest: -1
    property var _requestBatch: ({})
    property var _batches: ({})
    property int _batchSeq: 0

    readonly property var _role: ({ path: 258, name: 260, values: 264, mime: 267, mtime: 269, isDir: 270 })

    readonly property var dateDefs: {
        const out = []
        for (let i = 0; i < definitions.length; ++i)
            if (definitions[i].value_type === "date")
                out.push(definitions[i])
        return out
    }
    readonly property var dateDef: {
        if (sourceKey === "mtime")
            return null
        const wanted = sourceKey !== "" ? sourceKey : root.defaultDateProperty
        let first = null
        for (let i = 0; i < dateDefs.length; ++i) {
            if (!first)
                first = dateDefs[i]
            if (wanted === "" || dateDefs[i].key === wanted)
                return dateDefs[i]
        }
        // A stale general preference falls back to the first date property;
        // an explicit in-view choice that vanished does not.
        return sourceKey === "" ? first : null
    }
    readonly property bool usingModified: sourceKey === "mtime"
    readonly property string sourceLabel: usingModified ? qsTr("Modified") : dateDef ? (dateDef.label || dateDef.key) : ""
    readonly property bool editable: !usingModified && dateDef !== null && readOnlyReason === ""
        && !!service && service.ready === true

    // ── Dates ─────────────────────────────────────────────────────────────
    function pad(n) { return (n < 10 ? "0" : "") + n }
    function fmt(d) { return d.getFullYear() + "-" + pad(d.getMonth() + 1) + "-" + pad(d.getDate()) }
    function parse(s) {
        const m = /^(\d{4})-(\d{2})-(\d{2})/.exec(String(s || ""))
        return m ? new Date(Number(m[1]), Number(m[2]) - 1, Number(m[3])) : null
    }
    function addDays(s, n) {
        const d = parse(s)
        d.setDate(d.getDate() + n)
        return fmt(d)
    }
    function addMonths(s, n) {
        const d = parse(s)
        const day = d.getDate()
        const t = new Date(d.getFullYear(), d.getMonth() + n, 1)
        const last = new Date(t.getFullYear(), t.getMonth() + 1, 0).getDate()
        t.setDate(Math.min(day, last))
        return fmt(t)
    }
    readonly property int firstDayOfWeek: Qt.locale().firstDayOfWeek % 7
    readonly property var workDays: Qt.locale().weekDays
    function isWeekend(dayOfWeek) {
        return workDays && workDays.length ? workDays.indexOf(dayOfWeek) < 0
                                           : (dayOfWeek === 0 || dayOfWeek === 6)
    }

    readonly property var cells: {
        const first = new Date(year, month, 1)
        const offset = (first.getDay() - firstDayOfWeek + 7) % 7
        const out = []
        for (let i = 0; i < 42; ++i) {
            const d = new Date(year, month, 1 - offset + i)
            out.push({ date: fmt(d), day: d.getDate(), dow: d.getDay(), inMonth: d.getMonth() === month })
        }
        return out
    }

    function dateOf(row) {
        if (root.usingModified)
            return row.mtime > 0 ? root.fmt(new Date(row.mtime)) : ""
        if (!root.dateDef)
            return ""
        if (root.pending[row.path] !== undefined)
            return root.pending[row.path]
        const v = (row.values || {})[root.dateDef.key]
        return v ? String(v).substring(0, 10) : ""
    }
    readonly property var byDate: {
        const map = {}
        for (let i = 0; i < rows.length; ++i) {
            const d = dateOf(rows[i])
            if (d === "")
                continue
            if (!map[d])
                map[d] = []
            map[d].push(rows[i])
        }
        return map
    }
    readonly property var orderedPaths: {
        const out = []
        for (let i = 0; i < cells.length; ++i) {
            const list = byDate[cells[i].date] || []
            for (let j = 0; j < list.length; ++j)
                out.push(list[j].path)
        }
        return out
    }

    function goTo(dateString) {
        const d = parse(dateString)
        if (!d)
            return
        root.focusedDate = dateString
        if (d.getFullYear() !== root.year || d.getMonth() !== root.month) {
            root.year = d.getFullYear()
            root.month = d.getMonth()
        }
    }

    readonly property string stateText: {
        if (!root.queryModel)
            return qsTr("[!] Knowledge store unavailable")
        if (root.queryModel.error)
            return qsTr("[!] Couldn't load the calendar: %1").arg(root.queryModel.error)
        if (!root.definitionsLoaded)
            return qsTr("Loading…")
        if (!root.usingModified && root.dateDefs.length === 0)
            return qsTr("No date property yet. Add one to plan files by date.")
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
                       values: m.data(idx, _role.values) || ({}), mime: String(m.data(idx, _role.mime) || ""),
                       isDir: !!m.data(idx, _role.isDir),
                       mtime: Number(m.data(idx, _role.mtime)) || 0 })
        }
        return out
    }
    function rebuild() {
        Qt.callLater(root.fetchRest)
        const next = readRows()
        const pend = Object.assign({}, root.pending)
        if (root.dateDef) {
            for (let i = 0; i < next.length; ++i) {
                const p = next[i].path
                if (pend[p] !== undefined && String((next[i].values || {})[root.dateDef.key] || "").substring(0, 10) === pend[p])
                    delete pend[p]
            }
        }
        root.pending = pend
        root.rows = next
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
                    root.status = qsTr("[!] Couldn't set the date on %1 of %2 files: %3").arg(b.failed.length).arg(b.total).arg(b.error)
                } else {
                    root.status = b.total === 1 ? qsTr("%1 %2 applied to 1 file").arg(b.label).arg(b.date)
                                                : qsTr("%1 %2 applied to %3 files").arg(b.label).arg(b.date).arg(b.total)
                }
            }
            root._batches = batches
        }
    }

    // ── Writing dates ─────────────────────────────────────────────────────
    function refusal() {
        if (root.usingModified)
            return qsTr("Modified date can't be changed here")
        if (root.readOnlyReason !== "")
            return qsTr("Read-only: %1").arg(root.readOnlyReason)
        if (!root.service || root.service.ready !== true)
            return qsTr("Knowledge store unavailable")
        return ""
    }
    // Returns the number of writes; 0 when refused.
    function dropOnDay(paths, dateString) {
        const why = root.refusal()
        if (why !== "" || !root.dateDef) {
            root.status = "[!] " + (why !== "" ? why : qsTr("No date property"))
            return 0
        }
        const todo = []
        for (let i = 0; i < paths.length; ++i) {
            const row = root.rows.find(r => r.path === paths[i])
            if (!row || root.dateOf(row) !== dateString)
                todo.push(paths[i])
        }
        if (!todo.length)
            return 0
        const batchId = ++root._batchSeq
        const b = { total: todo.length, done: 0, failed: [], error: "", paths: todo, ids: [],
                    label: root.sourceLabel, date: dateString }
        const pend = Object.assign({}, root.pending)
        const map = Object.assign({}, root._requestBatch)
        for (let i = 0; i < todo.length; ++i) {
            const id = root.service.setValue(todo[i], root.dateDef.key, dateString)
            b.ids.push(id)
            map[id] = batchId
            pend[todo[i]] = dateString
        }
        const batches = Object.assign({}, root._batches)
        batches[batchId] = b
        root._batches = batches
        root._requestBatch = map
        root.pending = pend
        return todo.length
    }

    // The calendar has no single focused card: the week row shows the files of
    // the focused day, so focusedPath is the day-list row when that is open and
    // otherwise the first file on the focused day (empty for an empty day).
    readonly property string focusedPath: {
        const files = root.byDate[root.focusedDate] || []
        if (dayList.visible) {
            const chosen = files[dayListView.currentIndex]
            if (chosen)
                return chosen.path
        }
        return files.length ? files[0].path : ""
    }
    function isDirOf(path) {
        for (let i = 0; i < root.rows.length; ++i)
            if (root.rows[i].path === path)
                return !!root.rows[i].isDir
        return false
    }

    // Claim the fast keys so a window-level Delete (trash) or Space (quick
    // preview) cannot act while the calendar has focus.
    Keys.priority: Keys.BeforeItem
    Keys.onShortcutOverride: (event) => {
        if (event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier))
            return
        if (event.key === Qt.Key_Space || event.key === Qt.Key_Delete)
            event.accepted = true
    }
    Keys.onPressed: (event) => {
        if (dayList.visible)
            return
        const mods = event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.ShiftModifier | Qt.MetaModifier)
        if (mods !== 0)
            return
        if (event.key === Qt.Key_Left) root.goTo(root.addDays(root.focusedDate, -1))
        else if (event.key === Qt.Key_Right) root.goTo(root.addDays(root.focusedDate, 1))
        else if (event.key === Qt.Key_Up) root.goTo(root.addDays(root.focusedDate, -7))
        else if (event.key === Qt.Key_Down) root.goTo(root.addDays(root.focusedDate, 7))
        else if (event.key === Qt.Key_PageUp) root.goTo(root.addMonths(root.focusedDate, -1))
        else if (event.key === Qt.Key_PageDown) root.goTo(root.addMonths(root.focusedDate, 1))
        else if (event.key === Qt.Key_Home || event.key === Qt.Key_T) root.goTo(root.today)
        else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) root.openDayList()
        else if (event.key === Qt.Key_Space) {
            const list = root.byDate[root.focusedDate] || []
            if (!list.length)
                return
            root.previewRequested(list[0].path, root.orderedPaths)
        } else {
            return
        }
        event.accepted = true
    }

    function openDayList() {
        if ((root.byDate[root.focusedDate] || []).length === 0)
            return
        dayList.visible = true
        dayListView.currentIndex = 0
        dayListView.forceActiveFocus()
    }
    function closeDayList() {
        dayList.visible = false
        root.forceActiveFocus()
    }

    function selectAll() {}
    function focusPath(path) {
        const row = root.rows.find(r => r.path === path)
        if (row && root.dateOf(row) !== "")
            root.goTo(root.dateOf(row))
    }

    Accessible.role: Accessible.Pane
    Accessible.name: qsTr("Calendar by %1, %2").arg(root.sourceLabel)
        .arg(Qt.locale().standaloneMonthName(root.month) + " " + root.year)

    // ── Header ────────────────────────────────────────────────────────────
    Row {
        id: header
        visible: root.stateText === ""
        x: 12
        y: 8
        height: visible ? 36 : 0
        spacing: 8
        Button {
            objectName: "calendarPrev"
            text: "‹"
            Accessible.name: qsTr("Previous month")
            onClicked: root.goTo(root.addMonths(root.focusedDate, -1))
        }
        Text {
            objectName: "calendarTitle"
            width: 180
            anchors.verticalCenter: parent.verticalCenter
            horizontalAlignment: Text.AlignHCenter
            text: Qt.locale().standaloneMonthName(root.month) + " " + root.year
            color: Theme.text
            font.pointSize: Theme.fontLarge
            font.weight: Font.DemiBold
        }
        Button {
            objectName: "calendarNext"
            text: "›"
            Accessible.name: qsTr("Next month")
            onClicked: root.goTo(root.addMonths(root.focusedDate, 1))
        }
        Button {
            text: qsTr("Today")
            Accessible.name: qsTr("Go to today")
            onClicked: root.goTo(root.today)
        }
        ComboBox {
            objectName: "calendarSource"
            width: 200
            model: {
                const out = []
                for (let i = 0; i < root.dateDefs.length; ++i)
                    out.push(root.dateDefs[i].label || root.dateDefs[i].key)
                out.push(qsTr("Modified (read-only)"))
                return out
            }
            currentIndex: root.usingModified ? root.dateDefs.length
                : Math.max(0, root.dateDefs.indexOf(root.dateDef))
            onActivated: (index) => root.sourceKey = index >= root.dateDefs.length ? "mtime" : root.dateDefs[index].key
            Accessible.name: qsTr("Date property")
        }
    }

    // ── States ────────────────────────────────────────────────────────────
    Column {
        anchors.centerIn: parent
        width: Math.min(parent.width - 48, 420)
        spacing: 12
        visible: root.stateText !== ""
        Text {
            objectName: "calendarStateText"
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            color: root.stateText.indexOf("[!]") === 0 ? Theme.error : Theme.subtext
            font.pointSize: Theme.fontNormal
            text: root.stateText
        }
        Row {
            anchors.horizontalCenter: parent.horizontalCenter
            spacing: 8
            visible: root.definitionsLoaded && root.dateDefs.length === 0 && !!root.queryModel && !root.queryModel.error
            Button {
                objectName: "calendarCreateDate"
                text: qsTr("Create a Date property")
                enabled: root.readOnlyReason === "" && !!root.service && root.service.ready === true
                Accessible.name: text
                onClicked: root.createPropertyRequested("due", "date")
            }
            Button {
                objectName: "calendarUseModified"
                text: qsTr("Show by modified date")
                Accessible.name: text
                onClicked: root.sourceKey = "mtime"
            }
        }
    }

    // ── Grid ──────────────────────────────────────────────────────────────
    Row {
        id: weekdayRow
        visible: root.stateText === ""
        anchors.top: header.bottom
        anchors.topMargin: 6
        x: grid.x
        Repeater {
            model: 7
            delegate: Text {
                required property int index
                readonly property int dow: (root.firstDayOfWeek + index) % 7
                width: grid.cellWidth
                horizontalAlignment: Text.AlignHCenter
                text: Qt.locale().dayName(dow, Locale.ShortFormat)
                color: Theme.subtext
                // Weekends differ in shape, not only colour: italic heading.
                font.italic: root.isWeekend(dow)
                font.pointSize: Theme.fontSmall
            }
        }
    }

    Grid {
        id: grid
        objectName: "calendarGrid"
        visible: root.stateText === ""
        readonly property real cellWidth: Math.floor((root.width - 24) / 7)
        readonly property real cellHeight: Math.max(56, Math.floor((root.height - header.height - weekdayRow.height - statusLine.height - 40) / 6))
        x: 12
        anchors.top: weekdayRow.bottom
        anchors.topMargin: 4
        columns: 7

        Repeater {
            model: root.cells
            delegate: Rectangle {
                id: cell
                required property var modelData
                required property int index
                readonly property bool isToday: modelData.date === root.today
                readonly property bool isFocused: modelData.date === root.focusedDate
                readonly property bool weekend: root.isWeekend(modelData.dow)
                readonly property var entries: root.byDate[modelData.date] || []
                objectName: "calendarDay:" + modelData.date
                width: grid.cellWidth
                height: grid.cellHeight
                color: weekend ? Theme.calendarWeekend : Theme.base
                border.width: 1
                border.color: dropArea.containsDrag && root.editable
                    ? Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.35) : Theme.overlay
                Accessible.role: Accessible.Cell
                Accessible.name: Qt.locale().toString(root.parse(modelData.date), "dddd d MMMM yyyy")
                    + (isToday ? qsTr(", today") : "") + (weekend ? qsTr(", weekend") : "")
                    + (entries.length ? qsTr(", %1 files").arg(entries.length) : qsTr(", no files"))
                Accessible.selected: isFocused

                // Weekend cue beyond colour: a bar on the left edge.
                Rectangle {
                    objectName: "weekendMark"
                    visible: cell.weekend
                    width: 3
                    height: parent.height - 2
                    y: 1
                    x: 1
                    color: Theme.overlay
                }
                // Focus ring, drawn inside the today ring.
                Rectangle {
                    anchors.fill: parent
                    anchors.margins: cell.isToday ? 3 : 1
                    visible: cell.isFocused && root.activeFocus
                    color: "transparent"
                    border.width: 2
                    border.color: Theme.focusRing
                }
                // Today: ring (shape) + bold number + the word "Today" (text).
                Rectangle {
                    id: dayBadge
                    objectName: "dayBadge"
                    x: 6
                    y: 4
                    width: Math.max(22, dayNumber.implicitWidth + 8)
                    height: 22
                    radius: 11
                    color: "transparent"
                    border.width: cell.isToday ? 2 : 0
                    border.color: Theme.calendarToday
                    Text {
                        id: dayNumber
                        anchors.centerIn: parent
                        text: cell.modelData.day
                        color: !cell.modelData.inMonth ? Theme.muted : cell.isToday ? Theme.calendarToday : Theme.subtext
                        font.pointSize: Theme.fontSmall
                        font.bold: cell.isToday
                    }
                }
                Text {
                    objectName: "todayLabel"
                    visible: cell.isToday
                    anchors.left: dayBadge.right
                    anchors.leftMargin: 4
                    anchors.verticalCenter: dayBadge.verticalCenter
                    text: qsTr("Today")
                    color: Theme.calendarToday
                    font.pointSize: Theme.fontSmall
                    font.bold: true
                }

                Column {
                    anchors.top: dayBadge.bottom
                    anchors.topMargin: 2
                    x: 6
                    width: parent.width - 12
                    spacing: 1
                    Repeater {
                        model: cell.entries.slice(0, 3)
                        delegate: Text {
                            id: entry
                            required property var modelData
                            objectName: "calendarEntry:" + modelData.path
                            width: parent.width
                            text: modelData.name
                            color: cell.modelData.inMonth ? Theme.text : Theme.muted
                            font.pointSize: Theme.fontSmall
                            elide: Text.ElideMiddle
                            DragHandler {
                                target: null
                                enabled: root.editable
                                onActiveChanged: active ? root.beginDrag([entry.modelData.path], entry.modelData.name) : root.endDrag()
                                onCentroidChanged: if (active) root.moveDrag(centroid.scenePosition)
                            }
                            HoverHandler {
                                id: entryHover
                                cursorShape: root.editable ? Qt.OpenHandCursor : Qt.ForbiddenCursor
                            }
                            ToolTip.visible: !root.editable && entryHover.hovered && root.refusal() !== ""
                            ToolTip.text: root.refusal()
                            TapHandler {
                                onTapped: { root.forceActiveFocus(); root.focusedDate = cell.modelData.date }
                                onDoubleTapped: root.fileActivated(entry.modelData.path, !!entry.modelData.isDir)
                            }
                        }
                    }
                    Text {
                        objectName: "calendarMore"
                        visible: cell.entries.length > 3
                        text: qsTr("+%1 more").arg(cell.entries.length - 3)
                        color: Theme.subtext
                        font.pointSize: Theme.fontSmall
                    }
                }

                TapHandler {
                    onTapped: { root.forceActiveFocus(); root.goTo(cell.modelData.date) }
                    onDoubleTapped: { root.goTo(cell.modelData.date); root.openDayList() }
                }
                DropArea {
                    id: dropArea
                    anchors.fill: parent
                    keys: ["hyprfm-knowledge-cards"]
                    onEntered: (drag) => {
                        drag.accepted = root.editable
                        if (!root.editable)
                            root.status = "[!] " + root.refusal()
                    }
                    onDropped: (drop) => { drop.accepted = root.dropOnDay(root.dragPaths, cell.modelData.date) > 0 }
                }
            }
        }
    }

    // ── Day list (Return on a day) ────────────────────────────────────────
    Rectangle {
        id: dayList
        objectName: "calendarDayList"
        visible: false
        z: 50
        anchors.centerIn: parent
        width: Math.min(parent.width - 48, 360)
        height: Math.min(parent.height - 48, dayListView.contentHeight + 52)
        radius: Theme.radiusMedium
        color: Theme.surface
        border.width: 1
        border.color: Theme.overlay
        Accessible.role: Accessible.Dialog
        Accessible.name: qsTr("Files on %1").arg(root.focusedDate)
        Text {
            id: dayListTitle
            x: 12
            y: 10
            text: Qt.locale().toString(root.parse(root.focusedDate) || new Date(), "dddd d MMMM yyyy")
            color: Theme.text
            font.pointSize: Theme.fontNormal
            font.weight: Font.DemiBold
        }
        ListView {
            id: dayListView
            anchors.top: dayListTitle.bottom
            anchors.topMargin: 8
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.margins: 8
            clip: true
            model: dayList.visible ? (root.byDate[root.focusedDate] || []) : []
            delegate: Rectangle {
                id: dayRow
                required property var modelData
                required property int index
                width: dayListView.width
                height: 28
                radius: Theme.radiusSmall
                color: ListView.isCurrentItem ? Theme.selection : "transparent"
                border.width: ListView.isCurrentItem && dayListView.activeFocus ? 2 : 0
                border.color: Theme.focusRing
                Accessible.role: Accessible.ListItem
                Accessible.name: modelData.name
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    x: 8
                    width: parent.width - 16
                    text: dayRow.modelData.name
                    color: Theme.text
                    font.pointSize: Theme.fontNormal
                    elide: Text.ElideMiddle
                }
            }
            Keys.onPressed: (event) => {
                const list = root.byDate[root.focusedDate] || []
                const current = list[dayListView.currentIndex]
                if (event.key === Qt.Key_Escape) root.closeDayList()
                else if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter) && current) root.fileActivated(current.path, root.isDirOf(current.path))
                else if (event.key === Qt.Key_Space && current) root.previewRequested(current.path, list.map(r => r.path))
                else return
                event.accepted = true
            }
        }
    }

    // ── Drag proxy ────────────────────────────────────────────────────────
    property bool dragging: false
    property var dragPaths: []
    function beginDrag(paths, label) {
        root.dragPaths = paths
        dragProxy.label = label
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
        width: 160
        height: 28
        z: 100
        radius: Theme.radiusSmall
        color: Theme.surface
        border.width: 1
        border.color: Theme.accent
        Drag.active: root.dragging
        Drag.keys: ["hyprfm-knowledge-cards"]
        Drag.hotSpot.x: width / 2
        Drag.hotSpot.y: height / 2
        Accessible.ignored: true
        Text {
            anchors.centerIn: parent
            width: parent.width - 12
            text: dragProxy.label
            color: Theme.text
            font.pointSize: Theme.fontSmall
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
        objectName: "calendarCoverage"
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
        objectName: "calendarStatus"
        anchors.left: coverage.visible ? coverage.right : parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: 8
        // Fixed line height: binding to implicitHeight here loops through elide.
        height: text !== "" ? Math.ceil(fontInfo.height) : 0
        text: root.status !== "" ? root.status
            : root.usingModified && root.stateText === "" ? qsTr("Modified dates are read-only here") : ""
        color: root.status.indexOf("[!]") === 0 ? Theme.error : Theme.muted
        font.pointSize: Theme.fontSmall
        horizontalAlignment: Text.AlignRight
        elide: Text.ElideRight
        Accessible.role: Accessible.StaticText
        Accessible.name: text
    }
}
