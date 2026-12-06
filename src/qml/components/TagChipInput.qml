import QtQuick
import HyprFM

// Chip input for tags. Type to filter known tags, Enter adds (a new name
// creates the tag), Backspace on an empty field selects the last chip and a
// second Backspace removes it, Left/Right walk the chips. A chip's colour is
// a label slot index: fill Theme.labelFill(slot), text Theme.labelText(slot),
// plus a dot in the slot colour. C on a focused chip moves it to the next slot.
FocusScope {
    id: root

    // [{ name, slot, tagId, count }]; count < total marks a tag only some of
    // the selected files carry.
    property var tags: []
    property int total: 1
    property var suggestions: []
    property bool readOnly: false
    property alias text: field.text
    readonly property alias inputItem: field

    signal tagAdded(string name)
    signal tagRemoved(string name)
    signal slotCycled(string name)

    property int _suggestion: -1
    readonly property var _matches: {
        const needle = field.text.trim().toLowerCase()
        if (needle === "")
            return []
        const taken = {}
        for (let i = 0; i < root.tags.length; ++i)
            taken[String(root.tags[i].name).toLowerCase()] = true
        const out = []
        for (let j = 0; j < root.suggestions.length && out.length < 6; ++j) {
            const name = String(root.suggestions[j])
            const key = name.toLowerCase()
            if (!taken[key] && key.indexOf(needle) >= 0)
                out.push(name)
        }
        return out
    }

    implicitHeight: column.implicitHeight
    implicitWidth: 240
    activeFocusOnTab: true

    Accessible.role: Accessible.Grouping
    Accessible.name: qsTr("Tags")

    function chipAt(index) {
        return index >= 0 && index < chipRepeater.count ? chipRepeater.itemAt(index) : null
    }

    function focusChip(index) {
        const chip = chipAt(index)
        if (chip)
            chip.forceActiveFocus()
        else
            field.forceActiveFocus()
    }

    function addCurrent() {
        if (root.readOnly)
            return
        const picked = root._suggestion >= 0 && root._suggestion < root._matches.length
            ? root._matches[root._suggestion]
            : field.text.trim()
        if (picked === "")
            return
        root.tagAdded(picked)
        field.text = ""
        root._suggestion = -1
    }

    function removeAt(index) {
        if (root.readOnly || index < 0 || index >= root.tags.length)
            return
        const name = root.tags[index].name
        // Keep focus inside the input: the chip is about to go away.
        if (index > 0)
            root.focusChip(index - 1)
        else
            field.forceActiveFocus()
        root.tagRemoved(name)
    }

    // Chips remove tags with Delete/Backspace; claim those so a window-level
    // Delete (trash) cannot act on the file selection behind the inspector.
    Keys.priority: Keys.BeforeItem
    Keys.onShortcutOverride: (event) => {
        // Only a focused chip consumes these; the text field keeps Backspace
        // and Delete for editing. Modified keys keep their window meaning.
        if (event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier))
            return
        if ((event.key === Qt.Key_Delete || event.key === Qt.Key_Backspace) && root._chipFocused())
            event.accepted = true
    }

    onActiveFocusChanged: if (activeFocus && !field.activeFocus && !root._chipFocused()) field.forceActiveFocus()

    function _chipFocused() {
        for (let i = 0; i < chipRepeater.count; ++i) {
            const chip = chipRepeater.itemAt(i)
            if (chip && chip.activeFocus)
                return true
        }
        return false
    }

    Column {
        id: column
        width: parent.width
        spacing: Theme.spacing / 2

        Flow {
            id: flow
            width: parent.width
            spacing: Theme.spacing / 2

            Repeater {
                id: chipRepeater
                model: root.tags

                Rectangle {
                    id: chip
                    required property var modelData
                    required property int index
                    readonly property int slot: Number(modelData.slot) || 0
                    readonly property bool partial: (modelData.count || root.total) < root.total
                    objectName: "tagChip_" + modelData.name

                    height: Theme.compactControlSize
                    width: chipRow.implicitWidth + Theme.spacing * 1.5
                    radius: height / 2
                    color: Theme.labelFill(slot)
                    border.width: activeFocus ? 2 : 0
                    border.color: Theme.focusRing

                    Accessible.role: Accessible.Button
                    Accessible.name: (partial
                        ? qsTr("Tag %1, on %2 of %3 files").arg(modelData.name).arg(modelData.count).arg(root.total)
                        : qsTr("Tag %1").arg(modelData.name))
                        + (root.readOnly ? "" : qsTr(". Press Delete to remove"))
                    Accessible.focusable: true

                    Keys.onPressed: (event) => {
                        if (event.key === Qt.Key_Left) {
                            root.focusChip(chip.index - 1 >= 0 ? chip.index - 1 : 0)
                        } else if (event.key === Qt.Key_Right) {
                            if (chip.index + 1 < chipRepeater.count)
                                root.focusChip(chip.index + 1)
                            else
                                field.forceActiveFocus()
                        } else if (event.key === Qt.Key_Delete || event.key === Qt.Key_Backspace) {
                            root.removeAt(chip.index)
                        } else if (event.key === Qt.Key_C && !root.readOnly) {
                            root.slotCycled(chip.modelData.name)
                        } else if (event.key === Qt.Key_Escape) {
                            field.forceActiveFocus()
                        } else {
                            return
                        }
                        event.accepted = true
                    }

                    // Tier 2 motion: scale + fade on arrival; a 100 ms fade only
                    // under reduced motion (durations are 0 when animations are off).
                    transform: Scale {
                        id: chipScale
                        origin.x: chip.width / 2
                        origin.y: chip.height / 2
                    }
                    ParallelAnimation {
                        id: arrive
                        NumberAnimation { target: chip; property: "opacity"; from: 0; to: 1; duration: Theme.reducedMotion ? Math.min(Theme.animDurationFast, 100) : Theme.animDurationFast }
                        NumberAnimation { target: chipScale; properties: "xScale,yScale"; from: Theme.reducedMotion ? 1 : 0.92; to: 1; duration: Theme.animDurationFast; easing.type: Theme.animEasingEnter }
                    }
                    Component.onCompleted: arrive.start()

                    Row {
                        id: chipRow
                        anchors.centerIn: parent
                        spacing: Theme.spacing / 2

                        Rectangle {
                            width: Math.round(8 * Theme.uiScale)
                            height: width
                            radius: width / 2
                            anchors.verticalCenter: parent.verticalCenter
                            color: Theme.labelPalette.length === 8 ? Theme.labelPalette[chip.slot % 8] : Theme.accent
                            Accessible.ignored: true
                        }
                        Text {
                            text: chip.modelData.name
                            color: Theme.labelText(chip.slot)
                            font.pointSize: Theme.fontSmall
                            anchors.verticalCenter: parent.verticalCenter
                            Accessible.ignored: true
                        }
                        Text {
                            visible: chip.partial
                            text: chip.modelData.count + "/" + root.total
                            color: Theme.labelText(chip.slot)
                            font.pointSize: Theme.fontSmall
                            font.italic: true
                            anchors.verticalCenter: parent.verticalCenter
                            Accessible.ignored: true
                        }
                        Text {
                            visible: !root.readOnly
                            text: "×"
                            color: Theme.labelText(chip.slot)
                            font.pointSize: Theme.fontNormal
                            anchors.verticalCenter: parent.verticalCenter
                            Accessible.ignored: true

                            MouseArea {
                                anchors.fill: parent
                                anchors.margins: -4
                                cursorShape: Qt.PointingHandCursor
                                onClicked: root.removeAt(chip.index)
                            }
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        z: -1
                        onClicked: chip.forceActiveFocus()
                    }
                }
            }

            Item {
                id: fieldBox
                visible: !root.readOnly
                height: Theme.compactControlSize
                width: Math.min(flow.width, Math.round(160 * Theme.uiScale))

                TextInput {
                    id: field
                    objectName: "tagInput"
                    anchors.fill: parent
                    anchors.leftMargin: Theme.spacing / 2
                    verticalAlignment: TextInput.AlignVCenter
                    color: Theme.text
                    selectionColor: Theme.selection
                    selectedTextColor: Theme.text
                    font.pointSize: Theme.fontSmall
                    clip: true
                    focus: true
                    readOnly: root.readOnly
                    activeFocusOnTab: false

                    Accessible.role: Accessible.EditableText
                    Accessible.name: qsTr("Add a tag")
                    Accessible.description: root._matches.length
                        ? qsTr("%1 suggestions, Down to choose").arg(root._matches.length) : ""

                    onTextChanged: root._suggestion = -1

                    Keys.onPressed: (event) => {
                        if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                            root.addCurrent()
                        } else if (event.key === Qt.Key_Backspace && field.text === "" && chipRepeater.count) {
                            root.focusChip(chipRepeater.count - 1)
                        } else if (event.key === Qt.Key_Left && field.cursorPosition === 0 && chipRepeater.count) {
                            root.focusChip(chipRepeater.count - 1)
                        } else if (event.key === Qt.Key_Down && root._matches.length) {
                            root._suggestion = Math.min(root._suggestion + 1, root._matches.length - 1)
                        } else if (event.key === Qt.Key_Up && root._suggestion >= 0) {
                            root._suggestion -= 1
                        } else if (event.key === Qt.Key_Escape && field.text !== "") {
                            field.text = ""
                        } else {
                            return
                        }
                        event.accepted = true
                    }

                    Text {
                        anchors.fill: parent
                        verticalAlignment: Text.AlignVCenter
                        visible: field.text === "" && !field.activeFocus
                        text: root.tags.length ? qsTr("Add tag…") : qsTr("No tags — type to add")
                        color: Theme.muted
                        font: field.font
                        Accessible.ignored: true
                    }
                }

                Rectangle {
                    anchors.fill: parent
                    radius: Theme.radiusSmall
                    color: "transparent"
                    border.width: field.activeFocus ? 2 : 1
                    border.color: field.activeFocus ? Theme.focusRing : Theme.overlay
                }
            }
        }

        Text {
            visible: root.readOnly && root.tags.length === 0
            text: qsTr("No tags")
            color: Theme.muted
            font.pointSize: Theme.fontSmall
        }

        Column {
            id: suggestionList
            width: parent.width
            visible: field.activeFocus && root._matches.length > 0

            Repeater {
                model: suggestionList.visible ? root._matches : []

                Rectangle {
                    id: suggestion
                    required property var modelData
                    required property int index
                    width: suggestionList.width
                    height: Theme.compactControlSize
                    radius: Theme.radiusSmall
                    color: index === root._suggestion ? Theme.selection : "transparent"
                    Accessible.role: Accessible.ListItem
                    Accessible.name: modelData

                    Text {
                        anchors.fill: parent
                        anchors.leftMargin: Theme.spacing
                        verticalAlignment: Text.AlignVCenter
                        text: suggestion.modelData
                        color: Theme.text
                        font.pointSize: Theme.fontSmall
                        elide: Text.ElideRight
                    }
                    MouseArea {
                        anchors.fill: parent
                        onClicked: {
                            root._suggestion = suggestion.index
                            root.addCurrent()
                            field.forceActiveFocus()
                        }
                    }
                }
            }
        }
    }
}
