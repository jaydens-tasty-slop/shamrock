// How evenly a flicked list moves on the page: the pictures that the worker sends and
// those that the page draws, in the first part of the same flick's coast, many times. A
// measurement; it fails only if it can't be made.
//   [PLAYWRIGHT=/path/node_modules/playwright] node test/even.mjs chromium|webkit PLAYER PACKAGE.tar.xz [times]
// WEB: another folder than web/, for a comparison.
import { mkdtemp, readFile, rm } from 'node:fs/promises';
import { createRequire } from 'node:module';
import path from 'node:path';
import { createHash } from 'node:crypto';
import { startServer } from './server.mjs';

const [engine, player, file, times = '12'] = process.argv.slice(2);
const [W, H, TOP, FILES] = player === 'd30' ? [240, 296, 80, 98] : [240, 320, 60, 55];
const COAST_MS = 500;           // of each coast: later, a list moves less than a row a refresh

const server = await startServer(process.env.WEB), body = await readFile(file);
server.serve['/dev.tar.xz'] = body;
const WORDS = 'Amber Birch Cedar Delta Ember Fjord Grove Haven Inlet Jade Kelp Lotus Maple North Ocean Pearl Quartz River Stone Tidal'.split(' ');
const names = Array.from({ length: 180 }, (_, i) => `${100 + i} ${WORDS[i * 7 % 20]}.mp3`), each = 64;
const bytes = Buffer.alloc(names.length * each, 1);
server.serve['/files.bin'] = bytes;
server.serve['/builds.json'] = JSON.stringify({ extras: { url: 'files.bin', size: bytes.length, sha256: createHash('sha256').update(bytes).digest('hex'), credits: 'none',
  files: names.map(n => ({ path: 'Music/' + n, size: each, type: 'music' })) },
  builds: [{ id: 'dev', title: 'Rockbox', date: '2026-12-23', kind: 'release', source: 'https://example.com/', files: { [player]: { url: 'dev.tar.xz', size: body.length } } }] });

const { [engine]: kind } = createRequire(import.meta.url)(process.env.PLAYWRIGHT || 'playwright');
const profile = await mkdtemp(path.join(process.env.PROFILES || path.join(import.meta.dirname, '../build'), 'even-'));
const context = await kind.launchPersistentContext(profile, { viewport: { width: 390, height: 664 }, screen: { width: 390, height: 844 }, deviceScaleFactor: 3, hasTouch: true, isMobile: true,
  ...engine === 'chromium' && { executablePath: '/usr/bin/chromium' } });
