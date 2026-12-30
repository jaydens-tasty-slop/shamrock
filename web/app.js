import { PLAYERS, deviceOf, flavorsOf } from './players.js';
import { goOffline, outdated, reload } from './offline.js';
import { fromShelf, idOf, shelf, take } from './shelf.js';
import { asBuild, extrasOn, removeExtras, setUpKeeping, showKeeping, withKept } from './keep.js';
import { openBuilds, openPlayers, setUpPicker, shortName } from './picker.js';
import { realScale, setUpRealSize } from './real-size.js';
import { openSpeedTest } from './speed-test.js';
import { CardKeeper, cardName, loadCard } from './card.js';
import { createMicrophone, playbackOnly } from './microphone.js';

const $ = id => document.getElementById(id);
const params = new URLSearchParams(location.search);
// ?embed: the player and its keys alone, for a frame in another page.
const EMBED = params.has('embed');
document.body.classList.toggle('embed', EMBED);
// A page of tools/demos.py: one plugin of a release, and nothing that is kept here is touched.
const DEMO = JSON.parse(document.documentElement.dataset.demo ?? 'null');
document.body.classList.toggle('demo', !!DEMO);
// ?as=1 or 2: one of the two players of two.html, each with a card of its own
const AS = +params.get('as') || 0;
document.body.classList.toggle('narrow', !!AS);
const ROOT = new URL(document.documentElement.dataset.root ?? './', location.href);
const canvas = $('screen'), ctx = canvas.getContext('2d', { alpha: false });
// ?fake: the test picture, whatever is installed.
const EMULATOR = params.has('fake') ? './fake/emulator.js' : './emu/emulator.js';

// File URLs in the list are relative to it.
const LIST = new URL(params.has('fake') ? 'fake/builds.json' : 'builds.json', ROOT);

let builds = [];
let extras = null;      // test music, books and videos, from the list
let current = null;     // { playerId, build?, full?, file?, open? }
let emu = null, keeper = null, starting = false, paused = false;

// ---- Screen ----------------------------------------------------------------

// Whole-number scaling in the display's own pixels: each player pixel is k
// device pixels square, so an iPhone (3 per CSS pixel) gets more sizes to
// choose from than 1x, 2x, 3x. The room is the stage's: "measuring" has it take
// all it can get, and after that it is as large as style.css wants it.
function fitScreen() {
  const { width, height, inches } = PLAYERS[current.playerId].screen, dpr = window.devicePixelRatio || 1;
  const stage = $('stage'), controls = $('controls');
  controls.style.removeProperty('--ring');
  canvas.style.width = canvas.style.height = '0';
  document.body.classList.add('measuring');
  const css = getComputedStyle(stage), box = stage.getBoundingClientRect();
  const w = box.width - parseFloat(css.paddingLeft) - parseFloat(css.paddingRight);
  const h = box.height - parseFloat(css.paddingTop) - parseFloat(css.paddingBottom);
  document.body.classList.remove('measuring');
  const real = EMBED || DEMO ? 0 : realScale({ width, height, inches }) * dpr, room = Math.min(w * dpr / width, h * dpr / height);
  $('size-note').hidden = real <= room;
  // Halves are as good on a display this fine, where a whole step is a lot
  const step = AS ? 4 : dpr >= 3 && room < 6 ? 2 : 1;
  const k = real && real <= room ? real : Math.max(1, Math.floor(room * step + .001) / step);
  canvas.classList.toggle('smooth', !Number.isInteger(k * step));
  canvas.style.width = `${width * k / dpr}px`;
  canvas.style.height = `${height * k / dpr}px`;
  scale = k / dpr;
  // The ring gets what the screen leaves, up to a thumb's reach
  const css2 = getComputedStyle(controls), ring = parseFloat(css2.getPropertyValue('--ring')), most = parseFloat(css2.getPropertyValue('--ring-most'));
  if (most) controls.style.setProperty('--ring', `${Math.max(ring, Math.min(most, controls.clientWidth - (controls.classList.contains('alone') ? 32 : 150), Math.floor(ring + h - height * scale - 4)))}px`);
  roundCorners();
}

// The glass's round corners hide some of the picture: the emulator says how much.
let scale = 1, cornerRadius = 0;
const CORNERS = 'shamrock-corners';
try { $('corners').checked = localStorage.getItem(CORNERS) !== 'off'; } catch { $('corners').checked = true; }
function roundCorners() {
  $('glass').hidden = !cornerRadius;
  canvas.style.borderRadius = $('corners').checked ? `${cornerRadius * scale}px` : '';
}
$('corners').addEventListener('change', () => {
  try { localStorage.setItem(CORNERS, $('corners').checked ? 'on' : 'off'); } catch { /* for this visit */ }
  roundCorners();
});

