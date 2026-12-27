// Flicks of a long list as a thumb makes them on the page at iPhone 12 size: how
// many leave the list coasting, how fast and how far. A measurement; it fails
// only if it can't be made.
//   [PLAYWRIGHT=/path/node_modules/playwright] node test/flicks.mjs webkit PLAYER PACKAGE.tar.xz default|real [times [RESULTS.json [screenshot folder]]]
// The way is read off the pictures, the times off the player's own clock. The
// speed the player took for the finger's is worked out from the way: the coast's
// curve (Rockbox's apps/gui/bitmap/list.c) has one way for each speed.
import { mkdtemp, readFile, rm, writeFile } from 'node:fs/promises';
import { createRequire } from 'node:module';
import path from 'node:path';
import { createHash } from 'node:crypto';
import { startServer } from './server.mjs';

const [engine, player, file, view = 'default', times = '20', RESULTS = '', OUT = ''] = process.argv.slice(2);
// where the list's rows begin on the screen, and how high one is; dots an inch, for the
// curve; FRICTION: the coast's, in hundredths of Rockbox's own, where a target has another;
// the title's place
const [W, H, TOP, ROW, DPI, TITLE] = player === 'd30' ? [240, 296, 76, 57, 212, [90, 40, 150, 56]] : [240, 320, 52, 44, 160, [40, 26, 150, 44]];
const FRICTION = +(process.env.FRICTION || 100) / 100;
const FILES = player === 'd30' ? 98 : 55;               // the main menu's first row, then the card's
const STROKES = [];                                     // ms, CSS pixels, the speed at the lift against the mean
for (const lift of [1, .5]) for (const [ms, way] of [[60, 80], [60, 150], [90, 115], [120, 80], [120, 150]]) STROKES.push({ ms, way, lift });

const server = await startServer(), body = await readFile(file);
server.serve['/dev.tar.xz'] = body;
const WORDS = 'Amber Birch Cedar Delta Ember Fjord Grove Haven Inlet Jade Kelp Lotus Maple North Ocean Pearl Quartz River Stone Tidal'.split(' ');
const names = Array.from({ length: 180 }, (_, i) => `${100 + i} ${WORDS[i * 7 % 20]}.mp3`), each = 64;
const bytes = Buffer.alloc(names.length * each, 1);
server.serve['/files.bin'] = bytes;
server.serve['/builds.json'] = JSON.stringify({ extras: { url: 'files.bin', size: bytes.length, sha256: createHash('sha256').update(bytes).digest('hex'), credits: 'none',
  files: names.map(n => ({ path: 'Music/' + n, size: each, type: 'music' })) },
  builds: [{ id: 'dev', title: 'Rockbox', date: '2026-12-23', kind: 'release', source: 'https://example.com/', files: { [player]: { url: 'dev.tar.xz', size: body.length } } }] });
// The emulator's own time goes with each picture and each touch
async function patched(name, from, to) {
  const text = await readFile(new URL('../web/emu/' + name, import.meta.url), 'utf8');
  if (!text.includes(from)) throw new Error(name + ' has changed');
  server.serve['/emu/' + name] = text.replace(from, to);
}
await patched('worker.js', 'else x.touch(m.id, m.x, m.y, m.down);', 'else { x.touch(m.id, m.x, m.y, m.down); postMessage({ type: "flicks", touch: [x.guest_ms(), m.x, m.y, m.down], percent }); }');
server.serve['/emu/worker.js'] = server.serve['/emu/worker.js'].replace('m.frame = {', 'm.frame = { ms: x.guest_ms(),');
await patched('emulator.js', 'switch (m.type) {', 'self.flicks?.(m); switch (m.type) {');