const mean = l => l.reduce((a, b) => a + b, 0) / l.length;
const sorted = l => [...l].sort((a, b) => a - b), at = (l, q) => sorted(l)[Math.min(l.length - 1, l.length * q | 0)] ?? NaN;
let failed = 0;
try {
  const page = await context.newPage();
  page.on('pageerror', e => { failed++; console.log('even: FAIL', e.message); });
  await page.addInitScript(([top, bottom]) => {
    try { localStorage.setItem('shamrock-extras', 'on'); } catch { /* not yet a page */ }
    self.log = { sent: [], drawn: [], ticks: [], percent: 100, stats: null };
    self.keep = false;
    const rowsOf = (width, bit) => {        // only the letters: a backdrop has its own pattern
      const rows = [];
      for (let y = top; y < bottom; y++) { let h = 0; for (let x = 44; x < 200; x++) h = Math.imul(h, 31) + bit(y * width + x) | 0; rows.push(h); }
      return rows;
    };
    self.Worker = class extends Worker {
      constructor(...a) {
        super(...a);
        self.worker = this;
        this.addEventListener('message', ({ data: m }) => {
          if (m.stats) { log.stats = m.stats; if (keep) log.percent = Math.min(log.percent, m.stats.percent); }
          if (keep && m.frame) log.sent.push({ t: performance.now(), guest: m.stats.guestMs, rows: rowsOf(m.frame.width, i => m.frame.pixels[i] >> 10 & 1) });
        });
      }
    };
    // when the screen's refresh began that a picture was drawn for
    let refresh = 0;
    const next = self.requestAnimationFrame.bind(self);
    self.requestAnimationFrame = f => next(t => { if (keep && t !== refresh) log.ticks.push(t); refresh = t; f(t); });
    const put = CanvasRenderingContext2D.prototype.putImageData;
    CanvasRenderingContext2D.prototype.putImageData = function (image, ...a) {
      if (keep && this.canvas.id === 'screen') log.drawn.push({ t: refresh, rows: rowsOf(image.width, i => image.data[i * 4 + 1] >> 7) });
      return put.call(this, image, ...a);
    };
    // a finger, straight to the emulator: each stroke has the same points at the same times
    self.finger = (x, y, way, ms) => {
      const from = performance.now(), touch = (at, y, down) => worker.postMessage({ type: 'touch', id: 0, x, y, down, at: from + at });
      for (let at = 0; at <= ms; at += 16) touch(at, Math.round(y + way * at / ms), true);
      touch(ms + 2, y + way, false);
      return from + ms;
    };
  }, [TOP, H - 8]);
  await page.goto(server.base + '?player=' + player);
  await page.waitForFunction(() => self.crossOriginIsolated && document.getElementById('build-sub').textContent.includes('Rockbox'), null, { timeout: 30000 });
  const r = await page.evaluate(() => { const { left, top, width, height } = document.getElementById('screen').getBoundingClientRect(); return { left, top, width, height }; });
  const k = r.width / W, on = (x, y) => [r.left + (x + .5) * k, r.top + (y + .5) * k];
  await page.touchscreen.tap(...on(120, 160));
  await page.waitForFunction(() => document.getElementById('start').hidden, null, { timeout: 60000 });
  await page.waitForTimeout(9000);
  await page.touchscreen.tap(...on(90, 36));            // closes a welcome screen
  await page.waitForTimeout(1500);
  for (let i = 0; i < 2; i++) { await page.touchscreen.tap(...on(120, FILES)); await page.waitForTimeout(2500); }    // Files, Music
  if (process.env.SHOT) await page.screenshot({ path: process.env.SHOT });

  const flick = up => page.evaluate(a => finger(...a), [120, H * (up > 0 ? .75 : .35) | 0, -up * 110, 96]);
  for (let i = 0; i < 3; i++) { await flick(1); await page.waitForTimeout(1500); }     // off the list's top

  // How far B has moved from A, and the share of the rows both show that differ
  function moved(a, b) {
    let best = [0, 1];
    for (let s = -200; s <= 200; s++) {
      let same = 0, n = 0;
      for (let i = Math.max(0, -s); i < Math.min(a.length, a.length - s); i++) { n++; same += a[i + s] === b[i]; }
      if (1 - same / n < best[1] - .001 || 1 - same / n < best[1] + .001 && Math.abs(s) < Math.abs(best[0])) best = [s, 1 - same / n];
    }
    return best;
  }
  const found = { sent: [], drawn: [] }, broken = { sent: 0, drawn: 0 }, gaps = { sent: [], drawn: [] }, waits = [];
  let still = 0, moving = 0, sent = 0, lost = 0, percent = 100;
  for (let i = 0; i < +times; i++) {
    const up = i % 4 < 2 ? 1 : -1;                      // two down the list, two back
    await page.waitForTimeout(1500 + i * 7 % 20);
    await page.evaluate(() => { log.sent = []; log.drawn = []; log.ticks = []; keep = true; });
    const lifted = await flick(up);
    await page.waitForTimeout(COAST_MS + 100);
    const got = await page.evaluate(() => { keep = false; return log; });
    percent = Math.min(percent, got.percent);
    const from = lifted + 60, to = lifted + COAST_MS;   // (the lift has to reach the player first)
    for (const what of ['sent', 'drawn']) {
      const l = got[what], places = [];
      let place = 0;
      for (let j = 1; j < l.length; j++) {
        const [s, off] = moved(l[j - 1].rows, l[j].rows);
        place += s;
        if (l[j].t < from || l[j].t > to) continue;
        if (off > .04) broken[what]++;
        if (s) places.push([l[j].t, s]);
      }
      if (process.env.SEEN) console.log(what, l.map((f, j) => j ? `${(f.t - lifted).toFixed(0)}${f.guest ? '/' + (f.guest - l[j - 1].guest).toFixed(1) : ''}:${moved(l[j - 1].rows, f.rows)[0]}` : '').join(' '));
      found[what].push(places.length / (to - from) * 1000);
      for (let j = 1; j < places.length; j++) gaps[what].push(places[j][0] - places[j - 1][0]);
      if (what === 'drawn') {
        const ticks = got.ticks.filter(t => t >= from && t <= to), seen = new Set(places.map(p => p[0]));
        moving += ticks.length;
        still += ticks.filter(t => !seen.has(t)).length;
      }
    }
    // new places that never were on the page's screen
    const seen = new Set(got.drawn.map(d => d.rows.join()));
    got.sent.forEach((f, j) => {
      if (!j || f.t < from || f.t > to || f.rows.every((v, n) => v === got.sent[j - 1].rows[n])) return;
      sent++;
      if (!seen.has(f.rows.join())) lost++;
    });
    // from a picture's arrival to the refresh it is drawn for
    for (const d of got.drawn) { const s = got.sent.findLast(s => s.t <= d.t + 17 && s.rows.every((v, n) => v === d.rows[n])); if (s) waits.push(d.t - s.t); }
  }
  const n = (v, d = 1) => v.toFixed(d).padStart(6);
  for (const what of ['sent', 'drawn'])
    console.log(`even: ${engine} ${player} ${what.padEnd(5)} ${n(mean(found[what]))} places a second (${n(at(found[what], 0))} to ${n(at(found[what], .999))}); apart ${n(at(gaps[what], .5))} ms, 5th to 95th${n(at(gaps[what], .05))} to${n(at(gaps[what], .95))}; ${broken[what]} not whole`);
  console.log(`even: ${engine} ${player} the page's refreshes: ${n(100 * still / moving)}% bring no new place, ${n(100 * lost / sent)}% of the new places sent are never drawn; drawn ${n(at(waits, .5))} ms after it came; slowest CPU ${percent}%`);
  const load = await page.evaluate(async () => { const a = { ...log.stats }, t = performance.now(); await new Promise(r => setTimeout(r, 1000)); return (log.stats.guestMs - a.guestMs) / (performance.now() - t); });
  if (load < .95) { failed++; console.log(`even: FAIL the player ran at ${n(100 * load, 0)}% of its speed`); }
} catch (e) { failed++; console.log('even: FAIL', e.message); }
await context.close().catch(() => {});
await rm(profile, { recursive: true, force: true, maxRetries: 5 });
server.stop(); server.http.closeAllConnections();
process.exit(failed ? 1 : 0);
