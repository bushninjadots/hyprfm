import QtQuick
import QtQuick.Templates as T
import HyprFM

// A date editor that takes typed dates: the locale's short format, ISO
// (2026-12-24), "today", "tomorrow", "yesterday" and offsets such as +3d,
// -1w or +2m. Up/Down step a day, PageUp/PageDown a month, Alt+Down opens a
// calendar. Enter commits, Esc reverts. The value is always ISO yyyy-MM-dd.
FocusScope {
    id: root

    property string value: ""
    property bool mixed: false
    property bool readOnly: false
    property string label: qsTr("Date")

    signal committed(string iso)
    signal cleared()
    signal reverted()
    // Enter or Esc ended the edit; the owner may move focus back to its row.
    signal editingFinished()

    property bool _invalid: false
    readonly property bool editing: input.activeFocus
    readonly property var _valueDate: parseIso(root.value)

    implicitWidth: Math.round(180 * Theme.uiScale)
    implicitHeight: Theme.compactControlSize + (hint.visible ? hint.implicitHeight : 0)
    activeFocusOnTab: true

    Accessible.role: Accessible.EditableText
    Accessible.name: root.label
    Accessible.description: root.mixed ? qsTr("Mixed") : (root._valueDate ? root.displayText(root._valueDate) : qsTr("Not set"))

    function pad(n) { return (n < 10 ? "0" : "") + n }
    function toIso(d) { return d.getFullYear() + "-" + pad(d.getMonth() + 1) + "-" + pad(d.getDate()) }
    function today() { const n = new Date(); return new Date(n.getFullYear(), n.getMonth(), n.getDate()) }
    function addDays(d, n) { return new Date(d.getFullYear(), d.getMonth(), d.getDate() + n) }
    function addMonths(d, n) {
        const target = new Date(d.getFullYear(), d.getMonth() + n, 1)
        const last = new Date(target.getFullYear(), target.getMonth() + 1, 0).getDate()
        return new Date(target.getFullYear(), target.getMonth(), Math.min(d.getDate(), last))
    }

    function parseIso(text) {
        const m = /^(\d{4})-(\d{2})-(\d{2})/.exec(String(text || ""))
        if (!m)
            return null
        const d = new Date(Number(m[1]), Number(m[2]) - 1, Number(m[3]))
        return d.getMonth() === Number(m[2]) - 1 ? d : null
    }

    // Returns a Date, null for empty text, or undefined when unparseable.
    function parse(text) {
        const t = String(text || "").trim().toLowerCase()
        if (t === "")
            return null
        if (t === "today" || t === qsTr("today").toLowerCase())
            return today()
        if (t === "tomorrow" || t === qsTr("tomorrow").toLowerCase())
            return addDays(today(), 1)
        if (t === "yesterday" || t === qsTr("yesterday").toLowerCase())
            return addDays(today(), -1)
        const rel = /^([+-])\s*(\d{1,4})\s*([dwm]?)$/.exec(t)
        if (rel) {
            const n = Number(rel[2]) * (rel[1] === "-" ? -1 : 1)
            if (rel[3] === "m")
                return addMonths(today(), n)
            return addDays(today(), rel[3] === "w" ? n * 7 : n)
        }
        const iso = parseIso(t)
        if (iso && /^\d{4}-\d{2}-\d{2}$/.test(t))
            return iso
        const local = Date.fromLocaleDateString(Qt.locale(), String(text).trim(), Locale.ShortFormat)
        if (local instanceof Date && !isNaN(local.getTime()))
            return new Date(local.getFullYear(), local.getMonth(), local.getDate())
        return undefined
    }

    function displayText(d) {
        return d ? d.toLocaleDateString(Qt.locale(), Locale.ShortFormat) : ""
    }

    function relativeHint(d) {
        if (!d)
            return ""
        const days = Math.round((d.getTime() - today().getTime()) / 86400000)
        if (days === 0) return qsTr("today")
        if (days === 1) return qsTr("tomorrow")
        if (days === -1) return qsTr("yesterday")
        return days > 0 ? qsTr("in %1 days").arg(days) : qsTr("%1 days ago").arg(-days)
    }

    // The edit text is ISO so it round-trips exactly (a short locale format can
    // have a two-digit year); the locale form is shown while not editing.
    function resetText() {
        input.text = root.mixed || !root._valueDate ? "" : root.toIso(root._valueDate)
        root._invalid = false
    }

    function commitText() {
        const parsed = root.parse(input.text)
        if (parsed === undefined) {
            root._invalid = true
            return false
        }
        root._invalid = false
        if (parsed === null) {
            if (root.value !== "" || root.mixed)
                root.cleared()
        } else {
            const iso = root.toIso(parsed)
            input.text = iso
            if (iso !== root.value || root.mixed)
                root.committed(iso)
        }
        return true
    }

    function step(days, months) {
        if (root.readOnly)
            return
        const parsed = root.parse(input.text)
        const base = parsed ? parsed : today()
        const next = months ? addMonths(base, months) : addDays(base, days)
        input.text = root.toIso(next)
        root._invalid = false
    }

    function openCalendar() {
        if (root.readOnly)
            return
        const parsed = root.parse(input.text)
        calendar.cursor = parsed ? parsed : (root._valueDate ? root._valueDate : today())
        calendar.open()
    }

    onValueChanged: if (!input.activeFocus) resetText()
    onMixedChanged: if (!input.activeFocus) resetText()
    Component.onCompleted: resetText()
    onActiveFocusChanged: if (activeFocus && !input.activeFocus && !calendar.opened) input.forceActiveFocus()

    Rectangle {
        id: box
        width: parent.width
        height: Theme.compactControlSize
        radius: Theme.radiusSmall
        color: input.activeFocus ? Theme.base : "transparent"
        border.width: input.activeFocus || root._invalid ? 2 : 1
        border.color: root._invalid ? Theme.error : (input.activeFocus ? Theme.focusRing : Theme.overlay)

        TextInput {
            id: input
            objectName: "dateInput"
            anchors.fill: parent
            anchors.leftMargin: Theme.spacing / 2
            anchors.rightMargin: calButton.width + Theme.spacing / 2
            verticalAlignment: TextInput.AlignVCenter
            color: Theme.text
            opacity: activeFocus ? 1 : 0
            selectionColor: Theme.selection
            selectedTextColor: Theme.text
            font.pointSize: Theme.fontSmall
            readOnly: root.readOnly
            clip: true
            focus: true
            activeFocusOnTab: false
            selectByMouse: true

            Accessible.role: Accessible.EditableText
            Accessible.name: root.label
            Accessible.description: qsTr("Type a date, today, or +3d. Alt+Down opens a calendar")

            onActiveFocusChanged: if (activeFocus) selectAll()

            Keys.onPressed: (event) => {
                if (event.key === Qt.Key_Down && (event.modifiers & Qt.AltModifier)) {
                    root.openCalendar()
                } else if (event.key === Qt.Key_Up) {
                    root.step(1, 0)
                } else if (event.key === Qt.Key_Down) {
                    root.step(-1, 0)
                } else if (event.key === Qt.Key_PageUp) {
                    root.step(0, 1)
                } else if (event.key === Qt.Key_PageDown) {
                    root.step(0, -1)
                } else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                    if (root.commitText())
                        root.editingFinished()
                } else if (event.key === Qt.Key_Escape) {
                    root.resetText()
                    root.reverted()
                    root.editingFinished()
                } else {
                    return
                }
                event.accepted = true
            }

        }

        // Shown while not editing: the locale's short date, or Mixed / Not set.
        Text {
            anchors.fill: input
            verticalAlignment: Text.AlignVCenter
            visible: !input.activeFocus
            readonly property bool empty: root.mixed || !root._valueDate
            text: root.mixed ? qsTr("Mixed") : (root._valueDate ? root.displayText(root._valueDate) : qsTr("Not set"))
            font.italic: root.mixed
            font.pointSize: Theme.fontSmall
            color: empty ? Theme.muted : Theme.text
            elide: Text.ElideRight
            Accessible.ignored: true
        }

        Text {
            id: calButton
            anchors.right: parent.right
            anchors.rightMargin: Theme.spacing / 2
            anchors.verticalCenter: parent.verticalCenter
            visible: !root.readOnly
            text: "▾"
            color: Theme.subtext
            font.pointSize: Theme.fontSmall
            Accessible.ignored: true
            MouseArea {
                anchors.fill: parent
                anchors.margins: -6
                cursorShape: Qt.PointingHandCursor
                onClicked: root.openCalendar()
            }
        }
    }

    Text {
        id: hint
        anchors.top: box.bottom
        visible: root._invalid || (!input.activeFocus && !root.mixed && !!root._valueDate)
        text: root._invalid ? qsTr("[!] Not a date. Try 2026-12-24, today or +3d") : root.relativeHint(root._valueDate)
        color: root._invalid ? Theme.error : Theme.subtext
        font.pointSize: Theme.fontSmall
        width: parent.width
        wrapMode: Text.Wrap
    }

    T.Popup {
        id: calendar
        property var cursor: new Date()
        y: box.height + 2
        width: Math.round(7 * 32 * Theme.uiScale) + Theme.spacing * 2
        padding: Theme.spacing
        modal: false
        focus: true
        closePolicy: T.Popup.CloseOnEscape | T.Popup.CloseOnPressOutside
        onClosed: input.forceActiveFocus()

        function pick(d) {
            input.text = root.toIso(d)
            calendar.close()
            root.commitText()
        }

        background: Rectangle {
            color: Theme.surface
            radius: Theme.radiusMedium
            border.width: 1
            border.color: Theme.overlay
        }

        contentItem: FocusScope {
            implicitWidth: grid.implicitWidth
            implicitHeight: header.height + grid.implicitHeight + Theme.spacing
            focus: true

            Item {
                id: header
                width: parent.width
                height: Theme.compactControlSize

                Text {
                    anchors.centerIn: parent
                    text: calendar.cursor.toLocaleDateString(Qt.locale(), "MMMM yyyy")
                    color: Theme.text
                    font.pointSize: Theme.fontNormal
                    font.bold: true
                }
                Text {
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    text: "‹"
                    color: Theme.subtext
                    font.pointSize: Theme.fontLarge
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("Previous month")
                    MouseArea { anchors.fill: parent; anchors.margins: -6; onClicked: calendar.cursor = root.addMonths(calendar.cursor, -1) }
                }
                Text {
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    text: "›"
                    color: Theme.subtext
                    font.pointSize: Theme.fontLarge
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("Next month")
                    MouseArea { anchors.fill: parent; anchors.margins: -6; onClicked: calendar.cursor = root.addMonths(calendar.cursor, 1) }
                }
            }

            Grid {
                id: grid
                objectName: "dateCalendarGrid"
                anchors.top: header.bottom
                anchors.topMargin: Theme.spacing / 2
                columns: 7
                focus: true
                readonly property var first: new Date(calendar.cursor.getFullYear(), calendar.cursor.getMonth(), 1)
                readonly property int lead: (first.getDay() - Qt.locale().firstDayOfWeek + 7) % 7
                readonly property var start: root.addDays(first, -lead)

                Accessible.role: Accessible.Table
                Accessible.name: qsTr("Calendar, %1").arg(calendar.cursor.toLocaleDateString(Qt.locale(), Locale.LongFormat))

                Keys.priority: Keys.BeforeItem
                Keys.onShortcutOverride: (event) => {
                    if (event.key === Qt.Key_Space || event.key === Qt.Key_Return || event.key === Qt.Key_Enter)
                        event.accepted = true
                }
                Keys.onPressed: (event) => {
                    if (event.key === Qt.Key_Left) calendar.cursor = root.addDays(calendar.cursor, -1)
                    else if (event.key === Qt.Key_Right) calendar.cursor = root.addDays(calendar.cursor, 1)
                    else if (event.key === Qt.Key_Up) calendar.cursor = root.addDays(calendar.cursor, -7)
                    else if (event.key === Qt.Key_Down) calendar.cursor = root.addDays(calendar.cursor, 7)
                    else if (event.key === Qt.Key_PageUp) calendar.cursor = root.addMonths(calendar.cursor, -1)
                    else if (event.key === Qt.Key_PageDown) calendar.cursor = root.addMonths(calendar.cursor, 1)
                    else if (event.key === Qt.Key_Home || event.key === Qt.Key_T) calendar.cursor = root.today()
                    else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter || event.key === Qt.Key_Space) calendar.pick(calendar.cursor)
                    else return
                    event.accepted = true
                }

                Repeater {
                    model: 7
                    Text {
                        required property int index
                        width: Math.round(32 * Theme.uiScale)
                        height: Theme.compactControlSize * 0.8
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                        text: Qt.locale().dayName((Qt.locale().firstDayOfWeek + index) % 7, Locale.NarrowFormat)
                        color: Theme.subtext
                        font.pointSize: Theme.fontSmall
                        Accessible.ignored: true
                    }
                }

                Repeater {
                    model: 42
                    Rectangle {
                        id: day
                        required property int index
                        readonly property var date: root.addDays(grid.start, index)
                        readonly property bool inMonth: date.getMonth() === calendar.cursor.getMonth()
                        readonly property bool isToday: root.toIso(date) === root.toIso(root.today())
                        readonly property bool isCursor: root.toIso(date) === root.toIso(calendar.cursor)
                        width: Math.round(32 * Theme.uiScale)
                        height: Theme.compactControlSize
                        radius: Theme.radiusSmall
                        color: isCursor ? Theme.selection : "transparent"
                        border.width: isToday ? 2 : (isCursor && grid.activeFocus ? 1 : 0)
                        border.color: isToday ? Theme.calendarToday : Theme.focusRing
                        Accessible.ignored: true

                        Text {
                            anchors.centerIn: parent
                            text: day.date.getDate()
                            color: day.inMonth ? Theme.text : Theme.muted
                            font.pointSize: Theme.fontSmall
                            font.bold: day.isToday
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: calendar.pick(day.date)
                        }
                    }
                }
            }
        }
    }
}
