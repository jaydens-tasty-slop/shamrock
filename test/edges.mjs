// Swipes from a touch player's edges, begun beside the screen and on it, at two
// speeds, in the page at iPhone 12 size, as an installed page and inside
// Safari's bars. Chromium gets real touches; WebKit has no way to drag a finger
// in a test, so there the page gets the events a finger makes.
//   [PLAYWRIGHT=/path/node_modules/playwright] node test/edges.mjs chromium|webkit PLAYER PACKAGE.tar.xz [times [screenshot folder]]
import { mkdtemp, readFile, rm } from 'node:fs/promises';
import { createRequire } from 'node:module';
import path from 'node:path';
import { createHash } from 'node:crypto';
import { startServer } from './server.mjs';

const [engine, player, file, times = '10', OUT = ''] = process.argv.slice(2);
const server = await startServer(), body = await readFile(file);
server.serve['/dev.tar.xz'] = body;
// Now Playing comes down only while something plays: the MP3s of the test music
// that tools/builds.py extras put in web/
const all = JSON.parse(await readFile(new URL('../web/builds.json', import.meta.url), 'utf8')).extras;
const bytes = await readFile(new URL('../web/' + all.url, import.meta.url)), songs = [];
let offset = 0;
for (const f of all.files) { if (f.path.endsWith('.mp3')) songs.push(bytes.subarray(offset, offset + f.size)); offset += f.size; }
const names = songs.map((_, i) => `${i + 10}.mp3`);
names.push('00.m3u8'); songs.push(Buffer.from((names.slice(0, -1).join('\n') + '\n').repeat(40)));       // enough for the whole test
const music = Buffer.concat(songs);
server.serve['/music.bin'] = music;
const extras = { url: 'music.bin', size: music.length, sha256: createHash('sha256').update(music).digest('hex'), credits: 'none',
  files: songs.map((s, i) => ({ path: 'Music/' + names[i], size: s.length, type: 'music' })) };
server.serve['/builds.json'] = JSON.stringify({ extras, builds: [{ id: 'dev', title: 'Rockbox', date: '2026-12-23', kind: 'release',
  source: 'https://example.com/', files: { [player]: { url: 'dev.tar.xz', size: body.length } } }] });
const { [engine]: kind } = createRequire(import.meta.url)(process.env.PLAYWRIGHT || 'playwright');
let failed = 0;
const check = (what, ok, got = '') => { if (!ok) failed++; console.log(`edges: ${ok ? 'ok  ' : 'FAIL'} ${what}${ok ? '' : ' ' + JSON.stringify(got)}`); };
const PROFILES = process.env.PROFILES || path.join(import.meta.dirname, '../build');    // a folder in memory where the disk is busy
// the song's three rows; Settings, first and once it is marked; the arrow; the last row
const [W, H] = player === 'd30' ? [240, 296] : [240, 320], BAR = 26;
const [SONG, SETTINGS, AGAIN, ARROW, LAST] = player === 'd30' ? [98, 268, 212, [40, 40], 290] : [55, 212, 212, [18, 34], 316];