let image = null, rgba = null;
const LUT = new Uint32Array(65536);
for (let v = 0; v < 65536; v++) {
  const r = v >> 11, g = v >> 5 & 63, b = v & 31;
  LUT[v] = (0xff000000 | (b << 3 | b >> 2) << 16 | (g << 2 | g >> 4) << 8 | (r << 3 | r >> 2)) >>> 0;
}
function draw({ width, height, pixels, brightness, cornerRadius: radius = 0 }) {
  if (radius !== cornerRadius) { cornerRadius = radius; roundCorners(); }
  if (!image || image.width !== width || image.height !== height) {
    canvas.width = width; canvas.height = height;
    image = ctx.createImageData(width, height);
    rgba = new Uint32Array(image.data.buffer);
  }
  for (let i = 0; i < rgba.length; i++) rgba[i] = LUT[pixels[i]];
  ctx.putImageData(image, 0, 0);
  canvas.style.opacity = brightness === undefined ? '' : brightness ** 0.25;    // a dim panel still reads well
}

let shown = 0;
function loop() {
  if (emu && !paused) {
    const f = emu.frame();
    if (f) { draw(f); shown++; }
  }
  requestAnimationFrame(loop);
}

$('speed-test').addEventListener('click', async () => {
  const { speedTest } = await import(EMULATOR);
  openSpeedTest(speedTest);
  $('more-sheet').close();
});

// The pause button keeps its place while there is something to pause.
function showRunning() {
  $('pause').hidden = !emu;
  $('pause').classList.toggle('paused', paused);
  $('pause').setAttribute('aria-label', paused ? 'Go on' : 'Pause');
  document.body.classList.toggle('on', !!emu && !paused);
  if (!emu || paused) { $('speed').textContent = ''; $('slow').hidden = true; behind = 0; }
}

// ---- Speed -----------------------------------------------------------------

const SPEED = 'shamrock-show-speed';
try { $('show-speed').checked = localStorage.getItem(SPEED) === 'on'; } catch { /* off */ }
$('show-speed').addEventListener('change', () => {
  try { localStorage.setItem(SPEED, $('show-speed').checked ? 'on' : 'off'); } catch { /* for this visit */ }
});
// A device that can't keep up for this long is told of, and until it has kept up for as long
const BEHIND = 4;               // seconds
let mark = null, behind = 0;    // from -BEHIND, keeping up, to BEHIND
setInterval(() => {
  if (!emu || paused) { mark = null; return; }
  const s = emu.stats(), t = performance.now();
  if (mark && t > mark.t) {
    const dt = t - mark.t, mips = (s.instructions - mark.instructions) / dt / 1000;
    const real = 100 * (s.guestMs - mark.guestMs) / dt;
    behind = s.percent < 100 || real < 90 ? Math.min(BEHIND, Math.max(0, behind) + 1) : Math.max(-BEHIND, Math.min(0, behind) - 1);
    if (Math.abs(behind) === BEHIND) $('slow').hidden = behind < 0;
    $('speed').textContent = $('show-speed').checked ? `${mips.toFixed(0)} M instr/s · ${real.toFixed(0)}% speed${s.percent < 100 ? ` · CPU ${s.percent}%` : ''} · ${Math.round(shown * 1000 / dt)} fps` : '';
  }
  mark = { t, ...s };
  shown = 0;
}, 1000);

// ---- Sound -----------------------------------------------------------------

let audio = null, node = null, worklet = null;
// Has to be called inside a tap: Safari starts sound only then.
function unlockAudio() {
  playbackOnly();
  if (!audio) {
    audio = new (window.AudioContext || window.webkitAudioContext)({ latencyHint: 'interactive' });
    if (audio.audioWorklet)
      worklet = audio.audioWorklet.addModule('audio-worklet.js').then(() => {
        node = new AudioWorkletNode(audio, 'player', { numberOfInputs: 0, outputChannelCount: [2] });
        node.connect(audio.destination);
        return audio;
      });
    worklet?.catch(e => console.warn('No sound:', e));
  }
  if (audio.state !== 'running') audio.resume().catch(() => {});
}
// iOS may stop the sound when the microphone opens or closes
addEventListener('pointerup', () => { if (emu && !paused && audio && audio.state !== 'running') audio.resume().catch(() => {}); });
function onAudio(samples, rate) {
  if (!node) return;
  const copy = samples.slice();         // the emulator may reuse its buffer
  node.port.postMessage({ samples: copy, rate }, [copy.buffer]);
}

// The stage has the line on the microphone: it shows in a frame, too.
const microphone = createMicrophone({
  context: () => worklet ?? Promise.reject(new Error('no sound')),
  feed: (samples, rate) => emu?.microphone?.(samples, rate),
  show(text, allow = null) {
    $('mic').hidden = !text;
    $('mic-text').textContent = text;
    $('mic-allow').hidden = !allow;
    $('mic-allow').onclick = allow && (() => { unlockAudio(); allow(); });
  },
});
$('mic-close').addEventListener('click', () => { $('mic').hidden = true; });

// ---- Keys ------------------------------------------------------------------

