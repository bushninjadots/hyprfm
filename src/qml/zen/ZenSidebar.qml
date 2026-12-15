import QtQuick
import QtQuick.Layouts
import HyprFM

// The Zen layout's one sidebar: top row, address bar, Essentials, vertical
// tabs and the bottom menu, over the window backdrop (no fill of its own).
Item {
    id: root
    objectName: "zenSidebar"

    property var window: null
    property bool onRight: false
    property int minWidth: 160
    property int maxWidth: 480
    // Compact mode: drawn as a panel floating over the content card.
    property bool floating: false
    // Pointer over it, or its menu open: keep it shown in compact mode.
    readonly property bool engaged: sidebarHover.hovered || bottomBar.menuOpen
    property alias topRow: topRow
    property alias addressBar: addressBar
    property alias essentials: essentials
    property alias bottomBar: bottomBar

    signal widthRequested(int width)
    signal widthCommitted()

    HoverHandler { id: sidebarHover }

    Rectangle {
        visible: root.floating
        anchors.fill: parent
        anchors.topMargin: 2
        anchors.bottomMargin: -3
        radius: Theme.radiusLarge + 1
        color: Qt.rgba(Theme.crust.r, Theme.crust.g, Theme.crust.b, 0.35)
    }
    Rectangle {
        visible: root.floating
        anchors.fill: parent
        radius: Theme.radiusLarge
        color: Theme.mantle
        border.width: 1
        border.color: Qt.rgba(Theme.text.r, Theme.text.g, Theme.text.b, 0.08)
    }

    // Empty sidebar space moves the window, as the classic toolbar does.
    DragHandler {
        enabled: topRow.showWindowControls && root.window
        target: null
        acceptedButtons: Qt.LeftButton
        onActiveChanged: {
            if (active && root.window && root.window.startSystemMove)
                root.window.startSystemMove()
        }
    }

    ColumnLayout {
        id: column
        anchors.fill: parent
        // Outer edge 8 px; the edge facing the card is tight, because the
        // card's own 8 px margin already makes the gap (Zen's rhythm).
        readonly property int cardSide: root.floating ? 8 : 2
        anchors.leftMargin: root.onRight ? cardSide : 8
        anchors.rightMargin: root.onRight ? 8 : cardSide
        anchors.topMargin: 6
        anchors.bottomMargin: 8
        spacing: 10

        ZenTopRow {
            id: topRow
            Layout.fillWidth: true
            Layout.maximumWidth: column.width
            availableWidth: column.width
        }

        ZenAddressBar {
            id: addressBar
            z: 2
            Layout.fillWidth: true
            Layout.preferredHeight: implicitHeight
        }

        ZenEssentials {
            id: essentials
            Layout.fillWidth: true
            Layout.preferredHeight: implicitHeight
        }

        ZenTabList {
            Layout.fillWidth: true
            Layout.fillHeight: true
        }

        ZenBottomBar {
            id: bottomBar
            Layout.fillWidth: true
        }
    }

    // Resize grip on the edge that faces the content card.
    Item {
        id: resizeGrip
        objectName: "zenSidebarResize"
        visible: !root.floating
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.right: root.onRight ? undefined : parent.right
        anchors.left: root.onRight ? parent.left : undefined
        anchors.rightMargin: root.onRight ? 0 : -4
        anchors.leftMargin: root.onRight ? -4 : 0
        width: 8
        z: 10

        property int startWidth: 0

        HoverHandler { cursorShape: Qt.SizeHorCursor }
        DragHandler {
            id: resizeDrag
            target: null
            xAxis.enabled: true
            yAxis.enabled: false
            onActiveChanged: {
                if (active)
                    resizeGrip.startWidth = root.width
                else
                    root.widthCommitted()
            }
            onCentroidChanged: {
                if (!active)
                    return
                const dx = centroid.scenePosition.x - centroid.scenePressPosition.x
                const wanted = resizeGrip.startWidth + (root.onRight ? -dx : dx)
                root.widthRequested(Math.max(root.minWidth, Math.min(root.maxWidth, Math.round(wanted))))
            }
        }
    }
}
