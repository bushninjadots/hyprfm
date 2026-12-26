import QtQuick
import HyprFM
import "InkFx.js" as InkFx

// InkIconFx — delegate-local ink for HyprFM's file icons. Plain QQuickItems, not a Canvas: Canvas never paints in
// this app (the Vulkan RHI build drops its texture node, verified with a root-level canvas), while Rectangles render
// on every backend, software included. One ring pool + one fleck pool, updated from the same particle math.
Item {
    id: fx
    property real iconSize: 48
    property var fields: []
    property bool active: false

    readonly property bool motion: !Theme.reducedMotion
    readonly property color ink: Theme.accent

    width: Math.max(48, iconSize * 2.4)
    height: width
    visible: active
    z: 2
    Accessible.ignored: true

    function bloom() {
        if (!fx.motion) return
        intent.restart()
    }

    function _bloomNow() {
        for (let i = 0; i < fx.fields.length; i++) if (fx.fields[i].hover) fx.fields[i].life = fx.fields[i].t + 0.1
        const add = InkFx.hover(fx.width / 2, fx.height / 2, fx.iconSize, fx.ink)
        for (let i = 0; i < add.length; i++) add[i].hover = true
        fx.fields = fx.fields.concat(add)
        fx.active = true
    }

    function fadeOut() {
        intent.stop()
        for (let i = 0; i < fx.fields.length; i++) {
            const f = fx.fields[i]
            if (f.hover) f.life = Math.min(f.life, f.t + 0.12)
        }
    }

    function ripple() {
        if (!fx.motion) return
        fx.fields = fx.fields.concat(InkFx.ripple(fx.width / 2, fx.height / 2, fx.iconSize, fx.ink))
        fx.active = true
    }

    function burst() {
        if (!fx.motion) return
        if (fx.fields.length > 120) fx.fields.splice(0, fx.fields.length - 80)
        fx.fields = fx.fields.concat(InkFx.imprint(fx.width / 2, fx.height / 2, fx.iconSize, fx.ink))
        fx.active = true
    }

    function clear() {
        intent.stop()
        fx.fields = []
        fx.active = false
        _paint()
    }

    function _paint() {
        let ri = 0, fi = 0
        const fs = fx.fields
        for (let i = 0; i < fs.length; i++) {
            const f = fs[i]
            const p = Math.max(0, Math.min(1, f.t / f.life))
            if (f.kind === "ring") {
                const r = rings.itemAt(ri++)
                if (!r) continue
                const rad = f.r0 + (f.r1 - f.r0) * (1 - Math.pow(1 - p, 3))
                r.visible = true
                r.width = rad * 2
                r.height = rad * 2
                r.x = f.x - rad
                r.y = f.y - rad
                r.border.width = f.width
                r.opacity = (1 - p) * 0.55
            } else {
                const q = flecks.itemAt(fi++)
                if (!q) continue
                const sz = Math.max(0.8, f.r * (1 - p * 0.6))
                q.visible = true
                q.width = sz
                q.height = sz
                q.x = f.x - sz / 2
                q.y = f.y - sz / 2
                q.opacity = (1 - p) * 0.85
            }
        }
        for (let i = ri; i < rings.count; i++) rings.itemAt(i).visible = false
        for (let i = fi; i < flecks.count; i++) flecks.itemAt(i).visible = false
    }

    // 90 ms of dwell before the bloom: sweeping across a row must not light every cell it crosses
    Timer {
        id: intent
        interval: 90
        onTriggered: fx._bloomNow()
    }

    onHoveredChanged: {
        if (hovered) bloom()
        else fadeOut()
    }

    Rectangle {
        id: landGlow
        anchors.centerIn: parent
        width: fx.iconSize * 2.1
        height: fx.iconSize * 1.1
        radius: height / 2
        z: -1
        opacity: hovered ? 1 : 0
        visible: opacity > 0.01
        gradient: Gradient {
            orientation: Gradient.Horizontal
            GradientStop { position: 0.0; color: Qt.rgba(fx.ink.r, fx.ink.g, fx.ink.b, 0) }
            GradientStop { position: 0.5; color: Qt.rgba(fx.ink.r, fx.ink.g, fx.ink.b, 0.22) }
            GradientStop { position: 1.0; color: Qt.rgba(fx.ink.r, fx.ink.g, fx.ink.b, 0) }
        }
        Behavior on opacity { NumberAnimation { duration: fx.motion ? 140 : 0; easing.type: Easing.OutCubic } }
    }

    property bool hovered: false

    Repeater {
        id: rings
        model: 3
        Rectangle {
            visible: false
            color: "transparent"
            border.color: fx.ink
            radius: width / 2
            antialiasing: true
        }
    }

    Repeater {
        id: flecks
        model: 60
        Rectangle {
            visible: false
            color: fx.ink
            radius: width / 2
            antialiasing: true
        }
    }

    FrameAnimation {
        running: fx.active && fx.motion
        onTriggered: {
            InkFx.step(fx.fields, frameTime)
            fx._paint()
            if (fx.fields.length === 0) {
                fx.active = false
                fx._paint()
            }
        }
    }
}