// A quick tap can be over before the firmware looks at its keys, so everything
// pressed stays down at least this long.
const SHORTEST_PRESS = 80;
const presses = new Map();      // what is down -> { since, letGo, timer }
function pressed(what, letGo) {
  const before = presses.get(what);
  if (before) { clearTimeout(before.timer); before.letGo(); }
  presses.set(what, { since: performance.now(), letGo });
}
function released(what) {
  const p = presses.get(what);
  if (!p) return;
  const end = () => { presses.delete(what); p.letGo(); };
  const left = p.since + SHORTEST_PRESS - performance.now();
  if (left > 0) p.timer = setTimeout(end, left); else end();
}
function keyDown(name) {
  const e = emu;
  if (!e) return;
  pressed('key ' + name, () => e.key(name, false));
  e.key(name, true);
}
const keyUp = name => released('key ' + name);
function touchDown([slot, x, y], when) {
  emu.touch(slot, x, y, true, when);
  return Object.assign([slot, x, y], { emu, x, y, when });
}
function touchTo(touch, [x, y], when) {
  touch[1] = x; touch[2] = y;
  touch.moved ||= Math.hypot(x - touch.x, y - touch.y) > 8;
  touch.emu.touch(touch[0], x, y, true, when);
}
// A quick tap is made longer; a swipe isn't, or it would end with the finger at
// rest, and a player doesn't take that for one.
function touchUp(touch, when = performance.now()) {
  touch.emu.touch(...touch, false, touch.moved ? when : Math.max(when, touch.when + SHORTEST_PRESS));
}

// Several fingers and keyboard keys can hold one key: it goes up when
// the last of them lets go.
const holders = new Map();      // key name -> Set of who holds it
function hold(who, names) {
  for (const [name, set] of holders)
    if (set.has(who) && !names.includes(name)) {
      set.delete(who);
      if (!set.size) { holders.delete(name); keyUp(name); }
    }
  for (const name of names) {
    let set = holders.get(name);
    if (!set) { holders.set(name, set = new Set()); keyDown(name); }
    set.add(who);
  }
  for (const el of document.querySelectorAll('[data-key]')) el.classList.toggle('down', holders.has(el.dataset.key));
}
const touches = new Map();      // pointerId -> what touchDown() returned
function releaseAll() {
  for (const name of holders.keys()) keyUp(name);
  holders.clear();
  for (const t of touches.values()) touchUp(t);
  touches.clear(); outside.clear();
  for (const el of document.querySelectorAll('.down')) el.classList.remove('down');
}

// Calls names(event) for as long as a pointer is down on el.
function press(el, names) {
  const move = e => { e.preventDefault(); hold('p' + e.pointerId, names(e)); };
  el.addEventListener('pointerdown', e => {
    if (e.button) return;
    el.setPointerCapture(e.pointerId);
    move(e);
  });
  el.addEventListener('pointermove', e => { if (el.hasPointerCapture(e.pointerId)) move(e); });
  for (const t of ['pointerup', 'pointercancel', 'lostpointercapture'])
    el.addEventListener(t, e => hold('p' + e.pointerId, []));
  el.addEventListener('contextmenu', e => e.preventDefault());
}

// Which key of the ring a point presses: the middle or one side. Right between
// two sides, at the rim, a thumb presses both, as on the player (Up + Left is
// Home): but only where it comes down, not where it slides across, and in a zone
// so narrow that a thumb meant for one side doesn't land there.
const BETWEEN = { land: 10, stay: 20, rim: .68 };       // degrees to either side; of the radius
const both = new Map();         // pointerId -> the two keys it came down on
const began = new Map();        // pointerId -> the side it presses, if it came down on one
function padKeys(el, e) {
  const r = el.getBoundingClientRect(), x = e.clientX - r.left - r.width / 2, y = e.clientY - r.top - r.height / 2;
  const far = Math.hypot(x, y) / (r.width / 2), a = (Math.atan2(y, x) * 180 / Math.PI + 360) % 360;       // clockwise from the right
  const off = Math.abs(a % 90 - 45), pair = [['right', 'down'], ['down', 'left'], ['up', 'left'], ['up', 'right']][Math.floor(a / 90)];
  const side = ['right', 'down', 'left', 'up'][Math.round(a / 90) % 4], middle = far < .4;
  if (e.type === 'pointerdown') began.delete(e.pointerId);
  // A thumb that holds a side and rolls inwards doesn't press the middle
  if (!middle && (e.type === 'pointerdown' || began.has(e.pointerId))) began.set(e.pointerId, side);
  if (e.type === 'pointerdown' && off < BETWEEN.land && far > BETWEEN.rim) both.set(e.pointerId, pair);
  if (both.get(e.pointerId)?.join() === pair.join() && off < BETWEEN.stay && far > BETWEEN.rim - .15) return pair;
  both.delete(e.pointerId);
  return [began.get(e.pointerId) ?? (middle ? 'select' : side)];
}

function button(label, { key, title } = {}) {
  const b = document.createElement('button');
  b.type = 'button'; b.className = 'key'; b.textContent = label;
  if (key) b.dataset.key = key;
  if (title) { b.title = title; b.setAttribute('aria-label', title); }
  return b;
}

