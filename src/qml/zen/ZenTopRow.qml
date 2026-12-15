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

    // Narrow sidebars: buttons shrink first, then "up" steps aside (the
    // parent folder is still Alt+Up and the address bar), so nothing overlaps.
    readonly property int windowButtonCount: showWindowControls
        ? _parsedLayout.left.length + _parsedLayout.right.length : 0
    function _needed(size, navButtons) {
        const n = navButtons + 1 + windowButtonCount
        return n * size + (n - 1) * spacing + (windowButtonCount > 0 ? 4 : 0)
    }
    // The width the sidebar gives the row (not the row's own width, which
    // grows with its buttons).
    property real availableWidth: width
    readonly property int buttonSize: _needed(Theme.controlSize, 3) <= availableWidth
        ? Theme.controlSize : Theme.compactControlSize
    readonly property bool showUp: _needed(Theme.compactControlSize, 3) <= availableWidth
    readonly property int iconSize: buttonSize < Theme.controlSize ? 16 : 18

    spacing: 2
    implicitHeight: buttonSize

    WindowControls {
        visible: buttons.length > 0
        buttonSize: root.buttonSize
        buttons: root.showWindowControls ? root._parsedLayout.left : []
        onCloseRequested: root.closeRequested()
        onMinimizeRequested: root.minimizeRequested()
        onMaximizeRequested: root.maximizeRequested()
    }

    HoverRect {
        objectName: "zenBack"
        width: root.buttonSize; height: root.buttonSize
        hoverEnabled: root.canGoBack
        opacity: hoverEnabled ? 1.0 : 0.4
        tooltip: "Back"
        shortcut: "back"
        Accessible.role: Accessible.Button
        Accessible.name: "Back"
        onClicked: root.backRequested()
        IconChevronLeft { anchors.centerIn: parent; size: root.iconSize; color: Theme.text }
    }

    HoverRect {
        objectName: "zenForward"
        width: root.buttonSize; height: root.buttonSize
        hoverEnabled: root.canGoForward
        opacity: hoverEnabled ? 1.0 : 0.4
        tooltip: "Forward"
        shortcut: "forward"
        Accessible.role: Accessible.Button
        Accessible.name: "Forward"
        onClicked: root.forwardRequested()
        IconChevronRight { anchors.centerIn: parent; size: root.iconSize; color: Theme.text }
    }

    HoverRect {
        objectName: "zenUp"
        visible: root.showUp
        width: root.buttonSize; height: root.buttonSize
        hoverEnabled: root.canGoUp
        opacity: hoverEnabled ? 1.0 : 0.4
        tooltip: "Parent folder"
        shortcut: "parent"
        Accessible.role: Accessible.Button
        Accessible.name: "Parent folder"
        onClicked: root.upRequested()
        IconChevronUp { anchors.centerIn: parent; size: root.iconSize; color: Theme.text }
    }

    Item { Layout.fillWidth: true; implicitHeight: 1 }

    HoverRect {
        id: compactButton
        objectName: "zenCompactButton"
        width: root.buttonSize; height: root.buttonSize
        tooltip: "Compact mode"
        shortcut: "toggle_compact"
        Accessible.role: Accessible.Button
        Accessible.name: "Compact mode"
        onClicked: root.compactToggleRequested()
        IconPanelLeft { anchors.centerIn: parent; size: root.iconSize; color: compactButton.hovered ? Theme.accent : Theme.text }
    }

    WindowControls {
        visible: buttons.length > 0
        buttonSize: root.buttonSize
        buttons: root.showWindowControls ? root._parsedLayout.right : []
        onCloseRequested: root.closeRequested()
        onMinimizeRequested: root.minimizeRequested()
        onMaximizeRequested: root.maximizeRequested()
    }
}