// Where in the list a picture is, by the lines of text seen before: a step can be longer
// than what two pictures have in common.
const LINE = 24, known = new Map();                     // so many rows of pixels -> their place in the list
function* lines(rows) {
  const n = new Map(); let blank;
  for (const v of rows) { n.set(v, (n.get(v) ?? 0) + 1); if (n.get(v) > (n.get(blank) ?? 0)) blank = v; }
  for (let i = 1; i + LINE < rows.length; i++)          // each line of text once: with the blank row above it
    if (rows[i - 1] === blank && rows[i] !== blank) yield [i, rows.slice(i, i + LINE).join()];
}
function placeOf(rows) {
  const votes = new Map();
  for (const [i, line] of lines(rows)) if (known.has(line)) { const at = known.get(line) - i; votes.set(at, (votes.get(at) ?? 0) + 1); }
  return [...votes].sort((a, b) => b[1] - a[1])[0]?.[0] ?? null;
}
const learn = (rows, at) => { for (const [i, line] of lines(rows)) if (!known.has(line)) known.set(line, at + i); };
const wayOf = v => { const T = .82537 * (.35 * v / (3.0802 * FRICTION * DPI)) ** (1 / 1.3582); return v * T / 2.3582; };
const speedOf = way => { let lo = 0, hi = 30000; for (let i = 0; i < 40; i++) { const m = (lo + hi) / 2; if (wayOf(m) < way) lo = m; else hi = m; } return lo; };
const median = l => { const s = [...l].sort((a, b) => a - b); return s.length ? s[s.length >> 1] : NaN; };

const { [engine]: kind } = createRequire(import.meta.url)(process.env.PLAYWRIGHT || 'playwright');
const PROFILES = process.env.PROFILES || path.join(import.meta.dirname, '../build');
const profile = await mkdtemp(path.join(PROFILES, 'flicks-'));
const context = await kind.launchPersistentContext(profile, { viewport: { width: 390, height: 664 }, screen: { width: 390, height: 844 }, deviceScaleFactor: 3, hasTouch: true, isMobile: true,
  userAgent: 'Mozilla/5.0 (iPhone; CPU iPhone OS 18_0 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/18.0 Mobile/15E148 Safari/604.1',
  ...engine === 'chromium' && { executablePath: '/usr/bin/chromium' } });
