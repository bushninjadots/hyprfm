import QtQuick
import QtQuick.Controls
import HyprFM

// List over a KnowledgeQueryModel (a list-type saved view, R30): one fixed-
// height row per file with its icon, name, folder / size / modified date,
// up to three tag chips and the rating. The ListView takes the model
// directly, so only visible rows have delegates and paging goes through the
// model (fetchMore / loadMore near the end). Click selects, double-click or
// Return opens, Space previews in list order.
FocusScope {
    id: root
    objectName: "knowledgeListView"

    property var queryModel: null
    property var service: null
    property string readOnlyReason: ""
    property bool active: visible
    readonly property bool motionOn: visible && active && !Theme.reducedMotion

    signal fileActivated(string path, bool isDirectory)
    signal previewRequested(string path, var orderedPaths)

    readonly property int rowHeight: Math.round(44 * Theme.uiScale)
    readonly property alias currentIndex: list.currentIndex
    readonly property alias listView: list
    // The row the window's inspector and page editor act on while this view
    // covers the files (I6).
    readonly property string focusedPath: root.pathAt(list.currentIndex)

    readonly property var _role: ({ path: 258, isDir: 270 })
    function orderedPaths() {
        const m = root.queryModel
        const out = []
        if (!m)
            return out
        for (let i = 0; i < m.rowCount(); ++i)
            out.push(String(m.data(m.index(i, 0), _role.path)))
        return out
    }
    function pathAt(i) {
        const m = root.queryModel
        return m && i >= 0 && i < m.rowCount() ? String(m.data(m.index(i, 0), _role.path)) : ""
    }
    function isDirAt(i) {
        const m = root.queryModel
        return !!(m && i >= 0 && i < m.rowCount() && m.data(m.index(i, 0), _role.isDir))
    }
    function selectAll() {}
    function focusPath(path) {
        const i = root.orderedPaths().indexOf(path)
        if (i >= 0)
            list.currentIndex = i
    }
    function moveTo(i) {
        if (list.count === 0)
            return
        list.currentIndex = Math.max(0, Math.min(list.count - 1, i))
        list.positionViewAtIndex(list.currentIndex, ListView.Contain)
    }
    // More rows wait on the service: ask for the next page near the end.
    function loadMoreIfNeeded() {
        const m = root.queryModel
        if (m && !m.loading && list.count < m.count && typeof m.loadMore === "function")
            m.loadMore()
    }

    function sizeText(bytes) {
        const n = Number(bytes)
        if (!isFinite(n) || n <= 0)
            return ""
        const units = [qsTr("B"), qsTr("KB"), qsTr("MB"), qsTr("GB"), qsTr("TB")]
        let v = n
        let u = 0
        while (v >= 1024 && u < units.length - 1) {
            v /= 1024
            ++u
        }
        return (u === 0 ? String(v) : v.toFixed(v < 10 ? 1 : 0)) + " " + units[u]
    }
    function dateText(ms) {
        const n = Number(ms)
        return isFinite(n) && n > 0 ? new Date(n).toLocaleString(Qt.locale(), Locale.ShortFormat) : ""
    }
    function folderOf(path) {
        const p = String(path || "")
        const i = p.lastIndexOf("/")
        return i > 0 ? p.substring(0, i) : p
    }

    readonly property string stateText: {
        if (!root.queryModel)
            return qsTr("[!] Knowledge store unavailable")
        if (root.queryModel.error)
            return qsTr("[!] Couldn't load the list: %1").arg(root.queryModel.error)
        if (root.queryModel.loading && list.count === 0)
            return qsTr("Loading…")
        if (list.count === 0 && root.readOnlyReason !== "")
            return qsTr("No knowledge here: %1.").arg(root.readOnlyReason)
        if (list.count === 0)
            return qsTr("Nothing here yet. Files appear once they have tags, a rating or properties.")
        return ""
    }

    // Claim the fast keys so a window-level Delete (trash) or Space (quick
    // preview) cannot act while the list has focus.
    Keys.priority: Keys.BeforeItem
    Keys.onShortcutOverride: (event) => {
        if (event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier))
            return
        if (event.key === Qt.Key_Space || event.key === Qt.Key_Delete)
            event.accepted = true
    }
    Keys.onPressed: (event) => {
        if (event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier))
            return
        const page = Math.max(1, Math.floor(list.height / root.rowHeight) - 1)
        if (event.key === Qt.Key_Down) root.moveTo(list.currentIndex + 1)
        else if (event.key === Qt.Key_Up) root.moveTo(list.currentIndex - 1)
        else if (event.key === Qt.Key_Home) root.moveTo(0)
        else if (event.key === Qt.Key_End) { root.moveTo(list.count - 1); root.loadMoreIfNeeded() }
        else if (event.key === Qt.Key_PageDown) root.moveTo(list.currentIndex + page)
        else if (event.key === Qt.Key_PageUp) root.moveTo(list.currentIndex - page)
        else if (event.key === Qt.Key_Space && list.currentIndex >= 0)
            root.previewRequested(root.pathAt(list.currentIndex), root.orderedPaths())
        else if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter) && list.currentIndex >= 0)
            root.fileActivated(root.pathAt(list.currentIndex), root.isDirAt(list.currentIndex))
        else return
        event.accepted = true
    }

    Accessible.role: Accessible.List
    Accessible.name: qsTr("Knowledge list, %1 files").arg(list.count)

    Text {
        objectName: "knowledgeListStateText"
        anchors.centerIn: parent
        width: Math.min(parent.width - 48, 420)
        visible: root.stateText !== ""
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.WordWrap
        color: root.stateText.indexOf("[!]") === 0 ? Theme.error : Theme.subtext
        font.pointSize: Theme.fontNormal
        text: root.stateText
    }

    ListView {
        id: list
        objectName: "knowledgeList"
        anchors.fill: parent
        anchors.margins: 8
        visible: root.stateText === ""
        clip: true
        focus: true
        model: root.queryModel
        // Keys are handled by the scope (Home/End/PageUp/PageDown too).
        keyNavigationEnabled: false
        highlightFollowsCurrentItem: false
        boundsBehavior: Flickable.StopAtBounds
        reuseItems: true
        onCountChanged: if (currentIndex < 0 && count > 0) currentIndex = 0
        onAtYEndChanged: if (atYEnd && count > 0) root.loadMoreIfNeeded()
        ScrollBar.vertical: ScrollBar {}

        delegate: Item {
            id: rowItem
            required property int index
            required property string path
            required property string name
            required property int rating
            required property var tags
            required property string mimeType
            required property double mtimeMs
            required property bool missing
            required property bool isDir
            // sizeBytes through the model object: a model without that role
            // still builds rows.
            required property var model
            readonly property var tagList: tags || []
            readonly property bool isCurrent: ListView.isCurrentItem
            readonly property string details: [root.folderOf(path), root.sizeText(model.sizeBytes),
                                               root.dateText(mtimeMs)].filter(s => s !== "").join("  ·  ")
            objectName: "knowledgeListRow:" + path
            width: ListView.view.width
            height: root.rowHeight
            opacity: missing ? 0.6 : 1
            Accessible.role: Accessible.ListItem
            Accessible.name: name + ", " + details
                + (rating > 0 ? qsTr(", rated %1 of 5").arg(rating) : "")
                + (tagList.length ? qsTr(", tags %1").arg(tagList.map(t => t.name).join(", ")) : "")
                + (missing ? qsTr(", missing") : "")
            Accessible.selected: isCurrent

            Rectangle {
                anchors.fill: parent
                anchors.topMargin: 1
                anchors.bottomMargin: 1
                radius: Theme.radiusSmall
                color: Theme.selection
                opacity: rowItem.isCurrent ? 1 : 0
                border.width: rowItem.isCurrent && list.activeFocus ? 2 : 0
                border.color: Theme.focusRing
                Behavior on opacity {
                    enabled: root.motionOn
                    NumberAnimation { duration: Theme.motionMs(Theme.animDurationFast) }
                }
            }

            Image {
                id: icon
                x: 8
                anchors.verticalCenter: parent.verticalCenter
                width: Math.round(28 * Theme.uiScale)
                height: width
                sourceSize: Qt.size(width * 2, height * 2)
                asynchronous: true
                source: "image://icon/" + (rowItem.mimeType ? rowItem.mimeType.replace("/", "-") : "text-x-generic")
                    + (typeof config !== "undefined" && config ? "?theme=" + config.iconTheme : "")
                    + (rowItem.mimeType === "inode/directory" && Theme.hasFolderTint ? "&color=" + Theme.folderTint : (Theme.iconInk !== "" ? "&color=" + Theme.iconInk : ""))
                Accessible.ignored: true
            }
            Column {
                anchors.left: icon.right
                anchors.leftMargin: 10
                anchors.right: trailing.left
                anchors.rightMargin: 10
                anchors.verticalCenter: parent.verticalCenter
                spacing: 2
                Text {
                    objectName: "knowledgeListName"
                    width: parent.width
                    text: rowItem.name
                    color: Theme.text
                    font.pointSize: Theme.fontNormal
                    elide: Text.ElideMiddle
                }
                Text {
                    objectName: "knowledgeListDetails"
                    width: parent.width
                    text: rowItem.details
                    color: Theme.subtext
                    font.pointSize: Theme.fontSmall
                    elide: Text.ElideMiddle
                }
            }
            Row {
                id: trailing
                anchors.right: parent.right
                anchors.rightMargin: 12
                anchors.verticalCenter: parent.verticalCenter
                spacing: 4
                Repeater {
                    model: rowItem.tagList.slice(0, 3)
                    delegate: Rectangle {
                        required property var modelData
                        objectName: "knowledgeListTag"
                        anchors.verticalCenter: parent.verticalCenter
                        height: 18
                        width: Math.min(tagText.implicitWidth + 12, 88)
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
                    objectName: "knowledgeListMoreTags"
                    anchors.verticalCenter: parent.verticalCenter
                    visible: rowItem.tagList.length > 3
                    text: "+" + (rowItem.tagList.length - 3)
                    color: Theme.muted
                    font.pointSize: Theme.fontSmall
                }
                Text {
                    objectName: "knowledgeListRating"
                    anchors.verticalCenter: parent.verticalCenter
                    visible: rowItem.rating > 0
                    text: "★".repeat(Math.max(0, Math.min(5, rowItem.rating)))
                    color: Theme.rating
                    font.pointSize: Theme.fontSmall
                    Accessible.ignored: true
                }
            }
            TapHandler {
                onTapped: { list.currentIndex = rowItem.index; list.forceActiveFocus() }
                onDoubleTapped: root.fileActivated(rowItem.path, rowItem.isDir)
            }
        }
    }
}
