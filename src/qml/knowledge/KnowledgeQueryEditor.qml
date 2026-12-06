import QtQuick
import QtQuick.Layouts
import HyprFM
import Quill as Q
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

    ListModel { id: clauseRows }

    function syncClauseRows() {
        clauseRows.clear()
        for (let i = 0; i < root.clauses.length; ++i) {
            const row = root.clauses[i] || ({})
            clauseRows.append({
                kind: String(row.kind || ""),
                key: String(row.key || ""),
                op: String(row.op || ""),
                value: row.value === undefined || row.value === null ? "" : String(row.value)
            })
        }
    }

    function loadDefinitions() {
        if (!service || !service.requestPropertyDefinitions)
            return
        definitionsRequestId = service.requestPropertyDefinitions()
    }

    function isList(value) {
        return value !== null && value !== undefined && typeof value !== "string"
            && typeof value.length === "number"
    }

    function loadQuery(value) {
        const source = value || {}
        if (isList(source.all) && isList(source.any)) {
            queryLoadError = qsTr("This view combines AND and OR groups that the editor cannot modify safely.")
            clauses = []
            return
        }
        const group = isList(source.all) ? "all"
            : isList(source.any) ? "any" : "all"
        const nodes = isList(source[group]) ? source[group] : (source.field ? [source] : [])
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
            const nodeValue = node.field === "tag" && isList(node.value)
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
            const row = clauseRows.get(i)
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
            const row = clauseRows.get(i)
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
            if (row.kind !== "tag" && row.op !== "is_empty" && row.op !== "is_set") {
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
        if (index < 0 || index >= root.clauses.length)
            return
        const row = Object.assign({}, root.clauses[index])
        row[field] = value
        root.clauses[index] = row
        if (index < clauseRows.count)
            clauseRows.setProperty(index, field, field === "value" ? String(value) : value)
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
    onClausesChanged: syncClauseRows()
    Component.onCompleted: {
        loadDefinitions()
        loadQuery(query)
    }

    RowLayout {
        Layout.fillWidth: true
        Text { text: qsTr("Match"); color: Theme.subtext }
        Q.Dropdown {
            objectName: "queryGroupMode"
            model: [qsTr("all (AND)"), qsTr("any (OR)")]
            currentIndex: root.groupMode === "any" ? 1 : 0
            onSelected: (index) => root.groupMode = index === 1 ? "any" : "all"
        }
        Item { Layout.fillWidth: true }
        Q.Button { text: qsTr("+ Property"); variant: "secondary"; onClicked: root.addClause("property") }
        Q.Button { text: qsTr("+ Tag"); variant: "secondary"; onClicked: root.addClause("tag") }
        Q.Button { text: qsTr("+ Date"); variant: "secondary"; onClicked: root.addClause("date") }
        Q.Button { text: qsTr("+ Rating"); variant: "secondary"; onClicked: root.addClause("rating") }
    }

    Repeater {
        model: clauseRows
        delegate: RowLayout {
            required property int index
            required property string kind
            required property string key
            required property string op
            required property var value
            Layout.fillWidth: true
            Q.Dropdown {
                objectName: "queryField_" + index
                model: [qsTr("property"), qsTr("tag"), qsTr("date"), qsTr("rating")]
                currentIndex: Math.max(0, model.indexOf(kind))
                onSelected: (fieldIndex) => root.selectKind(index,
                    ["property", "tag", "date", "rating"][fieldIndex])
            }
            Q.Dropdown {
                objectName: "queryProperty_" + index
                visible: kind === "property" || kind === "date"
                model: root.availableDefinitions(kind).map(function(def) {
                    return def.label || def.key
                })
                currentIndex: Math.max(0, root.availableDefinitions(kind).findIndex(function(def) {
                    return def.key === key
                }))
                onSelected: (propertyIndex) => root.selectProperty(index, kind, propertyIndex)
            }
            Q.Dropdown {
                objectName: "queryOperator_" + index
                model: root.operatorChoices({kind: kind, key: key})
                currentIndex: Math.max(0, model.indexOf(op))
                onSelected: (operatorIndex, operator) => root.updateClause(index, "op", operator)
            }
            Loader {
                objectName: "queryValue_" + index
                Layout.fillWidth: true
                visible: op !== "is_empty" && op !== "is_set"
                property string valueType: kind === "rating" || kind === "date"
                    ? "number" : (root.definitionFor(key) || {}).value_type || "text"
                sourceComponent: valueType === "boolean" || valueType === "enum"
                    ? choiceValueEditor
                    : ((kind === "date"
                        || (root.definitionFor(key) || {}).value_type === "date")
                        && op !== "within_days") ? dateValueEditor : textValueEditor
                Component {
                    id: dateValueEditor
                    Components.DateField {
                        value: value !== undefined ? String(value) : ""
                        label: qsTr("Filter date")
                        onCommitted: (iso) => root.updateClause(index, "value", iso)
                    }
                }
                Component {
                    id: textValueEditor
                    Q.TextField {
                        objectName: "queryValueInput_" + index
                        text: value !== undefined ? String(value) : ""
                        placeholder: op === "within_days" ? qsTr("Days") : qsTr("Value")
                        Accessible.name: qsTr("Filter value")
                        onTextEdited: (textValue) => root.updateClause(index, "value", textValue)
                    }
                }
                Component {
                    id: choiceValueEditor
                    Q.Dropdown {
                        model: root.valueChoices({kind: kind, key: key})
                        currentIndex: model.indexOf(String(value))
                        Accessible.name: qsTr("Filter value")
                        onSelected: (choiceIndex, choice) => root.updateClause(index, "value",
                            valueType === "boolean" ? choice === "true" : choice)
                    }
                }
            }
            Q.Button {
                text: qsTr("Remove")
                variant: "ghost"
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
