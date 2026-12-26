.pragma library

// InkFx — the Ink-Form particle math for HyprFM's file icons: a ring + flecks on hover, a burst on click.
// Plain objects in a flat array; the view steps and draws them from one Canvas while they are alive.

function _rand(a, b) { return a + Math.random() * (b - a) }

function _css(c, a) {
    return "rgba(" + Math.round(c.r * 255) + "," + Math.round(c.g * 255) + "," + Math.round(c.b * 255) + ","
        + Math.max(0, Math.min(1, a)) + ")"
}

function _ring(x, y, r0, r1, width, life) {
    return { kind: "ring", x: x, y: y, r0: r0, r1: r1, width: width, t: 0, life: life, color: null }
}

function _fleck(x, y, vx, vy, r, life, gravity) {
    return { kind: "fleck", x: x, y: y, vx: vx, vy: vy, r: r, t: 0, life: life, g: gravity || 0, color: null }
}

// Inkform hover: ink leans IN toward the icon (the launcher pulls particles from the background into the result),
// with one soft ring settling under it. The flecks die at the icon edge instead of flying past it.
function hover(x, y, size, color) {
    const ring = _ring(x, y, size * 0.34, size * 0.70, 1.4, 0.42)
    ring.color = color
    const out = [ring]
    const n = 10
    for (let i = 0; i < n; i++) {
        const a = (i / n) * Math.PI * 2 + _rand(-0.18, 0.18)
        const d = _rand(0.62, 0.98) * size
        const sp = _rand(34, 72)
        const f = _fleck(x + Math.cos(a) * d, y + Math.sin(a) * d,
                         -Math.cos(a) * sp, -Math.sin(a) * sp,
                         _rand(0.9, 2.0), _rand(0.30, 0.46), 0)
        f.color = color
        out.push(f)
    }
    return out
}

// Inkform imprint: the ring collapses into the icon and the ink is drawn to the centre, the way a launched result
// prints into the page. Short and inward — not a firework.
// the press ripple alone (the glyph does the imprint)
function ripple(x, y, size, color) {
    const ring = _ring(x, y, size * 1.05, size * 0.30, 1.6, 0.32)
    ring.color = color
    return [ring]
}

function imprint(x, y, size, color) {
    const ring = _ring(x, y, size * 1.05, size * 0.30, 1.6, 0.32)
    ring.color = color
    const out = [ring]
    const n = 14
    for (let i = 0; i < n; i++) {
        const a = (i / n) * Math.PI * 2 + _rand(-0.12, 0.12)
        const d = _rand(0.45, 0.85) * size
        const sp = _rand(90, 170)
        const f = _fleck(x + Math.cos(a) * d, y + Math.sin(a) * d,
                         -Math.cos(a) * sp, -Math.sin(a) * sp,
                         _rand(1.0, 2.4), _rand(0.20, 0.34), 0)
        f.color = color
        out.push(f)
    }
    return out
}

function fade(fields) {
    for (let i = 0; i < fields.length; i++) {
        const f = fields[i]
        f.life = Math.min(f.life, f.t + 0.12)
    }
    return fields
}

function step(fields, dt) {
    const d = Math.min(dt, 0.05)   // a hitch must not teleport the flecks
    for (let i = fields.length - 1; i >= 0; i--) {
        const f = fields[i]
        f.t += d
        if (f.kind === "fleck") {
            f.x += f.vx * d
            f.y += f.vy * d
            const drag = Math.pow(0.16, d)
            f.vx *= drag
            f.vy = f.vy * drag + f.g * d
        }
        if (f.t >= f.life) fields.splice(i, 1)
    }
    return fields.length
}

function draw(ctx, fields, w, h) {
    ctx.clearRect(0, 0, w, h)
    for (let i = 0; i < fields.length; i++) {
        const f = fields[i]
        const p = Math.max(0, Math.min(1, f.t / f.life))
        if (f.kind === "ring") {
            const r = f.r0 + (f.r1 - f.r0) * (1 - Math.pow(1 - p, 3))
            ctx.beginPath()
            ctx.arc(f.x, f.y, r, 0, Math.PI * 2)
            ctx.strokeStyle = _css(f.color, (1 - p) * 0.55)
            ctx.lineWidth = f.width
            ctx.stroke()
        } else {
            ctx.beginPath()
            ctx.arc(f.x, f.y, Math.max(0.4, f.r * (1 - p * 0.6)), 0, Math.PI * 2)
            ctx.fillStyle = _css(f.color, (1 - p) * 0.85)
            ctx.fill()
        }
    }
}
