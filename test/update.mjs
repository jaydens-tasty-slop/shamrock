// A page that somebody kept before an update of the site, in WebKit at iPhone
// 12 size: `before` keeps every player's newest build and the test files in the
// folder PROFILE; run again with `after` once the site is new, it must take up
// the new page, builds and test files, and start each player without a connection.
//   node test/update.mjs ADDRESS PROFILE before|after [OUT]
import { createRequire } from 'node:module';
import path from 'node:path';

const { webkit } = createRequire(import.meta.url)(process.env.PLAYWRIGHT || 'playwright');
const [SITE, PROFILE, when, OUT] = process.argv.slice(2);
let failed = 0, context, page;
const check = (what, ok, got = '') => { if (!ok) failed++; console.log(`update: ${ok ? 'ok  ' : 'FAIL'} ${what}${ok ? '' : ' ' + JSON.stringify(got)}`); };
const text = id => page.evaluate(i => document.getElementById(i).textContent, id);
const shot = async name => OUT && page.screenshot({ path: path.join(OUT, `update-${name}.png`) });
async function visit(q, offline = false) {
  await context?.close();
  context = await webkit.launchPersistentContext(PROFILE, { viewport: { width: 390, height: 844 }, deviceScaleFactor: 3, hasTouch: true, isMobile: true,
    ...(offline ? { proxy: { server: 'http://127.0.0.1:9' } } : {}) });      // nobody answers there
  page = await context.newPage();
  page.on('pageerror', e => check('no errors', false, e.message));
  await page.goto(SITE + q);
  await page.waitForFunction(() => self.crossOriginIsolated && !document.body.classList.contains('loading'), null, { timeout: 30000 });
}
// The test files that are on the shelf, of all versions
const testFiles = () => page.evaluate(async () => (await (await import('./shelf.js')).shelf()).filter(e => !e.playerId));
const kept = () => page.evaluate(async () => (await Promise.all((await caches.keys()).map(async c => (await (await caches.open(c)).keys()).map(r => `${c} ${new URL(r.url).pathname.split('/').pop()}`)))).flat().sort());
async function keepAll() {
  // an older page has it all in one list
  const sheet = await page.locator('#open-more').count() ? 'more-sheet' : 'picker';
  await page.click(sheet === 'picker' ? '#open-picker' : '#open-more'); await page.waitForTimeout(500); await shot(`${when}-1`);
  console.log(`update: ${await text('keep-all')}; ${await text('extras-add')}`);
  if (await page.isEnabled('#keep-all')) await page.click('#keep-all');
  await page.waitForFunction(() => /: kept$|^All kept$/.test(document.getElementById('keep-all').textContent) && document.getElementById('keep-progress').hidden, null, { timeout: 400000 });
  if (await page.isVisible('#extras-add') && await page.isEnabled('#extras-add')) {
    await page.click('#extras-add');
    await page.waitForFunction(id => !document.getElementById(id).open, sheet, { timeout: 200000 });
  } else await page.keyboard.press('Escape');
  await page.waitForTimeout(1000);
}

try {
  await visit('');
  if (when === 'before') await keepAll();
  else {
    const was = await kept();
    await page.waitForTimeout(45000); await visit('');      // the new version waits for the old page to go
    await keepAll();
    const now = await kept();
    console.log(`update: gone ${JSON.stringify(was.filter(f => !now.includes(f)))}\nupdate: new ${JSON.stringify(now.filter(f => !was.includes(f)))}`);
    const list = await page.evaluate(async () => (await fetch('builds.json')).json());
    const files = await testFiles();
    check('the new test files are kept, and only those', files.length === 1 && files[0].whole && files[0].sha256 === (list.testFiles ?? list.extras).sha256, files);
    const newest = Object.keys(list.builds.reduce((a, b) => ({ ...a, ...b.files }), {}));
    for (const p of newest) {
      await visit('?player=' + p, true);
      const build = await text('build-sub');
      await page.click('#start');
      await page.waitForFunction(() => document.getElementById('start').hidden || document.getElementById('start').classList.contains('error'), null, { timeout: 60000 });
      await page.waitForTimeout(9000);
      check(`${p} runs without a connection: ${build}`, await page.evaluate(() => document.getElementById('start').hidden), await text('start-sub'));
      await shot(p);
    }
  }
  console.log(`update: ${(await kept()).join('\nupdate:   ')}`);
} catch (e) { failed++; console.log('update: FAIL', e.message); await shot('failed').catch(() => {}); }
await context?.close().catch(() => {});
console.log(failed ? `update: ${failed} failed` : `update: ${when} passed`);
process.exit(failed ? 1 : 0);