let failed = 0;
try {
  const page = await context.newPage();
  page.on('pageerror', e => { failed++; console.log('flicks: FAIL', e.message); });
  await page.addInitScript(([real, top, bottom, title]) => {
    try { localStorage.setItem('shamrock-extras', 'on'); localStorage.setItem('shamrock-real-size', real ? 'on' : 'off'); } catch { /* not yet a page */ }
    // each picture as a number a row of pixels: only the letters, as a backdrop has its own pattern
    self.log = { frames: [], touches: [], percent: 100, title: 0 };
    self.flicks = m => {
      if (m.type === 'flicks') { log.touches.push(m.touch); log.percent = Math.min(log.percent, m.percent); }
      if (m.type !== 'tick' || !m.frame) return;
      const { ms, width, pixels } = m.frame, rows = [];
      for (let y = top; y < bottom; y++) { let h = 0; for (let x = 44; x < 200; x++) h = Math.imul(h, 31) + (pixels[y * width + x] >> 10 & 1) | 0; rows.push(h); }
      let h = 0;
      for (let y = title[1]; y < title[3]; y++) for (let x = title[0]; x < title[2]; x++) h = Math.imul(h, 31) + pixels[y * width + x] | 0;
      log.title = h;
      const last = log.frames.at(-1);
      if (!last || last.rows.some((v, i) => v !== rows[i])) log.frames.push({ ms, rows });
    };
    const caught = new Map(), up = new Set(['pointerup', 'pointercancel']);
    Element.prototype.setPointerCapture = function (id) { caught.set(id, this); };
    // a finger, by its events 60 times a second; at the lift LIFT times its mean speed
    self.finger = async (x, y, way, ms, lift) => {
      const id = 1000 + Math.random() * 1e6 | 0;
      const send = (type, clientY) => {
        const to = caught.get(id) || document.elementFromPoint(x, clientY);
        to.dispatchEvent(new PointerEvent(type, { pointerId: id, pointerType: 'touch', isPrimary: true, bubbles: true, cancelable: true, clientX: x, clientY }));
        if (up.has(type)) caught.delete(id);
      };
      const at = u => y + way * ((2 - lift) * u - (1 - lift) * u * u), sent = [];
      send('pointerdown', y);
      const began = performance.now();
      for (let u = 0; u < 1;) {
        await new Promise(r => setTimeout(r, 16));
        u = Math.min(1, (performance.now() - began) / ms);
        send('pointermove', at(u)); sent.push([performance.now() - began, at(u)]);
      }
      send('pointerup', at(1));
      return { sent, took: performance.now() - began };
    };
  }, [view === 'real', TOP, H - 6, TITLE]);
  await page.goto(server.base + '?player=' + player);
  await page.waitForFunction(() => self.crossOriginIsolated && document.getElementById('build-sub').textContent.includes('Rockbox'), null, { timeout: 30000 });
  const r = await page.evaluate(() => { const { left, top, width, height } = document.getElementById('screen').getBoundingClientRect(); return { left, top, width, height }; });
  const k = r.width / W;                                // CSS pixels for one of the player's
  console.log(`flicks: ${player}, ${view}: ${r.width.toFixed(0)}x${r.height.toFixed(0)} CSS pixels, ${k.toFixed(3)} for one of the player's`);
  const on = (x, y) => [r.left + (x + .5) * k, r.top + (y + .5) * k];
  const frames = () => page.evaluate(() => log.frames.length);
  async function rest(ms = 400) { for (let last = await frames(), same = 0, i = 0; same < ms && i < 100; i++) { await page.waitForTimeout(50); const now = await frames(); same = now === last ? same + 50 : 0; last = now; } }
  const shot = what => OUT && page.screenshot({ path: path.join(OUT, `flicks-${player}-${view}-${what}.png`) });
  await page.touchscreen.tap(...on(120, 160));
  await page.waitForFunction(() => document.getElementById('start').hidden, null, { timeout: 60000 });
  await page.waitForTimeout(9000);
  await page.touchscreen.tap(...on(90, 36)); await rest(1000); await shot('menu');     // closes a welcome screen
  const title = () => page.evaluate(() => log.title);
  const home = await title();
  let list = null;                                      // Files opens where it was left
  const open = async () => { for (let i = 0; i < 2 && await title() !== list; i++) { await page.touchscreen.tap(...on(120, FILES)); await page.waitForTimeout(1500); await rest(); } };
  await open(); await shot('list');
  list = await title();
  // one flick; up: the finger goes up the glass
  async function flick({ ms, way, lift }, up) {
    await page.evaluate(() => { log.frames.splice(0, log.frames.length - 1); log.touches = []; log.percent = 100; });
    const [x, y] = on(120, up ? H * .75 : H * .27);
    const made = await page.evaluate(a => finger(...a), [x, y, up ? -way : way, ms, lift]);
    await page.waitForTimeout(150); await rest();
    const got = await page.evaluate(() => log);
    const shown = await title(), end = shown === list ? 'list' : shown === home ? 'home' : 'else';
    const lifted = got.touches.findLast(t => !t[3])[0], places = [];
    const from = placeOf(got.frames[0].rows); let sure = from !== null, at = 0;
    for (const f of got.frames.slice(1)) { const now = placeOf(f.rows); sure = now !== null && from !== null; if (sure) places.push([f.ms - lifted, at = now - from]); }
    const dir = up ? 1 : -1, down = got.touches.filter(t => t[3]);
    const dragged = Math.abs(down.at(-1)[2] - down[0][2]), whole = at * dir;
    return { ms, way, lift, up, sure, end, percent: got.percent, took: made.took, given: way / k / ms * 1000 * lift, mean: way / k / made.took * 1000, dragged, whole, coast: whole - dragged, lasted: places.at(-1)?.[0] ?? 0,
      touches: got.touches.map(t => [t[0] - lifted, t[2], t[3]]), places };
  }
  // the list's lines and their places, by a slow walk down it
  const LOW = 2600, HIGH = 6000, END = 8200;           // pixels: the longest flick stays in what is known
  const where = async () => placeOf(await page.evaluate(() => log.frames.at(-1).rows)) ?? Infinity;     // past what is known: far down
  async function learnt() {
    for (let at = 0; at < END;) {
      const shown = await page.evaluate(() => log.frames.at(-1).rows);
      const now = known.size ? placeOf(shown) : 0;
      if (now === null) throw new Error('lost on the way down the list');
      learn(shown, at = now);
      const [x, y] = on(120, H * .7);
      await page.evaluate(() => log.frames.splice(0, log.frames.length - 1));
      await page.evaluate(a => finger(...a), [x, y, -1.6 * ROW * k, 500, .2]); await rest(200);
    }
  }
  const middle = async () => { for (let i = 0; i < 9 && await where() < LOW; i++) await flick({ ms: 150, way: 130 * k, lift: 1 }, true); };        // off the list's top
  async function again() {                              // the list, whatever opened
    for (let tries = 1; ; tries++) {
      for (let i = 0; i < 4 && await title() !== home; i++) { await page.evaluate(a => finger(...a), [on(120, 0)[0], r.top + r.height + 12, -r.height * .7, 110, 1]); await page.waitForTimeout(1200); await rest(); }
      await open(); const opened = await title() === list;
      await middle();
      if (await title() === list) return;
      await shot('lost');
      console.log(`flicks: back to the list, try ${tries}: ${opened ? 'a flick left it' : 'it did not open'}`);
      if (tries === 4) throw new Error('the list is lost');
    }
  }
  await learnt();
  const all = [];
  for (let i = 0; i < +times; i++) for (const s of STROKES) {
    await page.waitForTimeout(i * 7 % 20);
    const at = await where();
    all.push(await flick(s, at < LOW || at < HIGH && !(i & 1)));
    if (all.at(-1).end !== 'list') { await shot(all.at(-1).end); await again(); }
  }
  await shot('last');
  if (RESULTS) await writeFile(RESULTS, JSON.stringify(all));
  console.log('  ms  CSS px lift |  coast  nothing  home  else | given  taken px/s (10th to 90th)  | the list went: px   rows  | unsure  slowest CPU');
  for (const s of [...STROKES, null]) {
    const l = all.filter(f => !s || f.ms === s.ms && f.way === s.way && f.lift === s.lift), here = l.filter(f => f.end === 'list' && f.sure);
    const going = here.filter(f => f.whole > 0 && f.lasted > 150), v = going.map(f => speedOf(Math.max(0, f.coast))).sort((a, b) => a - b), at = q => Math.round(v[Math.min(v.length - 1, v.length * q | 0)]);
    const p = (x, n) => String(x).padStart(n), way = median(going.map(f => f.whole));
    console.log(`${s ? p(s.ms, 4) + p(s.way, 8) + p(s.lift, 5) : p('all', 17)} | ${p(going.length, 4)}/${p(l.length, 3)} ${p(here.length - going.length, 5)} ${p(l.filter(f => f.end === 'home').length, 6)} ${p(l.filter(f => f.end === 'else').length, 5)} | ${p(s ? Math.round(l[0].given) : '', 5)} ${p(at(.5), 5)} ${p(`(${at(.1)} to ${at(.9)})`, 16)} | ${p(way, 12)} ${p((way / ROW).toFixed(1), 6)} | ${p(l.filter(f => f.end === 'list' && !f.sure).length, 3)} ${p(Math.min(...l.map(f => f.percent)), 6)}`);
  }
} catch (e) { failed++; console.log('flicks: FAIL', e.message); }
await context.close().catch(() => {});
await rm(profile, { recursive: true, force: true, maxRetries: 5 });
server.stop(); server.http.closeAllConnections();
process.exit(failed ? 1 : 0);
