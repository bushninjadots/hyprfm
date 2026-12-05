import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import HyprFM
import "../components" as Components

ColumnLayout {
    id: root
    objectName: "knowledgeQueryEditor"
    Accessible.role: Accessible.Grouping
    Accessible.name: qsTr("Typed view filter editor")

    property var service: null
    property var query: ({})
    property var definitions: []
    property int definitionsRequestId: 0
    property string groupMode: "all"
    property string validationError: ""
    property string queryLoadError: ""
    property var clauses: []
    signal queryValidated(var ast)

    function loadDefinitions() {
        if (!service || !service.requestPropertyDefinitions)
            return
        definitionsRequestId = service.requestPropertyDefinitions()
    }

    function loadQuery(value) {
        const source = value || {}
        if (Array.isArray(source.all) && Array.isArray(source.any)) {
            queryLoadError = qsTr("This view combines AND and OR groups that the editor cannot modify safely.")
            clauses = []
            return
        }
        const group = Array.isArray(source.all) ? "all"
            : Array.isArray(source.any) ? "any" : "all"
        const nodes = source[group] || (source.field ? [source] : [])
        const loaded = []
        queryLoadError = ""
        for (let i = 0; i < nodes.length; ++i) {
            const node = nodes[i]
            if (!node || !node.field || ["property", "tag", "rating"].indexOf(node.field) < 0) {
                queryLoadError = qsTr("This view contains a filter this editor cannot modify safely.")
                clauses = []
                return
            }
            let kind = node.field
            if (node.field === "property") {
                const definition = definitionFor(node.key)
                kind = definition && definition.value_type === "date" ? "date" : "property"
            }
            const nodeValue = node.field === "tag" && Array.isArray(node.value)
                ? node.value.join(", ") : node.value ?? ""
            loaded.push({ kind: kind, key: node.key || "", op: node.op || "", value: nodeValue })
        }
        groupMode = group
        clauses = loaded
    }

    function validate() {
        validationError = ""
        if (queryLoadError) {
            validationError = queryLoadError
            return false
        }
        for (let i = 0; i < clauses.length; ++i) {
            const row = clauses[i]
            if (row.kind === "property" && !row.key) {
                validationError = qsTr("Choose a property for each property filter.")
                return false
            }
            if (row.op !== "is_empty" && row.op !== "is_set" && String(row.value).trim() === "") {
                validationError = qsTr("Enter a value for each filter.")
                return false
            }
            if (row.kind === "rating" && (!Number.isInteger(Number(row.value))
                                             || Number(row.value) < 0 || Number(row.value) > 5)) {
                validationError = qsTr("Rating must be a whole number from 0 to 5.")
                return false
            }
            const dateFilter = row.kind === "date"
                || (definitionFor(row.key) || {}).value_type === "date"
            if (dateFilter && row.op === "within_days"
                    && (!Number.isInteger(Number(row.value)) || Number(row.value) < 0
                        || Number(row.value) > 3650)) {
                validationError = qsTr("Days must be a whole number from 0 to 3650.")
                return false
            }
            if (dateFilter && row.op !== "within_days" && row.op !== "is_empty"
                    && row.op !== "is_set"
                    && !/^\d{4}-\d{2}-\d{2}$/.test(String(row.value))) {
                validationError = qsTr("Enter a valid date.")
                return false
            }
            if (row.kind === "property" || row.kind === "date") {
                const definition = definitionFor(row.key)
                if (!definition) {
                    validationError = qsTr("Choose an available property.")
                    return false
                }
                const valueType = definition.value_type
                if (row.kind === "date" && valueType !== "date") {
                    validationError = qsTr("Choose a date property for a date filter.")
                    return false
                }
                const validOperators = operatorsForType(valueType)
                if (validOperators.indexOf(row.op) < 0) {
                    validationError = qsTr("That operator does not match the property type.")
                    return false
                }
                const needsValue = row.op !== "is_empty" && row.op !== "is_set"
                if (needsValue && valueType === "number" && !Number.isFinite(Number(row.value))) {
                    validationError = qsTr("Enter a valid number.")
                    return false
                }
                if (needsValue && valueType === "boolean" && row.value !== true && row.value !== false
                        && row.value !== "true" && row.value !== "false") {
                    validationError = qsTr("Choose true or false.")
                    return false
                }
                if (needsValue && valueType === "enum") {
                    const options = definition.options || []
                    const found = options.some(function(option) {
                        return option.value === row.value || option.value === String(row.value)
                    })
                    if (!found) {
                        validationError = qsTr("Choose an available option.")
                        return false
                    }
                }
            }
        }
        return true
    }

    function buildQuery() {
        const nodes = []
        for (let i = 0; i < clauses.length; ++i) {
            const row = clauses[i]
            let node
            if (row.kind === "property")
                node = { field: "property", key: row.key, op: row.op }
            else if (row.kind === "tag")
                node = { field: "tag", op: row.op, value: String(row.value).split(",")
                    .map(function(name) { return name.trim() }).filter(function(name) { return name !== "" }) }
            else if (row.kind === "date")
                node = { field: "property", key: row.key, op: row.op, value: row.value }
            else if (row.kind === "property" && definitionFor(row.key)
                     && definitionFor(row.key).value_type === "number")
                node = { field: "property", key: row.key, op: row.op, value: Number(row.value) }
            else if (row.kind === "property" && definitionFor(row.key)
                     && definitionFor(row.key).value_type === "boolean")
                node = { field: "property", key: row.key, op: row.op,
                    value: row.value === true || row.value === "true" }
            else
                node = { field: "rating", op: row.op, value: Number(row.value) }
            if (row.op !== "is_empty" && row.op !== "is_set") {
                const definition = definitionFor(row.key)
                if (row.kind === "rating" || row.kind === "date" && row.op === "within_days"
                        || definition && definition.value_type === "number")
                    node.value = Number(row.value)
                else if (definition && definition.value_type === "boolean")
                    node.value = row.value === true || row.value === "true"
                else
                    node.value = row.value
            }
            nodes.push(node)
        }
        const ast = { version: 1 }
        ast[groupMode] = nodes
        queryValidated(ast)
        return ast
    }

    function addClause(kind) {
        const next = clauses.slice()
        next.push({ kind: kind, key: "", op: kind === "tag" ? "has_any"
            : kind === "rating" ? "gte" : kind === "date" ? "before" : "contains", value: "" })
        clauses = next
    }

    function availableDefinitions(kind) {
        return root.definitions.filter(function(definition) {
            return kind !== "date" || definition.value_type === "date"
        })
    }

    function selectKind(index, kind) {
        updateClause(index, "kind", kind)
        updateClause(index, "op", kind === "tag" ? "has_any"
            : kind === "rating" ? "gte" : kind === "date" ? "before" : "contains")
    }

    function selectProperty(index, kind, propertyIndex) {
        const definition = availableDefinitions(kind)[propertyIndex]
        if (!definition)
            return
        updateClause(index, "key", definition.key)
        updateClause(index, "op", defaultOperator(definition.value_type))
    }

    function operatorsForType(type) {
        if (type === "date") return ["eq", "ne", "before", "after", "within_days", "is_empty", "is_set"]
        if (type === "number") return ["eq", "ne", "gt", "gte", "lt", "lte", "is_empty", "is_set"]
        if (type === "boolean") return ["eq", "ne", "is_empty", "is_set"]
        if (type === "enum") return ["eq", "ne", "is_empty", "is_set"]
        return ["contains", "eq", "ne", "starts_with", "is_empty", "is_set"]
    }

    function defaultOperator(type) {
        if (type === "date") return "before"
        if (type === "number") return "gte"
        if (type === "boolean" || type === "enum") return "eq"
        return "contains"
    }

    function operatorChoices(row) {
        if (row.kind === "tag") return ["has_any", "has_all", "has_none"]
        if (row.kind === "rating") return ["gte", "lte", "eq"]
        if (row.kind === "date") return operatorsForType("date")
        return operatorsForType((definitionFor(row.key) || {}).value_type || "text")
    }

    function valueChoices(row) {
        if (row.kind === "property" && (definitionFor(row.key) || {}).value_type === "boolean")
            return ["true", "false"]
        const definition = definitionFor(row.key)
        return definition && definition.value_type === "enum"
            ? (definition.options || []).map(function(option) { return option.value }) : []
    }

    function updateClause(index, field, value) {
        const next = clauses.slice()
        next[index] = Object.assign({}, next[index])
        next[index][field] = value
        clauses = next
    }

    function definitionFor(key) {
        for (let i = 0; i < definitions.length; ++i)
            if (definitions[i].key === key)
                return definitions[i]
        return null
    }

    Connections {
        target: root.service
        function onDefinitionsReady(requestId, rows) {
            if (requestId !== root.definitionsRequestId)
                return
            root.definitions = rows
            root.loadQuery(root.query)
        }
        function onDatabaseReadyChanged() { root.loadDefinitions() }
    }
    onQueryChanged: loadQuery(query)
    Component.onCompleted: {
        loadDefinitions()
        loadQuery(query)
    }

    RowLayout {
        Layout.fillWidth: true
        Text { text: qsTr("Match"); color: Theme.subtext }
        ComboBox {
            objectName: "queryGroupMode"
            model: [qsTr("all (AND)"), qsTr("any (OR)")]
            currentIndex: root.groupMode === "any" ? 1 : 0
            onActivated: root.groupMode = currentIndex === 1 ? "any" : "all"
        }
        Item { Layout.fillWidth: true }
        Button { text: qsTr("+ Property"); onClicked: root.addClause("property") }
        Button { text: qsTr("+ Tag"); onClicked: root.addClause("tag") }
        Button { text: qsTr("+ Date"); onClicked: root.addClause("date") }
        Button { text: qsTr("+ Rating"); onClicked: root.addClause("rating") }
    }

    Repeater {
        model: root.clauses
        delegate: RowLayout {
            required property int index
            required property var modelData
            Layout.fillWidth: true
            ComboBox {
                objectName: "queryField_" + index
                model: [qsTr("property"), qsTr("tag"), qsTr("date"), qsTr("rating")]
                currentIndex: Math.max(0, model.indexOf(modelData.kind))
                onActivated: root.selectKind(index, ["property", "tag", "date", "rating"][currentIndex])
            }
            ComboBox {
                objectName: "queryProperty_" + index
                visible: modelData.kind === "property" || modelData.kind === "date"
                model: root.availableDefinitions(modelData.kind).map(function(def) {
                    return def.label || def.key
                })
                onActivated: root.selectProperty(index, modelData.kind, currentIndex)
                Component.onCompleted: {
                    const definitions = root.availableDefinitions(modelData.kind)
                    for (let i = 0; i < definitions.length; ++i)
                        if (definitions[i].key === modelData.key) currentIndex = i
                }
            }
            ComboBox {
                objectName: "queryOperator_" + index
                model: root.operatorChoices(modelData)
                currentIndex: Math.max(0, model.indexOf(modelData.op))
                onActivated: root.updateClause(index, "op", model[currentIndex])
            }
            Loader {
                objectName: "queryValue_" + index
                Layout.fillWidth: true
                visible: modelData.op !== "is_empty" && modelData.op !== "is_set"
                property string valueType: modelData.kind === "rating" || modelData.kind === "date"
                    ? "number" : (root.definitionFor(modelData.key) || {}).value_type || "text"
                sourceComponent: valueType === "boolean" || valueType === "enum"
                    ? choiceValueEditor
                    : ((modelData.kind === "date"
                        || (root.definitionFor(modelData.key) || {}).value_type === "date")
                        && modelData.op !== "within_days") ? dateValueEditor : textValueEditor
                Component {
                    id: dateValueEditor
                    Components.DateField {
                        value: modelData.value !== undefined ? String(modelData.value) : ""
                        label: qsTr("Filter date")
                        onCommitted: (iso) => root.updateClause(index, "value", iso)
                    }
                }
                Component {
                    id: textValueEditor
                    TextField {
                        text: modelData.value !== undefined ? String(modelData.value) : ""
                        placeholderText: modelData.op === "within_days" ? qsTr("Days") : qsTr("Value")
                        Accessible.name: qsTr("Filter value")
                        onTextEdited: root.updateClause(index, "value", text)
                    }
                }
                Component {
                    id: choiceValueEditor
                    ComboBox {
                        model: root.valueChoices(modelData)
                        currentIndex: model.indexOf(String(modelData.value))
                        Accessible.name: qsTr("Filter value")
                        onActivated: root.updateClause(index, "value",
                            valueType === "boolean" ? model[currentIndex] === "true" : model[currentIndex])
                    }
                }
            }
            Button {
                text: qsTr("Remove")
                Accessible.name: qsTr("Remove filter")
                onClicked: {
                    const next = root.clauses.slice()
                    next.splice(index, 1)
                    root.clauses = next
                }
            }
        }
    }
    Text {
        objectName: "queryValidationError"
        visible: root.validationError !== "" || root.queryLoadError !== ""
        text: root.validationError || root.queryLoadError
        color: Theme.text
        wrapMode: Text.Wrap
    }
    Item { Layout.fillHeight: true }
}