// The ring with its other keys left and right of it, or a touch player's keys
function buildControls(p) {
  const box = $('controls'), sides = { left: document.createElement('div'), right: document.createElement('div') };
  for (const [name, side] of Object.entries(sides)) side.className = `side ${name}`;
  for (const k of [...p.above ?? [], ...p.keys ?? []]) {
    const b = button(k.label, { key: k.key, title: k.name });
    press(b, () => [k.key]);
    sides[k.side].append(b);
  }
  box.className = !p.pad ? 'row' : p.above || p.keys ? 'ring' : 'ring alone';
  box.replaceChildren(sides.left, sides.right);
  if (!p.pad) return;
  const pad = document.createElement('div'); pad.className = 'pad';
  pad.setAttribute('role', 'group'); pad.setAttribute('aria-label', 'Ring');
  for (const [name, cls, key] of [['up', 'up', 'up'], ['down', 'downkey', 'down'], ['left', 'left', 'left'], ['right', 'right', 'right'], ['center', 'center', 'select']]) {
    const i = document.createElement('i'); i.className = cls; i.dataset.key = key; i.textContent = p.pad[name] + '\uFE0E';
    i.setAttribute('role', 'button'); i.setAttribute('aria-label', name); pad.append(i);
  }
  press(pad, e => padKeys(pad, e));
  sides.left.after(pad);
}

// The keyboard's keys beside the player, and in More what its own can do
function showHelp({ help, tips, touch }) {
  const listed = (rows, tag) => {
    const list = document.createElement('dl');
    for (const [name, what] of rows) {
      const dt = document.createElement('dt'), dd = document.createElement('dd'), t = document.createElement(tag);
      t.textContent = name; dt.append(t); dd.textContent = what;
      list.append(dt, dd);
    }
    return list;
  };
  $('help').replaceChildren(listed(help, 'kbd'));
  $('tips').hidden = !tips.length;
  $('tips-title').textContent = touch ? 'Swipes' : 'Keys';
  $('tips').lastElementChild.replaceWith(listed(tips, 'b'));
}

const typing = e => document.querySelector('dialog[open]') || e.metaKey || e.ctrlKey || e.altKey;
addEventListener('keydown', e => {
  const names = current && PLAYERS[current.playerId].keyboard[e.code];
  if (!emu || paused || typing(e) || !names) return;
  e.preventDefault();
  if (!e.repeat) hold('k' + e.code, names);
});
addEventListener('keyup', e => hold('k' + e.code, []));

// ---- Touch screen ----------------------------------------------------------

function point(e) {
  const r = canvas.getBoundingClientRect(), { width, height } = PLAYERS[current.playerId].screen;
  const at = (v, max) => Math.max(0, Math.min(max - 1, Math.floor(v)));
  return [at((e.clientX - r.left) * width / r.width, width), at((e.clientY - r.top) * height / r.height, height)];
}
const touchable = e => emu && !paused && !e.button && PLAYERS[current.playerId].touch;
const freeSlot = () => { const used = [...touches.values()].map(t => t[0]); return [0, 1].find(s => !used.includes(s)); };
canvas.addEventListener('pointerdown', e => {
  const slot = freeSlot();
  if (!touchable(e) || slot === undefined) return;
  e.preventDefault();
  canvas.setPointerCapture(e.pointerId);
  const [x, y] = point(e);
  touches.set(e.pointerId, touchDown([slot, x, y], e.timeStamp));
});
canvas.addEventListener('pointermove', e => {
  const t = touches.get(e.pointerId);
  if (!t) return;
  // One event for each picture drawn; the moves between them are in it. A player
  // takes a gap in them for a finger at rest.
  const moves = e.getCoalescedEvents?.() ?? [];
  for (const m of moves.length ? moves : [e]) {
    touchTo(t, point(m), m.timeStamp);
  }
});
for (const type of ['pointerup', 'pointercancel', 'lostpointercapture'])
  canvas.addEventListener(type, e => {
    const t = touches.get(e.pointerId);
    if (!t) return;
    touches.delete(e.pointerId);
    touchUp(t, e.timeStamp);
  });

// The space around the screen, for swipes from its edges, which are hard to
// start on the outermost rows. A player takes only a finger that arrives moving
// for one from the edge, so a touch from out there reaches it once it has come
// DEPTH pixels onto the picture: from the edge itself, and quickly. A tap out
// there, or a finger that stays near the edge, does nothing.
const DEPTH = 24;
const EDGE_REST = 24;           // ms on the edge first: a player looks at its panel every 12 to 20 ms
const CATCH_UP = 16;            // ms from there to where the finger is by now
const POINTS_EVERY = 8;         // ms, for a quick swipe with few events
const player = $('player'), around = e => e.target === player || e.target === $('stage'), outside = new Map();       // pointerId -> { last, from: where it came onto the picture }
const place = e => ({ clientX: e.clientX, clientY: e.clientY, timeStamp: e.timeStamp });
const between = (a, b, f) => ({ clientX: a.clientX + (b.clientX - a.clientX) * f,
  clientY: a.clientY + (b.clientY - a.clientY) * f, timeStamp: a.timeStamp + (b.timeStamp - a.timeStamp) * f });
