import QtQuick
import HyprFM

// InkGlyph — an Ink-Form icon drawn as a particle formation (points sampled from the SVG by tools/inkform-glyphs.py).
// At rest it is a still dot glyph; on hover the dots breathe and lean away from the pointer; on click the formation
// imprints (squeezes toward its centre and springs back), the way an Inkform result prints into the page.
Item {
    id: g
    property var points: []
    property real iconSize: 64
    property color ink: Theme.text
    property bool hovered: false

    readonly property bool motion: !Theme.reducedMotion
    readonly property real dot: Math.max(1.4, iconSize / 32)

    width: iconSize
    height: iconSize
    Accessible.ignored: true

    property real _t: 0
    property real _jig: 0           // hover breathing 0..1
    property real _imp: 0           // imprint 0..1
    property real _impV: 0
    property real _mx: -9999
    property real _my: -9999

    function imprint() {
        if (!g.motion) return
        g._imp = 1
        g._impV = -0.6
        anim.restart()
    }

    function setPointer(localX, localY) {
        g._mx = localX
        g._my = localY
    }

    function reset() {
        g.hovered = false
        g._jig = 0
        g._imp = 0
        g._impV = 0
        g._mx = -9999
        g._my = -9999
        g._layout()
    }

    function _layout() {
        const n = g.points.length
        const scale = 1 - 0.16 * g._imp
        const t = g._t
        for (let i = 0; i < n; i++) {
            const d = dots.itemAt(i)
            if (!d) continue
            const p = g.points[i]
            let x = (p[0] * g.width - g.width / 2) * scale + g.width / 2
            let y = (p[1] * g.height - g.height / 2) * scale + g.height / 2
            // breathing: a small per-dot wobble while hovered, plus a lean away from the pointer
            if (g._jig > 0.001) {
                const ph = i * 1.7
                x += Math.sin(t * 7 + ph) * 1.2 * g._jig
                y += Math.cos(t * 6 + ph * 1.3) * 1.2 * g._jig
                const dx = x - g._mx, dy = y - g._my
                const dd = Math.sqrt(dx * dx + dy * dy)
                if (dd < g.width * 0.55 && dd > 0.001) {
                    const push = (1 - dd / (g.width * 0.55)) * 2.6 * g._jig
                    x += dx / dd * push
                    y += dy / dd * push
                }
            }
            d.x = x - d.width / 2
            d.y = y - d.height / 2
        }
    }

    Repeater {
        id: dots
        model: g.points
        Rectangle {
            width: g.dot
            height: g.dot
            radius: g.dot / 2
            color: g.ink
            antialiasing: true
        }
    }

    onPointsChanged: Qt.callLater(g._layout)
    onIconSizeChanged: Qt.callLater(g._layout)
    Component.onCompleted: g._layout()

    onHoveredChanged: anim.restart()

    FrameAnimation {
        id: anim
        running: g.motion && (g.hovered || g._imp > 0.001 || g._jig > 0.001)
        onTriggered: {
            const dt = Math.min(0.05, frameTime)
            g._t += dt
            g._jig += ((g.hovered ? 1 : 0) - g._jig) * Math.min(1, dt * 12)
            // damped spring for the imprint squeeze
            g._impV += (-38 * g._imp - 9 * g._impV) * dt
            g._imp = Math.max(0, Math.min(1, g._imp + g._impV * dt))
            if (!g.motion) { g._jig = 0; g._imp = 0 }
            g._layout()
        }
    }
}
