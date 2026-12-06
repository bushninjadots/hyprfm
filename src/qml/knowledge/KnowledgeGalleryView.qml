import QtQuick
import QtQuick.Controls
import HyprFM

// Gallery over a KnowledgeQueryModel (Ctrl+6, UX §2.7): large thumbnails in
// S / M / L (Ctrl+= / Ctrl+-), a name plus up to two caption fields.
// Previews are requested only by delegates that exist, and the GridView keeps
// no cache buffer, so only visible cards ask for thumbnails. Arrows move,
// Return opens, Space previews in gallery order.
FocusScope {
    id: root
    objectName: "knowledgeGalleryView"

    property var queryModel: null
    property var service: null
    property string readOnlyReason: ""
    property bool active: visible

    signal fileActivated(string path, bool isDirectory)
    signal previewRequested(string path, var orderedPaths)
    signal createPropertyRequested(string key, string valueType)

    // "S" | "M" | "L"
    property string size: "M"
    readonly property int cellSize: size === "S" ? 136 : size === "L" ? 272 : 192
    // Thumbnail requests made by delegates so far (a test seam for laziness).
    property int previewRequests: 0
    property var definitions: []
    property int _definitionsRequest: -1

    readonly property var dateDef: {
        for (let i = 0; i < definitions.length; ++i)
            if (definitions[i].value_type === "date")
                return definitions[i]
        return null
    }
    readonly property alias currentIndex: grid.currentIndex
    readonly property alias gridView: grid
    // The card the window's inspector and page editor act on while the
    // gallery covers the files (I6).
    readonly property string focusedPath: root.pathAt(grid.currentIndex)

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
    function grow(step) {
        const sizes = ["S", "M", "L"]
        root.size = sizes[Math.max(0, Math.min(2, sizes.indexOf(root.size) + step))]
    }
    function selectAll() {}
    function focusPath(path) {
        const list = root.orderedPaths()
        const i = list.indexOf(path)
        if (i >= 0)
            grid.currentIndex = i
    }

    function refreshDefinitions() {
        if (root.service && typeof root.service.requestPropertyDefinitions === "function")
            root._definitionsRequest = root.service.requestPropertyDefinitions()
    }
    onServiceChanged: refreshDefinitions()
    Component.onCompleted: refreshDefinitions()
    Connections {
        target: root.service
        ignoreUnknownSignals: true
        function onDefinitionsReady(requestId, list) {
            if (requestId === root._definitionsRequest)
                root.definitions = list
        }
        function onPropertyDefinitionsChanged() { root.refreshDefinitions() }
    }

    readonly property string stateText: {
        if (!root.queryModel)
            return qsTr("[!] Knowledge store unavailable")
        if (root.queryModel.error)
            return qsTr("[!] Couldn't load the gallery: %1").arg(root.queryModel.error)
        if (root.queryModel.loading && grid.count === 0)
            return qsTr("Loading…")
        if (grid.count === 0 && root.readOnlyReason !== "")
            return qsTr("No knowledge here: %1.").arg(root.readOnlyReason)
        if (grid.count === 0)
            return qsTr("Nothing here yet. Files appear once they have tags, a rating or properties.")
        return ""
    }

    // Claim the fast keys so a window-level Delete (trash) or Space (quick
    // preview) cannot act while the gallery has focus.
    Keys.priority: Keys.BeforeItem
    Keys.onShortcutOverride: (event) => {
        if (event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier))
            return
        if (event.key === Qt.Key_Space || event.key === Qt.Key_Delete)
            event.accepted = true
    }
    Keys.onPressed: (event) => {
        const ctrl = event.modifiers & Qt.ControlModifier
        if (ctrl && (event.key === Qt.Key_Equal || event.key === Qt.Key_Plus)) root.grow(1)
        else if (ctrl && event.key === Qt.Key_Minus) root.grow(-1)
        else if (event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier)) return
        else if (event.key === Qt.Key_Space && grid.currentIndex >= 0)
            root.previewRequested(root.pathAt(grid.currentIndex), root.orderedPaths())
        else if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter) && grid.currentIndex >= 0)
            root.fileActivated(root.pathAt(grid.currentIndex), root.isDirAt(grid.currentIndex))
        else return
        event.accepted = true
    }

    Accessible.role: Accessible.Pane
    Accessible.name: qsTr("Gallery, %1 files").arg(grid.count)

    Row {
        id: header
        x: 12
        y: 8
        height: 32
        spacing: 4
        visible: root.stateText === ""
        Text {
            anchors.verticalCenter: parent.verticalCenter
            text: qsTr("Size")
            color: Theme.subtext
            font.pointSize: Theme.fontSmall
            rightPadding: 4
        }
        Repeater {
            model: ["S", "M", "L"]
            delegate: Button {
                required property string modelData
                objectName: "gallerySize" + modelData
                text: modelData
                checkable: true
                checked: root.size === modelData
                Accessible.name: modelData === "S" ? qsTr("Small thumbnails")
                    : modelData === "L" ? qsTr("Large thumbnails") : qsTr("Medium thumbnails")
                onClicked: root.size = modelData
            }
        }
    }

    Text {
        objectName: "galleryStateText"
        anchors.centerIn: parent
        width: Math.min(parent.width - 48, 420)
        visible: root.stateText !== ""
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.WordWrap
        color: root.stateText.indexOf("[!]") === 0 ? Theme.error : Theme.subtext
        font.pointSize: Theme.fontNormal
        text: root.stateText
    }

    GridView {
        id: grid
        objectName: "galleryGrid"
        anchors.top: header.bottom
        anchors.topMargin: 8
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: 8
        visible: root.stateText === ""
        clip: true
        model: root.queryModel
        cellWidth: root.cellSize
        cellHeight: root.cellSize + 52
        // Delegates exist only for visible cells, so previews are lazy.
        cacheBuffer: 0
        focus: true
        keyNavigationEnabled: true
        boundsBehavior: Flickable.StopAtBounds
        onCountChanged: if (currentIndex < 0 && count > 0) currentIndex = 0

        delegate: Item {
            id: cardItem
            required property int index
            required property string path
            required property string name
            required property int rating
            required property var values
            required property string mimeType
            required property double mtimeMs
            readonly property bool isCurrent: GridView.isCurrentItem
            readonly property bool hasThumb: mimeType.startsWith("image/") || mimeType.startsWith("video/")
                || mimeType === "application/pdf"
            readonly property var dateValue: root.dateDef ? (values || {})[root.dateDef.key] : undefined
            objectName: "galleryCard:" + path
            width: grid.cellWidth
            height: grid.cellHeight
            Accessible.role: Accessible.ListItem
            Accessible.name: name + (rating > 0 ? qsTr(", rated %1 of 5").arg(rating) : "")
                + (dateValue ? ", " + (root.dateDef.label || root.dateDef.key) + " " + dateValue : "")
            Accessible.selected: isCurrent

            Rectangle {
                anchors.fill: parent
                anchors.margins: 6
                radius: Theme.radiusMedium
                color: cardItem.isCurrent ? Theme.selection : Theme.base
                border.width: cardItem.isCurrent && grid.activeFocus ? 2 : 1
                border.color: cardItem.isCurrent && grid.activeFocus ? Theme.focusRing : Theme.overlay

                Image {
                    id: thumb
                    objectName: "galleryThumb"
                    x: 8
                    y: 8
                    width: parent.width - 16
                    height: root.cellSize - 20
                    fillMode: Image.PreserveAspectFit
                    asynchronous: true
                    sourceSize: Qt.size(width * 2, height * 2)
                    // Only a card that exists (that is, is on screen) asks.
                    source: !root.visible ? ""
                        : !cardItem.hasThumb
                        ? "image://icon/" + (cardItem.mimeType ? cardItem.mimeType.replace("/", "-") : "text-x-generic")
                            + (typeof config !== "undefined" && config ? "?theme=" + config.iconTheme : "")
                        : cardItem.mimeType === "application/pdf"
                        ? "image://pdfpreview/" + encodeURIComponent(cardItem.path) + "?page=0"
                        : "image://thumbnail/" + encodeURIComponent(cardItem.path) + "?mtime=" + cardItem.mtimeMs
                    onSourceChanged: if (source !== "" && cardItem.hasThumb) root.previewRequests += 1
                    Accessible.ignored: true
                }
                Column {
                    anchors.top: thumb.bottom
                    anchors.topMargin: 6
                    x: 8
                    width: parent.width - 16
                    spacing: 2
                    Text {
                        width: parent.width
                        text: cardItem.name
                        color: Theme.text
                        font.pointSize: Theme.fontNormal
                        elide: Text.ElideMiddle
                        horizontalAlignment: Text.AlignHCenter
                    }
                    Text {
                        objectName: "galleryCaption"
                        width: parent.width
                        visible: text !== ""
                        text: [cardItem.rating > 0 ? "★".repeat(cardItem.rating) : "",
                               cardItem.dateValue ? cardItem.dateValue : ""].filter(s => s !== "").join("  ")
                        color: Theme.subtext
                        font.pointSize: Theme.fontSmall
                        elide: Text.ElideRight
                        horizontalAlignment: Text.AlignHCenter
                    }
                }
            }
            TapHandler {
                onTapped: { grid.currentIndex = cardItem.index; grid.forceActiveFocus() }
                onDoubleTapped: root.fileActivated(cardItem.path, root.isDirAt(cardItem.index))
            }
        }
    }
}