// How far along the way from a to b the picture begins (0 to 1), or null.
function entry(a, b) {
  const r = canvas.getBoundingClientRect();
  let from = 0, to = 1;
  for (const [p, d, low, high] of [[a.clientX, b.clientX - a.clientX, r.left, r.right], [a.clientY, b.clientY - a.clientY, r.top, r.bottom]]) {
    if (!d) { if (p < low || p > high) return null; continue; }
    const one = (low - p) / d, other = (high - p) / d;
    from = Math.max(from, Math.min(one, other)); to = Math.min(to, Math.max(one, other));
  }
  return from <= to ? from : null;
}
function along(id, e) {
  const o = outside.get(id), here = place(e);
  if (!o) return;
  let t = touches.get(id), last = o.last;
  o.last = here;
  if (!t) {
    const f = o.from ? null : entry(last, here), slot = freeSlot();
    if (f !== null) o.from = between(last, here, f);
    if (!o.from || slot === undefined) return;
    const a = point(o.from), b = point(here);
    if (Math.hypot(b[0] - a[0], b[1] - a[1]) < DEPTH) return;
    last = { ...o.from, timeStamp: here.timeStamp - CATCH_UP };
    touches.set(id, t = touchDown([slot, ...a], last.timeStamp - EDGE_REST));
  }
  const n = Math.max(1, Math.ceil((here.timeStamp - last.timeStamp) / POINTS_EVERY));
  for (let i = 1; i <= n; i++) {
    const p = between(last, here, i / n);
    touchTo(t, point(p), p.timeStamp);
  }
}
player.addEventListener('pointerdown', e => {
  if (!around(e) || !touchable(e)) return;
  e.preventDefault();
  player.setPointerCapture(e.pointerId);
  outside.set(e.pointerId, { last: place(e) });
});
player.addEventListener('pointermove', e => {
  const moves = e.getCoalescedEvents?.() ?? [];
  for (const m of moves.length ? moves : [e]) along(e.pointerId, m);
});
for (const type of ['pointerup', 'pointercancel', 'lostpointercapture'])
  player.addEventListener(type, e => {
    if (!outside.has(e.pointerId)) return;
    if (type === 'pointerup') along(e.pointerId, e);
    outside.delete(e.pointerId);
    const t = touches.get(e.pointerId);
    if (t) { touches.delete(e.pointerId); touchUp(t, e.timeStamp); }
  });
// or Safari takes a drag from the page's side for its own Back
player.addEventListener('touchstart', e => { if (around(e) && e.cancelable) e.preventDefault(); }, { passive: false });

// Safari ignores maximum-scale and some of touch-action: stop its pinch,
// double-tap zoom and rubber-banding by hand. The picker still scrolls.
for (const t of ['gesturestart', 'gesturechange', 'dblclick']) document.addEventListener(t, e => e.preventDefault(), { passive: false });
document.addEventListener('touchmove', e => { if ((!EMBED || emu) && (!e.target.closest?.('dialog') || e.touches.length > 1)) e.preventDefault(); }, { passive: false });
document.addEventListener('contextmenu', e => { if (!e.target.closest?.('dialog')) e.preventDefault(); });

// ---- Bluetooth -------------------------------------------------------------

// The players in other frames and tabs are in range (emu/worker.js). Each needs a
// number of its own, for its address: the first that is free, for as long as the page lives.
async function takeSeat(first) {
  for (let n = first; n < 100 && navigator.locks; n++)
    if (await new Promise(answer => navigator.locks.request(`air ${n}`, { ifAvailable: true }, lock => {
      answer(!!lock);
      return lock && new Promise(() => {});
    }))) return n;
  return AS || 1 + Math.floor(Math.random() * 255);
}
// The emulator's own headset: a switched-on one that the player can search for
const showHeadset = () => {
  $('headset-does').textContent = !$('headset').checked ? 'You hear what arrives there'
    : ['It is switched on with the player', 'Switch Bluetooth on in the player and search for "Shamrock Headset"',
      'Connected', 'Playing: you hear what arrives there'][emu ? emu.stats().headset || 1 : 0];
};
$('headset').addEventListener('change', () => { emu?.headset($('headset').checked); showHeadset(); });
setInterval(() => { if ($('more-sheet').open) showHeadset(); }, 500);
$('open-pair').addEventListener('click', () => { location.href = 'two.html' + linkOf(current); });
const seat = takeSeat(AS || 3);         // 1 and 2 are two.html's

// ---- Starting and stopping -------------------------------------------------

function overlay(title, sub = '', { error = false, progress = null, go = false } = {}) {
  $('start').hidden = title === null;
  $('start').classList.toggle('error', error);
  $('start').classList.toggle('go', go);           // a tap plays
  $('start').classList.toggle('over', !!emu);       // the picture stays in sight
  $('start-title').textContent = title ?? '';
  $('start-sub').textContent = sub;
  $('progress').hidden = progress === null;
  if (progress !== null) $('progress').value = progress;
}

const MB = bytes => (bytes / 1e6).toFixed(1);

// What to download: the small package, or everything if that was asked for.
const packageOf = ({ build, playerId, full }) => {
  const f = build.files[playerId];
  return full && f.full || f;
};

