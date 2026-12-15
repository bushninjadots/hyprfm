import QtQuick
import HyprFM

// Close / minimize / maximize buttons for one side of the window, in the
// order the "button_layout" setting lists them.
Row {
    id: root

    property var buttons: []
    property int buttonSize: Theme.controlSize

    signal closeRequested()
    signal minimizeRequested()
    signal maximizeRequested()

    spacing: 4

    Repeater {
        model: root.buttons
        delegate: HoverRect {
            required property string modelData
            objectName: "windowButton_" + modelData
            width: root.buttonSize; height: root.buttonSize
            tooltip: modelData === "close" ? "Close" : modelData === "minimize" ? "Minimize" : "Maximize"
            color: modelData === "close" && hovered
                ? Qt.rgba(Theme.error.r, Theme.error.g, Theme.error.b, 0.9)
                : (hovered ? Qt.rgba(Theme.text.r, Theme.text.g, Theme.text.b, 0.1) : "transparent")
            onClicked: {
                if (modelData === "close") root.closeRequested()
                else if (modelData === "minimize") root.minimizeRequested()
                else if (modelData === "maximize") root.maximizeRequested()
            }
            IconX { anchors.centerIn: parent; size: 14; color: parent.modelData === "close" && parent.hovered ? Theme.base : Theme.text; visible: parent.modelData === "close" }
            IconMinus { anchors.centerIn: parent; size: 14; color: Theme.text; visible: parent.modelData === "minimize" }
            IconSquare { anchors.centerIn: parent; size: 12; color: Theme.text; visible: parent.modelData === "maximize" }
        }
    }
}
