import QtQuick
import QtQuick.Controls
import HyprFM
import "ZenLogic.mjs" as ZenLogic

// Zen's vertical tabs: "+ New tab" on top, then one row per tab of the
// shared tab model. Drag a row to reorder, middle-click to close.
Item {
    id: root

    readonly property int rowHeight: Math.round(36 * Theme.uiScale)

    // The same folder icons as Essentials (Home, Downloads…), like Zen's
    // favicons.
    function iconFor(path) {
        const tiles = ZenLogic.essentialTiles([path], fsModel.homePath(), () => true)
        return tiles.length > 0 ? tiles[0].icon : "folder"
    }

    Rectangle {
        id: divider
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.leftMargin: 4
        anchors.rightMargin: 4
        height: 1
        color: Qt.rgba(Theme.text.r, Theme.text.g, Theme.text.b, 0.08)
    }

    Rectangle {
        id: newTab
        objectName: "zenNewTab"
        anchors.top: divider.bottom
        anchors.topMargin: 8
        anchors.left: parent.left
        anchors.right: parent.right
        height: root.rowHeight
        radius: Theme.radiusMedium
        color: newTabHover.hovered ? Qt.rgba(Theme.text.r, Theme.text.g, Theme.text.b, 0.07) : "transparent"
        Accessible.role: Accessible.Button
        Accessible.name: "New tab"

        HoverHandler { id: newTabHover }
        TapHandler { onTapped: tabModel.addTab() }

        IconPlus {
            id: plusIcon
            anchors.left: parent.left
            anchors.leftMargin: 12
            anchors.verticalCenter: parent.verticalCenter
            size: 15
            color: Theme.subtext
        }
        Text {
            anchors.left: plusIcon.right
            anchors.leftMargin: 12
            anchors.verticalCenter: parent.verticalCenter
            text: "New tab"
            color: Theme.subtext
            font.pointSize: Theme.fontNormal
        }
        ShortcutTip {
            text: "New tab"
            action: "new_tab"
            shown: newTabHover.hovered
        }
    }

    ListView {
        id: list
        objectName: "zenTabList"
        anchors.top: newTab.bottom
        anchors.topMargin: 2
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        model: tabModel
        clip: true
        spacing: 3
        boundsBehavior: Flickable.StopAtBounds
        reuseItems: true

        Component.onCompleted: positionViewAtIndex(tabModel.activeIndex, ListView.Contain)

        Connections {
            target: tabModel
            function onActiveIndexChanged() {
                Qt.callLater(() => list.positionViewAtIndex(tabModel.activeIndex, ListView.Contain))
            }
        }

        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

        delegate: Rectangle {
            id: row
            required property int index
            required property string title
            required property string path
            readonly property bool current: index === tabModel.activeIndex
            readonly property bool boosted: typeof boosts !== "undefined" && boosts !== null && path !== ""
                && (boosts.revision, !!boosts.effectiveBoost(path).source)

            objectName: "zenTab_" + index
            width: ListView.view.width
            height: root.rowHeight
            radius: Theme.radiusMedium
            // Zen's open tab is a raised pill, not an accent stripe.
            color: current ? Qt.rgba(Theme.text.r, Theme.text.g, Theme.text.b, 0.13)
                 : rowHover.hovered ? Qt.rgba(Theme.text.r, Theme.text.g, Theme.text.b, 0.065)
                 : "transparent"
            border.width: current ? Theme.zenBorderWidth : 0
            border.color: Theme.zenBorder
            opacity: reorder.active ? 0.6 : 1.0
            Accessible.role: Accessible.PageTab
            Accessible.name: row.title || "New Tab"

            ZenFolderIcon {
                id: tabIcon
                anchors.left: parent.left
                anchors.leftMargin: 12
                anchors.verticalCenter: parent.verticalCenter
                kind: root.iconFor(row.path)
                path: row.path
                size: 16
                color: row.current ? Theme.text : Theme.subtext
            }

            Text {
                anchors.left: tabIcon.right
                anchors.leftMargin: 10
                anchors.right: boostDot.visible ? boostDot.left : (closeButton.visible ? closeButton.left : parent.right)
                anchors.rightMargin: 6
                anchors.verticalCenter: parent.verticalCenter
                textFormat: Text.PlainText
                text: row.path === fsModel.homePath() ? "Home" : (row.title || "New Tab")
                color: row.current ? Theme.text : Theme.subtext
                font.pointSize: Theme.fontNormal
                font.weight: row.current ? Font.Medium : Font.Normal
                elide: Text.ElideRight
            }

            HoverHandler { id: rowHover }
            TapHandler {
                acceptedButtons: Qt.LeftButton | Qt.MiddleButton
                onTapped: (eventPoint, button) => {
                    if (button === Qt.MiddleButton) {
                        if (tabModel.count > 1)
                            tabModel.closeTab(row.index)
                    } else {
                        tabModel.activeIndex = row.index
                    }
                }
            }
            DragHandler {
                id: reorder
                target: null
                xAxis.enabled: false
                onActiveChanged: {
                    if (active)
                        return
                    const p = list.contentItem.mapFromItem(null, centroid.scenePosition.x, centroid.scenePosition.y)
                    const to = list.indexAt(list.width / 2, p.y)
                    if (to >= 0 && to !== row.index)
                        tabModel.moveTab(row.index, to)
                }
            }

            // This tab's folder has a Zen Boost.
            IconZap {
                id: boostDot
                objectName: "zenTabBoostDot_" + row.index
                visible: row.boosted
                anchors.right: closeButton.visible ? closeButton.left : parent.right
                anchors.rightMargin: 4
                anchors.verticalCenter: parent.verticalCenter
                size: 11
                color: Theme.accent
                Accessible.name: "Boosted"
            }

            Rectangle {
                id: closeButton
                width: 20; height: 20; radius: 10
                anchors.right: parent.right
                anchors.rightMargin: 6
                anchors.verticalCenter: parent.verticalCenter
                visible: tabModel.count > 1 && (rowHover.hovered || row.current)
                color: closeHover.hovered ? Qt.rgba(Theme.error.r, Theme.error.g, Theme.error.b, 0.8) : "transparent"
                Accessible.role: Accessible.Button
                Accessible.name: "Close tab"

                IconX {
                    anchors.centerIn: parent
                    size: 10
                    color: closeHover.hovered ? Theme.base : Theme.muted
                }
                HoverHandler { id: closeHover; cursorShape: Qt.PointingHandCursor }
                TapHandler { onTapped: tabModel.closeTab(row.index) }
                ShortcutTip {
                    text: "Close tab"
                    action: "close_tab"
                    shown: closeHover.hovered
                }
            }
        }
    }
}