// The test files, if they are wanted on the cards. A player starts
// without them if they can't be had now.
async function wantedExtras(live) {
  if (!extras || !DEMO && !extrasOn()) return null;
  const { start } = extras, before = start && (await shelf()).some(e => e.whole && e.id === idOf(start));
  try {
    const { bytes } = await take({ ...asBuild(extras), address: new URL(extras.url, LIST), keep: !DEMO, aside: !!DEMO, ...(before && { tries: 2 }),
      onProgress: got => live() && overlay('Loading', `${DEMO ? 'Its files' : 'Test files'}, ${MB(got)} of ${MB(extras.size)} MB`, { progress: got / extras.size }) });
    if (!DEMO) removeExtras(extras).catch(e => console.warn('Old test files stay:', e));
    return { bytes, files: extras.files, sha256: extras.sha256 };
  } catch (e) {
    console.warn('No test files:', e);
    const bytes = before && await fromShelf(start);
    if (bytes) {            // the earlier version's, which the list has first
      if (live()) note(`The new test files are not here yet, the earlier ones are on the card: ${e.message}`);
      let left = start.size;
      return { bytes, files: extras.files.filter(f => (left -= f.size) >= 0), sha256: start.sha256 };
    }
    if (live()) note(`The test files are not on the card now: ${e.message}`);
    return null;
  }
}

async function start() {
  if (starting || !current) return;
  unlockAudio();
  if (paused) { setPaused(false); return; }
  if (emu) return;
  if (outdated()) { sessionStorage.setItem(UPDATED, '1'); reload(); return; }
  const job = current;                  // another build may be picked meanwhile
  let again = '';
  starting = true;
  const live = () => job === current;
  try {
    overlay('Loading', '', { progress: 0 });
    note('');
    const from = job.build && packageOf(job);
    const file = job.file || await take({ ...job, file: from, address: new URL(from.url, LIST), aside: !!DEMO,
      onProgress: got => live() && overlay('Loading', `Downloading, ${MB(got)} of ${MB(from.size)} MB`, { progress: got / from.size }) });
    if (!live()) return;
    await letGo;                // the last player's card is still being saved
    const more = await wantedExtras(live);
    if (!live()) return;
    // a plugin opened by a link gets a new card each time
    const name = job.open ? null : await cardName(job.playerId, file.bytes, more?.sha256) + (AS ? `#${AS}` : '');
    const card = name && await loadCard(name).catch(e => { console.warn('No kept card:', e); return null; });
    const { createEmulator } = await import(EMULATOR);
    const e = await createEmulator({
      player: PLAYERS[job.playerId].runs ?? job.playerId, file, card, extras: more, open: job.open,
      settings: AS ? ['bluetooth: on'] : [], air: await seat,
      onAudio: (s, r) => live() && !paused && onAudio(s, r),
      onMicrophone: on => live() && microphone.want(on),
      onStatus: s => live() && !emu && overlay('Loading', s.stage, { progress: s.progress ?? 0 }),
      onExit: ({ reason }) => live() && ended(reason),
    });
    if (!live()) { e.stop(); return; }
    emu = e;
    if ($('headset').checked) e.headset(true);
    if (name) {
      const k = await CardKeeper.start(name, e, why => { if (live()) note(why); });
      if (emu !== e) { k.stop({ keep: false }); return; }     // it was stopped meanwhile
      keeper = k;
    }
    showRunning();
    overlay(null);
    if (document.hidden) setPaused(true);
  } catch (err) {
    console.error(err);
    const here = live() && !DEMO && err.cause && await keptOf(job);
    if (here && live()) {
      choose(here, { push: false });
      again = `${job.build.title} can't be downloaded now, so this is the build you kept.`;
    } else if (live()) overlay("It didn't start", `${err.message || err} Tap to try again.`, { error: true });
  } finally {
    starting = false;
    if (!live()) ready();
  }
  if (again) { await start(); note(again); }
}

// The newest kept build of the player whose build couldn't be downloaded
async function keptOf({ playerId, build }) {
  const here = (await shelf()).filter(e => e.keep && e.whole && e.playerId === playerId && e.build.id !== build?.id);
  const newest = builds.find(b => here.some(e => e.build.id === b.id));
  return newest && { playerId, build: newest, full: here.find(e => e.build.id === newest.id).full };
}

// Saves the card and stops the emulator. letGo resolves when that is done.
let letGo = Promise.resolve();
function stopPlayer() {
  const e = emu, k = keeper;
  emu = null; keeper = null; paused = false;
  microphone.want(false, true);
  if (e) letGo = (async () => { await k?.stop(); e.stop(); })();
}

function note(text) {
  $('card-note').textContent = text;
  $('card-note').hidden = !text;
}

function ended(reason) {
  releaseAll();
  stopPlayer();
  showRunning();
  overlay('The player stopped', `${reason}. Tap to start it again.`, { go: true });
}

function setPaused(on) {
  if (!emu || paused === on) return;
  releaseAll();
  paused = on;
  on ? emu.pause() : emu.resume();
  microphone.hold(on);
  if (on) keeper?.save();
  node?.port.postMessage({ flush: true });
  showRunning();
  if (on) { overlay('Paused', 'Tap to go on', { go: true }); } else overlay(null);
}

// ---- A demo ----------------------------------------------------------------

