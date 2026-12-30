// SPDX-License-Identifier: GPL-2.0-or-later
// Runs shamrock.wasm against the wall clock.

const CARD_MIB = 1024;
const STEP_MS = 4;          // guest time between looks at the clock
const BUSY_MS = 12;         // work this long, then let messages in
const LATE_MS = 60;         // further behind than this is given up

let x, running = false, over = false;
let origin = 0;             // performance.now() at guest time 0
let underruns = 0;
let percent = 100, busy = 0, looked = 0;
let timer = 0, queued = false;

const status = (stage, progress) => postMessage({ type: 'status', stage, progress });
const bytes = (p, n) => new Uint8Array(x.memory.buffer, p, n);

function text(p) {
  const all = new Uint8Array(x.memory.buffer, p);
  return new TextDecoder().decode(all.slice(0, all.indexOf(0)));
}
function withText(s, use) {
  const b = new TextEncoder().encode(s + '\0'), p = x.shamrock_alloc(b.length);
  bytes(p, b.length).set(b);
  try { return use(p); } finally { x.shamrock_dealloc(p); }
}
function check(error) { if (error) throw new Error(text(error)); }

async function load() {
  const env = { env: { emscripten_notify_memory_growth() {} },
                wasi_snapshot_preview1: new Proxy({}, { get: () => () => 52 }) };
  const response = await fetch(new URL('shamrock.wasm', import.meta.url));
  if (!response.ok) throw new Error('The emulator could not be loaded.');
  return WebAssembly.instantiate(await response.arrayBuffer(), env);
}

// More files for the card (docs/interface.md, extras), as a player can use them
function addExtras({ bytes: all, files }) {
  const has = path => withText(path, x.load_has);
  let at = 0;
  for (const f of files) {
    const data = all.subarray(at, at += f.size);
    if (f.needs && !has(f.needs) || f.type === 'model' && has(f.path)) continue;
    const p = x.shamrock_alloc(data.length);
    bytes(p, data.length).set(data);
    check(withText(f.path, path => x.load_add(path, p, data.length)));
    x.shamrock_dealloc(p);
  }
}

// The other players on the air are other workers: in another frame of the page, or
// in another tab. Each hears all the others; a paused one hears nothing.
const AIR = 'shamrock-air', TELL_MS = 500;
let air = null, hear = 0, number = 0, told = 0;
function airOn(n) {
  if (!n || !globalThis.BroadcastChannel || !x.air_on(n)) return;
  number = n;
  hear = x.shamrock_alloc(65536);
  air = new BroadcastChannel(AIR);
  air.onmessage = ({ data: m }) => {
    if (m.set) x.air_set(m.set.delay, m.set.loss, m.set.distance);
    if (!m.said || !running) return;
    bytes(hear, m.said.length).set(m.said);
    const words = new Uint32Array(x.memory.buffer, hear, m.said.length / 4);
    for (let at = 0; at < words.length;) {
      const n = words[at], us = words[at + 1];
      x.air_in(hear + at * 4 + 8, n, us);
      at += 2 + (n + 3 >> 2);
    }
  };
  air.postMessage({ new: number });
}
function airOut(now) {
  const n = x.air_said();
  if (n) air.postMessage({ said: bytes(x.air_out(), n).slice() });
  if (now - told < TELL_MS) return;
  told = now;
  const [on, links, sent, received, repeated] = [0, 1, 2, 3, 4].map(i => x.air_state(i));
  air.postMessage({ state: { number, on, links, sent, received, repeated } });
}

async function start({ player, file, extras, open, card, epoch, settings, air: seat }) {
  status('Starting', 0);
  x = (await load()).instance.exports;
  x._initialize?.();

  const PIECE = 1 << 18, p = x.shamrock_alloc(PIECE);
  x.load_begin(CARD_MIB);
  for (let at = 0; at < file.bytes.length; at += PIECE) {
    const piece = file.bytes.subarray(at, at + PIECE);
    bytes(p, piece.length).set(piece);
    check(x.load_feed(p, piece.length));
    status('Unpacking', at / file.bytes.length);
  }
  x.shamrock_dealloc(p);
  if (extras) addExtras(extras);
  for (const line of settings ?? []) withText(line, x.load_setting);
  if (open) check(withText(open.plugin, plugin => withText(open.file ?? '', file => x.load_open(plugin, file))));
  check(withText(player, name => x.start(name, epoch)));
  if (card) restoreCard(card);
  airOn(seat);
  postMessage({ type: 'ready' });
  resume();
}

function resume() {
  if (running || over || !x) return;
  running = true;
  origin = performance.now() - x.guest_ms();
  again(0);
}

// One turn is due at a time, whatever pause and resume do.
function again(ms) {
  if (queued) return;
  clearTimeout(timer);
  if (ms) timer = setTimeout(turn, ms);
  else { queued = true; wake.port2.postMessage(0); }
}

function report() {
  const m = { type: 'tick', listens: !!x.mic_on(), stats: { instructions: x.instructions(), guestMs: x.guest_ms(),
                                     idleMs: x.idle_ms(), underruns, percent, headset: x.headset_doing() } };
  const move = [];
  const p = x.frame();
  if (p) {
    const width = x.width(), height = x.height();
    const pixels = new Uint16Array(x.memory.buffer, p, width * height).slice();
    m.frame = { width, height, pixels, brightness: x.brightness() / 100,
                cornerRadius: x.corner_radius() };
    move.push(pixels.buffer);
  }
  const rate = x.audio_rate_hz(), frames = x.audio_take();
  if (frames) {
    m.audio = new Int16Array(x.memory.buffer, x.audio_data(), frames * 2).slice();
    m.rate = rate;
    move.push(m.audio.buffer);
  }
  postMessage(m, move);
}

