import { PLAYERS } from './players.js';
import { isolate } from './isolate.js';

const $ = id => document.getElementById(id);
const params = new URLSearchParams(location.search);
const canvas = $('screen'), ctx = canvas.getContext('2d', { alpha: false });
// ?fake: the test picture, whatever is installed.
const EMULATOR = params.has('fake') ? './fake/emulator.js' : './emu/emulator.js';

// File URLs in the list are relative to it.
const LIST = new URL(params.has('fake') ? 'fake/builds.json' : 'builds.json', location.href);

let builds = [];
let current = null;     // { playerId, build?, file? }
let emu = null, starting = false, paused = false;

// ---- Screen ----------------------------------------------------------------

// Whole-number scaling in the display's own pixels: each player pixel is k
// device pixels square, so an iPhone (3 per CSS pixel) gets more sizes to
// choose from than 1x, 2x, 3x.
function fitScreen() {
  const { width, height } = PLAYERS[current.playerId].screen, dpr = window.devicePixelRatio || 1;
  const player = $('player'), box = player.getBoundingClientRect(), css = getComputedStyle(player);
  const desktop = matchMedia('(min-width: 700px) and (min-height: 600px)').matches;
  const row = css.flexDirection === 'row', controls = $('controls').getBoundingClientRect();
  let w, h;
  if (desktop) {
    w = innerWidth - 80;
    h = innerHeight - controls.height - $('help').offsetHeight - document.querySelector('header').offsetHeight - 120;
  } else {
    w = box.width - 8 - (row ? controls.width + 28 : 0);
    h = box.height - 16 - (row ? 0 : controls.height + 8);
  }
  const k = Math.max(1, Math.floor(Math.min(w * dpr / width, h * dpr / height)));
  canvas.style.width = `${width * k / dpr}px`;
  canvas.style.height = `${height * k / dpr}px`;
}

let image = null, rgba = null;
const LUT = new Uint32Array(65536);
for (let v = 0; v < 65536; v++) {
  const r = v >> 11, g = v >> 5 & 63, b = v & 31;
  LUT[v] = (0xff000000 | (b << 3 | b >> 2) << 16 | (g << 2 | g >> 4) << 8 | (r << 3 | r >> 2)) >>> 0;
}
function draw({ width, height, pixels, brightness }) {
  if (!image || image.width !== width || image.height !== height) {
    canvas.width = width; canvas.height = height;
    image = ctx.createImageData(width, height);
    rgba = new Uint32Array(image.data.buffer);
  }
  for (let i = 0; i < rgba.length; i++) rgba[i] = LUT[pixels[i]];
  ctx.putImageData(image, 0, 0);
  canvas.style.opacity = brightness === undefined ? '' : brightness && 0.3 + 0.7 * brightness;   // a dim backlight still reads
}

let shown = 0;
function loop() {
  if (emu && !paused) {
    const f = emu.frame();
    if (f) { draw(f); shown++; }
  }
  requestAnimationFrame(loop);
}

// ---- Speed -----------------------------------------------------------------