let gone = false;               // no release has it
const fullPage = () => new URL(current?.build ? linkTo(current.build, current.playerId) : './', ROOT).href;
function setUpDemo() {
  const { title, keys, player = 'yp3', build: id, open } = DEMO;
  const build = builds.find(b => b.id === id) ?? builds.find(b => b.kind === 'release' && b.files[player]);
  gone = !DEMO.player || !build;
  extras = DEMO.extras ?? null;
  $('demo').hidden = EMBED;
  $('demo-title').textContent = title;
  $('demo-keys').textContent = keys ?? '';
  $('demo-restart').hidden = gone;
  choose({ playerId: player, build: gone ? undefined : build, open }, { push: false });
  $('demo-full').href = fullPage();
  if (gone) overlay(`${title} isn't here now`, 'Tap to open the full emulator.');
}
$('demo-restart').addEventListener('click', () => {
  if (starting) return;
  choose({ ...current }, { push: false });
  start();
});

function ready() {
  const p = PLAYERS[current.playerId];
  const size = current.build ? `, ${MB(packageOf(current).size)} MB` : '';
  overlay('Tap to start', `${DEMO ? `${DEMO.title} on the ` : ''}${p.title}, with sound${size}`, { go: true });
}

// ---- Picking a build -------------------------------------------------------

// The build of the last visit, for a start from the Home Screen
const LAST = 'shamrock-last';
// Set when Start had to load a new version of the page first
const UPDATED = 'shamrock-updated';

// and that of each player: { player: link }
const EACH = 'shamrock-last-builds';
const lastOnes = () => { try { return JSON.parse(localStorage.getItem(EACH)) ?? {}; } catch { return {}; } };
const setKept = (key, value) => { try { localStorage.setItem(key, value); } catch { /* for this visit */ } };
const linkOf = ({ build, playerId, full }) => linkTo(build, playerId, full);
// What a player starts with: the newest release, else the newest dev build
const firstBuild = id => builds.find(b => b.kind === 'release' && b.files[id]) ?? builds.find(b => b.files[id]);
// Another player: its last build, if that is still here
function switchTo(id) {
  if (current.build) setKept(EACH, JSON.stringify({ ...lastOnes(), [deviceOf(current.playerId)]: linkOf(current) }));
  const q = new URLSearchParams(lastOnes()[id]), of = q.get('player'), build = builds.find(b => b.id === q.get('build') && Object.hasOwn(b.files, of));
  if (build && flavorsOf(id).includes(of)) choose({ playerId: of, build, full: q.has('full') && !!build.files[of].full });
  else {
    const first = firstBuild(id);
    choose({ playerId: id, build: first, full: $('keep-full').checked && !!first?.files[id].full });
  }
}

const linkTo = (build, playerId, full) => {
  const q = new URLSearchParams({ build: build.id, player: playerId });
  if (full) q.set('full', '');
  if (params.has('fake')) q.set('fake', '');
  return '?' + q;
};

// The address and the next visit have the build that is shown
function remember() {
  history.replaceState(null, '', linkOf(current));
  setKept(LAST, linkOf(current));
}

function choose(next, { push = true } = {}) {
  releaseAll();
  current = next;
  stopPlayer();
  note('');
  node?.port.postMessage({ flush: true });
  const p = PLAYERS[next.playerId], b = next.build;
  if (b && push) remember();
  if (next.file && push) history.replaceState(null, '', location.pathname + (params.has('fake') ? '?fake' : ''));
  $('build-name').textContent = p.title;
  $('build-sub').textContent = b ? shortName(b, next.playerId) : next.file ? next.file.name : 'Pick a build';
  $('open-players').setAttribute('aria-label', `Player: ${p.title}`);
  $('open-picker').setAttribute('aria-label', b || next.file ? `Build: ${$('build-sub').textContent}` : 'Pick a build');
  showHelp(p);
  $('pair').hidden = !p.bluetooth || !b;
  if (b) $(next.full ? 'keep-full' : 'keep-quick').checked = true;
  $('size-note').textContent = `Not the real size: the ${p.title}'s screen doesn't fit`;
  $('real-inches').textContent = `As large as on the ${p.title}: ${p.screen.inches} inches corner to corner${p.screen.guess ? ', a guess' : ''}.`;
  showRunning();
  document.body.style.setProperty('--body', p.body.color);
  document.querySelector('meta[name=theme-color]').content = p.body.color;
  document.body.style.setProperty('--edge', p.body.edge);
  document.body.style.setProperty('--radius', p.body.radius + 'px');
  canvas.width = p.screen.width; canvas.height = p.screen.height; canvas.style.opacity = '';
  image = null; cornerRadius = 0;
  document.body.classList.remove('loading');
  buildControls(p);
  $('player').classList.toggle('touch', p.touch);
  fitScreen();
  b || next.file ? ready() : overlay('Pick a build', `None listed for the ${p.title} yet`);
  showKeeping();
}

// ---- The sheets ------------------------------------------------------------

