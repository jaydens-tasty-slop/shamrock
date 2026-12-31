// New test files for a page that has kept the earlier ones, in WebKit at iPhone
// 12 size: only what is new is fetched, and until that is here the earlier ones
// stay and are used. BEFORE and AFTER: the site's web/ then and now, each as it
// is published (its version.js too). Needs playwright (see webkit.mjs):
//   node test/files.mjs BEFORE AFTER PLAYER [screenshot folder]
import { createHash } from 'node:crypto';
import { mkdtemp, readFile, rm } from 'node:fs/promises';
import { createRequire } from 'node:module';
import path from 'node:path';
import { startServer } from './server.mjs';

const { webkit } = createRequire(import.meta.url)(process.env.PLAYWRIGHT || 'playwright');
const [BEFORE, AFTER, player, OUT] = process.argv.slice(2);
const listOf = async web => JSON.parse(await readFile(path.join(web, 'builds.json'), 'utf8'));
const old = (await listOf(BEFORE)).extras, { testFiles: now, extras } = await listOf(AFTER);
const NEW = '/' + now.url, rest = now.size - now.start.size;

let failed = 0;
const check = (what, ok, got = '') => { if (!ok) failed++; console.log(`files: ${ok ? 'ok  ' : 'FAIL'} ${what}${ok ? '' : ' ' + JSON.stringify(got)}`); };
const server = await startServer(BEFORE);
const profile = await mkdtemp(path.join(import.meta.dirname, '../build/files-'));
const context = await webkit.launchPersistentContext(profile, { viewport: { width: 390, height: 844 }, deviceScaleFactor: 3, hasTouch: true, isMobile: true });
let page;
const loaded = () => page.waitForFunction(() => self.crossOriginIsolated && !document.body.classList.contains('loading'), null, { timeout: 30000 });
async function visit() {
  const last = page;
  page = await context.newPage();
  page.on('pageerror', e => check('no errors', false, e.message));
  await last?.close();
  server.sentOf = {};
  await page.goto(server.base + '?player=' + player);
  await loaded();
}
async function start(name) {
  await page.click('#start');
  await page.waitForFunction(() => document.getElementById('start').hidden || document.getElementById('start').classList.contains('error'), null, { timeout: 60000 });
  check(`${name}: the player starts`, await page.evaluate(() => document.getElementById('start').hidden));
  await page.waitForTimeout(500);
  if (OUT) await page.screenshot({ path: path.join(OUT, `files-${name}.png`) });
}
const text = id => page.evaluate(i => document.getElementById(i).textContent, id);
const newPage = () => page.evaluate(() => caches.keys()).then(async keys => keys.length && (await page.evaluate(() => fetch('shelf.js').then(r => r.text()))).includes('fromShelf'));
// What is on the shelf without a player: { sha256: whole }
const shelf = () => page.evaluate(async () => Object.fromEntries((await (await import('./shelf.js')).shelf()).filter(e => !e.playerId).map(e => [e.sha256, e.whole])));
const only = async sha256 => JSON.stringify(await shelf()) === JSON.stringify({ [sha256]: true });
// The checksums of the first files of FILE, as it is on the shelf
const sums = (file, files) => page.evaluate(async ([file, files]) => {
  const all = await (await import('./shelf.js')).fromShelf(file), out = [];
  let at = 0;
  for (const f of files) out.push([f.path, Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256', all.subarray(at, at += f.size))), b => b.toString(16).padStart(2, '0')).join('')].join(' '));
  return out;
}, [file, files]);
// Only the earlier files are here again
const again = () => page.evaluate(async file => {
  const s = await import('./shelf.js');
  for (const e of await s.shelf()) if (!e.playerId) await s.remove(e.id);
  await s.take({ build: { id: 'extras', title: '' }, playerId: null, file, address: new URL(file.url, location.href), keep: true });
}, extras);

try {
  const bytes = await readFile(path.join(BEFORE, old.url));
  let at = 0;
  const were = old.files.map(f => `${f.path} ${createHash('sha256').update(bytes.subarray(at, at += f.size)).digest('hex')}`);
  check('the list has the version before as the start', now.start.sha256 === old.sha256 && now.start.size === old.size && extras.sha256 === old.sha256, [now.start, old.sha256]);

  await visit();
  await page.click('#open-more'); await page.click('#extras-add');
  await page.waitForFunction(() => !document.getElementById('more-sheet').open, null, { timeout: 60000 });
  await start('before');
  check('the earlier files are kept', await only(old.sha256), await shelf());

  server.web = AFTER;
  await visit();
  check('the first visit has the earlier page', !await newPage());
  await start('earlier-page');
  check('it fetches no test files', !server.sentOf[NEW] && !server.sentOf['/' + extras.url], server.sentOf);
  check('and has the ones it had', await only(old.sha256), await shelf());

  for (let i = 0; i < 6 && !await newPage(); i++) { await page.waitForTimeout(5000); await visit(); }
  check('the new page is here', await newPage());

  server.sentOf = {}; server.cut[NEW] = 2e6;
  const request = server.requests.length;
  await page.click('#start');
  for (let i = 0; i < 100 && !server.requests.slice(request).includes('/sub' + NEW); i++) await page.waitForTimeout(100);
  server.down = true;
  await page.waitForFunction(() => document.getElementById('start').hidden || document.getElementById('start').classList.contains('error'), null, { timeout: 60000 });
  check('a break in the middle: the player starts with the earlier files', await page.evaluate(() => document.getElementById('start').hidden) && (await text('card-note')).includes('earlier ones'), await text('card-note'));
  if (OUT) await page.screenshot({ path: path.join(OUT, 'files-break.png') });
  const between = await shelf(), first = server.sentOf[NEW];
  check('which stay', between[old.sha256] === true && !between[now.sha256], between);

  server.down = false;
  await visit(); await start('after');
  const sent = first + server.sentOf[NEW];
  check(`then only the rest is fetched: ${sent} bytes in all, ${rest} are new`, sent >= rest && sent < rest + 2e6, [first, server.sentOf]);
  await page.waitForTimeout(1000);
  check('the new files are kept, the earlier version is gone', await only(now.sha256), await shelf());
  const are = await sums(now, now.files);
  check(`all ${were.length} earlier files are as they were, and ${are.length - were.length} are new`, JSON.stringify(are.slice(0, were.length)) === JSON.stringify(were));

  await visit(); await again(); server.sentOf = {};
  await start('at-once');
  check(`without a break: ${server.sentOf[NEW]} bytes`, server.sentOf[NEW] === rest, server.sentOf);

  await visit(); await again(); server.sentOf = {}; server.noRange = true;
  await start('no-range'); await page.waitForTimeout(1000);
  check(`a server that always sends all: ${server.sentOf[NEW]} bytes, and the files are right`, server.sentOf[NEW] === now.size && await only(now.sha256), [server.sentOf, await shelf()]);
  server.noRange = false;

  await visit(); await again(); server.sentOf = {}; server.spoiled = NEW;
  await start('spoiled'); await page.waitForTimeout(1000);
  check(`a wrong byte in the rest: then all is fetched, ${server.sentOf[NEW]} bytes`, server.sentOf[NEW] === rest + now.size && await only(now.sha256), [server.sentOf, await shelf()]);

  await visit(); await again(); server.sentOf = {}; server.packs = true;
  await start('github'); await page.waitForTimeout(1000);
  check(`GitHub Pages, for a browser that takes gzip: ${server.sentOf[NEW]} bytes`, server.sentOf[NEW] === rest && await only(now.sha256), [server.sentOf, await shelf()]);

  await visit(); await again(); server.packs = NEW;
  await start('packed'); await page.waitForTimeout(1000);
  check('a part of the packed file: then all is fetched', await only(now.sha256), [server.sentOf, await shelf()]);
  server.packs = false;

  await visit(); await again(); server.sentOf = {}; server.shifted = NEW;
  await start('shifted'); await page.waitForTimeout(1000);
  check(`a part that begins elsewhere: then all is fetched, ${server.sentOf[NEW]} bytes`, server.sentOf[NEW] >= now.size && await only(now.sha256), [server.sentOf, await shelf()]);
  server.shifted = '';

  // a download that was cut goes on with the packed file
  await visit(); await page.evaluate(async () => { const s = await import('./shelf.js'); for (const e of await s.shelf()) if (!e.playerId) await s.remove(e.id); });
  server.cut[NEW] = 5e6; server.packs = false;
  const asked = server.requests.length;
  await page.click('#start');
  for (let i = 0; i < 100 && !server.requests.slice(asked).includes('/sub' + NEW); i++) await page.waitForTimeout(100);
  server.packs = NEW;
  await page.waitForFunction(() => document.getElementById('start').hidden, null, { timeout: 60000 }); await page.waitForTimeout(1000);
  check('a download that was cut, and goes on with a part of the packed file', await only(now.sha256), await shelf());
} catch (e) { failed++; console.log('files: FAIL', e.message); }
await context.close().catch(() => {});
await rm(profile, { recursive: true, force: true, maxRetries: 5 });
server.stop(); server.http.closeAllConnections();
console.log(failed ? `files: ${failed} failed` : 'files: all passed');
process.exit(failed ? 1 : 0);
