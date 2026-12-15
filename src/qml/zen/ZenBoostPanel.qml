import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import HyprFM
import Quill as Q
import "ZenLogic.mjs" as ZenLogic

// Zen Boost editor for the open folder: colours (tint + border), text,
// layout, light/dark, Focus and Zap. Every change saves at once; an
// inherited Boost becomes the folder's own on the first change.
Popup {
    id: popup

    required property var controller
    required property var window

    readonly property var own: controller.ownBoost
    readonly property var eff: controller.effective
    // "Change with wallpaper": swatches save theme slots ("@labelN") that
    // Matugen recolours with the wallpaper; off saves fixed colours. On
    // unless this folder's colours are already fixed.
    property var _followChoice: null
    readonly property bool followWallpaper: _followChoice !== null
        ? _followChoice : !(_isFixed(eff.tint) || _isFixed(eff.borderColor))
    function _isFixed(v) {
        return !!v && String(v).charAt(0) === "#"
    }
    function _slotValue(index, colour) {
        return followWallpaper ? "@label" + index : String(colour)
    }
    function _isChosen(value, index, colour) {
        if (!value)
            return false
        return value === "@label" + index || (_isFixed(value) && Qt.colorEqual(value, colour))
    }
    // Turns the colours already picked into theme slots or fixed colours.
    function _setFollow(on) {
        _followChoice = on
        const palette = Theme.swatchPalette
        const changes = {}
        for (const key of ["tint", "borderColor"]) {
            const v = eff[key]
            if (!v)
                continue
            if (on && _isFixed(v)) {
                for (let i = 0; i < palette.length; ++i) {
                    if (Qt.colorEqual(palette[i], v)) {
                        changes[key] = "@label" + i
                        break
                    }
                }
            } else if (!on && !_isFixed(v)) {
                const hex = ZenLogic.resolveBoostColour(v, palette)
                if (hex)
                    changes[key] = hex
            }
        }
        if (Object.keys(changes).length > 0)
            controller.update(changes)
    }
    readonly property string folderName: {
        const p = controller.path;
        if (p === fsModel.homePath())
            return "Home";
        return _baseName(p);
    }
    function _baseName(p) {
        const t = String(p).replace(/[/]+$/, "");
        return t.substring(t.lastIndexOf("/") + 1) || t;
    }

    width: Math.min(340 * Theme.uiScale, window.width - 24)
    height: Math.min(body.implicitHeight + footer.implicitHeight + 10 + topPadding + bottomPadding, window.height - 24)
    padding: 14
    modal: false
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    background: Rectangle {
        radius: Theme.radiusLarge
        color: Theme.containerColor(Theme.mantle, 0.97)
        border.width: Math.max(1, Theme.zenBorderWidth)
        border.color: Theme.zenBorder
    }

    component SectionHeader: RowLayout {
        id: sh
        property string title
        property bool canReset: false
        signal reset
        Layout.fillWidth: true
        Layout.topMargin: 6
        Text {
            text: sh.title
            color: Theme.subtext
            font.pointSize: Theme.fontSmall
            font.weight: Font.DemiBold
            font.capitalization: Font.AllUppercase
            Layout.fillWidth: true
        }
        Text {
            visible: sh.canReset
            text: "Reset"
            color: Theme.accent
            font.pointSize: Theme.fontSmall
            Accessible.role: Accessible.Button
            Accessible.name: "Reset " + sh.title
            TapHandler {
                onTapped: sh.reset()
            }
        }
    }

    component Swatch: Rectangle {
        id: sw
        property color swatch: "transparent"
        property bool chosen: false
        property string label: ""
        signal picked
        width: 24 * Theme.uiScale
        height: width
        radius: width / 2
        color: swatch
        border.width: chosen ? 2 : 1
        border.color: chosen ? Theme.text : Qt.rgba(Theme.text.r, Theme.text.g, Theme.text.b, 0.25)
        Accessible.role: Accessible.Button
        Accessible.name: label
        TapHandler {
            onTapped: sw.picked()
        }
    }

    component Choice: Rectangle {
        id: ch
        property string text
        property bool chosen: false
        signal picked
        Layout.fillWidth: true
        implicitHeight: Theme.compactControlSize
        radius: Theme.radiusMedium
        color: chosen ? Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.26) : chHover.hovered ? Qt.rgba(Theme.text.r, Theme.text.g, Theme.text.b, 0.1) : "transparent"
        border.width: 1
        border.color: chosen ? Theme.accent : Qt.rgba(Theme.text.r, Theme.text.g, Theme.text.b, 0.15)
        Accessible.role: Accessible.RadioButton
        Accessible.name: text
        Accessible.checked: chosen
        Text {
            anchors.centerIn: parent
            text: ch.text
            color: Theme.text
            font.pointSize: Theme.fontSmall
        }
        HoverHandler {
            id: chHover
        }
        TapHandler {
            onTapped: ch.picked()
        }
    }

    contentItem: ColumnLayout {
        spacing: 10

        Flickable {
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: width
            contentHeight: body.implicitHeight
            boundsBehavior: Flickable.StopAtBounds

            ColumnLayout {
                id: body
                objectName: "zenBoostPanel"
                width: parent.width
                spacing: 8

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    IconZap {
                        size: 18
                        color: popup.controller.boosted ? Theme.accent : Theme.subtext
                    }
                    Text {
                        Layout.fillWidth: true
                        text: popup.folderName
                        elide: Text.ElideMiddle
                        textFormat: Text.PlainText
                        color: Theme.text
                        font.pointSize: Theme.fontLarge
                        font.weight: Font.DemiBold
                    }
                }
                Text {
                    objectName: "boostInheritedNote"
                    visible: popup.controller.inherited
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    text: "Inherited from " + popup._baseName(popup.controller.sourcePath) + ". Changing anything gives this folder its own Boost."
                    color: Theme.subtext
                    font.pointSize: Theme.fontSmall
                }
                Q.Toggle {
                    objectName: "boostThisFolderOnly"
                    Layout.fillWidth: true
                    label: "This folder only (not subfolders)"
                    checked: popup.own.thisFolderOnly === true
                    onToggled: value => popup.controller.update({
                            thisFolderOnly: value ? true : null
                        })
                }

                SectionHeader {
                    title: "Colours"
                    canReset: !!popup.own.tint || !!popup.own.borderColor
                    onReset: popup.controller.resetSection("colours")
                }
                Q.Toggle {
                    objectName: "boostFollowWallpaper"
                    Layout.fillWidth: true
                    label: "Change with wallpaper"
                    checked: popup.followWallpaper
                    onToggled: value => popup._setFollow(value)
                }
                Flow {
                    Layout.fillWidth: true
                    spacing: 8
                    Repeater {
                        model: Theme.swatchPalette
                        delegate: Swatch {
                            required property var modelData
                            required property int index
                            objectName: "boostTintSwatch_" + index
                            swatch: modelData
                            label: "Tint " + (index + 1)
                            chosen: popup._isChosen(popup.eff.tint, index, modelData)
                            onPicked: popup.controller.update({
                                tint: popup._slotValue(index, modelData),
                                tintStrength: popup.eff.tintStrength !== undefined ? popup.eff.tintStrength : 0.6
                            })
                        }
                    }
                }
                Q.Slider {
                    objectName: "boostTintStrength"
                    Layout.fillWidth: true
                    enabled: !!popup.eff.tint
                    label: "Tint strength (%)"
                    from: 10
                    to: 100
                    stepSize: 5
                    showValue: true
                    value: Math.round((popup.eff.tintStrength !== undefined ? popup.eff.tintStrength : 0.6) * 100)
                    onMoved: v => popup.controller.update({
                            tintStrength: v / 100
                        })
                }
                Text {
                    text: "Border"
                    color: Theme.subtext
                    font.pointSize: Theme.fontSmall
                }
                Flow {
                    Layout.fillWidth: true
                    spacing: 8
                    Choice {
                        objectName: "boostBorderAuto"
                        width: 46 * Theme.uiScale
                        text: "Auto"
                        chosen: !popup.eff.borderColor
                        onPicked: popup.controller.update({
                            borderColor: null
                        })
                    }
                    Repeater {
                        model: Theme.swatchPalette
                        delegate: Swatch {
                            required property var modelData
                            required property int index
                            objectName: "boostBorderSwatch_" + index
                            swatch: modelData
                            label: "Border colour " + (index + 1)
                            chosen: popup._isChosen(popup.eff.borderColor, index, modelData)
                            onPicked: popup.controller.update({
                                borderColor: popup._slotValue(index, modelData)
                            })
                        }
                    }
                }

                SectionHeader {
                    title: "Text"
                    canReset: !!popup.own.fontFamily || popup.own.textScale !== undefined
                    onReset: popup.controller.resetSection("text")
                }
                Q.Dropdown {
                    objectName: "boostFont"
                    Layout.fillWidth: true
                    label: "Font"
                    previewFont: true
                    model: ["Default"].concat(config.availableFonts)
                    currentIndex: popup.eff.fontFamily ? Math.max(0, model.indexOf(popup.eff.fontFamily)) : 0
                    onSelected: (index, value) => popup.controller.update({
                            fontFamily: index === 0 ? null : value
                        })
                }
                Q.Slider {
                    objectName: "boostTextScale"
                    Layout.fillWidth: true
                    label: "Text size (%)"
                    from: 85
                    to: 130
                    stepSize: 5
                    showValue: true
                    value: Math.round((popup.eff.textScale || 1) * 100)
                    onMoved: v => popup.controller.update({
                            textScale: v === 100 ? null : v / 100
                        })
                }

                SectionHeader {
                    title: "Layout"
                    canReset: !!popup.own.viewMode || !!popup.own.sortBy || popup.own.sortAscending !== undefined || !!popup.own.gridColumns
                    onReset: popup.controller.resetSection("layout")
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    Repeater {
                        model: [
                            {
                                mode: "grid",
                                name: "Grid"
                            },
                            {
                                mode: "detailed",
                                name: "List"
                            },
                            {
                                mode: "miller",
                                name: "Columns"
                            }
                        ]
                        delegate: Choice {
                            required property var modelData
                            objectName: "boostView_" + modelData.mode
                            text: modelData.name
                            chosen: popup.eff.viewMode === modelData.mode
                            onPicked: popup.controller.update({
                                viewMode: modelData.mode
                            })
                        }
                    }
                }
                Q.Dropdown {
                    id: sortChoice
                    objectName: "boostSort"
                    Layout.fillWidth: true
                    label: "Sort by"
                    readonly property var keys: ["", "name", "size", "modified", "type"]
                    model: ["Folder default", "Name", "Size", "Date modified", "Type"]
                    currentIndex: Math.max(0, keys.indexOf(popup.eff.sortBy || ""))
                    onSelected: (index, value) => popup.controller.update({
                            sortBy: index === 0 ? null : sortChoice.keys[index]
                        })
                }
                Q.Button {
                    objectName: "boostSaveLayout"
                    Layout.fillWidth: true
                    variant: "secondary"
                    size: "small"
                    text: "Keep this folder's current view"
                    onClicked: {
                        if (!popup.controller.boosted || popup.controller.inherited)
                            popup.controller.update({});
                        popup.controller.saveCurrentLayout();
                    }
                }

                SectionHeader {
                    title: "Light or dark"
                    canReset: !!popup.own.scheme
                    onReset: popup.controller.resetSection("scheme")
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    Repeater {
                        model: [
                            {
                                key: "",
                                name: "Follow app"
                            },
                            {
                                key: "light",
                                name: "Light"
                            },
                            {
                                key: "dark",
                                name: "Dark"
                            }
                        ]
                        delegate: Choice {
                            required property var modelData
                            objectName: "boostScheme_" + (modelData.key || "follow")
                            text: modelData.name
                            chosen: (popup.eff.scheme || "") === modelData.key
                            onPicked: popup.controller.update({
                                scheme: modelData.key || null
                            })
                        }
                    }
                }

                SectionHeader {
                    title: "Focus"
                }
                Q.Toggle {
                    objectName: "boostFocus"
                    Layout.fillWidth: true
                    label: "Hide the sidebar and toolbar here"
                    checked: popup.eff.focus === true
                    onToggled: value => popup.controller.update({
                            focus: value ? true : null
                        })
                }

                SectionHeader {
                    title: "Zap (hide files)"
                    canReset: (popup.own.zapPatterns || []).length > 0 || (popup.own.zapPaths || []).length > 0
                    onReset: popup.controller.resetSection("zap")
                }
                Flow {
                    Layout.fillWidth: true
                    spacing: 6
                    visible: (popup.eff.zapPatterns || []).length > 0
                    Repeater {
                        model: popup.eff.zapPatterns || []
                        delegate: Rectangle {
                            id: chip
                            required property var modelData
                            height: Theme.compactControlSize * 0.8
                            width: chipText.implicitWidth + 32
                            radius: height / 2
                            color: Qt.rgba(Theme.text.r, Theme.text.g, Theme.text.b, 0.08)
                            border.width: 1
                            border.color: Theme.zenBorder
                            Text {
                                id: chipText
                                anchors.left: parent.left
                                anchors.leftMargin: 10
                                anchors.verticalCenter: parent.verticalCenter
                                text: chip.modelData
                                textFormat: Text.PlainText
                                color: Theme.text
                                font.pointSize: Theme.fontSmall
                            }
                            IconX {
                                anchors.right: parent.right
                                anchors.rightMargin: 8
                                anchors.verticalCenter: parent.verticalCenter
                                size: 11
                                color: Theme.subtext
                                Accessible.role: Accessible.Button
                                Accessible.name: "Stop hiding " + chip.modelData
                                TapHandler {
                                    onTapped: {
                                        const left = (popup.eff.zapPatterns || []).filter(p => p !== chip.modelData);
                                        popup.controller.update({
                                            zapPatterns: left.length > 0 ? left : null
                                        });
                                    }
                                }
                            }
                        }
                    }
                }
                Q.TextField {
                    objectName: "boostZapPattern"
                    Layout.fillWidth: true
                    placeholder: "Hide names like *.log, then Enter"
                    onSubmitted: value => {
                        const pattern = value.trim();
                        if (pattern === "")
                            return;
                        const list = (popup.eff.zapPatterns || []).slice();
                        if (list.indexOf(pattern) < 0)
                            list.push(pattern);
                        popup.controller.update({
                            zapPatterns: list
                        });
                        text = "";
                    }
                }
                Q.Button {
                    objectName: "boostPickZap"
                    Layout.fillWidth: true
                    variant: "secondary"
                    size: "small"
                    text: "Pick files to zap"
                    onClicked: {
                        popup.close();
                        popup.window.startZapMode();
                    }
                }
                Repeater {
                    model: popup.own.zapPaths || []
                    delegate: RowLayout {
                        id: zapRow
                        required property var modelData
                        Layout.fillWidth: true
                        Text {
                            Layout.fillWidth: true
                            text: popup._baseName(zapRow.modelData)
                            textFormat: Text.PlainText
                            elide: Text.ElideMiddle
                            color: Theme.subtext
                            font.pointSize: Theme.fontSmall
                        }
                        Text {
                            text: "Unzap"
                            color: Theme.accent
                            font.pointSize: Theme.fontSmall
                            Accessible.role: Accessible.Button
                            Accessible.name: "Unzap " + popup._baseName(zapRow.modelData)
                            TapHandler {
                                onTapped: popup.controller.unzapPath(zapRow.modelData)
                            }
                        }
                    }
                }
            }
        }

        // Stays in view however far the sections scroll.
        Q.Button {
            id: footer
            objectName: "boostRemove"
            Layout.fillWidth: true
            visible: popup.controller.boosted
            variant: "danger"
            text: popup.controller.inherited ? "Remove " + popup._baseName(popup.controller.sourcePath) + "'s Boost" : "Remove Boost"
            onClicked: popup.controller.removeBoost()
        }
    }
}
