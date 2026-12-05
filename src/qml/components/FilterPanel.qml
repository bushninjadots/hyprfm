import QtQuick
import QtQuick.Layouts
import HyprFM
import Quill as Q

Rectangle {
    id: root
    objectName: "filterPanel"
    Accessible.role: Accessible.Grouping
    Accessible.name: "Search filters"

    property var activeTypes: []  // array of active type values
    property string activeDateFilter: ""
    property string activeSizeFilter: ""
    property var knowledgeService: typeof knowledge !== "undefined" ? knowledge : null
    property var propertyDefinitions: []
    property int definitionsRequestId: 0
    property string propertyKey: ""
    property string propertyOperator: "contains"
    property string propertyValue: ""
    property string propertyFilterError: ""

    signal typeFilterChanged(string filter)
    signal dateFilterChanged(string filter)
    signal sizeFilterChanged(string filter)
    signal clearAllFilters()
    signal propertyFilterChanged(var clause)

    function requestDefinitions() {
        if (knowledgeService && knowledgeService.ready && knowledgeService.requestPropertyDefinitions)
            definitionsRequestId = knowledgeService.requestPropertyDefinitions()
    }

    function propertyDefinition(key) {
        return root.propertyDefinitions.find(function(definition) { return definition.key === key }) || null
    }

    function propertyOperators() {
        const type = (propertyDefinition(root.propertyKey) || {}).value_type || "text"
        if (type === "date") return ["eq", "ne", "before", "after", "within_days", "is_empty", "is_set"]
        if (type === "number") return ["eq", "ne", "gt", "gte", "lt", "lte", "is_empty", "is_set"]
        if (type === "boolean" || type === "enum") return ["eq", "ne", "is_empty", "is_set"]
        return ["contains", "eq", "ne", "starts_with", "is_empty", "is_set"]
    }

    function defaultPropertyOperator(type) {
        if (type === "date") return "before"
        if (type === "number") return "gte"
        if (type === "boolean" || type === "enum") return "eq"
        return "contains"
    }

    Connections {
        target: root.knowledgeService
        function onDefinitionsReady(requestId, definitions) {
            if (requestId === root.definitionsRequestId)
                root.propertyDefinitions = definitions
        }
        function onDatabaseReadyChanged() { root.requestDefinitions() }
    }
    Component.onCompleted: requestDefinitions()

    function applyState(typeFilter, dateFilter, sizeFilter) {
        activeTypes = typeFilter ? typeFilter.split(",").filter(function(v) { return v !== "" }) : []
        activeDateFilter = dateFilter || ""
        activeSizeFilter = sizeFilter || ""
    }

    function isTypeActive(value) {
        return activeTypes.indexOf(value) >= 0
    }

    function toggleType(value) {
        var types = activeTypes.slice()
        var idx = types.indexOf(value)
        if (idx >= 0)
            types.splice(idx, 1)
        else
            types.push(value)
        activeTypes = types
        typeFilterChanged(types.join(","))
    }

    color: Theme.mantle
    implicitHeight: content.implicitHeight + 16

    ColumnLayout {
        id: content
        anchors.fill: parent
        anchors.margins: 8
        spacing: 8

        RowLayout {
            spacing: 16

            // -- Type filter --
            ColumnLayout {
                spacing: 4

                Text {
                    text: "Type"
                    font.pointSize: Theme.fontSmall
                    color: Theme.muted
                    font.weight: Font.Medium
                }

                Flow {
                    Layout.fillWidth: true
                    spacing: 4

                    Repeater {
                        model: [
                            { label: "Folders", value: "folders" },
                            { label: "Documents", value: "documents" },
                            { label: "Images", value: "images" },
                            { label: "Audio", value: "audio" },
                            { label: "Video", value: "video" },
                            { label: "Code", value: "code" },
                        ]

                        delegate: Rectangle {
                            required property var modelData
                            width: chipText.implicitWidth + 16
                            height: 26
                            radius: 13
                            color: root.isTypeActive(modelData.value)
                                ? Theme.accent
                                : Qt.rgba(Theme.text.r, Theme.text.g, Theme.text.b, 0.08)

                            Behavior on color { ColorAnimation { duration: 150 } }

                            Text {
                                id: chipText
                                anchors.centerIn: parent
                                text: modelData.label
                                font.pointSize: Theme.fontSmall
                                color: root.isTypeActive(modelData.value) ? Theme.base : Theme.subtext
                            }

                            MouseArea {
                                anchors.fill: parent
                                cursorShape: Qt.PointingHandCursor
                                onClicked: root.toggleType(modelData.value)
                            }
                        }
                    }
                }
            }

            // -- Separator --
            Rectangle { width: 1; Layout.fillHeight: true; color: Qt.rgba(Theme.text.r, Theme.text.g, Theme.text.b, 0.1) }

            // -- Date filter --
            ColumnLayout {
                spacing: 4

                Text {
                    text: "Modified"
                    font.pointSize: Theme.fontSmall
                    color: Theme.muted
                    font.weight: Font.Medium
                }

                Flow {
                    Layout.fillWidth: true
                    spacing: 4

                    Repeater {
                        model: [
                            { label: "Today", value: "today" },
                            { label: "This week", value: "week" },
                            { label: "This month", value: "month" },
                            { label: "This year", value: "year" },
                        ]

                        delegate: Rectangle {
                            required property var modelData
                            width: dateText.implicitWidth + 16
                            height: 26
                            radius: 13
                            color: root.activeDateFilter === modelData.value
                                ? Theme.accent
                                : Qt.rgba(Theme.text.r, Theme.text.g, Theme.text.b, 0.08)

                            Behavior on color { ColorAnimation { duration: 150 } }

                            Text {
                                id: dateText
                                anchors.centerIn: parent
                                text: modelData.label
                                font.pointSize: Theme.fontSmall
                                color: root.activeDateFilter === modelData.value ? Theme.base : Theme.subtext
                            }

                            MouseArea {
                                anchors.fill: parent
                                cursorShape: Qt.PointingHandCursor
                                onClicked: {
                                    if (root.activeDateFilter === modelData.value) {
                                        root.activeDateFilter = ""
                                        root.dateFilterChanged("")
                                    } else {
                                        root.activeDateFilter = modelData.value
                                        root.dateFilterChanged(modelData.value)
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // -- Separator --
            Rectangle { width: 1; Layout.fillHeight: true; color: Qt.rgba(Theme.text.r, Theme.text.g, Theme.text.b, 0.1) }

            // -- Size filter --
            ColumnLayout {
                spacing: 4

                Text {
                    text: "Size"
                    font.pointSize: Theme.fontSmall
                    color: Theme.muted
                    font.weight: Font.Medium
                }

                Flow {
                    Layout.fillWidth: true
                    spacing: 4

                    Repeater {
                        model: [
                            { label: "< 10KB", value: "tiny" },
                            { label: "< 1MB", value: "small" },
                            { label: "< 100MB", value: "medium" },
                            { label: "< 1GB", value: "large" },
                            { label: "> 1GB", value: "huge" },
                        ]

                        delegate: Rectangle {
                            required property var modelData
                            width: sizeText.implicitWidth + 16
                            height: 26
                            radius: 13
                            color: root.activeSizeFilter === modelData.value
                                ? Theme.accent
                                : Qt.rgba(Theme.text.r, Theme.text.g, Theme.text.b, 0.08)

                            Behavior on color { ColorAnimation { duration: 150 } }

                            Text {
                                id: sizeText
                                anchors.centerIn: parent
                                text: modelData.label
                                font.pointSize: Theme.fontSmall
                                color: root.activeSizeFilter === modelData.value ? Theme.base : Theme.subtext
                            }

                            MouseArea {
                                anchors.fill: parent
                                cursorShape: Qt.PointingHandCursor
                                onClicked: {
                                    if (root.activeSizeFilter === modelData.value) {
                                        root.activeSizeFilter = ""
                                        root.sizeFilterChanged("")
                                    } else {
                                        root.activeSizeFilter = modelData.value
                                        root.sizeFilterChanged(modelData.value)
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // -- Spacer + Clear --
            Item { Layout.fillWidth: true }

            Rectangle {
                Layout.preferredWidth: clearText.implicitWidth + 16
                Layout.preferredHeight: 26
                Layout.alignment: Qt.AlignBottom
                radius: 13
                color: clearHover.hovered
                    ? Qt.rgba(Theme.error.r, Theme.error.g, Theme.error.b, 0.15)
                    : "transparent"
                visible: root.activeTypes.length > 0 || root.activeDateFilter !== "" || root.activeSizeFilter !== ""

                Text {
                    id: clearText
                    anchors.centerIn: parent
                    text: "Clear all"
                    font.pointSize: Theme.fontSmall
                    color: Theme.error
                }

                HoverHandler { id: clearHover; cursorShape: Qt.PointingHandCursor }

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        root.activeTypes = []
                        root.activeDateFilter = ""
                        root.activeSizeFilter = ""
                        root.clearAllFilters()
                    }
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 6
            Text {
                text: qsTr("Property")
                color: Theme.muted
                font.pointSize: Theme.fontSmall
                font.weight: Font.Medium
            }
            Q.Dropdown {
                objectName: "filterPropertyKey"
                Layout.preferredWidth: 150
                model: root.propertyDefinitions.map(function(definition) {
                    return definition.label || definition.key
                })
                // Dropdown only reports selections; the owner keeps this in
                // sync so reopening starts on the chosen property.
                currentIndex: Math.max(0, root.propertyDefinitions.findIndex(function(definition) {
                    return definition.key === root.propertyKey
                }))
                onSelected: (index) => {
                    const definition = root.propertyDefinitions[index]
                    root.propertyKey = definition.key
                    root.propertyOperator = root.defaultPropertyOperator(definition.value_type)
                    root.propertyFilterError = ""
                }
            }
            Q.Dropdown {
                objectName: "filterPropertyOperator"
                Layout.preferredWidth: 125
                model: root.propertyOperators()
                currentIndex: Math.max(0, model.indexOf(root.propertyOperator))
                onSelected: (index, value) => root.propertyOperator = value
            }
            Q.TextField {
                objectName: "filterPropertyValue"
                Layout.fillWidth: true
                visible: root.propertyOperator !== "is_empty" && root.propertyOperator !== "is_set"
                text: root.propertyValue
                placeholder: qsTr("Value")
                Accessible.name: qsTr("Property filter value")
                onTextEdited: (value) => {
                    root.propertyValue = value
                    root.propertyFilterError = ""
                }
                onSubmitted: root.applyPropertyFilter()
            }
            Q.Button {
                objectName: "applyPropertyFilter"
                text: qsTr("Apply")
                variant: "primary"
                enabled: root.propertyKey !== ""
                    && (root.propertyOperator === "is_empty" || root.propertyOperator === "is_set"
                        || root.propertyValue.trim() !== "")
                onClicked: root.applyPropertyFilter()
            }
            Q.Button {
                objectName: "saveAsViewFromFilters"
                text: qsTr("Save as view")
                variant: "secondary"
                visible: root.propertyKey !== "" || root.activeTypes.length > 0
                    || root.activeDateFilter !== "" || root.activeSizeFilter !== ""
                onClicked: root.propertyFilterChanged({ action: "saveAsView" })
            }
        }
        Text {
            visible: root.propertyFilterError !== ""
            text: root.propertyFilterError
            color: Theme.warning
            font.pointSize: Theme.fontSmall
            wrapMode: Text.Wrap
        }
    }

    function applyPropertyFilter() {
        if (!propertyKey)
            return
        propertyFilterError = ""
        const definition = propertyDefinition(propertyKey)
        const type = definition ? definition.value_type : "text"
        const clause = { field: "property", key: propertyKey, op: propertyOperator }
        if (propertyOperator !== "is_empty" && propertyOperator !== "is_set") {
            if (type === "number" || type === "date" && propertyOperator === "within_days") {
                if (!Number.isFinite(Number(propertyValue))) {
                    propertyFilterError = qsTr("Enter a valid number.")
                    return
                }
                clause.value = Number(propertyValue)
            } else if (type === "boolean") {
                if (propertyValue !== "true" && propertyValue !== "false") {
                    propertyFilterError = qsTr("Enter true or false.")
                    return
                }
                clause.value = propertyValue === "true"
            } else if (type === "date") {
                if (!/^\d{4}-\d{2}-\d{2}$/.test(propertyValue)) {
                    propertyFilterError = qsTr("Enter a date as YYYY-MM-DD.")
                    return
                }
                clause.value = propertyValue
            } else {
                clause.value = propertyValue
            }
        }
        propertyFilterChanged(clause)
    }
}