// What the microphone hears waits in the emulator, which keeps it short (emu/mic.c).
function listen({ samples, rate }) {
  if (!x || !running && rate) return;
  const p = x.shamrock_alloc(samples.byteLength || 1);
  bytes(p, samples.byteLength).set(new Uint8Array(samples.buffer, samples.byteOffset, samples.byteLength));
  x.mic_in(p, samples.length, rate);
  x.shamrock_dealloc(p);
}

// A host too slow for the player gets a player with a slower CPU: its menus lag,
// but its sound goes on. Looks at how much of the time the emulator worked.
const LOOK_MS = 250;
function pace(now) {
  const dt = now - looked;
  if (dt < LOOK_MS) return;
  const load = busy / dt;
  busy = 0;
  looked = now;
  if (dt > 4 * LOOK_MS) return;             // it was paused
  const next = load > .9 ? percent * .8 : load < .6 ? percent * 1.15 : percent;
  const to = Math.max(10, Math.min(100, Math.round(next)));
  if (to !== percent) x.cpu_percent(percent = to);
}

// Keys and touches reach the player as far apart as the fingers made them: after
// a hiccup several arrive at once. A key would be up again before the player
// looked, and a stroke's last touch would hide where it began.
const LONGEST_WAIT = 100;       // ms, or a slow phone's strokes would lag more and more
const inputs = [];              // not applied yet, in order; due: guest ms
const down = new Set();         // key names and touch ids
let shift = 0;                  // from the page's clock to the guest's
function input(m) {
  const now = x.guest_ms(), what = m.name ?? m.id;
  if (!down.size) shift = now - m.at;       // a new press or stroke: at once
  shift = Math.min(Math.max(shift, now - m.at), now + LONGEST_WAIT - m.at);
  if (m.down) down.add(what); else down.delete(what);
  inputs.push({ ...m, due: m.at + shift });
  applyInputs();
}
function applyInputs() {
  // the guest's clock counts whole ns, so it can stop just short of due
  while (inputs.length && inputs[0].due < x.guest_ms() + .001) {
    const m = inputs.shift();
    if (m.type === 'key') withText(m.name, p => x.key(p, m.down));
    else x.touch(m.id, m.x, m.y, m.down);
  }
}

function turn() {
  if (!running) return;
  const began = performance.now();
  let now = began;
  // a picture goes to the page at once
  while (now - began < BUSY_MS && x.guest_ms() < now - origin && !x.frame_ready()) {
    if (air) airOut(now);
    applyInputs();
    if (!x.run(Math.min(x.guest_ms() + STEP_MS, now - origin, inputs[0]?.due ?? Infinity))) {
      running = false;
      over = true;
      report();
      postMessage({ type: 'exit', reason: text(x.end_reason()) });
      return;
    }
    now = performance.now();
  }
  if (now - origin - x.guest_ms() > LATE_MS) {
    origin = now - x.guest_ms();
    underruns++;
  }
  if (air) airOut(now);
  report();
  busy += performance.now() - began;
  pace(performance.now());
  // behind: go on at once (a message, not a timer, so nothing is added)
  again(now - origin - x.guest_ms() > 1 ? 0 : STEP_MS);
}
const wake = new MessageChannel();
wake.port1.onmessage = () => { queued = false; turn(); };

const CHUNK = 65536;
function saveCard() {
  const changes = [];
  for (let i = 0; (i = x.card_next_change(i)) >= 0; i++)
    changes.push({ index: i, bytes: bytes(x.card_chunk(i), CHUNK).slice() });
  postMessage({ type: 'card', changes }, changes.map(c => c.bytes.buffer));
}
function restoreCard(changes) {
  const p = x.shamrock_alloc(CHUNK);
  for (const c of changes) {
    bytes(p, CHUNK).set(c.bytes);
    x.card_restore(c.index, p);
  }
  x.shamrock_dealloc(p);
}

// A second to warm up (browsers compile hot code late), then a second measured.
async function speedTest() {
  const { instance } = await load();
  const run = instance.exports.speed_test, results = [];
  instance.exports._initialize?.();
  for (let which = 0; which < 3; which++) {
    let from = 0, begin = 0;
    for (const ms of [1000, 1000]) {
      from = run(which, 1);
      begin = performance.now();
      while (performance.now() - begin < ms) run(which, 1);
    }
    results.push((run(which, 0) - from) / (performance.now() - begin) * 1000);
  }
  postMessage({ type: 'speed', results });
}

onmessage = async ({ data: m }) => {
  try {
    switch (m.type) {
      case 'start': await start(m); break;
      case 'speedTest': await speedTest(); break;
      case 'key': case 'touch': input(m); break;
      case 'microphone': listen(m); break;
      case 'headset': x.headset_on(m.on); break;
      case 'pause': running = false; break;
      case 'resume': resume(); break;
      case 'saveCard': saveCard(); break;
    }
  } catch (e) {
    running = false;
    postMessage({ type: 'error', message: e.message });
  }
};
