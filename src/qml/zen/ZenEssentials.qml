import QtQuick
import QtQuick.Controls
import HyprFM
import "ZenLogic.mjs" as ZenLogic

// Zen's Essentials: big icon tiles for the folders you always use. Global
// across workspaces; missing folders are left out.
Item {
    id: root
    objectName: "zenEssentials"

    property var paths: []
    property string currentPath: ""
    // Bumped to look at the disk again: a folder can disappear (or come
    // back) while HyprFM runs.
    property int revision: 0
    readonly property var tiles: {
        revision
        return ZenLogic.essentialTiles(paths, fsModel.homePath(), p => fileOps.pathExists(p))
    }
    readonly property int spacing: 8
    // Each tile needs room for its name: as many columns as fit, up to 4.
    readonly property int minTileWidth: Math.round(80 * Theme.uiScale)
    readonly property int columns: Math.max(1, Math.min(4, tiles.length,
        Math.floor((width + spacing) / (minTileWidth + spacing))))
    readonly property int tileHeight: Math.round(58 * Theme.uiScale)

    signal tileClicked(string path)
    signal tileMiddleClicked(string path)
    signal tileContextRequested(string path, point position)
    signal moveRequested(string fromPath, string toPath)
    signal addRequested(string path)

    // With no tiles the grid stays a drop zone, so folders can be added again.
    implicitHeight: tiles.length === 0 ? tileHeight
        : Math.ceil(tiles.length / columns) * (tileHeight + spacing) - spacing

    function refresh() {
        revision++
    }

    // Look again whenever a folder opens: never in the middle of a click on
    // the grid, so a tile cannot move under the pointer between press and
    // release.
    onCurrentPathChanged: refresh()

    Rectangle {
        objectName: "zenEssentialsDrop"
        visible: root.tiles.length === 0
        anchors.fill: parent
        radius: Theme.radiusMedium
        color: "transparent"
        border.width: 1
        border.color: Qt.rgba(Theme.text.r, Theme.text.g, Theme.text.b, 0.15)
        Text {
            anchors.centerIn: parent
            width: parent.width - 16
            horizontalAlignment: Text.AlignHCenter
            elide: Text.ElideRight
            text: "Drop folders here for Essentials"
            color: Theme.subtext
            font.pointSize: Theme.fontSmall
        }
    }

    function tileAt(sceneX, sceneY) {
        const p = grid.mapFromItem(null, sceneX, sceneY)
        const hit = grid.childAt(p.x, p.y)
        return hit && hit.tilePath ? hit.tilePath : ""
    }

    Grid {
        id: grid
        anchors.fill: parent
        columns: root.columns
        spacing: root.spacing

        Repeater {
            model: root.tiles
            delegate: Rectangle {
                id: tile
                required property var modelData
                required property int index
                readonly property string tilePath: modelData.path
                readonly property bool current: root.currentPath === modelData.path

                objectName: "zenEssential_" + modelData.name
                width: (root.width - root.spacing * (root.columns - 1)) / root.columns
                height: root.tileHeight
                radius: Theme.radiusLarge
                color: current ? Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.20)
                     : tileHover.hovered ? Qt.rgba(Theme.text.r, Theme.text.g, Theme.text.b, 0.12)
                     : Qt.rgba(Theme.text.r, Theme.text.g, Theme.text.b, 0.065)
                border.width: 1
                border.color: current ? Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.55)
                            : Qt.rgba(Theme.text.r, Theme.text.g, Theme.text.b, 0.04)
                opacity: reorder.active ? 0.6 : 1.0
                Accessible.role: Accessible.Button
                Accessible.name: modelData.name

                Column {
                    anchors.centerIn: parent
                    width: parent.width - 12
                    spacing: 5

                    ZenFolderIcon {
                        anchors.horizontalCenter: parent.horizontalCenter
                        kind: tile.modelData.icon
                        path: tile.modelData.path
                        size: Math.round(20 * Theme.uiScale)
                        color: tile.current ? Theme.accent : Theme.text
                    }
                    Text {
                        width: parent.width
                        horizontalAlignment: Text.AlignHCenter
                        textFormat: Text.PlainText
                        elide: Text.ElideRight
                        text: tile.modelData.name
                        color: tile.current ? Theme.text : Theme.subtext
                        font.pointSize: Theme.fontSmall
                        font.weight: tile.current ? Font.Medium : Font.Normal
                    }
                }

                HoverHandler { id: tileHover }
                TapHandler {
                    acceptedButtons: Qt.LeftButton | Qt.MiddleButton | Qt.RightButton
                    onTapped: (eventPoint, button) => {
                        if (button === Qt.MiddleButton)
                            root.tileMiddleClicked(tile.modelData.path)
                        else if (button === Qt.RightButton)
                            root.tileContextRequested(tile.modelData.path, eventPoint.scenePosition)
                        else if (!fileOps.pathExists(tile.modelData.path))
                            Qt.callLater(root.refresh)   // deleted since: drop the tile once this click is done
                        else
                            root.tileClicked(tile.modelData.path)
                    }
                }
                DragHandler {
                    id: reorder
                    target: null
                    onActiveChanged: {
                        if (active)
                            return
                        const to = root.tileAt(centroid.scenePosition.x, centroid.scenePosition.y)
                        if (to !== "" && to !== tile.modelData.path)
                            root.moveRequested(tile.modelData.path, to)
                    }
                }

                ToolTip {
                    visible: tileHover.hovered && !reorder.active
                    delay: 600
                    text: tile.modelData.name
                }
            }
        }
    }

    DropArea {
        anchors.fill: parent
        keys: ["text/uri-list"]
        onDropped: (drop) => {
            for (const url of drop.urls) {
                const path = decodeURIComponent(String(url).replace(/^file:\/\//, ""))
                if (path !== "" && fileOps.pathExists(path))
                    root.addRequested(path)
            }
            drop.accept()
        }
    }
}
