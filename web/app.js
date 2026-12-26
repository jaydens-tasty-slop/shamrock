import { PLAYERS } from './players.js';
import { goOffline, outdated } from './offline.js';
import { take, shelf } from './shelf.js';
import { asBuild, extrasOn, setUpKeeping, showKeeping, withKept } from './keep.js';
import { realScale, setUpRealSize } from './real-size.js';
import { openSpeedTest } from './speed-test.js';
import { CardKeeper, cardName, loadCard } from './card.js';

const $ = id => document.getElementById(id);
const params = new URLSearchParams(location.search);
// ?embed: the player and its keys alone, for a frame in another page.
const EMBED = params.has('embed');
document.body.classList.toggle('embed', EMBED);
// A page of tools/demos.py: one plugin of a release, and nothing that is kept here is touched.
const DEMO = JSON.parse(document.documentElement.dataset.demo ?? 'null');
document.body.classList.toggle('demo', !!DEMO);
const ROOT = new URL(document.documentElement.dataset.root ?? './', location.href);
const canvas = $('screen'), ctx = canvas.getContext('2d', { alpha: false });
// ?fake: the test picture, whatever is installed.
const EMULATOR = params.has('fake') ? './fake/emulator.js' : './emu/emulator.js';

// File URLs in the list are relative to it.
const LIST = new URL(params.has('fake') ? 'fake/builds.json' : 'builds.json', ROOT);

let builds = [];
let extras = null;      // test music and books, from the list
let current = null;     // { playerId, build?, full?, file?, open? }
let emu = null, keeper = null, starting = false, paused = false;

// ---- Screen ----------------------------------------------------------------

