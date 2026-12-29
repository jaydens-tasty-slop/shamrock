// A demo page (tools/demos.py) as a visitor has it, at a site's root and under a
// folder, alone and in a frame; it leaves what the browser keeps alone.
//   [PLAYWRIGHT=/path/node_modules/playwright] node test/demo.mjs chromium|webkit [screenshot folder]
import { mkdtemp, readFile, rm } from 'node:fs/promises';
import { createRequire } from 'node:module';
import path from 'node:path';
import { startServer } from './server.mjs';

const [engine, OUT] = process.argv.slice(2);
const server = await startServer(), { [engine]: kind } = createRequire(import.meta.url)(process.env.PLAYWRIGHT || 'playwright');
const demos = JSON.parse(await readFile(new URL('../web/demo/demos.json', import.meta.url)));
const all = Object.entries(demos), here = all.find(([, d]) => d.player)[0], none = all.find(([, d]) => !d.player)[0];
let failed = 0;
const check = (what, ok, got = '') => { if (!ok) failed++; console.log(`demo: ${ok ? 'ok  ' : 'FAIL'} ${what}${ok ? '' : ' ' + JSON.stringify(got)}`); };
const profile = await mkdtemp(path.join(process.env.PROFILES || path.join(import.meta.dirname, '../build'), 'demo-'));
const context = await kind.launchPersistentContext(profile, { viewport: { width: 390, height: 844 }, deviceScaleFactor: 3, hasTouch: true, isMobile: true,
  ...engine === 'chromium' && { executablePath: '/usr/bin/chromium' } });
const root = new URL('/', server.base).href;
// what the browser keeps for this address
const keeps = page => page.evaluate(async () => {
  const seen = [JSON.stringify(localStorage)];
  for (const name of ['shamrock', 'shamrock-builds']) {
    const db = await new Promise((ok, no) => { const q = indexedDB.open(name, 1); q.onupgradeneeded = () => { for (const s of name === 'shamrock' ? ['pieces'] : ['builds', 'pieces']) q.result.createObjectStore(s, s === 'builds' ? { keyPath: 'id' } : {}); }; q.onsuccess = () => ok(q.result); q.onerror = no; });
    for (const s of db.objectStoreNames) seen.push(await new Promise(ok => { const q = db.transaction(s).objectStore(s).getAllKeys(); q.onsuccess = () => ok(`${name}/${s}: ${JSON.stringify(q.result)}`); }));
    db.close();
  }
  return seen.join('\n');
});
const showing = page => page.evaluate(() => [...document.body.children].filter(e => e.getClientRects().length).map(e => e.id).join());
const picture = page => page.evaluate(() => { const c = document.getElementById('screen'), d = c.getContext('2d').getImageData(0, 0, c.width, c.height).data; return new Set(new Uint32Array(d.buffer)).size; });
const started = page => page.waitForFunction(() => document.getElementById('start').hidden, null, { timeout: 60000 });

try {
  const page = await context.newPage();
  page.on('pageerror', e => check('no errors', false, e.message));
  await page.goto(root + '?build=none');
  // a first visit loads itself again once the service worker is there
  await page.waitForFunction(() => self.crossOriginIsolated && document.getElementById('start-title').textContent !== 'Tap to start' && navigator.serviceWorker.controller, null, { timeout: 20000 });
  await page.evaluate(() => localStorage.setItem('shamrock-last', '?build=mine&player=yp3'));
  const before = await keeps(page);
  for (const base of [root, server.base]) {
    const at = base === root ? 'root' : 'folder';
    server.requests.length = 0;
    const r = await page.goto(`${base}demo/${here}`);
    await page.waitForFunction(() => document.getElementById('start-title').textContent === 'Tap to start' && !document.body.classList.contains('loading'), null, { timeout: 20000 });
    check(`${at}: the demo's page`, r.status() === 200 && (await page.title()).startsWith(demos[here].title), await page.title());
    check(`${at}: the player, the demo's line and its links`, await showing(page) === 'player,demo', await showing(page));
    check(`${at}: it takes nothing before the tap`, !server.requests.some(p => p.endsWith('.xz')), server.requests);
    const link = await page.getAttribute('#demo-full', 'href');
    check(`${at}: the way to the full emulator`, link.startsWith(`${base}?build=${demos[here].build}&player=`), link);
    const fits = await page.evaluate(() => { const b = document.getElementById('demo').getBoundingClientRect(), c = document.getElementById('controls').getBoundingClientRect(); return b.bottom <= innerHeight && c.bottom <= b.top + 1; });
    check(`${at}: it fits a phone`, fits);
    check(`${at}: the line says how to leave`, (await page.innerText('#demo')).includes('To leave, hold the middle.'), await page.innerText('#demo'));
    await page.tap('#start');
    await started(page);
    await page.waitForTimeout(12000);
    check(`${at}: the plugin shows`, await picture(page) > 1);
    if (OUT) await page.screenshot({ path: path.join(OUT, `demo-${engine}-${at}.png`) });
    await page.tap('#demo-restart');
    await started(page);
    await page.waitForTimeout(1000);
    check(`${at}: Restart starts it again`, !await page.evaluate(() => document.getElementById('start').hidden === false));
  }
  await page.goto(`${root}demo/${none}`);
  await page.waitForFunction(() => document.getElementById('start-title').textContent.includes("isn't here now"), null, { timeout: 20000 });
  check('a demo that no release has says so', true);
  if (OUT) await page.screenshot({ path: path.join(OUT, `demo-${engine}-none.png`) });
  const [full] = await Promise.all([context.waitForEvent('page'), page.tap('#start')]);
  await full.waitForLoadState();
  check('and a tap leads to the full emulator', full.url() === root, full.url());
  await full.close();
  const lost = await page.goto(`${server.base}demo/nothing`);
  check('an unknown name: 404, and the way on', lost.status() === 404 && await page.locator('#full').count() === 1, lost.status());

  await page.goto(`${root}demo/${here}?embed`);
  await page.setViewportSize({ width: 340, height: 600 });
  await page.waitForFunction(() => document.getElementById('start-title').textContent === 'Tap to start' && !document.body.classList.contains('loading'), null, { timeout: 20000 });
  check('?embed: only the player', await showing(page) === 'player', await showing(page));
  await page.goto(root + '?build=none');
  const after = await keeps(page);
  check('builds, cards and settings kept here are as before', after === before, [before, after]);
} catch (e) { failed++; console.log('demo: FAIL', e.message); }
await context.close().catch(() => {});
await rm(profile, { recursive: true, force: true, maxRetries: 5 });
server.stop(); server.http.closeAllConnections();
console.log(failed ? `demo: ${failed} failed` : 'demo: all passed');
process.exit(failed ? 1 : 0);
