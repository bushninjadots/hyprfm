import QtQuick
import QtQuick.Layouts
import HyprFM

// Top of the Zen sidebar: window buttons, back / forward / up, and the
// compact-mode toggle. Empty space moves the window.
RowLayout {
    id: root

    property bool showWindowControls: false
    property string windowButtonLayout: ":minimize,maximize,close"
    property bool canGoBack: false
    property bool canGoForward: false
    property bool canGoUp: true

    signal backRequested()
    signal forwardRequested()
    signal upRequested()
    signal compactToggleRequested()
    signal closeRequested()
    signal minimizeRequested()
    signal maximizeRequested()

    readonly property var _parsedLayout: {
        const parts = (windowButtonLayout || ":minimize,maximize,close").split(":")
        const list = (s) => s ? s.split(",").map(b => b.trim()).filter(b => b !== "") : []
        return { left: list(parts[0]), right: list(parts.length > 1 ? parts[1] : "") }
    }

    spacing: 2
    implicitHeight: Theme.controlSize

    WindowControls {
        visible: buttons.length > 0
        buttons: root.showWindowControls ? root._parsedLayout.left : []
        onCloseRequested: root.closeRequested()
        onMinimizeRequested: root.minimizeRequested()
        onMaximizeRequested: root.maximizeRequested()
    }

    HoverRect {
        objectName: "zenBack"
        width: Theme.controlSize; height: Theme.controlSize
        hoverEnabled: root.canGoBack
        opacity: hoverEnabled ? 1.0 : 0.4
        tooltip: "Back"
        shortcut: "back"
        Accessible.role: Accessible.Button
        Accessible.name: "Back"
        onClicked: root.backRequested()
        IconChevronLeft { anchors.centerIn: parent; size: 18; color: Theme.text }
    }

    HoverRect {
        objectName: "zenForward"
        width: Theme.controlSize; height: Theme.controlSize
        hoverEnabled: root.canGoForward
        opacity: hoverEnabled ? 1.0 : 0.4
        tooltip: "Forward"
        shortcut: "forward"
        Accessible.role: Accessible.Button
        Accessible.name: "Forward"
        onClicked: root.forwardRequested()
        IconChevronRight { anchors.centerIn: parent; size: 18; color: Theme.text }
    }

    HoverRect {
        objectName: "zenUp"
        width: Theme.controlSize; height: Theme.controlSize
        hoverEnabled: root.canGoUp
        opacity: hoverEnabled ? 1.0 : 0.4
        tooltip: "Parent folder"
        shortcut: "parent"
        Accessible.role: Accessible.Button
        Accessible.name: "Parent folder"
        onClicked: root.upRequested()
        IconChevronUp { anchors.centerIn: parent; size: 18; color: Theme.text }
    }

    Item { Layout.fillWidth: true; implicitHeight: 1 }

    HoverRect {
        id: compactButton
        objectName: "zenCompactButton"
        width: Theme.controlSize; height: Theme.controlSize
        tooltip: "Compact mode"
        shortcut: "toggle_compact"
        Accessible.role: Accessible.Button
        Accessible.name: "Compact mode"
        onClicked: root.compactToggleRequested()
        IconPanelLeft { anchors.centerIn: parent; size: 18; color: compactButton.hovered ? Theme.accent : Theme.text }
    }

    WindowControls {
        visible: buttons.length > 0
        buttons: root.showWindowControls ? root._parsedLayout.right : []
        onCloseRequested: root.closeRequested()
        onMinimizeRequested: root.minimizeRequested()
        onMaximizeRequested: root.maximizeRequested()
    }
}
