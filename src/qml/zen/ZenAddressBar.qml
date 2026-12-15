import QtQuick
import HyprFM
import "ZenLogic.mjs" as ZenLogic

// Zen's URL bar: shows the current folder; typing a path ("/", "~",
// "smb://") goes there, anything else searches the folder.
Item {
    id: root

    property string path: ""
    property bool editing: false
    // A search this bar opened while typing; Escape closes it again.
    property bool startedSearch: false
    property var suggestionItems: []
    property int suggestionIndex: -1
    readonly property string inputKind: editing ? ZenLogic.addressInputKind(input.text) : "path"

    signal navigateRequested(string path)
    // The folder's Zen Boost panel (the bolt at the right end).
    signal boostRequested()
    readonly property bool boosted: typeof boosts !== "undefined" && boosts !== null && root.path !== ""
        && (boosts.revision, !!boosts.effectiveBoost(root.path).source)
    signal searchRequested(string query)
    signal searchSubmitted()
    signal finished()
    signal cancelled(bool closeSearch)

    implicitHeight: Math.round(38 * Theme.uiScale)

    function displayPath(p) {
        const home = fsModel.homePath()
        if (p === home)
            return "~"
        if (p.startsWith(home + "/"))
            return "~" + p.substring(home.length)
        return p
    }

    function expandedPath(text) {
        const trimmed = text.trim()
        if (trimmed === "~")
            return fsModel.homePath()
        if (trimmed.startsWith("~/"))
            return fsModel.homePath() + trimmed.substring(1)
        return trimmed
    }

    function startEditing() {
        startedSearch = false
        editing = true
        input.text = root.path
        input.selectAll()
        input.forceActiveFocus()
        updateSuggestions()
    }

    function stopEditing() {
        editing = false
        suggestionItems = []
        suggestionIndex = -1
    }

    function updateSuggestions() {
        const query = input.text.trim()
        if (!editing || ZenLogic.addressInputKind(query) !== "path" || query === root.path) {
            suggestionItems = []
            suggestionIndex = -1
            return
        }
        suggestionItems = fsModel.pathSuggestions(query.startsWith("~") ? query : expandedPath(query),
                                                  query.endsWith("/") ? -1 : 8)
        suggestionIndex = -1
    }

    function commit() {
        const kind = ZenLogic.addressInputKind(input.text)
        if (kind === "path") {
            const target = suggestionIndex >= 0 && suggestionIndex < suggestionItems.length
                ? (suggestionItems[suggestionIndex].path || input.text)
                : expandedPath(input.text)
            stopEditing()
            root.navigateRequested(target)
        } else if (kind === "search") {
            stopEditing()
            root.searchSubmitted()
        } else {
            stopEditing()
        }
        root.finished()
    }

    function cancel() {
        const closeSearch = startedSearch
        startedSearch = false
        stopEditing()
        root.cancelled(closeSearch)
    }

    Rectangle {
        id: field
        objectName: "zenAddressField"
        anchors.fill: parent
        radius: Theme.radiusLarge
        color: root.editing ? Theme.surface : Qt.rgba(Theme.text.r, Theme.text.g, Theme.text.b, fieldHover.hovered ? 0.10 : 0.065)
        border.width: root.editing ? Math.max(1, Theme.zenBorderWidth) : Theme.zenBorderWidth
        border.color: root.editing ? Theme.accent : Theme.zenBorder

        HoverHandler { id: fieldHover }
        TapHandler {
            enabled: !root.editing
            onTapped: root.startEditing()
        }

        IconSearch {
            id: kindIcon
            visible: root.inputKind === "search"
            anchors.left: parent.left
            anchors.leftMargin: 12
            anchors.verticalCenter: parent.verticalCenter
            size: 15
            color: Theme.subtext
        }
        IconHome {
            id: homeIcon
            visible: !kindIcon.visible && !root.editing && root.path === fsModel.homePath()
            anchors.left: parent.left
            anchors.leftMargin: 12
            anchors.verticalCenter: parent.verticalCenter
            size: 15
            color: Theme.subtext
        }
        IconFolder {
            visible: !kindIcon.visible && !homeIcon.visible
            anchors.left: parent.left
            anchors.leftMargin: 12
            anchors.verticalCenter: parent.verticalCenter
            size: 15
            color: Theme.subtext
        }

        Text {
            visible: !root.editing
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.leftMargin: 36
            anchors.rightMargin: 36
            anchors.verticalCenter: parent.verticalCenter
            textFormat: Text.PlainText
            text: root.displayPath(root.path)
            color: Theme.text
            font.pointSize: Theme.fontNormal
            elide: Text.ElideMiddle
        }

        Rectangle {
            id: boostButton
            objectName: "zenBoostButton"
            visible: !root.editing
            anchors.right: parent.right
            anchors.rightMargin: 5
            anchors.verticalCenter: parent.verticalCenter
            width: 28 * Theme.uiScale
            height: width
            radius: Theme.radiusMedium
            color: boostHover.hovered ? Qt.rgba(Theme.text.r, Theme.text.g, Theme.text.b, 0.12) : "transparent"
            Accessible.role: Accessible.Button
            Accessible.name: root.boosted ? "Edit this folder's Boost" : "Boost this folder"
            IconZap {
                anchors.centerIn: parent
                size: 15
                color: root.boosted ? Theme.accent : Theme.subtext
            }
            HoverHandler { id: boostHover }
            TapHandler { onTapped: root.boostRequested() }
        }

        TextInput {
            id: input
            objectName: "zenAddressInput"
            visible: root.editing
            Accessible.role: Accessible.EditableText
            Accessible.name: "Address: folder path or search"
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.leftMargin: 36
            anchors.rightMargin: 10
            anchors.verticalCenter: parent.verticalCenter
            color: Theme.text
            font.pointSize: Theme.fontNormal
            selectionColor: Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.4)
            selectByMouse: true
            clip: true

            onTextChanged: {
                if (!root.editing)
                    return
                if (ZenLogic.addressInputKind(text) === "search") {
                    root.startedSearch = true
                    root.suggestionItems = []
                    root.searchRequested(text.trim())
                } else {
                    if (root.startedSearch)
                        root.searchRequested("")
                    root.updateSuggestions()
                }
            }

            Keys.onDownPressed: (event) => {
                if (root.suggestionItems.length === 0)
                    return
                root.suggestionIndex = Math.min(root.suggestionItems.length - 1, root.suggestionIndex + 1)
                suggestionList.positionViewAtIndex(root.suggestionIndex, ListView.Contain)
                event.accepted = true
            }
            Keys.onUpPressed: (event) => {
                if (root.suggestionItems.length === 0)
                    return
                root.suggestionIndex = Math.max(0, root.suggestionIndex - 1)
                suggestionList.positionViewAtIndex(root.suggestionIndex, ListView.Contain)
                event.accepted = true
            }
            Keys.onTabPressed: (event) => {
                if (root.suggestionItems.length === 0)
                    return
                const s = root.suggestionItems[Math.max(0, root.suggestionIndex)]
                input.text = s.displayPath || s.path || ""
                input.cursorPosition = input.text.length
                event.accepted = true
            }
            Keys.onReturnPressed: root.commit()
            Keys.onEnterPressed: root.commit()
            Keys.onEscapePressed: root.cancel()

            onActiveFocusChanged: {
                if (!activeFocus && root.editing)
                    blurTimer.restart()
            }
        }
    }

    Timer {
        id: blurTimer
        interval: 0
        onTriggered: {
            if (!input.activeFocus && !suggestionsHover.hovered)
                root.stopEditing()
        }
    }

    Rectangle {
        id: suggestionsPanel
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.bottom
        anchors.topMargin: 6
        visible: root.editing && root.suggestionItems.length > 0
        height: Math.min(suggestionList.contentHeight + 8, 248)
        z: 20
        radius: Theme.radiusMedium
        color: Theme.containerColor(Theme.mantle, 0.98)
        border.width: Math.max(1, Theme.zenBorderWidth)
        border.color: Theme.zenBorder
        clip: true

        HoverHandler { id: suggestionsHover }

        ListView {
            id: suggestionList
            anchors.fill: parent
            anchors.margins: 4
            model: root.suggestionItems
            interactive: contentHeight > height
            boundsBehavior: Flickable.StopAtBounds
            spacing: 2

            delegate: Rectangle {
                id: suggestion
                required property int index
                required property var modelData

                width: suggestionList.width
                height: 30
                radius: Theme.radiusSmall
                color: root.suggestionIndex === index
                    ? Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.18)
                    : suggestionHover.hovered ? Qt.rgba(Theme.text.r, Theme.text.g, Theme.text.b, 0.08) : "transparent"

                HoverHandler { id: suggestionHover }
                TapHandler {
                    onTapped: {
                        root.suggestionIndex = suggestion.index
                        root.commit()
                    }
                }

                Text {
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    anchors.rightMargin: 10
                    verticalAlignment: Text.AlignVCenter
                    textFormat: Text.PlainText
                    text: suggestion.modelData.displayPath || suggestion.modelData.path || ""
                    color: Theme.text
                    font.pointSize: Theme.fontSmall
                    elide: Text.ElideMiddle
                }
            }
        }
    }
}