// A sheet holds the player while it is open; if it ran, it goes on after that.
let goOn = null;
function openSheet(show) {
  if (emu && !paused) goOn = emu;
  setPaused(true);
  show();
}
for (const d of document.querySelectorAll('dialog.sheet')) {
  d.addEventListener('close', () => {
    if (document.querySelector('dialog[open]')) return;         // another one took over
    if (goOn && goOn === emu && !document.hidden) { unlockAudio(); setPaused(false); }
    goOn = null;
  });
  d.addEventListener('click', e => { if (e.target === d || e.target.closest('.close')) d.close(); });
}
$('open-players').addEventListener('click', () => openSheet(openPlayers));
$('open-picker').addEventListener('click', () => openSheet(openBuilds));
$('open-more').addEventListener('click', () => openSheet(() => { askReset(false); showKeeping(); showHeadset(); $('more-sheet').showModal(); }));

// Asks once more on the button itself: resetting can't be undone.
let resetAsked = false;
function askReset(asked) {
  resetAsked = asked;
  $('reset-card').disabled = !keeper?.release;     // not another tab's card
  $('reset-card').textContent = asked ? 'Erase it all?' : 'Reset';
}
$('reset-card').addEventListener('click', async () => {
  if (!resetAsked) { askReset(true); return; }
  const k = keeper, e = emu, same = current;
  emu = keeper = null; paused = false;
  microphone.want(false, true);
  letGo = (async () => { try { await k.reset(); } finally { e.stop(); } })();
  let failed = false;
  await letGo.catch(err => { failed = true; console.warn('The card was not reset:', err); });
  letGo = Promise.resolve();
  if (current !== same) return;
  choose({ ...same });
  if (failed) note("The card couldn't be reset.");
  $('more-sheet').close();
});
$('file').addEventListener('change', async e => {
  const f = e.target.files[0];
  e.target.value = '';
  if (!f) return;
  const bytes = new Uint8Array(await f.arrayBuffer());
  choose({ playerId: current.playerId, file: { name: f.name, bytes } });
  $('picker').close();
});
$('start').addEventListener('click', () => gone ? window.open(fullPage(), '_blank', 'noopener') : current?.build || current?.file ? start() : openBuilds());
$('pause').addEventListener('click', () => paused ? start() : setPaused(true));
$('card-note').addEventListener('click', () => note(''));
document.addEventListener('visibilitychange', () => { if (document.hidden) setPaused(true); });
addEventListener('blur', releaseAll);
addEventListener('pagehide', () => setPaused(true));
addEventListener('resize', () => current && fitScreen());
setUpRealSize(() => current && fitScreen());

// What the page shows first: the address's build, the last one, or the newest release
function pickFirst() {
  let playerId = params.get('player');
  const wanted = builds.find(b => params.get('build') === 'latest' ? !playerId || b.files[playerId] : b.id === params.get('build'));
  const open = /^[\w-]+(\/[\w-]+)+\/?$/.exec(params.get('open') ?? '')?.[0];      // a plugin, as apps/clock
  if (!Object.hasOwn(PLAYERS, playerId ?? '')) playerId = wanted ? Object.keys(wanted.files)[0] : 'yp3';
  const build = wanted ? (wanted.files[playerId] ? wanted : undefined) : firstBuild(playerId);
  const missing = params.get('build') && !wanted && !fromLast;
  choose({ playerId, build: missing ? undefined : build, full: params.has('full'), open: open && { plugin: open } }, { push: false });
  if (listError) overlay('No list of builds', listError, { error: true });
  else if (missing) overlay('That build is gone', 'Only the newest dev builds are kept. Tap to pick another.', { error: true });
  else if (sessionStorage.getItem(UPDATED)) overlay('Updated. Tap again to start', $('start-sub').textContent);
}

// ---- Go --------------------------------------------------------------------

if (!EMBED && !DEMO) await goOffline();
self.caches?.delete('builds').catch(() => {});         // where builds were before shelf.js
let listError = '';
try {
  const res = await fetch(LIST, { cache: 'no-cache' });
  if (!res.ok) throw new Error(res.status);
  const list = await res.json();
  ({ builds } = list);
  extras = list.testFiles ?? list.extras ?? null;
} catch (e) { listError = "Couldn't load the list of builds. You can still open a file."; console.warn(e); }
const kept = (await shelf()).filter(e => e.keep && e.whole && e.playerId);
builds = withKept(builds, kept);
if (builds.length) listError = '';
const play = (build, playerId, full) => { choose({ playerId, build, full }); $('more-sheet').close(); };
setUpKeeping({ list: LIST, builds: () => builds, current: () => current, extras: () => extras,
  restart: () => { choose({ ...current }, { push: false }); $('more-sheet').close(); }, play });
setUpPicker({ builds: () => builds, current: () => current, link: linkTo, play, remember, switchTo });

// A start without an address of its own goes on with the last build.
let last = '';
try { last = localStorage.getItem(LAST) ?? ''; } catch { /* the first one, then */ }
if (!EMBED && !DEMO && !params.has('build') && !params.has('player') && last)
  for (const [k, v] of new URLSearchParams(last)) if (['build', 'player', 'full'].includes(k)) params.set(k, v);
const fromLast = !new URLSearchParams(location.search).has('build');

if (DEMO) setUpDemo();
else pickFirst();
sessionStorage.removeItem(UPDATED);
requestAnimationFrame(loop);
