'use strict'
// What is on screen is always the current result: `pieces` of the source, one after another.
// Every change asks the app to write that result for real, and the player then plays that file.

const $ = id => document.getElementById(id)
const video = $('video')

let info, peaks            // the source: where it can be cut, and how it sounds
let pieces = []            // [{start, end}], positions in info.at
let bounds = []            // every cut of the result: {t, piece, cut, key}
let keys = []              // the bounds where the picture can resume
let total = 0              // seconds
let undone = [], done = []
let sel = null             // {a, b}: bounds
let placing = false        // choosing where the selection goes
let view = { from: 0, span: 20 }
let dropAt = null
let stopAt = null          // pause here (when watching only the selection)
let savedPieces = ''
let busy = false
let version = 0

const clamp = (x, lo, hi) => Math.min(hi, Math.max(lo, x))
const plural = (n, one, many) => `${n.toLocaleString('es', { maximumFractionDigits: 1 })} ${n === 1 ? one : many}`
function clock(t, decimals = 2) {
  const unit = 10 ** decimals, x = Math.round(Math.max(0, t) * unit), s = Math.floor(x / unit)
  const two = n => String(n).padStart(2, '0')
  const h = Math.floor(s / 3600), m = Math.floor(s / 60) % 60
  return (h ? h + ':' + two(m) : m) + ':' + two(s % 60) + (decimals ? ',' + String(x % unit).padStart(decimals, '0') : '')
}

// ---- Talking to the app

async function ask(path, body) {
  let r
  try { r = await fetch(path, body === undefined ? {} : { method: 'POST', body: JSON.stringify(body) }) }
  catch { throw Error('Easy Cut se ha cerrado. Vuelve a abrirlo.') }
  if (!r.ok) throw Error((await r.json().catch(() => ({}))).message || 'Algo ha fallado.')
  return r
}

async function during(text, work) {
  if (busy) return false
  busy = true
  $('toast').hidden = true
  hint('')
  $('busy-text').textContent = text
  const late = setTimeout(() => { $('busy').hidden = false }, 150)
  try { await work(); return true }
  catch (e) { toast(e.message, true); return false }
  finally { clearTimeout(late); busy = false; $('busy').hidden = true; refresh() }
}

let toastTimer
function toast(text, bad = false) {
  clearTimeout(toastTimer)
  $('toast').textContent = text
  $('toast').className = bad ? 'bad' : ''
  $('toast').hidden = false
  toastTimer = setTimeout(() => { $('toast').hidden = true }, bad ? 12000 : 7000)
}
$('toast').onclick = () => { $('toast').hidden = true }

// ---- Opening

async function showEditor() {
  info = await (await ask('info')).json()
  peaks = new Uint8Array(await (await ask('peaks')).arrayBuffer())
  pieces = [{ start: 0, end: info.at.length - 1 }]
  info.isKey = new Set(info.keys)
  savedPieces = JSON.stringify(pieces)
  done = []; undone = []; sel = null; placing = false
  measure()
  view = { from: 0, span: Math.min(20, total) }
  $('name').textContent = info.name
  const gap = total / info.keys.length
  const notes = []
  if (info.keys.length < 2 && total > 2) notes.push('Este vídeo se exportó sin puntos donde reanudar la imagen: sin recodificar solo se le puede quitar el final. Pide que lo exporten con un fotograma clave cada segundo y GOP cerrado.')
  else if (gap > 1.5) notes.push(`En este vídeo la imagen solo puede continuar cada ${gap.toFixed(1).replace('.', ',')} s de media (las marcas ▲). Para cortar más fino, pide que lo exporten con un fotograma clave cada segundo o menos.`)
  if (info.light_preview) notes.push('El navegador no puede reproducir este formato, así que ves una copia ligera. Se guarda con la calidad original.')
  $('notice').textContent = notes.join(' ')
  $('notice').hidden = !notes.length
  $('start').hidden = true
  $('editor').hidden = false
  loadVideo(0, false)
}

