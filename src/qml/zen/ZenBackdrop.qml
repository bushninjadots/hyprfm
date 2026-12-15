import QtQuick
import HyprFM

// What shows around the Zen sidebar and the content card. The plain theme
// for now; the workspace gradient and grain come with workspaces.
Rectangle {
    objectName: "zenBackdrop"
    color: Theme.containerColor(Theme.mantle, 0.85)
}