async function layout(name, height, inset) {
  // on a busy PC a page now and then waits for its worker for ever: start over
  for (let tries = 1; ; tries++) try { return await once(name, height, inset); } catch (e) {
    if (tries === 4 || !e.message.includes('Timeout')) throw e;
    console.log(`edges: ${name}: no start, again`);
  }
}
async function once(name, height, inset) {
  const began = Date.now();
  const profile = await mkdtemp(path.join(PROFILES, 'edges-'));
  const context = await kind.launchPersistentContext(profile, { viewport: { width: 390, height }, deviceScaleFactor: 3, hasTouch: true, isMobile: true,
    ...engine === 'chromium' && { executablePath: '/usr/bin/chromium' } });
  try {
    const page = await context.newPage();
    page.on('pageerror', e => check('no errors', false, e.message));
    page.on('console', m => m.type() === 'error' && console.log('edges: ' + m.text()));
    await page.goto(server.base + '?player=' + player);
    await page.waitForFunction(() => self.crossOriginIsolated && document.getElementById('build-sub').textContent.includes('Rockbox'), null, { timeout: 30000 });
    await page.evaluate(() => localStorage.setItem('shamrock-extras', 'on'));      // read as the player starts
    // the notch and the home bar of an installed page
    if (inset) { await page.addStyleTag({ content: 'body { padding-top: 47px !important; padding-bottom: 34px !important }' }); await page.evaluate(() => dispatchEvent(new Event('resize'))); }
    await page.evaluate(() => {
      // a finger made of events: setPointerCapture refuses a pointer that isn't there
      const caught = new Map(), up = new Set(['pointerup', 'pointercancel']);
      Element.prototype.setPointerCapture = function (id) { caught.set(id, this); };
      window.finger = async (points, ms, rate, land) => {
        const id = 1000 + Math.random() * 1e6 | 0;
        const send = (type, [clientX, clientY]) => {
          const to = caught.get(id) || document.elementFromPoint(clientX, clientY);
          to.dispatchEvent(new PointerEvent(type, { pointerId: id, pointerType: 'touch', isPrimary: true, bubbles: true, cancelable: true, clientX, clientY }));
          if (up.has(type)) caught.delete(id);
        };
        const [a, b] = points;
        send('pointerdown', a);
        if (land) await new Promise(r => setTimeout(r, land));
        const began = performance.now();
        for (let part = 0; part < 1;) {
          await new Promise(r => setTimeout(r, rate));
          part = Math.min(1, (performance.now() - began) / ms);
          send('pointermove', [a[0] + (b[0] - a[0]) * part, a[1] + (b[1] - a[1]) * part]);
        }
        send('pointerup', b);
      };
    });
    const cdp = engine === 'chromium' ? await context.newCDPSession(page) : null;
    const touch = (type, ...p) => cdp.send('Input.dispatchTouchEvent', { type, touchPoints: p.map(([x, y]) => ({ id: 0, x, y })) });
    async function drag(a, b, ms, land = 0) {
      if (!cdp) return page.evaluate(([p, m, l]) => window.finger(p, m, 16, l), [[a, b], ms, land]);
      await touch('touchStart', a);
      if (land) await page.waitForTimeout(land);
      const began = Date.now(), sent = [];
      for (let part = 0; part < 1;) {
        await page.waitForTimeout(16);
        part = Math.min(1, (Date.now() - began) / ms);
        sent.push(touch('touchMove', [a[0] + (b[0] - a[0]) * part, a[1] + (b[1] - a[1]) * part]));
      }
      await Promise.all([...sent, touch('touchEnd')]);
    }
    const picture = () => page.evaluate(bar => { const c = document.getElementById('screen'), d = c.getContext('2d').getImageData(0, bar, c.width, c.height - bar).data; let h = 0; for (const v of d) h = h * 31 + v | 0; return h; }, BAR);
    async function still(ms = 500) {             // Now Playing never is: 2 s then
      let last = await picture(), same = 0;
      for (let i = 0; i < 20 && same < ms / 100; i++) { await page.waitForTimeout(100); const now = await picture(); same = now === last ? same + 1 : 0; last = now; }
      return last;
    }
    const changed = async before => { for (let i = 0; i < 25 && await picture() === before; i++) await page.waitForTimeout(100); return still(); };
    const r = await page.evaluate(() => { const { left, top, width, height } = document.getElementById('screen').getBoundingClientRect(); return { left, top, width, height }; });
    const on = (x, y) => [r.left + (x + .5) * r.width / W, r.top + (y + .5) * r.height / H];
    const tap = async (x, y) => { const before = await picture(); await page.touchscreen.tap(...on(x, y)); return changed(before); };
    // the only screen that goes on moving by itself
    const nowPlaying = async () => { const was = await picture(); for (let i = 0; i < 25; i++) { await page.waitForTimeout(100); if (await picture() !== was) return true; } return false; };
    const shot = what => OUT && page.screenshot({ path: path.join(OUT, `edges-${engine}-${player}-${name}-${what}.png`) });

    const room = await page.evaluate(() => { const b = e => document.querySelector(e).getBoundingClientRect(), s = b('#screen'); return { above: s.top - b('#player').top, below: b('#controls').top - s.bottom, left: s.left }; });
    console.log(`edges: ${name}: ${Math.round(room.above)} px above, ${Math.round(room.below)} below, ${Math.round(room.left)} left`);
    check(`${name}: room for a finger`, room.above >= 30 && room.below >= 30, room);
    await page.touchscreen.tap(...on(120, 160));
    await page.waitForFunction(() => document.getElementById('start').hidden, null, { timeout: 60000 });
    console.log(`edges: ${name}: started after ${Math.round((Date.now() - began) / 1000)} s`);
    await page.waitForTimeout(9000); await still();
    await tap(90, 36);                  // closes a new card's welcome screen
    await still(1000); await shot('menu');
    for (let i = 0; i < 3; i++) { await tap(120, SONG); await page.waitForTimeout(1500); await shot('song'); }
    await page.waitForTimeout(4000); await shot('playing');
    const up = () => drag([r.left + r.width / 2, r.top + r.height - 3], [r.left + r.width / 2, r.top + r.height - 230], 110);
    await up(); await page.waitForTimeout(1500);
    const before = await still(1000), inside = await tap(120, SETTINGS); await shot('settings');
    check(`${name}: a tap opens Settings`, inside !== before);
    const home = await tap(...ARROW);     // the row that was opened is marked now
    check(`${name}: and again`, await tap(120, AGAIN) === inside);
    await page.touchscreen.tap(on(120, 0)[0], r.top - 15); await page.touchscreen.tap(on(120, 0)[0], r.top + r.height + 15); await page.waitForTimeout(1200);
    check(`${name}: taps beside the screen do nothing`, await still() === inside);
    const top = r.top, bottom = r.top + r.height, mid = r.left + r.width / 2;
    // from the middle of the space beside the screen, or 3 rows onto it
    const out = Math.min(20, room.above / 2, room.below / 2), in_ = 3.5 * r.height / H;
    const ways = {};
    for (const [where, d] of [['beside the screen', out], ['on its edge', -in_]])
      for (const [speed, ms] of [['slow', 600], ['fast', 110]]) {
        const land = d < 0 ? 40 : 0;        // on the screen a finger rests a moment as it lands
        // on the screen a slow one scrolls the list, as on the player
        if (d > 0 || speed === 'fast') ways[`up from below, ${where}, ${speed}`] = { want: home, from: [mid, bottom + d], to: [mid, bottom - 230], ms };
        ways[`down from above, ${where}, ${speed}`] = { want: null, from: [mid, top - d], to: [mid, top + 230], ms, land };
        ways[`right from the left, ${where}, ${speed}`] = { want: home, from: [r.left - Math.min(d, room.left / 2), top + r.height / 2], to: [r.left + 240, top + r.height / 2], ms, land };
      }
    for (const [what, { want, from, to, ms, land }] of Object.entries(ways)) {
      let good = 0; const got = [];
      for (let i = 0; i < +times; i++) {
        if (await picture() !== inside) {           // back to Settings, whatever happened
          for (let n = 0; n < 4 && await still() !== home; n++) { await up(); await page.waitForTimeout(1200); }
          await tap(120, AGAIN);
        }
        if (await picture() !== inside) { got.push('lost'); continue; }
        await page.waitForTimeout(i * 7);           // at different moments of the player's look at its panel
        await drag(from, to, ms, land);
        const now = await changed(inside);
        if (!want && now !== home && now !== inside && !good) await shot('from-the-top');
        if (want ? now === want : now !== home && now !== inside && await nowPlaying()) good++; else { got.push(now === inside ? 'nothing' : now === home ? 'home' : 'else'); await shot('failed'); }
      }
      check(`${name}: ${what}: ${good} of ${times}`, good === +times, got);
    }
    // taps on the outermost rows are the screen's as ever
    if (await picture() !== inside) { await up(); await page.waitForTimeout(1200); await tap(120, AGAIN); }
    const last = await tap(120, LAST); await shot('last-row');
    check(`${name}: a tap on the last rows opens what is there`, last !== inside && last !== home);
    const moved = await page.evaluate(() => [scrollX, scrollY, visualViewport.scale, String(getSelection())].join());
    check(`${name}: the page didn't scroll, zoom or select`, moved === '0,0,1,', moved);
  } finally {
    await context.close().catch(() => {});
    await rm(profile, { recursive: true, force: true, maxRetries: 5 });
  }
}
try {
  await layout('installed', 844, true);
  await layout('browser', 664, false);
} catch (e) { failed++; console.log('edges: FAIL', e.message); }
server.stop(); server.http.closeAllConnections();
console.log(failed ? `edges: ${failed} failed` : 'edges: all passed');
process.exit(failed ? 1 : 0);