const leaveOk = () => !changed() || confirm('Hay cambios sin guardar. ¿Quieres descartarlos?')
const open = (path, body, text) => during(text, async () => { if ((await ask(path, body)).status === 200) await showEditor() })
const choose = () => { if (leaveOk()) open('choose', {}, 'Abriendo…') }
$('choose').onclick = $('another').onclick = choose
$('by-path').onsubmit = e => { e.preventDefault(); open('open', { path: $('path').value.trim().replace(/^(['"])(.*)\1$/, '$2') }, 'Leyendo el vídeo…') }

// ---- The result and its cuts

const time = cut => info.time[cut]

function measure() {
  bounds = []; total = 0
  pieces.forEach((p, piece) => {
    const shift = total - time(p.start)
    for (let cut = p.start; cut < p.end; cut++) bounds.push({ t: time(cut) + shift, piece, cut, key: info.isKey.has(cut) })
    total += time(p.end) - time(p.start)
  })
  bounds.push({ t: total, piece: pieces.length, cut: -1, key: true })
  bounds.forEach((b, i) => { b.i = i })
  keys = bounds.filter(b => b.key)
}

function nearestIndex(list, t) {
  let lo = 0, hi = list.length - 1
  while (lo < hi) { const mid = (lo + hi) >> 1; if (list[mid].t < t) lo = mid + 1; else hi = mid }
  return lo > 0 && t - list[lo - 1].t < list[lo].t - t ? lo - 1 : lo
}
const nearest = (list, t) => list[nearestIndex(list, t)]

/// The pieces split at `marks`, each part with the time where it starts.
function splitAt(...marks) {
  const parts = []
  let t = 0
  pieces.forEach((p, piece) => {
    const inside = marks.filter(m => m.piece === piece && m.cut > p.start).map(m => m.cut).sort((x, y) => x - y)
    let start = p.start
    for (const end of [...new Set(inside), p.end]) {
      parts.push({ start, end, t })
      t += time(end) - time(start)
      start = end
    }
  })
  return parts
}

/// Parts that continue each other in the source become one piece again, so nothing is cut there.
function joined(parts) {
  const out = []
  for (const { start, end } of parts) {
    const last = out[out.length - 1]
    if (last && last.end === start) last.end = end
    else out.push({ start, end })
  }
  return out
}

const inside = p => p.t > sel.a.t - 1e-6 && p.t < sel.b.t - 1e-6
const changed = () => !!info && JSON.stringify(pieces) !== savedPieces

async function apply(next, lookAt, before = { pieces, sel }) {
  const ok = await during('Preparando el resultado…', async () => {
    await ask('build', { pieces: next.map(p => ({ start: info.at[p.start], end: info.at[p.end] })) })
    pieces = next; sel = null; placing = false
    measure()
    if (before) { done.push(before); undone = [] }
  })
  if (ok) loadVideo(clamp(lookAt - 2, 0, total), before !== null)
  return ok
}

function remove() {
  if (!sel) return
  const rest = joined(splitAt(sel.a, sel.b).filter(p => !inside(p)))
  if (!rest.length) return toast('No puedes quitar el vídeo entero.', true)
  const at = sel.a.t
  apply(rest, at).then(ok => { if (ok) toast(at < 0.01 || at > total - 0.01 ? 'Quitado.' : 'Quitado. Mira cómo queda el corte; si no te convence, pulsa Deshacer.') })
}

function startMove() {
  if (!sel) return
  // The moved piece and what follows both need a place where the picture can start.
  const i = nearestIndex(keys, sel.a.t)
  const a = keys[i].t < sel.b.t ? keys[i] : keys[i - 1]
  if (a.t <= 0 && sel.b.t >= total) return toast('El trozo elegido es el vídeo entero.', true)
  const shifted = Math.abs(a.t - sel.a.t) > 0.02
  sel.a = a
  placing = true; dropAt = null
  video.pause()
  refresh()
  if (shifted) hint('Para moverlo, el trozo tiene que empezar en una marca ▲: lo he ajustado a la más cercana.')
}

function drop(mark) {
  if (mark.t > sel.a.t - 1e-6 && mark.t < sel.b.t + 1e-6) return toast('Ahí es donde ya está. Elige otro sitio.', true)
  const parts = splitAt(sel.a, sel.b, mark)
  const moving = parts.filter(inside), rest = parts.filter(p => !inside(p))
  let i = rest.findIndex(p => p.t > mark.t - 1e-6)
  if (i < 0) i = rest.length
  const length = sel.b.t - sel.a.t
  apply(joined([...rest.slice(0, i), ...moving, ...rest.slice(i)]), mark.t > sel.a.t ? mark.t - length : mark.t)
    .then(ok => { if (ok) toast('Movido. Mira cómo queda; si no te convence, pulsa Deshacer.') })
}

async function history(from, to) {
  const step = from[from.length - 1]
  if (!step || busy) return
  const here = { pieces, sel }
  const at = step.sel ? step.sel.a.t : video.currentTime
  if (await apply(step.pieces, at, null)) {
    from.pop(); to.push(here)
    // The bounds were measured again, but the same pieces give the same ones.
    sel = step.sel && { a: bounds[step.sel.a.i], b: bounds[step.sel.b.i] }
    if (sel) reveal(sel.a.t)
    refresh()
  }
}

async function save() {
  if (!changed()) return
  await during('Guardando…', async () => {
    const { path } = await (await ask('save', {})).json()
    savedPieces = JSON.stringify(pieces)
    toast('Guardado en ' + path)
  })
}

// ---- Player

function loadVideo(at, play) {
  stopAt = null
  video.src = 'video?v=' + ++version
  video.currentTime = at
  setSpeed(speed)
  reveal(at)
  if (play) video.play().catch(() => {})
  refresh()
}
video.onerror = () => { if (info) toast('No se puede reproducir este vídeo en este navegador. Prueba con Chrome.', true) }

const seek = t => { stopAt = null; video.currentTime = clamp(t, 0, Math.max(0, total - 0.001)) }
function toggle() {
  stopAt = null
  if (video.paused) video.play().catch(() => {}); else video.pause()
}
/// Shows the frame on the kept side of an edge: the last one before `a`, the first one from `b`.
function showEdge(side) {
  video.pause()
  const frame = 0.004
  seek(side === 'a' ? sel.a.t - frame : sel.b.t + frame)
}

let speed = 1
/// Only how fast it is watched. The file is never touched.
function setSpeed(x) {
  speed = x
  video.defaultPlaybackRate = video.playbackRate = x
  for (const b of document.querySelectorAll('[data-speed]')) b.setAttribute('aria-pressed', +b.dataset.speed === x)
}
for (const b of document.querySelectorAll('[data-speed]')) b.onclick = () => setSpeed(+b.dataset.speed)

// ---- Selecting

function setEdge(side, t) {
  const was = sel
  if (side === 'a') {
    const b = sel ? sel.b : keys[keys.length - 1]
    let i = nearestIndex(bounds, t)
    if (bounds[i].t >= b.t) i = b.i - 1
    sel = { a: bounds[Math.max(0, i)], b }
  } else {
    const a = sel ? sel.a : bounds[0]
    let i = nearestIndex(keys, t)
    while (i < keys.length - 1 && keys[i].t <= a.t) i++
    sel = { a, b: keys[i] }
    if (sel.b.t <= a.t) { sel = was; return }
    const off = sel.b.t - t
    hint(Math.abs(off) > 0.15 ? `Sin recodificar, la imagen solo puede continuar en las marcas ▲. La más cercana está ${plural(Math.abs(off), 'segundo', 'segundos')} ${off > 0 ? 'después' : 'antes'}.` : '')
  }
  refresh()
}

function nudge(side, by) {
  const list = side === 'a' ? bounds : keys
  const to = list[clamp(list.indexOf(sel[side]) + by, 0, list.length - 1)]
  if (side === 'a' ? to.t >= sel.b.t : to.t <= sel.a.t) return
  sel[side] = to
  hint('')
  showEdge(side); reveal(to.t); refresh()
}
for (const b of document.querySelectorAll('[data-nudge]')) b.onclick = () => { const [side, by] = b.dataset.nudge.split(','); nudge(side, +by) }

function cancel() {
  if (placing) placing = false; else sel = null
  hint(''); refresh()
}

// ---- Drawing

const detail = $('detail'), overview = $('overview')
const hint = text => { $('hint').textContent = text }
function reveal(t) { if (t < view.from || t > view.from + view.span) setView(t - view.span / 3) }
function setView(from, span = view.span) { view = { span, from: clamp(from, 0, Math.max(0, total - span)) } }

/// Loudest moment of the result between two times, from 0 to 1.
function loudness(t0, t1, piece) {
  const p = pieces[piece.i], shift = time(p.start) - piece.t - info.peaks_start
  const from = Math.max(0, Math.floor((t0 + shift) * 100)), to = Math.min(peaks.length, Math.max(from + 1, Math.ceil((t1 + shift) * 100)))
  let top = 0
  for (let i = from; i < to; i++) if (peaks[i] > top) top = peaks[i]
  return Math.sqrt(top / 255)
}

function paint(canvas, from, span, full) {
  const ratio = devicePixelRatio, w = canvas.clientWidth, h = canvas.clientHeight
  if (canvas.width !== Math.round(w * ratio) || canvas.height !== Math.round(h * ratio)) { canvas.width = Math.round(w * ratio); canvas.height = Math.round(h * ratio) }
  const g = canvas.getContext('2d')
  g.setTransform(ratio, 0, 0, ratio, 0, 0)
  g.clearRect(0, 0, w, h)
  const x = t => (t - from) / span * w
  const ruler = full ? 0 : 20, foot = full ? 0 : 14, middle = ruler + (h - ruler - foot) / 2, room = (h - ruler - foot) / 2 - 3

  const starts = []
  let t = 0
  pieces.forEach((p, i) => { starts.push({ i, t }); t += time(p.end) - time(p.start) })
  let k = 0
  g.fillStyle = '#7d8796'
  for (let px = 0; px < w; px++) {
    const t0 = from + px / w * span, t1 = from + (px + 1) / w * span
    while (k + 1 < starts.length && starts[k + 1].t <= t0) k++
    const y = Math.max(0.5, loudness(t0, Math.min(t1, k + 1 < starts.length ? starts[k + 1].t : total), starts[k]) * room)
    g.fillRect(px, middle - y, 1, y * 2)
  }

  if (!full) {
    g.font = '12px system-ui'; g.textBaseline = 'top'
    const step = [0.5, 1, 2, 5, 10, 30, 60, 120, 300, 600, 1800].find(s => s / span * w > 70) || 3600
    for (let s = Math.ceil(from / step) * step; s < from + span; s += step) {
      g.fillStyle = '#3a3f48'; g.fillRect(x(s), 0, 1, ruler)
      g.fillStyle = '#a3a9b4'; g.fillText(clock(s, step < 1 ? 1 : 0), x(s) + 4, 3)
    }
  }
  if (sel) {
    g.fillStyle = placing ? '#4c9dff55' : '#ff625755'
    g.fillRect(x(sel.a.t), ruler, Math.max(2, x(sel.b.t) - x(sel.a.t)), h - ruler)
  }
  // Where the picture can resume.
  if (!full) {
    g.fillStyle = '#ffc24b'
    let last = -99
    for (let i = nearestIndex(keys, from); i < keys.length && keys[i].t <= from + span; i++) {
      const kx = x(keys[i].t)
      if (kx - last < 7) continue
      last = kx
      g.beginPath(); g.moveTo(kx, h - 12); g.lineTo(kx - 5, h - 2); g.lineTo(kx + 5, h - 2); g.fill()
      if (placing) g.fillRect(kx, ruler, 1, h - ruler - 12)
    }
  }
  // Where two pieces meet.
  g.fillStyle = '#5ddc9a'
  for (const s of starts.slice(1)) g.fillRect(x(s.t) - 1, ruler, 2, h - ruler - foot)
  if (sel && !full && !placing) {
    g.fillStyle = '#ff6257'
    for (const e of [sel.a, sel.b]) { g.fillRect(x(e.t) - 1, ruler, 3, h - ruler); g.beginPath(); g.roundRect(x(e.t) - 6, middle - 15, 13, 30, 5); g.fill() }
  }
  if (placing && dropAt) { g.fillStyle = '#4c9dff'; g.fillRect(x(dropAt.t) - 2, 0, 4, h) }
  if (full) { g.strokeStyle = '#eceef1'; g.lineWidth = 1.5; g.strokeRect(x(view.from) + 1, 1, Math.max(4, view.span / span * w - 2), h - 2) }
  g.fillStyle = '#fff'
  g.fillRect(x(video.currentTime) - 1, 0, 2, h)
}

function frame() {
  if (info && !$('editor').hidden) {
    const t = video.currentTime
    if (stopAt !== null && t >= stopAt) { video.pause(); stopAt = null }
    if (!video.paused && !drag && (t > view.from + view.span * 0.9 || t < view.from)) setView(t - view.span * 0.1)
    $('clock').textContent = `${clock(t)} de ${clock(total)}`
    paint(detail, view.from, view.span, false)
    paint(overview, 0, total, true)
  }
  requestAnimationFrame(frame)
}

function refresh() {
  if (!info) return
  $('play').textContent = video.paused ? '▶ Reproducir' : '❚❚ Pausa'
  $('undo').disabled = !done.length
  $('redo').disabled = !undone.length
  $('save').disabled = !changed()
  $('no-selection').hidden = !!sel
  $('selection').hidden = !sel || placing
  $('placing').hidden = !placing
  if (sel) {
    $('sel-a').textContent = clock(sel.a.t)
    $('sel-b').textContent = clock(sel.b.t)
    $('sel-length').textContent = `(${plural(Math.round((sel.b.t - sel.a.t) * 10) / 10, 'segundo', 'segundos')})`
  }
}
video.onplay = video.onpause = refresh

// ---- Mouse and keyboard

let drag = null
const timeAt = (e, canvas) => {
  const r = canvas.getBoundingClientRect(), f = clamp((e.clientX - r.left) / r.width, 0, 1)
  return canvas === overview ? f * total : view.from + f * view.span
}
/// The edge of the selection under the pointer, if any.
function edgeAt(e) {
  if (!sel || placing) return null
  const t = timeAt(e, detail), near = 9 / detail.clientWidth * view.span
  const da = Math.abs(t - sel.a.t), db = Math.abs(t - sel.b.t)
  return Math.min(da, db) > near ? null : da < db ? 'a' : 'b'
}

detail.onpointerdown = e => {
  if (busy || e.button) return
  const t = timeAt(e, detail)
  if (placing) return drop(nearest(keys, t))
  detail.setPointerCapture(e.pointerId)
  drag = { side: edgeAt(e), x: e.clientX, t }
}
detail.onpointermove = e => {
  const t = timeAt(e, detail)
  if (placing) { dropAt = nearest(keys, t); return }
  if (!drag) { detail.style.cursor = edgeAt(e) ? 'ew-resize' : ''; return }
  if (!drag.side) {
    if (Math.abs(e.clientX - drag.x) < 5) return
    // A new selection: the press is one edge and the pointer drags the other.
    drag.fresh = true
  }
  if (drag.fresh) {
    sel = null
    const a = Math.min(t, drag.t), b = Math.max(t, drag.t)
    drag.side = t < drag.t ? 'a' : 'b'
    let first = nearest(bounds, a)
    if (first.t >= total) first = bounds[bounds.length - 2]
    sel = { a: first, b: keys[keys.length - 1] }
    setEdge('b', b)
  } else setEdge(drag.side, t)
  showEdge(drag.side)
}
detail.onpointerup = detail.onpointercancel = e => {
  if (drag && !drag.side) { seek(drag.t) }
  drag = null
}
detail.addEventListener('wheel', e => {
  e.preventDefault()
  if (e.ctrlKey || e.metaKey) zoom(e.deltaY > 0 ? 1.2 : 1 / 1.2, timeAt(e, detail))
  else setView(view.from + (e.deltaY + e.deltaX) / 800 * view.span)
}, { passive: false })

function zoom(by, around = clamp(video.currentTime, view.from, view.from + view.span)) {
  const span = clamp(view.span * by, Math.min(2, total), total)
  setView(around - (around - view.from) * span / view.span, span)
}
$('zoom-in').onclick = () => zoom(0.5)
$('zoom-out').onclick = () => zoom(2)

overview.onpointerdown = e => {
  if (busy || e.button) return
  if (placing) return drop(nearest(keys, timeAt(e, overview)))
  overview.setPointerCapture(e.pointerId)
  drag = { overview: true }
  overview.onpointermove(e)
}
overview.onpointermove = e => {
  const t = timeAt(e, overview)
  if (placing) { dropAt = nearest(keys, t); setView(t - view.span / 2) }
  else if (drag) { seek(t); setView(t - view.span / 2) }
}
overview.onpointerup = overview.onpointercancel = () => { drag = null }

video.onclick = $('play').onclick = toggle
$('mark-start').onclick = () => { setEdge('a', video.currentTime); hint('Ahora ve hasta donde acaba el trozo y pulsa O, o arrastra el borde rojo.') }
$('mark-end').onclick = () => setEdge('b', video.currentTime)
$('hear').onclick = () => { seek(sel.a.t); stopAt = sel.b.t; video.play().catch(() => {}) }
$('remove').onclick = remove
$('move').onclick = startMove
$('cancel').onclick = $('cancel-move').onclick = cancel
$('to-start').onclick = () => drop(bounds[0])
$('to-end').onclick = () => drop(bounds[bounds.length - 1])
$('undo').onclick = () => history(done, undone)
$('redo').onclick = () => history(undone, done)
$('save').onclick = save

addEventListener('keydown', e => {
  if ($('editor').hidden || busy || e.target.matches('input')) return
  const k = e.key.toLowerCase(), command = e.ctrlKey || e.metaKey
  const act = command
    ? { z: () => (e.shiftKey ? $('redo') : $('undo')).click(), y: () => $('redo').click(), s: save }[k]
    : {
        ' ': toggle,
        arrowleft: () => { video.pause(); seek(video.currentTime - (e.shiftKey ? 1 : 1 / 25)); reveal(video.currentTime) },
        arrowright: () => { video.pause(); seek(video.currentTime + (e.shiftKey ? 1 : 1 / 25)); reveal(video.currentTime) },
        i: () => { if (!placing) $('mark-start').click() },
        o: () => { if (!placing) $('mark-end').click() },
        1: () => setSpeed(1),
        2: () => setSpeed(2),
        delete: () => { if (!placing) remove() },
        backspace: () => { if (!placing) remove() },
        escape: cancel,
      }[k]
  if (act) { e.preventDefault(); act() }
})
// Buttons don't keep the focus, so the space bar always plays and pauses.
addEventListener('click', e => { const b = e.target.closest('button'); if (b && e.detail) b.blur() })

addEventListener('beforeunload', e => { if (changed()) e.preventDefault() })
addEventListener('pagehide', () => navigator.sendBeacon('bye'))
addEventListener('pageshow', e => { if (e.persisted) location.reload() })

setSpeed(1)
requestAnimationFrame(frame)
during('Leyendo el vídeo…', async () => { if ((await ask('hello', {})).status === 200) await showEditor() })
