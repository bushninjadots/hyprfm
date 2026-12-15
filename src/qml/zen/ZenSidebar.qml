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
    property alias topRow: topRow
    property alias addressBar: addressBar
    property alias essentials: essentials
    property alias bottomBar: bottomBar

    signal widthRequested(int width)
    signal widthCommitted()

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
        anchors.leftMargin: 8
        anchors.rightMargin: 8
        anchors.topMargin: 8
        anchors.bottomMargin: 8
        spacing: 8

        ZenTopRow {
            id: topRow
            Layout.fillWidth: true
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
            Layout.topMargin: 4
        }

        ZenTabList {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.topMargin: 4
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
