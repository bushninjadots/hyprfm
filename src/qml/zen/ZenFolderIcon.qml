import QtQuick
import HyprFM

// One line icon per kind of folder (Home, Downloads, Documents…), drawn in
// the UI's own stroke style so the sidebar reads at a glance. `kind` is the
// icon name ZenLogic.essentialTiles gives a path.
Item {
    id: root

    property string kind: "folder"
    property string path: ""
    property real size: 18
    property color color: Theme.text

    implicitWidth: size
    implicitHeight: size

    Loader {
        anchors.centerIn: parent
        sourceComponent: {
            if (root.path === "/")
                return driveIcon
            if (root.path.indexOf("://") > 0)
                return remoteIcon
            switch (root.kind) {
            case "go-home": return homeIcon
            case "folder-download": return downloadIcon
            case "folder-documents": return documentsIcon
            case "folder-pictures": return picturesIcon
            case "folder-music": return musicIcon
            case "folder-videos": return videosIcon
            case "user-desktop": return desktopIcon
            default: return folderIcon
            }
        }
    }

    Component { id: homeIcon; IconHome { size: root.size; color: root.color } }
    Component { id: downloadIcon; IconDownload { size: root.size; color: root.color } }
    Component { id: documentsIcon; IconFileText { size: root.size; color: root.color } }
    Component { id: picturesIcon; IconImage { size: root.size; color: root.color } }
    Component { id: musicIcon; IconMusic { size: root.size; color: root.color } }
    Component { id: videosIcon; IconVideo { size: root.size; color: root.color } }
    Component { id: desktopIcon; IconMonitor { size: root.size; color: root.color } }
    Component { id: driveIcon; IconHardDrive { size: root.size; color: root.color } }
    Component { id: remoteIcon; IconGlobe { size: root.size; color: root.color } }
    Component { id: folderIcon; IconFolder { size: root.size; color: root.color } }
}
