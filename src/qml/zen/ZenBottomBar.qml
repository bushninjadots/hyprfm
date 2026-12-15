import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import HyprFM

// Bottom of the Zen sidebar. The places classic shows in its sidebar body
// (devices, trash, recents, network) and Settings live in one menu here;
// the start of the row is kept for workspace icons.
RowLayout {
    id: root

    readonly property bool menuOpen: menu.opened

    signal deviceActivated(int index, bool mounted, string mountPoint, string backend)
    signal trashRequested()
    signal recentsRequested()
    signal networkRequested()
    signal settingsRequested()

    spacing: 4
    implicitHeight: Theme.controlSize

    // Workspace icons go here.
    Item { Layout.fillWidth: true; implicitHeight: 1 }

    HoverRect {
        id: menuButton
        objectName: "zenMenuButton"
        width: Theme.controlSize; height: Theme.controlSize
        tooltip: "Places and settings"
        Accessible.role: Accessible.ButtonMenu
        Accessible.name: "Places and settings"
        onClicked: menu.opened ? menu.close() : menu.open()
        IconGrid { anchors.centerIn: parent; size: 18; color: menu.opened || menuButton.hovered ? Theme.accent : Theme.text }
    }

    Popup {
        id: menu
        parent: menuButton
        x: Math.min(0, -width + menuButton.width)
        y: -height - 6
        width: 240
        padding: 6
        modal: false
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent

        property bool devicesExpanded: false
        onClosed: devicesExpanded = false

        background: Rectangle {
            radius: Theme.radiusMedium
            color: Theme.containerColor(Theme.mantle, 0.98)
            border.width: 1
            border.color: Qt.rgba(Theme.text.r, Theme.text.g, Theme.text.b, 0.12)
        }

        component Entry: Rectangle {
            id: entry
            property string label
            property Component icon
            signal activated()
            Layout.fillWidth: true
            implicitHeight: 32
            radius: Theme.radiusSmall
            color: entryHover.hovered ? Qt.rgba(Theme.text.r, Theme.text.g, Theme.text.b, 0.08) : "transparent"
            Accessible.role: Accessible.MenuItem
            Accessible.name: label
            HoverHandler { id: entryHover }
            TapHandler { onTapped: entry.activated() }
            Loader {
                id: entryIcon
                anchors.left: parent.left
                anchors.leftMargin: 8
                anchors.verticalCenter: parent.verticalCenter
                sourceComponent: entry.icon
            }
            Text {
                anchors.left: parent.left
                anchors.leftMargin: 36
                anchors.right: parent.right
                anchors.rightMargin: 8
                anchors.verticalCenter: parent.verticalCenter
                text: entry.label
                color: Theme.text
                font.pointSize: Theme.fontNormal
                elide: Text.ElideRight
            }
        }

        contentItem: ColumnLayout {
            spacing: 2

            Entry {
                objectName: "zenMenu_devices"
                label: menu.devicesExpanded ? "Devices ▾" : "Devices ▸"
                icon: Component { IconHardDrive { size: 16; color: Theme.subtext } }
                onActivated: menu.devicesExpanded = !menu.devicesExpanded
            }

            Repeater {
                model: menu.devicesExpanded ? devices : null
                delegate: Entry {
                    required property int index
                    required property string deviceName
                    required property string mountPoint
                    required property bool mounted
                    required property string backend
                    objectName: "zenMenu_device_" + index
                    label: deviceName
                    opacity: mounted ? 1.0 : 0.7
                    icon: Component { IconUsb { size: 14; color: Theme.subtext } }
                    Layout.leftMargin: 16
                    onActivated: {
                        menu.close()
                        root.deviceActivated(index, mounted, mountPoint, backend)
                    }
                }
            }

            Entry {
                objectName: "zenMenu_trash"
                label: "Trash"
                icon: Component { IconTrash { size: 16; color: Theme.subtext } }
                onActivated: { menu.close(); root.trashRequested() }
            }
            Entry {
                objectName: "zenMenu_recents"
                label: "Recents"
                icon: Component { IconClock { size: 16; color: Theme.subtext } }
                onActivated: { menu.close(); root.recentsRequested() }
            }
            Entry {
                objectName: "zenMenu_network"
                label: "Connect to server…"
                icon: Component { IconGlobe { size: 16; color: Theme.subtext } }
                onActivated: { menu.close(); root.networkRequested() }
            }
            Rectangle {
                Layout.fillWidth: true
                Layout.topMargin: 2
                Layout.bottomMargin: 2
                implicitHeight: 1
                color: Qt.rgba(Theme.text.r, Theme.text.g, Theme.text.b, 0.08)
            }
            Entry {
                objectName: "zenMenu_settings"
                label: "Settings"
                icon: Component { IconSettings { size: 16; color: Theme.subtext } }
                onActivated: { menu.close(); root.settingsRequested() }
            }
        }
    }
}