let mark = null;
setInterval(() => {
  if (!emu || paused) { mark = null; return; }
  const s = emu.stats(), t = performance.now();
  if (mark && t > mark.t) {
    const dt = t - mark.t, mips = (s.instructions - mark.instructions) / dt / 1000;
    const real = 100 * (s.guestMs - mark.guestMs) / dt;
    $('speed').textContent = `${mips.toFixed(0)} M instr/s\n${real.toFixed(0)}% speed · ${Math.round(shown * 1000 / dt)} fps`;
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

// Several fingers, keyboard keys and combos can hold one key: it goes up when
// the last of them lets go.
const holders = new Map();      // key name -> Set of who holds it
function hold(who, names) {
  for (const [name, set] of holders)
    if (set.has(who) && !names.includes(name)) {
      set.delete(who);
      if (!set.size) { holders.delete(name); emu?.key(name, false); }
    }
  for (const name of names) {
    let set = holders.get(name);
    if (!set) { holders.set(name, set = new Set()); emu?.key(name, true); }
    set.add(who);
  }
  for (const el of document.querySelectorAll('[data-key]')) el.classList.toggle('down', holders.has(el.dataset.key));
}
const touches = new Map();      // pointerId -> [slot, x, y]
function releaseAll() {
  for (const name of holders.keys()) emu?.key(name, false);
  holders.clear();
  for (const [slot, x, y] of touches.values()) emu?.touch(slot, x, y, false);
  touches.clear();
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
  if (p.keys) {
    const grid = document.createElement('div'); grid.className = 'keys';
    for (const k of p.keys) {
      const b = button(k.label, { key: k.key, title: k.name });
      press(b, () => [k.key]);
      grid.append(b);
    }
    box.append(grid);
  }
}

const typing = e => $('picker').open || e.metaKey || e.ctrlKey || e.altKey;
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
canvas.addEventListener('pointerdown', e => {
  if (!emu || paused || e.button || !PLAYERS[current.playerId].touch) return;
  const used = [...touches.values()].map(t => t[0]), slot = [0, 1].find(s => !used.includes(s));
  if (slot === undefined) return;
  e.preventDefault();
  canvas.setPointerCapture(e.pointerId);
  const [x, y] = point(e);
  touches.set(e.pointerId, [slot, x, y]);
  emu.touch(slot, x, y, true);
});
canvas.addEventListener('pointermove', e => {
  const t = touches.get(e.pointerId);
  if (!t) return;
  [t[1], t[2]] = point(e);
  emu?.touch(t[0], t[1], t[2], true);
});
for (const type of ['pointerup', 'pointercancel', 'lostpointercapture'])
  canvas.addEventListener(type, e => {
    const t = touches.get(e.pointerId);
    if (!t) return;
    touches.delete(e.pointerId);
    emu?.touch(t[0], t[1], t[2], false);
  });

// Safari ignores maximum-scale and some of touch-action: stop its pinch,
// double-tap zoom and rubber-banding by hand. The picker still scrolls.
for (const t of ['gesturestart', 'gesturechange', 'dblclick']) document.addEventListener(t, e => e.preventDefault(), { passive: false });
document.addEventListener('touchmove', e => { if (!e.target.closest?.('dialog') || e.touches.length > 1) e.preventDefault(); }, { passive: false });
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

async function download({ url, size }, onProgress) {
  const res = await fetch(new URL(url, LIST));
  if (!res.ok) throw new Error(`Couldn't download the build (${res.status}).`);
  const reader = res.body.getReader(), parts = [];
  let got = 0;
  for (;;) {
    const { done, value } = await reader.read();
    if (done) break;
    parts.push(value); got += value.length;
    onProgress(size ? Math.min(1, got / size) : 0);
  }
  const bytes = new Uint8Array(got);
  let at = 0;
  for (const p of parts) { bytes.set(p, at); at += p.length; }
  return { name: url.split('/').pop(), bytes };
}

async function start() {
  if (starting || !current) return;
  unlockAudio();
  if (paused) { setPaused(false); return; }
  if (emu) return;
  const job = current;                  // another build may be picked meanwhile
  starting = true;
  const live = () => job === current;
  try {
    overlay('Loading', '', { progress: 0 });
    const file = job.file || await download(job.build.files[job.playerId], p => live() && overlay('Loading', 'Downloading', { progress: p }));
    if (!live()) return;
    const { createEmulator } = await import(EMULATOR);
    const e = await createEmulator({
      player: job.playerId, file, card: null,
      onAudio: (s, r) => live() && !paused && onAudio(s, r),
      onStatus: s => live() && !emu && overlay('Loading', s.stage, { progress: s.progress ?? 0 }),
      onExit: ({ reason }) => live() && ended(reason),
    });
    if (!live()) { e.stop(); return; }
    emu = e;
    $('pause').hidden = false;
    overlay(null);
    if (document.hidden) setPaused(true);
  } catch (err) {
    console.error(err);
    if (live()) overlay("It didn't start", `${err.message || err} Tap to try again.`, { error: true });
  } finally {
    starting = false;
    if (!live()) ready();
  }
}

function ended(reason) {
  releaseAll();
  emu = null; paused = false;
  $('pause').hidden = true; $('speed').textContent = '';
  overlay('The player stopped', `${reason}. Tap to start it again.`);
}

function setPaused(on) {
  if (!emu || paused === on) return;
  releaseAll();
  paused = on;
  on ? emu.pause() : emu.resume();
  node?.port.postMessage({ flush: true });
  $('pause').hidden = on;
  if (on) { $('speed').textContent = ''; overlay('Paused', 'Tap to go on'); } else overlay(null);
}

function ready() {
  const p = PLAYERS[current.playerId];
  overlay('Tap to start', `${p.title}, with sound`);
}

// ---- Picking a build -------------------------------------------------------

const linkTo = (build, playerId) => {
  const q = new URLSearchParams({ build: build.id, player: playerId });
  if (params.has('fake')) q.set('fake', '');
  return '?' + q;
};

function choose(next, { push = true } = {}) {
  releaseAll();
  const old = emu;
  current = next; emu = null; paused = false;
  old?.stop();
  node?.port.postMessage({ flush: true });
  const p = PLAYERS[next.playerId], b = next.build;
  if (b && push) history.replaceState(null, '', linkTo(b, next.playerId));
  if (next.file && push) history.replaceState(null, '', location.pathname + (params.has('fake') ? '?fake' : ''));
  $('build-name').textContent = p.title;
  $('build-sub').textContent = b ? `${b.title} · ${b.date}` : next.file ? next.file.name : 'Pick a build';
  $('dev-note').hidden = b?.kind !== 'dev';
  $('help').textContent = p.help;
  $('pause').hidden = true; $('speed').textContent = '';
  document.body.style.setProperty('--body', p.body.color);
  document.body.style.setProperty('--edge', p.body.edge);
  document.body.style.setProperty('--radius', p.body.radius + 'px');
  canvas.width = p.screen.width; canvas.height = p.screen.height; canvas.style.opacity = '';
  image = null;
  buildControls(p);
  fitScreen();
  b || next.file ? ready() : overlay('Pick a build', `None listed for the ${p.title} yet`);
  renderPicker();
}

function renderPicker() {
  const id = current.playerId;
  $('players').querySelectorAll('label').forEach(l => l.remove());
  for (const [pid, p] of Object.entries(PLAYERS)) {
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
  for (const kind of ['release', 'dev']) {
    const list = $('list-' + kind), rows = builds.filter(b => b.kind === kind && b.files[id]);
    list.replaceChildren(...rows.map(b => {
      const li = document.createElement('li'), a = document.createElement('a'), t = document.createElement('b'), s = document.createElement('small');
      a.href = linkTo(b, id);
      if (b === current.build) a.setAttribute('aria-current', 'true');
      t.textContent = b.title;
      s.textContent = `${b.date} · ${(b.files[id].size / 1048576).toFixed(1)} MB`;
      a.append(t, s);
      a.addEventListener('click', e => {
        if (e.metaKey || e.ctrlKey || e.shiftKey) return;
        e.preventDefault(); choose({ playerId: id, build: b }); $('picker').close();
      });
      li.append(a);
      if (b.source && /^https:/.test(b.source)) {
        const src = document.createElement('a');
        src.className = 'src'; src.href = b.source; src.textContent = 'Source'; src.target = '_blank'; src.rel = 'noopener';
        li.append(src);
      }
      return li;
    }));
    if (!rows.length) {
      const li = document.createElement('li'); li.className = 'none'; li.textContent = `None for the ${PLAYERS[id].title} yet`;
      list.append(li);
    }
  }
}

$('open-picker').addEventListener('click', () => { setPaused(true); $('picker').showModal(); });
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
$('start').addEventListener('click', () => current?.build || current?.file ? start() : $('picker').showModal());
$('pause').addEventListener('click', () => setPaused(true));
document.addEventListener('visibilitychange', () => { if (document.hidden) setPaused(true); });
addEventListener('blur', releaseAll);
addEventListener('pagehide', () => setPaused(true));
addEventListener('resize', () => current && fitScreen());

// ---- Go --------------------------------------------------------------------

await isolate();
let listError = '';
try {
  const res = await fetch(LIST, { cache: 'no-cache' });
  if (!res.ok) throw new Error(res.status);
  builds = (await res.json()).builds;
} catch (e) { listError = "Couldn't load the list of builds. You can still open a file."; console.error(e); }

const wanted = builds.find(b => b.id === params.get('build'));
let playerId = params.get('player');
if (!Object.hasOwn(PLAYERS, playerId ?? '')) playerId = wanted ? Object.keys(wanted.files)[0] : 'yp3';
const build = wanted ? (wanted.files[playerId] ? wanted : undefined) : builds.find(b => b.kind === 'release' && b.files[playerId]) ?? builds.find(b => b.files[playerId]);
const missing = params.get('build') && !wanted;
choose({ playerId, build: missing ? undefined : build }, { push: false });
if (listError) overlay('No list of builds', listError, { error: true });
else if (missing) overlay('That build is gone', 'Only the newest dev builds are kept. Tap to pick another.', { error: true });
requestAnimationFrame(loop);
