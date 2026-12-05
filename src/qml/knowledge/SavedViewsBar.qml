import QtQuick
import QtQuick.Layouts
import QtQuick.Window
import HyprFM
import Quill as Q

Rectangle {
    id: root
    objectName: "savedViewsBar"
    Accessible.role: Accessible.ToolBar
    Accessible.name: qsTr("Saved views")

    property var viewsModel: null
    property var queryModel: null
    property var service: null
    property string currentPath: ""
    property var currentQuery: ({})
    property string currentViewType: "list"
    property var currentPresentation: ({})
    property string pendingName: ""
    property string saveError: ""
    property int pendingWriteId: 0
    property int pendingDeleteId: 0
    property string pendingDeleteViewId: ""
    property bool pendingDeleteWasActive: false
    property int deleteRow: -1
    property string pendingNewViewId: ""
    property var pendingSnapshot: ({})
    property bool namingView: false
    property string scopeChoice: "folder"
    property var savedSnapshot: ({})

    signal viewActivated(var view)
    // A folder-scoped view no longer applies: the window must return to the
    // normal file view so a stale knowledge list cannot cover the files.
    signal viewCleared()
    signal validationRequested()

    readonly property bool available: {
        for (let row = 0; viewsModel && row < viewsModel.count; ++row)
            if (scoped(viewsModel.view(row))) return true
        return false
    }
    visible: available || namingView || deleteDialog.visible || saveError !== ""
    implicitHeight: available || namingView || deleteDialog.visible || saveError !== ""
        ? Theme.compactControlSize + 12 : 0
    color: Theme.mantle

    onCurrentPathChanged: {
        if (!viewsModel || !viewsModel.activeViewId || savedSnapshot.scope !== "folder")
            return
        const savedPath = root.pathKey(savedSnapshot.presentation.scopePath || "")
        const currentPath = root.pathKey(root.currentPath)
        if (!savedPath || savedPath !== currentPath) {
            viewsModel.activeViewId = ""
            viewsModel.modified = false
            root.currentQuery = {}
            root.currentPresentation = ({})
            root.savedSnapshot = ({})
            if (queryModel) {
                queryModel.viewType = "list"
                queryModel.query = ({})
                queryModel.refresh()
            }
            root.viewCleared()
            return
        }
        if (queryModel) {
            queryModel.query = queryForCurrentScope()
            queryModel.refresh()
        }
    }

    function scoped(row) {
        return row.scope === "all"
            || (row.scope === "folder" && row.presentation
                && root.pathKey(row.presentation.scopePath || "") === root.pathKey(root.currentPath))
    }

    function pathKey(path) {
        const value = String(path || "")
        if (!value)
            return ""
        return root.service && typeof root.service.pathKeyFor === "function"
            ? root.service.pathKeyFor(value) || value : value.replace(/\/+$/, "")
    }

    function hasQueryClauses(query) {
        if (!query || typeof query !== "object")
            return false
        if (query.field)
            return true
        if (root.isList(query.all))
            return query.all.length > 0
        if (root.isList(query.any))
            return query.any.length > 0
        return Object.keys(query).some((key) => key !== "version")
    }

    function isList(value) {
        return value !== null && value !== undefined && typeof value !== "string"
            && typeof value.length === "number"
    }

    function stripStoredScope(query, scopePath) {
        if (!query || !root.isList(query.all) || !scopePath)
            return query || ({})
        const expected = root.pathKey(scopePath) + "/"
        const remaining = []
        for (let i = 0; i < query.all.length; ++i) {
            const node = query.all[i]
            if (!node || node.field !== "path" || node.op !== "prefix")
                remaining.push(node)
            else {
                const value = String(node.value || "")
                if (root.pathKey(value.replace(/\/+$/, "")) + "/" !== expected)
                    remaining.push(node)
            }
        }
        if (remaining.length === query.all.length)
            return query
        return remaining.length ? Object.assign({}, query, { all: remaining }) : ({})
    }

    function activateView(row) {
        if (!viewsModel || row < 0 || row >= viewsModel.count)
            return
        const fullView = viewsModel.view(row)
        viewsModel.activeViewId = fullView.view_id || ""
        viewsModel.modified = false
        root.currentQuery = stripStoredScope(fullView.query || {},
            (fullView.presentation || {}).scopePath || "")
        root.currentPresentation = fullView.presentation || {}
        root.scopeChoice = fullView.scope || root.currentPresentation.scope || "all"
        root.savedSnapshot = {
            query: root.currentQuery,
            view_type: fullView.view_type || "list",
            presentation: fullView.presentation || {},
            scope: fullView.scope || (fullView.presentation || {}).scope || "all"
        }
        root.viewActivated(fullView)
        if (root.queryModel) {
            root.queryModel.viewType = fullView.view_type || "list"
            root.queryModel.query = root.queryForCurrentScope()
            root.queryModel.refresh()
        }
    }

    function currentSnapshot() {
        const modelViewType = root.queryModel ? root.queryModel.viewType : root.currentViewType
        const supportedTypes = ["list", "board", "calendar", "gallery"]
        const viewType = supportedTypes.indexOf(modelViewType) >= 0 ? modelViewType : "list"
        return {
            query: root.currentQuery || {},
            view_type: viewType,
            presentation: root.currentPresentation || {},
            scope: root.scopeChoice,
            sort_order: 0
        }
    }

    function saveActive() {
        if (!viewsModel || !viewsModel.activeViewId)
            return
        const row = viewsModel.rowForId(viewsModel.activeViewId)
        if (row < 0)
            return
        // Start from the complete stored record so its serialized presentation
        // and any future fields survive the update.
        const fullView = viewsModel.view(row)
        const snapshot = currentSnapshot()
        fullView.query = snapshot.query
        fullView.view_type = snapshot.view_type
        fullView.presentation = Object.assign({}, fullView.presentation || {}, snapshot.presentation,
            { scope: snapshot.scope, scopePath: root.pathKey(root.currentPath) })
        const requestId = viewsModel.saveView(fullView)
        if (requestId <= 0)
            return
        root.pendingWriteId = requestId
        root.pendingNewViewId = ""
        root.pendingSnapshot = {
            query: snapshot.query,
            view_type: snapshot.view_type,
            presentation: fullView.presentation,
            scope: snapshot.scope
        }
    }

    function saveAsNew() {
        const name = pendingName.trim()
        if (!name || !viewsModel)
            return
        const snapshot = currentSnapshot()
        snapshot.name = name
        snapshot.view_id = newViewId()
        snapshot.presentation = Object.assign({}, snapshot.presentation,
            { scope: snapshot.scope, scopePath: root.pathKey(root.currentPath) })
        const requestId = viewsModel.saveView(snapshot)
        if (requestId <= 0)
            return
        root.pendingWriteId = requestId
        root.pendingNewViewId = snapshot.view_id
        root.pendingSnapshot = {
            query: snapshot.query,
            view_type: snapshot.view_type,
            presentation: snapshot.presentation,
            scope: snapshot.scope
        }
        namingView = false
        pendingName = ""
    }

    function openSaveAs() {
        root.namingView = true
        saveDialog.open()
    }

    function newViewId() {
        // Qt's QML global has no createUuid() method; use a v4-shaped random id.
        return "xxxxxxxx-xxxx-4xxx-yxxx-xxxxxxxxxxxx".replace(/[xy]/g, function(token) {
            const random = Math.floor(Math.random() * 16)
            return (token === "x" ? random : (random & 3) | 8).toString(16)
        })
    }

    function revertActive() {
        if (!root.savedSnapshot || !root.savedSnapshot.query)
            return
        root.currentQuery = root.savedSnapshot.query
        root.currentPresentation = root.savedSnapshot.presentation
        root.scopeChoice = root.savedSnapshot.scope || "all"
        if (root.queryModel) {
            root.queryModel.viewType = root.savedSnapshot.view_type
            root.queryModel.query = root.queryForCurrentScope()
            root.queryModel.refresh()
        }
        if (root.viewsModel)
            root.viewsModel.modified = false
    }

    function queryForCurrentScope() {
        const query = root.currentQuery || {}
        if (root.scopeChoice !== "folder" || !root.currentPath)
            return query
        const folder = root.pathKey(root.currentPath)
        const prefix = folder.endsWith("/") ? folder : folder + "/"
        const clauses = [{ field: "path", op: "prefix", value: prefix }]
        if (root.hasQueryClauses(query))
            clauses.push(query)
        return { version: 1, all: clauses }
    }

    function removeAt(row) {
        if (!viewsModel || row < 0 || row >= viewsModel.count)
            return
        deleteRow = row
        deleteDialog.open()
    }

    function confirmDelete() {
        if (!viewsModel || deleteRow < 0 || deleteRow >= viewsModel.count)
            return
        const fullView = viewsModel.view(deleteRow)
        pendingDeleteWasActive = viewsModel.activeViewId === fullView.view_id
        pendingDeleteId = viewsModel.removeView(fullView.view_id)
        if (pendingDeleteId > 0)
            pendingDeleteViewId = fullView.view_id
        deleteRow = -1
    }

    function move(row, delta) {
        if (!viewsModel || row < 0 || row >= viewsModel.count)
            return
        const target = row + delta
        if (target < 0 || target >= viewsModel.count)
            return
        const source = viewsModel.view(row)
        const destination = viewsModel.view(target)
        const sourceOrder = Number(source.sort_order || row)
        source.sort_order = Number(destination.sort_order || target)
        destination.sort_order = sourceOrder
        // Both saves use complete records, retaining presentation_json fields.
        root.saveNonActive(source)
        root.saveNonActive(destination)
        viewsModel.reload()
    }

    function saveNonActive(view) {
        if (viewsModel)
            viewsModel.saveView(view, false)
    }

    Connections {
        target: root.service
        function onOperationFinished(requestId, ok, error) {
            if (requestId === root.pendingDeleteId) {
                if (!ok) {
                    root.saveError = error || qsTr("The saved view could not be deleted.")
                } else if (root.pendingDeleteWasActive) {
                    if (root.queryModel) {
                        root.queryModel.query = ({})
                        root.queryModel.viewType = "list"
                        root.queryModel.refresh()
                    }
                }
                root.pendingDeleteId = 0
                root.pendingDeleteViewId = ""
                root.pendingDeleteWasActive = false
                return
            }
            if (requestId !== root.pendingWriteId)
                return
            if (ok) {
                root.savedSnapshot = root.pendingSnapshot
                if (root.pendingNewViewId && root.viewsModel)
                    root.viewsModel.activeViewId = root.pendingNewViewId
                if (root.viewsModel)
                    root.viewsModel.modified = false
                root.saveError = ""
            } else {
                if (root.viewsModel)
                    root.viewsModel.modified = true
                root.saveError = error || qsTr("The saved view could not be saved.")
            }
            root.pendingWriteId = 0
            root.pendingNewViewId = ""
            root.pendingSnapshot = ({})
        }
        function onDatabaseReadyChanged() {
            if (root.service && root.service.ready && root.viewsModel)
                root.viewsModel.reload()
        }
    }
    Connections {
        target: root.queryModel
        ignoreUnknownSignals: true
        function onRowInvalidated() {
            if (root.queryModel)
                root.queryModel.refresh()
        }
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 8
        anchors.rightMargin: 8
        spacing: 6

        Repeater {
            model: root.viewsModel
            delegate: Item {
                id: chip
                required property int index
                required property string viewId
                required property string name
                required property string scope
                required property var presentation
                readonly property bool applies: root.scoped({ scope: scope, presentation: presentation })
                readonly property bool selected: root.viewsModel
                    && root.viewsModel.activeViewId === viewId
                Layout.preferredWidth: applies ? chipButton.implicitWidth : 0
                Layout.preferredHeight: applies ? Theme.compactControlSize : 0
                visible: applies
                Accessible.role: Accessible.Button
                Accessible.name: name + (selected ? qsTr(", active view") : "")
                activeFocusOnTab: applies
                objectName: "savedViewChip_" + viewId

                Rectangle {
                    id: chipButton
                    anchors.fill: parent
                    implicitWidth: chipLabel.implicitWidth + (root.viewsModel.modified && chip.selected ? 34 : 20)
                    radius: Theme.radiusSmall
                    color: chip.selected ? Theme.surface : "transparent"
                    border.width: chip.activeFocus ? 2 : 0
                    border.color: Theme.focusRing

                    Text {
                        id: chipLabel
                        anchors.centerIn: parent
                        text: chip.name
                        color: chip.selected ? Theme.text : Theme.subtext
                        font.pointSize: Theme.fontSmall
                        font.weight: chip.selected ? Font.Bold : Font.Normal
                        elide: Text.ElideRight
                    }
                    Rectangle {
                        visible: chip.selected && root.viewsModel.modified
                        width: 7; height: 7; radius: 4
                        color: Theme.accent
                        anchors.left: chipLabel.right
                        anchors.leftMargin: 5
                        anchors.verticalCenter: chipLabel.verticalCenter
                    }
                    Rectangle {
                        visible: chip.selected
                        height: 2
                        color: Theme.accent
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                    }
                    TapHandler {
                        onTapped: {
                            chip.forceActiveFocus()
                            root.activateView(chip.index)
                        }
                    }
                }
                Keys.priority: Keys.BeforeItem
                Keys.onShortcutOverride: (event) => {
                    const alt = (event.modifiers & Qt.AltModifier) !== 0
                    if (event.key === Qt.Key_Delete || event.key === Qt.Key_F2
                            || event.key === Qt.Key_Space
                            || alt && (event.key === Qt.Key_Left || event.key === Qt.Key_Right))
                        event.accepted = true
                }
                Keys.onReturnPressed: root.activateView(index)
                Keys.onSpacePressed: root.activateView(index)
                Keys.onDeletePressed: root.removeAt(index)
                Keys.onPressed: (event) => {
                    if (event.key === Qt.Key_F2) {
                        renameDialog.openFor(index)
                        event.accepted = true
                    } else if (event.modifiers & Qt.AltModifier && event.key === Qt.Key_Left) {
                        root.move(index, -1)
                        event.accepted = true
                    } else if (event.modifiers & Qt.AltModifier && event.key === Qt.Key_Right) {
                        root.move(index, 1)
                        event.accepted = true
                    }
                }
            }
        }

        Rectangle { Layout.fillHeight: true; Layout.preferredWidth: 1; color: Theme.overlay; visible: root.available }
        Q.Dropdown {
            id: scopePicker
            objectName: "savedViewScope"
            Layout.preferredWidth: 105
            Layout.preferredHeight: Theme.compactControlSize
            model: [qsTr("This folder"), qsTr("Everywhere")]
            currentIndex: root.scopeChoice === "all" ? 1 : 0
            onSelected: (scopeIndex) => {
                root.scopeChoice = scopeIndex === 1 ? "all" : "folder"
                if (root.viewsModel && root.viewsModel.activeViewId) {
                    root.viewsModel.modified = true
                    if (root.queryModel) {
                        root.queryModel.query = root.queryForCurrentScope()
                        root.queryModel.refresh()
                    }
                }
            }
        }
        Item { Layout.fillWidth: true }
        Text {
            visible: root.viewsModel && root.viewsModel.modified && root.viewsModel.activeViewId !== ""
            text: qsTr("● Modified")
            color: Theme.accent
            font.pointSize: Theme.fontSmall
            Accessible.name: qsTr("Modified saved view")
        }
        Text {
            visible: root.saveError !== ""
            text: root.saveError
            color: Theme.warning
            font.pointSize: Theme.fontSmall
            elide: Text.ElideRight
            Accessible.role: Accessible.AlertMessage
        }
        Q.Button {
            visible: root.viewsModel && root.viewsModel.modified && root.viewsModel.activeViewId !== ""
            text: qsTr("Save")
            variant: "primary"
            onClicked: root.saveActive()
        }
        Q.Button {
            objectName: "saveViewAsButton"
            text: qsTr("Save as…")
            variant: "secondary"
            onClicked: root.openSaveAs()
        }
        Q.Button {
            text: qsTr("Revert")
            variant: "ghost"
            visible: root.viewsModel && root.viewsModel.modified
            onClicked: root.revertActive()
        }
        Q.Button {
            objectName: "editViewFiltersButton"
            text: qsTr("Filters")
            variant: "secondary"
            onClicked: queryEditor.open()
        }
        Q.Button {
            objectName: "saveViewShortcutButton"
            text: qsTr("Save view")
            variant: "ghost"
            Accessible.name: qsTr("Save current view")
            onClicked: root.openSaveAs()
        }
    }

    Q.Dialog {
        id: queryEditor
        objectName: "knowledgeQueryDialog"
        parent: root.Window.window ? root.Window.window.contentItem : root
        anchors.fill: parent
        z: 10000
        title: qsTr("Edit view filters")
        dialogWidth: Math.min(640, Math.max(360,
            root.Window.window ? root.Window.window.width - 48 : root.width))
        ColumnLayout {
            Layout.fillWidth: true
            KnowledgeQueryEditor {
                id: editor
                objectName: "knowledgeQueryEditor"
                Layout.fillWidth: true
                service: root.service
                query: root.currentQuery
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                Q.Button { text: qsTr("Cancel"); variant: "ghost"; onClicked: queryEditor.reject() }
                Q.Button {
                    text: qsTr("Apply filters")
                    variant: "primary"
                    onClicked: {
                        if (!editor.validate()) {
                            root.validationRequested()
                            return
                        }
                        root.currentQuery = editor.buildQuery()
                        if (root.queryModel) {
                            root.queryModel.query = root.queryForCurrentScope()
                            root.queryModel.refresh()
                        }
                        if (root.viewsModel)
                            root.viewsModel.modified = true
                        queryEditor.accept()
                    }
                }
            }
        }
    }

    Q.Dialog {
        id: saveDialog
        objectName: "saveViewDialog"
        parent: root.Window.window ? root.Window.window.contentItem : root
        anchors.fill: parent
        z: 10001
        title: qsTr("Save view")
        dialogWidth: Math.min(440, Math.max(320,
            root.Window.window ? root.Window.window.width - 48 : root.width))
        onOpened: viewName.inputItem.forceActiveFocus()
        onAccepted: root.saveAsNew()
        onRejected: root.namingView = false
        ColumnLayout {
            Layout.fillWidth: true
            Q.TextField {
                id: viewName
                objectName: "savedViewName"
                text: root.pendingName
                placeholder: qsTr("View name")
                Accessible.name: qsTr("Saved view name")
                onTextEdited: (value) => root.pendingName = value
                onSubmitted: saveDialog.accept()
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                Q.Button { text: qsTr("Cancel"); variant: "ghost"; onClicked: saveDialog.reject() }
                Q.Button {
                    text: qsTr("Save")
                    variant: "primary"
                    enabled: root.pendingName.trim() !== ""
                    onClicked: saveDialog.accept()
                }
            }
        }
    }

    Q.Dialog {
        id: renameDialog
        objectName: "renameViewDialog"
        parent: root.Window.window ? root.Window.window.contentItem : root
        anchors.fill: parent
        z: 10002
        property int row: -1
        function openFor(index) {
            row = index
            renameName.text = root.viewsModel.view(index).name || ""
            open()
        }
        title: qsTr("Rename view")
        onAccepted: {
            if (row < 0 || !root.viewsModel) return
            const fullView = root.viewsModel.view(row)
            fullView.name = renameName.text.trim()
            if (fullView.name) root.saveNonActive(fullView)
        }
        ColumnLayout {
            Layout.fillWidth: true
            Q.TextField {
                id: renameName
                objectName: "renameViewName"
                placeholder: qsTr("New view name")
                Accessible.name: qsTr("New view name")
                onSubmitted: renameDialog.accept()
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                Q.Button { text: qsTr("Cancel"); variant: "ghost"; onClicked: renameDialog.reject() }
                Q.Button { text: qsTr("Rename"); variant: "primary"; onClicked: renameDialog.accept() }
            }
        }
    }

    Q.Dialog {
        id: deleteDialog
        objectName: "confirmDeleteSavedViewDialog"
        parent: root.Window.window ? root.Window.window.contentItem : root
        anchors.fill: parent
        z: 10003
        title: qsTr("Delete saved view?")
        closeOnOverlayPress: false
        ColumnLayout {
            Layout.fillWidth: true
            Text {
                Layout.fillWidth: true
                text: root.deleteRow >= 0 && root.viewsModel
                    ? qsTr("Delete ‘%1’? This cannot be undone.").arg(root.viewsModel.view(root.deleteRow).name)
                    : qsTr("Delete this saved view? This cannot be undone.")
                color: Q.Theme.textPrimary
                wrapMode: Text.Wrap
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                Q.Button { text: qsTr("Cancel"); variant: "ghost"; onClicked: deleteDialog.reject() }
                Q.Button {
                    objectName: "confirmDeleteSavedView"
                    text: qsTr("Delete")
                    variant: "danger"
                    onClicked: deleteDialog.accept()
                }
            }
        }
        onAccepted: root.confirmDelete()
    }

    Shortcut {
        sequence: config.shortcutMap["save_view"] || "Ctrl+Shift+S"
        onActivated: {
        if (root.viewsModel && root.viewsModel.activeViewId)
                root.saveActive()
            else
                root.openSaveAs()
        }
    }
}
