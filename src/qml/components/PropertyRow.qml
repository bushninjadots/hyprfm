import QtQuick
import QtQuick.Layouts
import HyprFM
import Quill as Q

// One typed key/value row. Tab walks rows; Enter (or a click) edits the value,
// Enter commits, Esc reverts and returns to the row, Delete on the row clears
// the value. Text takes Shift+Enter for a new line. Types match the store:
// text, number, boolean, date and enum (options [{value, label, slot}]).
// A plain Item, not a FocusScope: focusing the row must not re-enter the editor.
Item {
    id: root

    property string propertyKey: ""
    property string label: propertyKey
    property string type: "text"
    property var value: undefined
    property bool mixed: false
    property var options: []
    property bool readOnly: false

    signal committed(var value)
    signal cleared()

    readonly property bool hasValue: value !== undefined && value !== null && String(value) !== ""
    readonly property bool editing: editorLoader.item ? editorLoader.item.activeFocus || (editorLoader.item.editing === true) : false
    readonly property string displayValue: {
        if (root.mixed)
            return qsTr("Mixed")
        if (!root.hasValue)
            return qsTr("Not set")
        if (root.type === "boolean")
            return root.value === true || root.value === 1 || root.value === "true" ? qsTr("Yes") : qsTr("No")
        if (root.type === "enum")
            return root.optionLabel(root.value)
        if (root.type === "date") {
            const m = /^(\d{4})-(\d{2})-(\d{2})/.exec(String(root.value))
            return m ? new Date(Number(m[1]), Number(m[2]) - 1, Number(m[3])).toLocaleDateString(Qt.locale(), Locale.ShortFormat) : String(root.value)
        }
        return String(root.value)
    }

    implicitHeight: Math.max(Theme.compactControlSize, layout.implicitHeight) + Theme.spacing / 2
    implicitWidth: 260
    Layout.fillWidth: true
    activeFocusOnTab: true

    Accessible.role: Accessible.Row
    Accessible.name: qsTr("%1: %2").arg(root.label).arg(root.displayValue)
    Accessible.description: root.readOnly ? qsTr("Read-only") : qsTr("Press Enter to edit, Delete to clear")
    Accessible.focusable: true

    function optionLabel(v) {
        for (let i = 0; i < root.options.length; ++i)
            if (String(root.options[i].value) === String(v))
                return root.options[i].label || String(v)
        return String(v)
    }
    function optionSlot(v) {
        for (let i = 0; i < root.options.length; ++i)
            if (String(root.options[i].value) === String(v))
                return Number(root.options[i].slot) || 0
        return -1
    }

    function beginEdit() {
        if (root.readOnly)
            return
        if (root.type === "boolean") {
            root.commit(!(root.value === true || root.value === 1 || root.value === "true"))
            return
        }
        const editor = editorLoader.item
        if (!editor)
            return
        if (typeof editor.startEdit === "function")
            editor.startEdit()
        else
            editor.forceActiveFocus()
        if (root.type === "enum")
            editor.dropdownOpen = true
    }

    function endEdit() {
        root.forceActiveFocus()
    }

    // Programmatic entry point (tests, Quick Preview fast keys).
    function commit(v) {
        if (root.readOnly)
            return
        if (v === undefined || v === null || String(v) === "")
            root.cleared()
        else
            root.committed(v)
    }

    // Delete (clear) and Space (boolean toggle) belong to the row while it has
    // focus, not to the window's trash / quick-preview shortcuts.
    Keys.priority: Keys.BeforeItem
    Keys.onShortcutOverride: (event) => {
        if (root.editing)
            return
        if (event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier))
            return
        if (event.key === Qt.Key_Delete || event.key === Qt.Key_Backspace
                || (event.key === Qt.Key_Space && root.type === "boolean"))
            event.accepted = true
    }
    Keys.onPressed: (event) => {
        if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter || (event.key === Qt.Key_Space && root.type === "boolean")) {
            root.beginEdit()
            event.accepted = true
        } else if ((event.key === Qt.Key_Delete || event.key === Qt.Key_Backspace) && !root.readOnly && (root.hasValue || root.mixed)) {
            root.cleared()
            event.accepted = true
        }
    }

    Rectangle {
        anchors.fill: parent
        radius: Theme.radiusSmall
        color: rowMouse.containsMouse && !root.readOnly ? Theme.surface : "transparent"
        border.width: root.activeFocus && !root.editing ? 2 : 0
        border.color: Theme.focusRing
    }

    MouseArea {
        id: rowMouse
        anchors.fill: parent
        hoverEnabled: true
        onClicked: {
            root.forceActiveFocus()
            root.beginEdit()
        }
    }

    RowLayout {
        id: layout
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        anchors.leftMargin: Theme.spacing / 2
        anchors.rightMargin: Theme.spacing / 2
        spacing: Theme.spacing

        Text {
            Layout.preferredWidth: Math.round(parent.width * 0.36)
            Layout.alignment: Qt.AlignTop
            Layout.topMargin: Math.round((Theme.compactControlSize - implicitHeight) / 2)
            text: root.label
            color: Theme.subtext
            font.pointSize: Theme.fontSmall
            elide: Text.ElideRight
            Accessible.ignored: true
        }

        Loader {
            id: editorLoader
            Layout.fillWidth: true
            Layout.preferredHeight: item ? item.implicitHeight : Theme.compactControlSize
            sourceComponent: root.type === "date" ? dateEditor
                : root.type === "enum" ? enumEditor
                : root.type === "boolean" ? boolEditor
                : root.type === "number" ? numberEditor
                : textEditor
        }
    }

    Component {
        id: textEditor
        Item {
            id: textBox
            property bool editing: edit.activeFocus
            // Grows with the text up to 6 lines, then scrolls. The font is set
            // in points, so font.pixelSize is -1: measure the line instead.
            implicitHeight: editing
                ? Math.max(Theme.compactControlSize, Math.min(edit.contentHeight, lineMetrics.height * 6) + Theme.spacing)
                : Theme.compactControlSize

            FontMetrics {
                id: lineMetrics
                font: edit.font
            }

            function startEdit() {
                edit.text = root.mixed || !root.hasValue ? "" : String(root.value)
                edit.forceActiveFocus()
                edit.selectAll()
            }

            Text {
                anchors.fill: parent
                visible: !textBox.editing
                verticalAlignment: Text.AlignVCenter
                text: root.displayValue
                color: root.hasValue && !root.mixed ? Theme.text : Theme.muted
                font.italic: root.mixed
                font.pointSize: Theme.fontSmall
                elide: Text.ElideRight
                maximumLineCount: 1
                Accessible.ignored: true
            }

            Flickable {
                anchors.fill: parent
                visible: textBox.editing
                contentHeight: edit.contentHeight
                clip: true
                interactive: contentHeight > height

                TextEdit {
                    id: edit
                    objectName: "propertyTextEditor_" + root.propertyKey
                    width: parent.width
                    wrapMode: TextEdit.Wrap
                    color: Theme.text
                    selectionColor: Theme.selection
                    selectedTextColor: Theme.text
                    font.pointSize: Theme.fontSmall
                    activeFocusOnTab: false
                    Accessible.role: Accessible.EditableText
                    Accessible.name: root.label

                    Keys.onPressed: (event) => {
                        if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter) && !(event.modifiers & Qt.ShiftModifier)) {
                            const v = edit.text
                            root.endEdit()
                            if (v !== (root.hasValue ? String(root.value) : "") || root.mixed)
                                root.commit(v)
                            event.accepted = true
                        } else if (event.key === Qt.Key_Escape) {
                            edit.text = root.hasValue ? String(root.value) : ""
                            root.endEdit()
                            event.accepted = true
                        }
                    }
                }
            }

            Rectangle {
                anchors.fill: parent
                visible: textBox.editing
                radius: Theme.radiusSmall
                color: "transparent"
                border.width: 2
                border.color: Theme.focusRing
            }
        }
    }

    Component {
        id: numberEditor
        Item {
            id: numberBox
            property bool editing: numberInput.activeFocus
            implicitHeight: Theme.compactControlSize

            function startEdit() {
                numberInput.text = root.mixed || !root.hasValue ? "" : String(root.value)
                numberInput.forceActiveFocus()
                numberInput.selectAll()
            }

            Text {
                anchors.fill: parent
                visible: !numberBox.editing
                verticalAlignment: Text.AlignVCenter
                text: root.displayValue
                color: root.hasValue && !root.mixed ? Theme.text : Theme.muted
                font.italic: root.mixed
                font.pointSize: Theme.fontSmall
                Accessible.ignored: true
            }

            TextInput {
                id: numberInput
                objectName: "propertyNumberEditor_" + root.propertyKey
                anchors.fill: parent
                anchors.leftMargin: Theme.spacing / 2
                visible: numberBox.editing
                verticalAlignment: TextInput.AlignVCenter
                color: Theme.text
                font.pointSize: Theme.fontSmall
                validator: DoubleValidator { notation: DoubleValidator.StandardNotation }
                activeFocusOnTab: false
                Accessible.role: Accessible.EditableText
                Accessible.name: root.label

                Keys.onPressed: (event) => {
                    if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                        const t = numberInput.text.trim()
                        root.endEdit()
                        if (t === "")
                            root.commit(undefined)
                        else if (Number(t) !== Number(root.value) || root.mixed)
                            root.commit(Number(t))
                        event.accepted = true
                    } else if (event.key === Qt.Key_Escape) {
                        root.endEdit()
                        event.accepted = true
                    }
                }
            }

            Rectangle {
                anchors.fill: parent
                visible: numberBox.editing
                radius: Theme.radiusSmall
                color: "transparent"
                border.width: 2
                border.color: Theme.focusRing
            }
        }
    }

    Component {
        id: boolEditor
        Item {
            id: boolBox
            implicitHeight: Theme.compactControlSize
            readonly property bool on: root.value === true || root.value === 1 || root.value === "true"

            Row {
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.spacing / 2
                Rectangle {
                    width: Math.round(16 * Theme.uiScale)
                    height: width
                    radius: Theme.radiusSmall
                    color: boolBox.on && !root.mixed ? Theme.accent : "transparent"
                    border.width: 1
                    border.color: Theme.subtext
                    anchors.verticalCenter: parent.verticalCenter
                    Text {
                        anchors.centerIn: parent
                        visible: !root.mixed && boolBox.on
                        text: "✓"
                        color: Theme.base
                        font.pointSize: Theme.fontSmall
                    }
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: root.displayValue
                    color: root.hasValue && !root.mixed ? Theme.text : Theme.muted
                    font.italic: root.mixed
                    font.pointSize: Theme.fontSmall
                }
            }
        }
    }

    Component {
        id: enumEditor
        RowLayout {
            id: enumBox
            property alias dropdownOpen: dropdown.dropdownOpen
            property bool editing: dropdown.activeFocus || dropdown.dropdownOpen
            readonly property int slot: root.mixed ? -1 : root.optionSlot(root.value)
            spacing: Theme.spacing / 2
            implicitHeight: Theme.compactControlSize

            function startEdit() { dropdown.forceActiveFocus() }

            Rectangle {
                visible: enumBox.slot >= 0
                Layout.preferredWidth: Math.round(8 * Theme.uiScale)
                Layout.preferredHeight: Layout.preferredWidth
                radius: width / 2
                color: Theme.labelPalette.length === 8 && enumBox.slot >= 0 ? Theme.labelPalette[enumBox.slot % 8] : Theme.accent
                Accessible.ignored: true
            }

            Q.Dropdown {
                id: dropdown
                objectName: "propertyEnum_" + root.propertyKey
                Layout.fillWidth: true
                enabled: !root.readOnly
                activeFocusOnTab: false
                label: ""
                // Entry 0 is the empty state: "Mixed" or "Not set"; picking it clears.
                model: [root.mixed ? qsTr("Mixed") : qsTr("Not set")].concat(root.options.map(o => o.label || o.value))
                currentIndex: {
                    if (root.mixed || !root.hasValue)
                        return 0
                    for (let i = 0; i < root.options.length; ++i)
                        if (String(root.options[i].value) === String(root.value))
                            return i + 1
                    return 0
                }
                Accessible.name: root.label
                onSelected: (index, text) => {
                    root.endEdit()
                    if (index === 0)
                        root.commit(undefined)
                    else if (String(root.options[index - 1].value) !== String(root.value) || root.mixed)
                        root.commit(root.options[index - 1].value)
                }
                Keys.onEscapePressed: root.endEdit()
            }
        }
    }

    Component {
        id: dateEditor
        DateField {
            id: dateField
            objectName: "propertyDate_" + root.propertyKey
            value: root.hasValue && !root.mixed ? String(root.value) : ""
            mixed: root.mixed
            readOnly: root.readOnly
            label: root.label
            activeFocusOnTab: false
            onCommitted: (iso) => root.commit(iso)
            onCleared: root.commit(undefined)
            onEditingFinished: root.endEdit()
        }
    }
}
