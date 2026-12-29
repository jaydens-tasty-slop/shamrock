// The slim view (?embed) in a frame of another site's page, with a plugin that
// the link names (?open): only a tap loads and starts it, and until then a finger
// on it scrolls the page around it.
//   [PLAYWRIGHT=/path/node_modules/playwright] node test/embed.mjs chromium|webkit PLAYER PACKAGE.tar.xz [screenshot folder]
import { createServer } from 'node:http';
import { mkdtemp, readFile, rm } from 'node:fs/promises';
import { createRequire } from 'node:module';
import path from 'node:path';
import { startServer } from './server.mjs';

const [engine, player, file, OUT = ''] = process.argv.slice(2);
const server = await startServer(), body = await readFile(file);
server.serve['/dev.tar.xz'] = body;
const build = (id, files) => ({ id, title: id, date: '2026-12-23', kind: 'dev', source: 'https://example.com/', files });
server.serve['/builds.json'] = JSON.stringify({ builds: [build('newest', {}), build('dev', { [player]: { url: 'dev.tar.xz', size: body.length } })] });
const { [engine]: kind } = createRequire(import.meta.url)(process.env.PLAYWRIGHT || 'playwright');
let failed = 0;
const check = (what, ok, got = '') => { if (!ok) failed++; console.log(`embed: ${ok ? 'ok  ' : 'FAIL'} ${what}${ok ? '' : ' ' + JSON.stringify(got)}`); };

// "localhost" is another site than the page's 127.0.0.1
const outer = createServer((q, r) => r.writeHead(200, { 'Content-Type': 'text/html' }).end(`<!DOCTYPE html>
  <meta name="viewport" content="width=device-width"><body style="margin:0"><p style="height:60px;margin:0">A showcase</p>
  <iframe style="border:0;display:block;margin:auto;width:340px;height:600px" src="${server.base}?embed&build=latest&player=${player}&open=${new URL(q.url, 'http://x').searchParams.get('open')}"></iframe>
  <p style="height:2000px">More</p>`)).listen(0, '127.0.0.1');
await new Promise(r => outer.on('listening', r));

const profile = await mkdtemp(path.join(process.env.PROFILES || path.join(import.meta.dirname, '../build'), 'embed-'));
const context = await kind.launchPersistentContext(profile, { viewport: { width: 390, height: 844 }, deviceScaleFactor: 3, hasTouch: true, isMobile: true,
  ...engine === 'chromium' && { executablePath: '/usr/bin/chromium' } });
const seen = {};
try {
  for (const plugin of ['apps/clock', 'games/2048', 'apps/nothing']) {
    const page = await context.newPage();
    page.on('pageerror', e => check('no errors', false, e.message));
    server.requests.length = 0;
    await page.goto(`http://localhost:${outer.address().port}/?open=${plugin}`);
    const frame = page.frames()[1], text = () => frame.evaluate(() => document.getElementById('start').innerText);
    await frame.waitForFunction(() => document.getElementById('start-title').textContent.includes('Tap to start'), null, { timeout: 30000 });
    const slim = await frame.evaluate(() => [...document.body.children].filter(e => e.getClientRects().length).map(e => e.id).join());
    check(`${plugin}: only the player shows`, slim === 'player', slim);
    const fits = await frame.evaluate(() => { const r = [...document.querySelectorAll('#bezel, #controls > *')].map(e => e.getBoundingClientRect()); return r.every(b => b.top >= 0 && b.left >= 0 && b.bottom <= innerHeight && b.right <= innerWidth); });
    check(`${plugin}: it fits the frame`, fits);
    check(`${plugin}: each key's name fits on it`, await frame.evaluate(() => [...document.querySelectorAll('#controls .key')].every(k => k.scrollWidth <= k.clientWidth)));
    check(`${plugin}: nothing is loaded before the tap`, !server.requests.some(p => p.endsWith('.xz') || p.endsWith('.wasm')), server.requests);
    const cdp = engine === 'chromium' ? await context.newCDPSession(page) : null;
    const drag = async (y = 400) => {
      const touch = (type, ...p) => cdp.send('Input.dispatchTouchEvent', { type, touchPoints: p.map(y => ({ x: 195, y })) });
      await touch('touchStart', y);
      for (let d = 10; d <= 300; d += 10) { await touch('touchMove', y - d); await page.waitForTimeout(16); }
      await touch('touchEnd'); await page.waitForTimeout(600);
      const at = await page.evaluate(() => scrollY); await page.evaluate(() => scrollTo(0, 0)); return at;
    };
    if (cdp) { const at = await drag(800); check(`${plugin}: a finger beside it scrolls the page`, at > 100, at); }
    if (cdp) { const at = await drag(); check(`${plugin}: a finger scrolls the page before the start`, at > 100, at); }
    await page.screenshot({ path: OUT ? path.join(OUT, `embed-${engine}-${player}-${path.basename(plugin)}-0.png`) : undefined });
    const box = await frame.locator('#screen').boundingBox();
    await page.touchscreen.tap(box.x + box.width / 2, box.y + box.height / 2);
    if (plugin === 'apps/nothing') {
      await frame.waitForFunction(() => document.getElementById('start').classList.contains('error'), null, { timeout: 60000 });
      check('a plugin that is not in the build: the page says so', (await text()).includes('This build has no plugin apps/nothing.'), await text());
    } else {
      await frame.waitForFunction(() => document.getElementById('start').hidden, null, { timeout: 60000 });
      await page.waitForTimeout(12000);
      const picture = () => frame.evaluate(() => { const c = document.getElementById('screen'), d = c.getContext('2d').getImageData(0, 0, c.width, c.height).data; let h = 0; for (const v of d) h = h * 31 + v | 0; return h; });
      seen[plugin] = await picture();
      await page.screenshot({ path: OUT ? path.join(OUT, `embed-${engine}-${player}-${path.basename(plugin)}-1.png`) : undefined });
      if (cdp) { const at = await drag(); check(`${plugin}: and stays still while it plays`, at === 0, at); }
      if (plugin === 'games/2048') {
        const before = await picture(), key = frame.locator('.pad [data-key=down]');
        if (await key.count()) { const b = await frame.locator('.pad').boundingBox(); await page.touchscreen.tap(b.x + b.width / 2, b.y + b.height * .9); }
        else await page.touchscreen.tap(box.x + box.width / 2, box.y + box.height * .36);
        await page.waitForTimeout(1500);
        check(`${plugin}: it obeys`, await picture() !== before);
      }
    }
    await page.close();
  }
  check('each link opened its own plugin', seen['apps/clock'] !== seen['games/2048'], seen);
} catch (e) { failed++; console.log('embed: FAIL', e.message); }
await context.close().catch(() => {});
await rm(profile, { recursive: true, force: true, maxRetries: 5 });
for (const s of [outer, server.http]) { s.close(); s.closeAllConnections(); }
console.log(failed ? `embed: ${failed} failed` : 'embed: all passed');
process.exit(failed ? 1 : 0);
