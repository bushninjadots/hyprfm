import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import HyprFM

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
    property string pendingNewViewId: ""
    property var pendingSnapshot: ({})
    property bool namingView: false
    property string scopeChoice: "folder"
    property var savedSnapshot: ({})

    signal viewActivated(var view)
    signal validationRequested()

    readonly property bool available: {
        for (let row = 0; viewsModel && row < viewsModel.count; ++row)
            if (scoped(viewsModel.view(row))) return true
        return false
    }
    visible: available
    implicitHeight: visible ? Theme.compactControlSize + 12 : 0
    color: Theme.mantle

    onCurrentPathChanged: {
        if (viewsModel && viewsModel.activeViewId && savedSnapshot.scope === "folder" && queryModel) {
            queryModel.query = queryForCurrentScope()
            queryModel.refresh()
        }
    }

    function scoped(row) {
        return row.scope === "all"
            || (row.scope === "folder" && row.presentation
                && String(row.presentation.scopePath || "").replace(/\/$/, "")
                    === String(root.currentPath || "").replace(/\/$/, ""))
    }

    function activateView(row) {
        if (!viewsModel || row < 0 || row >= viewsModel.count)
            return
        const fullView = viewsModel.view(row)
        viewsModel.activeViewId = fullView.view_id || ""
        viewsModel.modified = false
        root.currentQuery = fullView.query || {}
        root.currentViewType = fullView.view_type || "list"
        root.currentPresentation = fullView.presentation || {}
        root.scopeChoice = fullView.scope || root.currentPresentation.scope || "all"
        root.savedSnapshot = {
            query: fullView.query || {},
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
        const supportedTypes = ["board", "calendar", "gallery"]
        const viewType = supportedTypes.indexOf(root.currentViewType) >= 0
            ? root.currentViewType : "list"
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
            { scope: snapshot.scope, scopePath: root.currentPath })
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
            { scope: snapshot.scope, scopePath: root.currentPath })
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
        root.currentViewType = root.savedSnapshot.view_type
        root.currentPresentation = root.savedSnapshot.presentation
        root.scopeChoice = root.savedSnapshot.scope || "all"
        if (root.queryModel) {
            root.queryModel.viewType = root.currentViewType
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
        const prefix = root.currentPath.endsWith("/") ? root.currentPath : root.currentPath + "/"
        return { version: 1, all: [{ field: "path", op: "prefix", value: prefix }, query] }
    }

    function removeAt(row) {
        if (!viewsModel || row < 0 || row >= viewsModel.count)
            return
        const fullView = viewsModel.view(row)
        viewsModel.removeView(fullView.view_id)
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
        viewsModel.saveView(source)
        viewsModel.saveView(destination)
        viewsModel.reload()
    }

    Connections {
        target: root.service
        function onOperationFinished(requestId, ok, error) {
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

        Rectangle { Layout.fillHeight: true; width: 1; color: Theme.overlay; visible: root.available }
        ComboBox {
            id: scopePicker
            objectName: "savedViewScope"
            Layout.preferredWidth: 105
            Layout.preferredHeight: Theme.compactControlSize
            model: [qsTr("This folder"), qsTr("Everywhere")]
            currentIndex: root.scopeChoice === "all" ? 1 : 0
            onActivated: {
                root.scopeChoice = currentIndex === 1 ? "all" : "folder"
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
        Button {
            visible: root.viewsModel && root.viewsModel.modified && root.viewsModel.activeViewId !== ""
            text: qsTr("Save")
            onClicked: root.saveActive()
        }
        Button {
            objectName: "saveViewAsButton"
            text: qsTr("Save as…")
            onClicked: root.namingView = true
        }
        Button {
            text: qsTr("Revert")
            visible: root.viewsModel && root.viewsModel.modified
            onClicked: root.revertActive()
        }
        Button {
            objectName: "editViewFiltersButton"
            text: qsTr("Filters")
            onClicked: queryEditor.open()
        }
        Button {
            objectName: "saveViewShortcutButton"
            text: "+"
            Accessible.name: qsTr("Save current view")
            onClicked: root.namingView = true
        }
    }

    Dialog {
        id: queryEditor
        objectName: "knowledgeQueryDialog"
        modal: true
        title: qsTr("Edit view filters")
        standardButtons: Dialog.Save | Dialog.Cancel
        width: Math.min(640, Math.max(320, root.width - 48))
        contentItem: KnowledgeQueryEditor {
            id: editor
            objectName: "knowledgeQueryEditor"
            service: root.service
            query: root.currentQuery
        }
        onAccepted: {
            if (!editor.validate())
            {
                Qt.callLater(() => queryEditor.open())
                return
            }
            root.currentQuery = editor.buildQuery()
            root.validationRequested()
            if (root.queryModel) {
                root.queryModel.query = root.queryForCurrentScope()
                root.queryModel.refresh()
            }
            if (root.viewsModel)
                root.viewsModel.modified = true
        }
    }

    Dialog {
        id: saveDialog
        visible: root.namingView
        modal: true
        title: qsTr("Save view")
        standardButtons: Dialog.Save | Dialog.Cancel
        onOpened: viewName.forceActiveFocus()
        onAccepted: root.saveAsNew()
        onRejected: root.namingView = false
        contentItem: TextField {
            id: viewName
            objectName: "savedViewName"
            text: root.pendingName
            placeholderText: qsTr("View name")
            Accessible.name: qsTr("Saved view name")
            onTextChanged: root.pendingName = text
            onAccepted: saveDialog.accept()
        }
    }

    Dialog {
        id: renameDialog
        property int row: -1
        function openFor(index) {
            row = index
            renameName.text = root.viewsModel.view(index).name || ""
            open()
        }
        modal: true
        title: qsTr("Rename view")
        standardButtons: Dialog.Save | Dialog.Cancel
        onAccepted: {
            if (row < 0 || !root.viewsModel) return
            const fullView = root.viewsModel.view(row)
            fullView.name = renameName.text.trim()
            if (fullView.name) root.viewsModel.saveView(fullView)
        }
        contentItem: TextField { id: renameName; Accessible.name: qsTr("New view name") }
    }

    Shortcut {
        sequence: config.shortcutMap["save_view"] || "Ctrl+Shift+S"
        onActivated: {
            if (root.viewsModel && root.viewsModel.activeViewId)
                root.saveActive()
            else
                root.namingView = true
        }
    }
}
