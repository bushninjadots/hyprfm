import QtQuick
import HyprFM

// Five rating glyphs. Filled ones use Theme.rating, empty ones are muted
// outlines, and the value is always spelled out as text ("3 of 5"), so the
// state never rests on colour alone. 0-5 set the value, Left/Right step it,
// clicking the current value clears it.
Item {
    id: root

    property int value: 0
    property bool mixed: false
    property bool readOnly: false
    property string label: qsTr("Rating")

    signal ratingChosen(int rating)

    property int _hover: -1
    readonly property int _shown: _hover >= 0 ? _hover + 1 : (mixed ? 0 : value)
    readonly property string valueText: mixed ? qsTr("Mixed") : qsTr("%1 of 5").arg(value)

    implicitWidth: row.implicitWidth + 8
    implicitHeight: Math.max(Theme.compactControlSize, row.implicitHeight)
    activeFocusOnTab: true
    opacity: enabled ? 1 : 0.6

    Accessible.role: Accessible.Slider
    Accessible.name: root.label
    Accessible.description: root.valueText
    Accessible.focusable: true

    function choose(rating) {
        if (root.readOnly || !root.enabled)
            return
        root.ratingChosen(Math.max(0, Math.min(5, rating)))
    }

    Keys.onPressed: (event) => {
        if (event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier))
            return
        if (event.key >= Qt.Key_0 && event.key <= Qt.Key_5) {
            root.choose(event.key - Qt.Key_0)
            event.accepted = true
        } else if (event.key === Qt.Key_Right || event.key === Qt.Key_Up) {
            root.choose((root.mixed ? 0 : root.value) + 1)
            event.accepted = true
        } else if (event.key === Qt.Key_Left || event.key === Qt.Key_Down) {
            root.choose((root.mixed ? 0 : root.value) - 1)
            event.accepted = true
        }
    }

    Row {
        id: row
        anchors.verticalCenter: parent.verticalCenter
        x: 4
        spacing: Math.round(2 * Theme.uiScale)

        Repeater {
            model: 5

            Text {
                id: glyph
                required property int index
                readonly property bool filled: index < root._shown
                text: filled ? "★" : "☆"
                color: filled ? Theme.rating : Theme.muted
                font.pointSize: Theme.fontLarge
                width: Theme.compactControlSize * 0.8
                height: Theme.compactControlSize
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                Accessible.ignored: true

                Behavior on color {
                    ColorAnimation { duration: Theme.animDurationFast }
                }

                MouseArea {
                    anchors.fill: parent
                    enabled: !root.readOnly && root.enabled
                    hoverEnabled: true
                    cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                    onEntered: root._hover = glyph.index
                    onExited: if (root._hover === glyph.index) root._hover = -1
                    onClicked: {
                        root.forceActiveFocus()
                        const picked = glyph.index + 1
                        root.choose(!root.mixed && picked === root.value ? 0 : picked)
                    }
                }
            }
        }

        Text {
            text: root.valueText
            color: Theme.subtext
            font.pointSize: Theme.fontSmall
            font.italic: root.mixed
            height: Theme.compactControlSize
            verticalAlignment: Text.AlignVCenter
            leftPadding: Theme.spacing / 2
            Accessible.ignored: true
        }
    }

    Rectangle {
        anchors.fill: parent
        radius: Theme.radiusSmall
        color: "transparent"
        border.width: 2
        border.color: Theme.focusRing
        visible: root.activeFocus
    }
}
