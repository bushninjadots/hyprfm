import QtQuick
import HyprFM
import "../knowledge" as Knowledge

Item {
    id: root

    // "grid" | "detailed" | "miller"
    property string viewMode: "grid"
    property var fileModel: null
    property string currentPath: ""
    // Why the folder could not be listed; shown instead of an empty view (#74).
    property string loadError: ""
    // How much wider this view will be once a running pane animation ends
    // (negative when it is shrinking). The grid is laid out at that width
    // and clipped by the pane, so its columns do not reflow every frame.
    property real settledWidthOffset: 0

    signal fileActivated(string filePath, bool isDirectory)
    signal contextMenuRequested(string filePath, bool isDirectory, point position)
    signal selectionChanged()
    signal interactionStarted()
    signal transferRequested(var paths, string destinationPath, bool moveOperation)
    signal sortRequested(string column, bool ascending)

    // Each view is built the first time it is shown and kept after that, so
    // switching back is instant. Building all three at startup cost the time
    // of two views nobody was looking at. Null until built.
    readonly property var gridViewItem: gridLoader.item
    readonly property var detailedViewItem: detailedLoader.item
    readonly property var millerViewItem: millerLoader.item

    // ── Knowledge views (board / calendar / gallery / list) ────────────────
    // Shown in place of the file views while the shared knowledgeQuery model
    // asks for one of them (Ctrl+4/5/6 or a saved view). The file views keep
    // their state underneath and come back when viewType returns to "list".
    readonly property var knowledgeQueryModel: typeof knowledgeQuery !== "undefined" ? knowledgeQuery : null
    // The window's knowledge view is on (a list-type saved view, R30). The
    // query's default viewType is "list" too, so "list" alone never covers
    // the file views; it takes this flag as well.
    property bool knowledgeListActive: false
    property string knowledgeViewType: !knowledgeQueryModel ? ""
        : ["board", "calendar", "gallery"].indexOf(knowledgeQueryModel.viewType) >= 0
        ? knowledgeQueryModel.viewType
        : root.knowledgeListActive && knowledgeQueryModel.viewType === "list" ? "list" : ""
    readonly property bool knowledgeActive: knowledgeViewType !== ""
    readonly property var knowledgeViewItem: knowledgeLoader.item
    // Writes are refused here, with this reason (remote, trash, file picker).
    readonly property string knowledgeReadOnlyReason: root.readOnlyReasonFor(String(root.currentPath))
    // fileOps classifies trash and remote (file:// stays local); archives are
    // checked by scheme and by any archive file on the way up the path.
    function readOnlyReasonFor(p) {
        if (p === "")
            return ""
        if (typeof picker !== "undefined" && picker)
            return qsTr("knowledge can't be edited from the file picker")
        if (/^archive:/i.test(p) || /\/gvfs\/archive:/.test(p) || root.insideArchive(p))
            return qsTr("knowledge isn't stored inside archives")
        if (typeof fileOps !== "undefined" && fileOps) {
            if (fileOps.isTrashPath(p))
                return qsTr("knowledge isn't stored for items in the trash")
            if (fileOps.isRemotePath(p))
                return qsTr("knowledge isn't stored for remote locations")
        }
        return ""
    }
    function insideArchive(p) {
        if (typeof fileOps === "undefined" || !fileOps || p.indexOf("://") >= 0)
            return false
        let path = p.replace(/\/+$/, "")
        while (path.lastIndexOf("/") > 0) {
            if (fileOps.isArchive(path))
                return true
            path = path.substring(0, path.lastIndexOf("/"))
        }
        return false
    }
    signal knowledgePreviewRequested(string path, var orderedPaths)
    signal knowledgePropertyRequested(string key, string valueType)

    // The window focuses "the active view" by view mode; while a knowledge
    // view covers the file views, hand that focus on to it.
    function redirectFocus(view) {
        if (view.activeFocus && root.knowledgeActive && root.knowledgeViewItem)
            root.knowledgeViewItem.forceActiveFocus()
    }

    function clamp(value, lo, hi) {
        return Math.max(lo, Math.min(hi, value))
    }

    // Zoom is persisted in sessionState. A view takes the saved value when it
    // is built and writes back what it actually accepted, since views clamp:
    // an out-of-range or negative value in session.json would otherwise be
    // shown corrected but never fixed on disk. Values of 0 mean "nothing
    // saved", so the view keeps its own default. After that the views follow
    // sessionState (the settings panel writes it directly) and feed it; this
    // cannot ping-pong, because assigning a value a view already holds emits
    // nothing and the clamp is idempotent. It also keeps both split panes at
    // the same zoom, which is what the single saved value always meant.
    function applyZoom() {
        const grid = root.gridViewItem
        const detailed = root.detailedViewItem
        const miller = root.millerViewItem
        if (grid && sessionState.gridColumns > 0)
            grid.columnCount = clamp(sessionState.gridColumns, grid.minColumns, grid.maxColumns)
        if (detailed && sessionState.rowHeightDetailed > 0)
            detailed.rowHeight = clamp(sessionState.rowHeightDetailed,
                                       detailed.minRowHeight, detailed.maxRowHeight)
        if (miller && sessionState.rowHeightMiller > 0)
            miller.rowHeight = clamp(sessionState.rowHeightMiller,
                                     miller.minRowHeight, miller.maxRowHeight)
    }

    Connections {
        target: sessionState
        function onGridColumnsChanged() { root.applyZoom() }
        function onRowHeightDetailedChanged() { root.applyZoom() }
        function onRowHeightMillerChanged() { root.applyZoom() }
    }

    function activeView() {
        if (knowledgeActive && knowledgeViewItem) return knowledgeViewItem
        if (viewMode === "grid") return gridViewItem
        if (viewMode === "miller") return millerViewItem
        return detailedViewItem
    }

    function selectAll() {
        const view = activeView()
        if (view)
            view.selectAll()
    }

    // Only a shown view has a model, and focusPath ignores a view without
    // one, so this only ever reaches the view on screen.
    function focusPath(path, reveal) {
        const view = activeView()
        if (view)
            view.focusPath(path, reveal)
    }

    Loader {
        id: gridLoader
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: Math.max(0, parent.width + root.settledWidthOffset)
        active: root.viewMode === "grid" || item !== null
        sourceComponent: Component {
            FileGridView {
                property bool zoomReady: false
                visible: root.viewMode === "grid" && !root.knowledgeActive
                onActiveFocusChanged: root.redirectFocus(this)
                model: visible ? root.fileModel : null
                currentPath: root.currentPath

                onFileActivated: (fp, isDir) => root.fileActivated(fp, isDir)
                onContextMenuRequested: (fp, isDir, pos) => root.contextMenuRequested(fp, isDir, pos)
                onSelectedIndicesChanged: root.selectionChanged()
                onInteractionStarted: root.interactionStarted()
                onTransferRequested: (paths, destinationPath, moveOperation) => root.transferRequested(paths, destinationPath, moveOperation)
                onColumnCountChanged: if (zoomReady) sessionState.gridColumns = columnCount

                Component.onCompleted: {
                    if (sessionState.gridColumns > 0)
                        columnCount = root.clamp(sessionState.gridColumns, minColumns, maxColumns)
                    sessionState.gridColumns = columnCount
                    zoomReady = true
                }
            }
        }
    }

    Loader {
        id: detailedLoader
        anchors.fill: parent
        active: root.viewMode === "detailed" || item !== null
        sourceComponent: Component {
            FileDetailedView {
                property bool zoomReady: false
                visible: root.viewMode === "detailed" && !root.knowledgeActive
                onActiveFocusChanged: root.redirectFocus(this)
                viewModel: visible ? root.fileModel : null
                currentPath: root.currentPath

                onFileActivated: (fp, isDir) => root.fileActivated(fp, isDir)
                onContextMenuRequested: (fp, isDir, pos) => root.contextMenuRequested(fp, isDir, pos)
                onSortRequested: (col, asc) => root.sortRequested(col, asc)
                onSelectedIndicesChanged: root.selectionChanged()
                onInteractionStarted: root.interactionStarted()
                onTransferRequested: (paths, destinationPath, moveOperation) => root.transferRequested(paths, destinationPath, moveOperation)
                onRowHeightChanged: if (zoomReady) sessionState.rowHeightDetailed = rowHeight

                Component.onCompleted: {
                    if (sessionState.rowHeightDetailed > 0)
                        rowHeight = root.clamp(sessionState.rowHeightDetailed, minRowHeight, maxRowHeight)
                    sessionState.rowHeightDetailed = rowHeight
                    zoomReady = true
                }
            }
        }
    }

    Loader {
        id: millerLoader
        anchors.fill: parent
        active: root.viewMode === "miller" || item !== null
        sourceComponent: Component {
            FileMillerView {
                property bool zoomReady: false
                visible: root.viewMode === "miller" && !root.knowledgeActive
                onActiveFocusChanged: root.redirectFocus(this)
                fileModel: visible ? root.fileModel : null
                currentPath: root.currentPath

                onFileActivated: (fp, isDir) => root.fileActivated(fp, isDir)
                onContextMenuRequested: (fp, isDir, pos) => root.contextMenuRequested(fp, isDir, pos)
                onSelectionChanged: root.selectionChanged()
                onInteractionStarted: root.interactionStarted()
                onTransferRequested: (paths, destinationPath, moveOperation) => root.transferRequested(paths, destinationPath, moveOperation)
                onRowHeightChanged: if (zoomReady) sessionState.rowHeightMiller = rowHeight

                Component.onCompleted: {
                    if (sessionState.rowHeightMiller > 0)
                        rowHeight = root.clamp(sessionState.rowHeightMiller, minRowHeight, maxRowHeight)
                    sessionState.rowHeightMiller = rowHeight
                    zoomReady = true
                }
            }
        }
    }

    Text {
        objectName: "loadErrorText"
        anchors.centerIn: parent
        width: Math.min(parent.width - 48, 420)
        visible: root.loadError !== ""
        text: root.loadError
        color: Theme.subtext
        font.pointSize: Theme.fontNormal
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.Wrap
    }

    Loader {
        id: knowledgeLoader
        objectName: "knowledgeViewLoader"
        anchors.fill: parent
        active: root.knowledgeActive
        sourceComponent: root.knowledgeViewType === "board" ? boardComponent
            : root.knowledgeViewType === "calendar" ? calendarComponent
            : root.knowledgeViewType === "gallery" ? galleryComponent
            : root.knowledgeViewType === "list" ? listComponent : null
    }
    Component {
        id: boardComponent
        Knowledge.KnowledgeBoardView {
            queryModel: root.knowledgeQueryModel
            service: typeof knowledge !== "undefined" ? knowledge : null
            readOnlyReason: root.knowledgeReadOnlyReason
            groupByProperty: typeof config !== "undefined" && config ? config.boardGroupProperty : ""
            onFileActivated: (path, isDir) => root.fileActivated(path, isDir)
            onPreviewRequested: (path, ordered) => root.knowledgePreviewRequested(path, ordered)
            onCreatePropertyRequested: (key, type) => root.knowledgePropertyRequested(key, type)
            onActiveFocusChanged: if (activeFocus) root.interactionStarted()
        }
    }
    Component {
        id: calendarComponent
        Knowledge.KnowledgeCalendarView {
            queryModel: root.knowledgeQueryModel
            service: typeof knowledge !== "undefined" ? knowledge : null
            readOnlyReason: root.knowledgeReadOnlyReason
            defaultDateProperty: typeof config !== "undefined" && config ? config.calendarDateProperty : ""
            onFileActivated: (path, isDir) => root.fileActivated(path, isDir)
            onPreviewRequested: (path, ordered) => root.knowledgePreviewRequested(path, ordered)
            onCreatePropertyRequested: (key, type) => root.knowledgePropertyRequested(key, type)
            onActiveFocusChanged: if (activeFocus) root.interactionStarted()
        }
    }
    Component {
        id: galleryComponent
        Knowledge.KnowledgeGalleryView {
            queryModel: root.knowledgeQueryModel
            service: typeof knowledge !== "undefined" ? knowledge : null
            readOnlyReason: root.knowledgeReadOnlyReason
            onFileActivated: (path, isDir) => root.fileActivated(path, isDir)
            onPreviewRequested: (path, ordered) => root.knowledgePreviewRequested(path, ordered)
            onCreatePropertyRequested: (key, type) => root.knowledgePropertyRequested(key, type)
            onActiveFocusChanged: if (activeFocus) root.interactionStarted()
        }
    }
    Component {
        id: listComponent
        Knowledge.KnowledgeListView {
            queryModel: root.knowledgeQueryModel
            service: typeof knowledge !== "undefined" ? knowledge : null
            readOnlyReason: root.knowledgeReadOnlyReason
            onFileActivated: (path, isDir) => root.fileActivated(path, isDir)
            onPreviewRequested: (path, ordered) => root.knowledgePreviewRequested(path, ordered)
            onActiveFocusChanged: if (activeFocus) root.interactionStarted()
        }
    }
}