// Whole-number scaling in the display's own pixels: each player pixel is k
// device pixels square, so an iPhone (3 per CSS pixel) gets more sizes to
// choose from than 1x, 2x, 3x.
function fitScreen() {
  $('size-note').hidden = true;
  const { width, height, inches } = PLAYERS[current.playerId].screen, dpr = window.devicePixelRatio || 1;
  const player = $('player'), box = player.getBoundingClientRect(), css = getComputedStyle(player);
  const desktop = matchMedia('(min-width: 700px) and (min-height: 600px)').matches;
  const row = css.flexDirection === 'row', controls = $('controls').getBoundingClientRect();
  const beside = row ? controls.width + 28 : 0, below = row ? 0 : controls.height;
  const strips = PLAYERS[current.playerId].touch;     // room for swipes to start in, style.css
  let w, h;
  if (desktop) {
    w = innerWidth - 80 - beside;
    h = innerHeight - below - document.querySelector('header').offsetHeight -
        $('help').offsetHeight - $('demo').offsetHeight - (row ? 76 : 98);          // the body's padding, the gap, the help's margin
  } else {
    w = box.width - 8 - beside;
    h = box.height - (row ? 16 : below + (strips ? 68 : 24));
  }
  const real = EMBED || DEMO ? 0 : realScale({ width, height, inches }) * dpr, room = Math.min(w * dpr / width, h * dpr / height);
  $('size-note').hidden = real <= room;
  const k = real && real <= room ? real : Math.max(1, Math.floor(room));
  canvas.classList.toggle('smooth', !Number.isInteger(k));
  canvas.style.width = `${width * k / dpr}px`;
  canvas.style.height = `${height * k / dpr}px`;
  scale = k / dpr;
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

for (const id of ['speed-test', 'picker-speed-test']) $(id).addEventListener('click', async () => {
  setPaused(true);
  $('picker').close();
  const { speedTest } = await import(EMULATOR);
  openSpeedTest(speedTest);
});
// The speed takes the place of the test's button while a player runs.
const showRunning = on => { $('pause').hidden = !on; $('speed-test').hidden = on; document.body.classList.toggle('on', on); };

// ---- Speed -----------------------------------------------------------------

let mark = null;
setInterval(() => {
  if (!emu || paused) { mark = null; return; }
  const s = emu.stats(), t = performance.now();
  if (mark && t > mark.t) {
    const dt = t - mark.t, mips = (s.instructions - mark.instructions) / dt / 1000;
    const real = 100 * (s.guestMs - mark.guestMs) / dt;
    $('speed').textContent = `${mips.toFixed(0)} M instr/s\n${real.toFixed(0)}% speed${s.percent < 100 ? ` · CPU ${s.percent}%` : ''} · ${Math.round(shown * 1000 / dt)} fps`;
  }
  mark = { t, ...s };
  shown = 0;
}, 1000);

// ---- Sound -----------------------------------------------------------------

let audio = null, node = null;
// Has to be called inside a tap: Safari starts sound only then.
function unlockAudio() {
  if (navigator.audioSession) navigator.audioSession.type = 'playback';   // play with the ring switch on silent
  if (!audio) {
    audio = new (window.AudioContext || window.webkitAudioContext)({ latencyHint: 'interactive' });
    if (audio.audioWorklet)
      audio.audioWorklet.addModule('audio-worklet.js').then(() => {
        node = new AudioWorkletNode(audio, 'player', { numberOfInputs: 0, outputChannelCount: [2] });
        node.connect(audio.destination);
      }).catch(e => console.warn('No sound:', e));
  }
  if (audio.state !== 'running') audio.resume().catch(() => {});
}
function onAudio(samples, rate) {
  if (!node) return;
  const copy = samples.slice();         // the emulator may reuse its buffer
  node.port.postMessage({ samples: copy, rate }, [copy.buffer]);
}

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

// Several fingers, keyboard keys and combos can hold one key: it goes up when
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

// Which keys of the pad a point presses: the middle, one side, or in a corner
// both sides (Up + Left is Home).
function padKeys(el, e) {
  const r = el.getBoundingClientRect(), x = e.clientX - r.left - r.width / 2, y = e.clientY - r.top - r.height / 2;
  if (Math.hypot(x, y) < r.width * 0.2) return ['select'];
  const a = (Math.atan2(y, x) * 180 / Math.PI + 360) % 360, keys = [];
  const near = c => Math.abs((a - c + 540) % 360 - 180) < 58;     // 26 degree corners
  if (near(270)) keys.push('up'); if (near(90)) keys.push('down');
  if (near(180)) keys.push('left'); if (near(0)) keys.push('right');
  return keys;
}

function button(label, { key, title } = {}) {
  const b = document.createElement('button');
  b.type = 'button'; b.className = 'key'; b.textContent = label;
  if (key) b.dataset.key = key;
  if (title) { b.title = title; b.setAttribute('aria-label', title); }
  return b;
}

function buildControls(p) {
  const box = $('controls');
  box.replaceChildren();
  const keys = (list, cls) => {
    const grid = document.createElement('div'); grid.className = cls;
    for (const k of list) {
      const b = button(k.label, { key: k.key, title: k.name });
      press(b, () => [k.key]);
      grid.append(b);
    }
    box.append(grid);
  };
  if (p.above) keys(p.above, 'above');
  if (p.pad) {
    const row = document.createElement('div'); row.className = 'pad-row';
    const pad = document.createElement('div'); pad.className = 'pad';
    pad.setAttribute('role', 'group'); pad.setAttribute('aria-label', 'Direction pad; use the arrow keys and Enter');
    for (const [name, cls, key] of [['up', 'up', 'up'], ['down', 'downkey', 'down'], ['left', 'left', 'left'], ['right', 'right', 'right'], ['center', 'center', 'select']]) {
      const i = document.createElement('i'); i.className = cls; i.dataset.key = key; i.textContent = p.pad[name] + '\uFE0E'; pad.append(i);
    }
    press(pad, e => padKeys(pad, e));
    row.append(pad);
    if (p.combos) {
      const col = document.createElement('div'); col.className = 'combos';
      for (const c of p.combos) {
        const b = button(c.label, { title: `${c.label}: ${c.hint}` });
        press(b, () => c.keys);
        col.append(b);
      }
      row.append(col);
    }
    box.append(row);
  }
  if (p.keys) keys(p.keys, 'keys');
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
const player = $('player'), outside = new Map();       // pointerId -> { last, from: where it came onto the picture }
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
  if (e.target !== player || !touchable(e)) return;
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
player.addEventListener('touchstart', e => { if (e.target === player && e.cancelable) e.preventDefault(); }, { passive: false });

// Safari ignores maximum-scale and some of touch-action: stop its pinch,
// double-tap zoom and rubber-banding by hand. The picker still scrolls.
for (const t of ['gesturestart', 'gesturechange', 'dblclick']) document.addEventListener(t, e => e.preventDefault(), { passive: false });
document.addEventListener('touchmove', e => { if ((!EMBED || emu) && (!e.target.closest?.('dialog') || e.touches.length > 1)) e.preventDefault(); }, { passive: false });
document.addEventListener('contextmenu', e => { if (!e.target.closest?.('dialog')) e.preventDefault(); });

// ---- Starting and stopping -------------------------------------------------

function overlay(title, sub = '', { error = false, progress = null } = {}) {
  $('start').hidden = title === null;
  $('start').classList.toggle('error', error);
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

// The test music and books, if they are wanted on the cards. A player starts
// without them if they can't be had now.
async function wantedExtras(live) {
  if (!extras || !DEMO && !extrasOn()) return null;
  try {
    const { bytes } = await take({ ...asBuild(extras), address: new URL(extras.url, LIST), keep: !DEMO, aside: !!DEMO,
      onProgress: got => live() && overlay('Loading', `${DEMO ? 'Its files' : 'Test music and books'}, ${MB(got)} of ${MB(extras.size)} MB`, { progress: got / extras.size }) });
    return { bytes, files: extras.files };
  } catch (e) {
    console.warn('No test music:', e);
    if (live()) note(`The test music and books are not on the card now: ${e.message}`);
    return null;
  }
}

async function start() {
  if (starting || !current) return;
  unlockAudio();
  if (paused) { setPaused(false); return; }
  if (emu) return;
  if (outdated()) { sessionStorage.setItem(UPDATED, '1'); location.reload(); return; }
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
    const name = job.open ? null : await cardName(job.playerId, file.bytes, more && extras.sha256);
    const card = name && await loadCard(name).catch(e => { console.warn('No kept card:', e); return null; });
    const { createEmulator } = await import(EMULATOR);
    const e = await createEmulator({
      player: PLAYERS[job.playerId].runs ?? job.playerId, file, card, extras: more, open: job.open,
      onAudio: (s, r) => live() && !paused && onAudio(s, r),
      onStatus: s => live() && !emu && overlay('Loading', s.stage, { progress: s.progress ?? 0 }),
      onExit: ({ reason }) => live() && ended(reason),
    });
    if (!live()) { e.stop(); return; }
    emu = e;
    if (name) {
      const k = await CardKeeper.start(name, e, why => { if (live()) note(why); });
      if (emu !== e) { k.stop({ keep: false }); return; }     // it was stopped meanwhile
      keeper = k;
    }
    showRunning(true);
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
  if (e) letGo = (async () => { await k?.stop(); e.stop(); })();
}

function note(text) {
  $('card-note').textContent = text;
  $('card-note').hidden = !text;
}

function ended(reason) {
  releaseAll();
  stopPlayer();
  showRunning(false); $('speed').textContent = '';
  overlay('The player stopped', `${reason}. Tap to start it again.`);
}

function setPaused(on) {
  if (!emu || paused === on) return;
  releaseAll();
  paused = on;
  on ? emu.pause() : emu.resume();
  if (on) keeper?.save();
  node?.port.postMessage({ flush: true });
  showRunning(!on);
  if (on) { $('speed').textContent = ''; overlay('Paused', 'Tap to go on'); } else overlay(null);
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
  overlay('Tap to start', `${DEMO ? `${DEMO.title} on the ` : ''}${p.title}, with sound${size}`);
}

// ---- Picking a build -------------------------------------------------------

// The build of the last visit, for a start from the Home Screen
const LAST = 'shamrock-last';
// Set when Start had to load a new version of the page first
const UPDATED = 'shamrock-updated';

const linkTo = (build, playerId, full) => {
  const q = new URLSearchParams({ build: build.id, player: playerId });
  if (full) q.set('full', '');
  if (params.has('fake')) q.set('fake', '');
  return '?' + q;
};

function choose(next, { push = true } = {}) {
  releaseAll();
  current = next;
  stopPlayer();
  note('');
  node?.port.postMessage({ flush: true });
  const p = PLAYERS[next.playerId], b = next.build;
  if (b && push) history.replaceState(null, '', linkTo(b, next.playerId, next.full));
  if (b && push) try { localStorage.setItem(LAST, linkTo(b, next.playerId, next.full)); } catch { /* for this visit */ }
  if (next.file && push) history.replaceState(null, '', location.pathname + (params.has('fake') ? '?fake' : ''));
  $('build-name').textContent = p.title;
  $('build-sub').textContent = b ? `${b.date} · ${b.title}` : next.file ? next.file.name : 'Pick a build';
  $('help').textContent = p.help;
  const device = p.name ?? p.title;
  $('size-note').textContent = `Not the real size: the ${device}'s screen doesn't fit here.`;
  $('real-inches').textContent = `The ${device}'s is ${p.screen.inches} inches, corner to corner${p.screen.guess ? ', a guess' : ''}.`;
  showRunning(false); $('speed').textContent = '';
  document.body.style.setProperty('--body', p.body.color);
  document.body.style.setProperty('--edge', p.body.edge);
  document.body.style.setProperty('--radius', p.body.radius + 'px');
  canvas.width = p.screen.width; canvas.height = p.screen.height; canvas.style.opacity = '';
  image = null; cornerRadius = 0;
  buildControls(p);
  $('player').classList.toggle('touch', p.touch);
  fitScreen();
  b || next.file ? ready() : overlay('Pick a build', `None listed for the ${p.title} yet`);
  renderPicker();
  showKeeping();
}

// A dev build's place in the source
const madeFrom = b => `${b.branch} ${b.commit.slice(0, 10)}`;

function buildLink(build, playerId, full, title, detail) {
  const a = document.createElement('a'), t = document.createElement('b'), s = document.createElement('small');
  a.href = linkTo(build, playerId, full);
  if (build === current.build && full === !!current.full) a.setAttribute('aria-current', 'true');
  if (full) a.className = 'full';
  t.textContent = title; s.textContent = detail;
  a.append(t, s);
  a.addEventListener('click', e => {
    if (e.metaKey || e.ctrlKey || e.shiftKey) return;
    e.preventDefault(); choose({ playerId, build, full }); $('picker').close();
  });
  return a;
}

function renderPicker() {
  const id = current.playerId;
  $('players').querySelectorAll('label').forEach(l => l.remove());
  for (const [pid, p] of Object.entries(PLAYERS)) {
    if (p.status && pid !== id && !builds.some(b => b.files[pid])) continue;       // nothing of it to show yet
    const label = document.createElement('label'), input = document.createElement('input');
    input.type = 'radio'; input.name = 'player'; input.value = pid; input.checked = pid === id;
    input.addEventListener('change', () => {
      const same = current.build?.files[pid] ? current.build : builds.find(b => b.files[pid]);
      choose({ playerId: pid, build: same });
      $('players').querySelector(':checked').focus();
    });
    label.append(input, p.title);
    $('players').append(label);
  }
  const { title, status } = PLAYERS[id];
  $('player-status').hidden = !status;
  $('player-status').textContent = `${title}: ${status}.`;
  for (const kind of ['release', 'dev']) {
    const list = $('list-' + kind), rows = builds.filter(b => b.kind === kind && b.files[id]);
    list.replaceChildren(...rows.map(b => {
      const li = document.createElement('li'), f = b.files[id];
      li.append(buildLink(b, id, false, b.commit ? madeFrom(b) : b.title, `${b.date} · ${MB(f.size)} MB`));
      if (b.source && /^https:/.test(b.source)) {
        const src = document.createElement('a');
        src.className = 'src'; src.href = b.source; src.textContent = 'Source'; src.target = '_blank'; src.rel = 'noopener';
        li.append(src);
      }
      if (f.full) li.append(buildLink(b, id, true, 'With everything', `${kind === 'dev' ? 'Game music too' : 'All fonts and game music'} · ${MB(f.full.size)} MB`));
      return li;
    }));
    if (!rows.length) {
      const li = document.createElement('li'); li.className = 'none'; li.textContent = `None for the ${PLAYERS[id].title} yet`;
      list.append(li);
    }
  }
}

$('open-picker').addEventListener('click', () => { setPaused(true); askReset(false); showKeeping(); $('picker').showModal(); });

// Asks once more on the button itself: resetting can't be undone.
let resetAsked = false;
function askReset(asked) {
  resetAsked = asked;
  $('reset-card').disabled = !keeper?.release;     // not another tab's card
  $('reset-card').textContent = asked ? 'Tap again to erase your changes' : 'Reset the card';
}
$('reset-card').addEventListener('click', async () => {
  if (!resetAsked) { askReset(true); return; }
  const k = keeper, e = emu, same = current;
  emu = keeper = null; paused = false;
  letGo = (async () => { try { await k.reset(); } finally { e.stop(); } })();
  let failed = false;
  await letGo.catch(err => { failed = true; console.warn('The card was not reset:', err); });
  letGo = Promise.resolve();
  if (current !== same) return;
  choose({ ...same });
  if (failed) note("The card couldn't be reset.");
  $('picker').close();
});
$('close-picker').addEventListener('click', () => $('picker').close());
$('picker').addEventListener('click', e => { if (e.target === $('picker')) $('picker').close(); });
$('file').addEventListener('change', async e => {
  const f = e.target.files[0];
  e.target.value = '';
  if (!f) return;
  const bytes = new Uint8Array(await f.arrayBuffer());
  choose({ playerId: current.playerId, file: { name: f.name, bytes } });
  $('picker').close();
});
$('start').addEventListener('click', () => gone ? window.open(fullPage(), '_blank', 'noopener') : current?.build || current?.file ? start() : $('picker').showModal());
$('pause').addEventListener('click', () => setPaused(true));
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
  const build = wanted ? (wanted.files[playerId] ? wanted : undefined) : builds.find(b => b.kind === 'release' && b.files[playerId]) ?? builds.find(b => b.files[playerId]);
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
  ({ builds, extras = null } = await res.json());
} catch (e) { listError = "Couldn't load the list of builds. You can still open a file."; console.warn(e); }
const kept = (await shelf()).filter(e => e.keep && e.whole && e.playerId);
builds = withKept(builds, kept);
if (builds.length) listError = '';
setUpKeeping({ list: LIST, builds: () => builds, current: () => current, extras: () => extras,
  restart: () => { choose({ ...current }, { push: false }); $('picker').close(); },
  play: (build, playerId, full) => { choose({ playerId, build, full }); $('picker').close(); } });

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
