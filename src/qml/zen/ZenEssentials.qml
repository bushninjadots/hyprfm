import QtQuick
import QtQuick.Controls
import HyprFM
import "ZenLogic.mjs" as ZenLogic

// Zen's Essentials: big icon tiles for the folders you always use. Global
// across workspaces; missing folders are left out.
Item {
    id: root

    property var paths: []
    property string currentPath: ""
    readonly property var tiles: ZenLogic.essentialTiles(paths, fsModel.homePath(),
                                                         p => fileOps.pathExists(p))
    readonly property int columns: Math.max(1, Math.min(4, tiles.length))
    readonly property int spacing: 6
    readonly property int tileHeight: Math.round(46 * Theme.uiScale)

    signal tileClicked(string path)
    signal tileMiddleClicked(string path)
    signal tileContextRequested(string path, point position)
    signal moveRequested(string fromPath, string toPath)
    signal addRequested(string path)

    implicitHeight: tiles.length === 0 ? 0
        : Math.ceil(tiles.length / columns) * (tileHeight + spacing) - spacing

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
                radius: Theme.radiusMedium
                color: current ? Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.18)
                     : tileHover.hovered ? Qt.rgba(Theme.text.r, Theme.text.g, Theme.text.b, 0.11)
                     : Qt.rgba(Theme.text.r, Theme.text.g, Theme.text.b, 0.06)
                border.width: current ? 1 : 0
                border.color: Theme.accent
                opacity: reorder.active ? 0.6 : 1.0
                Accessible.role: Accessible.Button
                Accessible.name: modelData.name

                Image {
                    anchors.centerIn: parent
                    width: 22; height: 22
                    sourceSize: Qt.size(44, 44)
                    asynchronous: true
                    source: "image://icon/" + tile.modelData.icon + "?theme=" + config.iconTheme + "&r=" + config.iconRevision
                }

                HoverHandler { id: tileHover }
                TapHandler {
                    acceptedButtons: Qt.LeftButton | Qt.MiddleButton | Qt.RightButton
                    onTapped: (eventPoint, button) => {
                        if (button === Qt.MiddleButton)
                            root.tileMiddleClicked(tile.modelData.path)
                        else if (button === Qt.RightButton)
                            root.tileContextRequested(tile.modelData.path, eventPoint.scenePosition)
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
