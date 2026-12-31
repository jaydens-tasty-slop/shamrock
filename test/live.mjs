// The published page in WebKit, Safari's engine, at iPhone 12 size: keeps the
// newest for all players and the test files, cuts the connection, starts each
// and plays the test music. Needs playwright (see webkit.mjs):
//   node test/live.mjs ADDRESS OUT PLAYER...
import { mkdtemp, rm } from 'node:fs/promises';
import { createRequire } from 'node:module';
import net from 'node:net';
import path from 'node:path';

const { webkit } = createRequire(import.meta.url)(process.env.PLAYWRIGHT || 'playwright');
const [SITE, OUT, ...players] = process.argv.slice(2);

// The browser's only way out: closing it is the cut connection.
const open = new Set();
let down = false, refused = 0;
const proxy = net.createServer(client => {
  open.add(client);
  client.on('error', () => {}).on('close', () => open.delete(client));
  client.once('data', head => {
    const to = /^CONNECT ([^:]+):(\d+)/.exec(head.toString());
    if (down || !to) { refused++; client.destroy(); return; }
    const server = net.connect(+to[2], to[1], () => { client.write('HTTP/1.1 200 OK\r\n\r\n'); client.pipe(server).pipe(client); });
    server.on('error', () => client.destroy()); client.on('close', () => server.destroy());
  });
}).listen(0, '127.0.0.1');
await new Promise(r => proxy.on('listening', r));

let failed = 0;
const check = (what, ok, got = '') => { if (!ok) failed++; console.log(`live: ${ok ? 'ok  ' : 'FAIL'} ${what}${ok ? '' : ' ' + JSON.stringify(got)}`); };
const profile = await mkdtemp(path.join(import.meta.dirname, '../build/live-'));
let context, page;
async function visit(q) {
  await context?.close();
  context = await webkit.launchPersistentContext(profile, { viewport: { width: 390, height: 844 }, deviceScaleFactor: 3, hasTouch: true, isMobile: true,
    proxy: { server: `http://127.0.0.1:${proxy.address().port}` } });
  page = await context.newPage();
  page.on('pageerror', e => check('no errors', false, e.message));
  // counts the sound the page hands to its player
  await page.addInitScript(() => { self.heard = { frames: 0, max: 0 }; const p = MessagePort.prototype, post = p.postMessage; p.postMessage = function (m, ...r) { if (m?.samples) { heard.frames += m.samples.length / 2; for (const v of m.samples) heard.max = Math.max(heard.max, Math.abs(v)); } return post.call(this, m, ...r); }; });
  await page.goto(SITE + q);
  await page.waitForFunction(() => self.crossOriginIsolated && !document.body.classList.contains('loading'), null, { timeout: 30000 });
}
const shot = name => page.screenshot({ path: path.join(OUT, `live-${name}.png`) });
const text = id => page.evaluate(i => document.getElementById(i).textContent, id);

try {
  await visit('');
  check('the headers are there', await page.evaluate(() => self.crossOriginIsolated && !!self.SharedArrayBuffer));
  await page.click('#open-more'); await page.waitForTimeout(500);
  await page.click('#keep-all');
  await page.waitForFunction(() => document.getElementById('keep-all').textContent === 'All kept' && document.getElementById('keep-progress').hidden, null, { timeout: 400000 });
  console.log(`live: ${await text('keep-all')}, ${await text('keep-all-what')}`);
  const credits = await page.getAttribute('#extras-credits', 'href');
  check('the credits are there', await page.evaluate(async u => (await (await fetch(u)).text()).includes('Kimiko Ishizaka'), credits), credits);
  await page.click('#extras-add');
  await page.waitForFunction(() => !document.getElementById('more-sheet').open, null, { timeout: 120000 });
  await page.waitForTimeout(500);

  down = true; for (const c of open) c.destroy();
  for (const p of players) {
    await visit('?player=' + p);
    const videos = await page.evaluate(async p => (await (await fetch('builds.json')).json()).builds.find(b => b.files[p]).files[p].videos ?? false, p);
    check(`${p}: videos are ${videos ? '' : 'not '}among the test files`, (await page.textContent('#extras b')).includes('videos') === videos, await page.textContent('#extras b'));
    await page.click('#start');
    await page.waitForFunction(() => document.getElementById('start').hidden || document.getElementById('start').classList.contains('error'), null, { timeout: 60000 });
    await page.waitForTimeout(9000);
    check(`${p} runs without a connection: ${await text('build-sub')} ${await text('card-note')}`, await page.evaluate(() => document.getElementById('start').hidden), await text('start-sub'));
    await shot(p);
    // Home, Files, Playlists (the last but for Videos, which the card has if the build can play them), All test tracks
    const at = async sel => page.locator(sel).first().boundingBox(), press = async (x, y, wait = 1500) => { await page.touchscreen.tap(x, y); await page.waitForTimeout(wait); };
    if (await page.locator('.pad').count()) {
      const pad = await at('.pad'), key = (x, y) => press(pad.x + pad.width * x, pad.y + pad.height * y);
      const home = '.key:text("Power")';
      if (p === 'ts17') { const k = await at(home); await press(k.x + k.width / 2, k.y + k.height / 2, 1500); }
      if (p === 'yp3') await key(.2, .2);           // between Up and Left
      await key(.5, .5); await key(.5, .1); if (videos) await key(.5, .1); await key(.5, .5); await key(.5, .5);
      await page.waitForTimeout(4000);
      await page.evaluate(() => { heard.frames = heard.max = 0; }); await page.waitForTimeout(3000);
      const h = await page.evaluate(() => heard);
      check(`${p} plays the test music`, h.frames > 90000 && h.max > 500, h);
      await shot(p + '-plays');
    }
  }
  check('the connection stayed cut', refused > 0 && open.size === 0, [refused, open.size]);
} catch (e) { failed++; console.log('live: FAIL', e.message); await shot('failed').catch(() => {}); }
await context?.close().catch(() => {});
await rm(profile, { recursive: true, force: true, maxRetries: 5 });
proxy.close();
console.log(failed ? `live: ${failed} failed` : 'live: all passed');
process.exit(failed ? 1 : 0);
