// The page in WebKit, Safari's engine, at iPhone 12 size: keep a build, cut the
// connection, start it. Needs playwright with its WebKit:
//   PLAYWRIGHT=/path/node_modules/playwright test/webkit.mjs PLAYER PACKAGE... [screenshot folder]
import { createHash } from 'node:crypto';
import { mkdtemp, readFile, rm } from 'node:fs/promises';
import { createRequire } from 'node:module';
import path from 'node:path';
import { startServer, version } from './server.mjs';

const { webkit } = createRequire(import.meta.url)(process.env.PLAYWRIGHT || 'playwright');
const args = process.argv.slice(2), OUT = args.length % 2 ? args.pop() : '';
const server = await startServer(), files = {};
for (let i = 0; i < args.length; i += 2) {
  const body = await readFile(args[i + 1]), url = path.basename(args[i + 1]);
  server.serve['/' + url] = body;
  files[args[i]] = { url, size: body.length, sha256: createHash('sha256').update(body).digest('hex') };
}
// the test music, if tools/builds.py extras put it in web/
const listed = await readFile(new URL('../web/builds.json', import.meta.url), 'utf8').then(JSON.parse, () => ({}));
server.serve['/builds.json'] = JSON.stringify({ extras: listed.extras, builds: [{ id: 'real', title: 'Rockbox', date: '2026-12-23', kind: 'release', source: 'https://example.com/', files },
  { id: 'other', title: 'Rockbox, not kept', date: '2026-12-01', kind: 'dev', source: 'https://example.com/', files: { [Object.keys(files)[0]]: { url: 'other.tar', size: 1000, sha256: '0'.repeat(64) } } }] });
server.serve['/version.js'] = version();

let failed = 0;
const check = (what, ok, got = '') => { if (!ok) failed++; console.log(`webkit: ${ok ? 'ok  ' : 'FAIL'} ${what}${ok ? '' : ' ' + JSON.stringify(got)}`); };
const profile = await mkdtemp(path.join(import.meta.dirname, '../build/webkit-'));
const options = { viewport: { width: 390, height: 844 }, deviceScaleFactor: 3, hasTouch: true, isMobile: true };
let context, page;
const open = async q => {
  context = await webkit.launchPersistentContext(profile, options);
  page = await context.newPage();
  page.on('pageerror', e => check('no errors', false, e.message));
  await page.goto(server.base + q);
  await page.waitForFunction(() => self.crossOriginIsolated && !document.body.classList.contains('loading'), null, { timeout: 20000 });
};
const shot = name => OUT && page.screenshot({ path: path.join(OUT, `webkit-${name}.png`) });
const text = id => page.evaluate(i => document.getElementById(i).textContent, id);
// One of these: how much memory the browser's processes use, in MB
const memory = async () => {
  const { execFileSync } = await import('node:child_process');
  return execFileSync('ps', ['-eo', 'rss=,comm=']).toString().split('\n').filter(l => l.includes('WebKitWebProces') || l.includes('WPEWebProcess'))
    .reduce((m, l) => Math.max(m, parseInt(l) / 1000), 0);
};

const players = Object.keys(files);
try {
  await open('?player=' + players[0]);
  await page.click('#open-picker'); await page.waitForTimeout(500); await shot('keeping');
  if (players.length > 1) { await page.click('#close-picker'); await page.click('#open-more'); await page.waitForTimeout(500); }
  const cut = '/' + files[players[0]].url;
  server.cut[cut] = 5e6;
  await page.click(players.length > 1 ? '#keep-all' : '#list-release .keep');
  let most = await memory(), first = most;
  const watch = setInterval(async () => { most = Math.max(most, await memory()); }, 300);
  await page.waitForFunction(n => document.querySelectorAll('#kept .play').length === n && document.getElementById('keep-progress').hidden, players.length, { timeout: 120000 });
  clearInterval(watch);
  check('a file is asked for by its checksum: no cache has an older one', players.every(p => files[p].sha256.startsWith(server.asked['/sub/' + files[p].url] || '?')), server.asked);
  check(`${players.length} kept, after a break at 5 MB (resumed at ${server.ranges})`, server.ranges.length === 1 && server.ranges[0] >= 4e6, server.ranges);
  console.log(`webkit: ${first.toFixed(0)} MB before, at most ${most.toFixed(0)} MB while keeping; ${await text('keep-room')}`);
  await page.waitForTimeout(300); await shot('kept');
  if (players.length === 1) { check('the row says so', (await page.textContent('#list-release .keep')).includes('Kept')); await page.click('#close-picker'); await page.click('#open-more'); }
  if (listed.extras) {
    await page.click('#extras-add');
    await page.waitForFunction(() => !document.getElementById('more-sheet').open, null, { timeout: 60000 });
    await page.click('#open-more');
    const t = Date.now(); await page.waitForFunction(() => document.getElementById('extras-what').textContent.startsWith('On every'), null, { timeout: 15000 }).catch(() => {}); console.log(`webkit: the picker was right after ${Date.now() - t} ms`);
    check('the test music is on the cards', (await text('extras-what')).startsWith('On every') && await page.evaluate(async u => (await fetch(u)).ok, await page.getAttribute('#extras-credits', 'href')), await text('extras-what'));
    await page.evaluate(() => document.getElementById('extras').scrollIntoView()); await shot('extras');
  }
  await context.close();

  server.down = true;
  await open(`?build=other&player=${players[0]}`);
  await context.setOffline(true);
  const began = Date.now(); await page.click('#start');
  await page.waitForFunction(() => document.getElementById('start').hidden || document.getElementById('start').classList.contains('error'), null, { timeout: 30000 });
  console.log(`webkit: it started ${Date.now() - began} ms after the tap`);
  await page.waitForTimeout(500); await shot('kept-instead');
  check('a build that is not here: the kept one starts, and the page says so', await page.evaluate(() => document.getElementById('start').hidden) && (await text('build-sub')) === 'Release · 23 Dec' && (await text('card-note')).includes('the build you kept'), [await text('build-sub'), await text('start-sub'), await text('card-note')]);
  await context.close();
  for (const p of players) {
    await open('?player=' + p);
    await page.click('#start');
    await page.waitForFunction(() => document.getElementById('start').hidden || document.getElementById('start').classList.contains('error'), null, { timeout: 60000 });
    await page.waitForTimeout(9000);
    const colors = await page.evaluate(() => { const c = document.getElementById('screen'); return new Set(new Uint32Array(c.getContext('2d').getImageData(0, 0, c.width, c.height).data.buffer)).size; });
    check(`${p} boots without a connection: ${await text('speed')}`, await page.evaluate(() => document.getElementById('start').hidden) && colors > 1, [colors, await text('start-sub')]);
    await shot('offline-' + p);
    if (listed.extras && !await page.isHidden('.pad')) {        // Home, then Files
      const at = await page.locator('.pad').boundingBox(), tap = async (x, y) => { await page.touchscreen.tap(at.x + at.width * x, at.y + at.height * y); await page.waitForTimeout(1500); };
      await tap(.2, .2);        // between Up and Left
      await tap(.5, .5); await shot('files-' + p);
    }
    await context.close();
  }
} catch (e) { failed++; console.log('webkit: FAIL', e.message); await shot('failed')?.catch?.(() => {}); }
await context?.close().catch(() => {});
await rm(profile, { recursive: true, force: true, maxRetries: 5 });
server.stop(); server.http.closeAllConnections();
console.log(failed ? `webkit: ${failed} failed` : 'webkit: all passed');
process.exit(failed ? 1 : 0);
