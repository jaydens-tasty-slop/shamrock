// Two fingers, one between two keys, and long presses on the ring, with a real
// build of the YP3 in the page:
// node test/chords.mjs PACKAGE.tar.xz [screenshot folder]
import { spawnSync } from 'node:child_process';
import { readFile } from 'node:fs/promises';

const [file, OUT = '', PART] = process.argv.slice(2);
// Each in a browser of its own: headless Chromium has no touches left on a page that
// is loaded after one with two fingers.
if (!PART) process.exit(['home', 'plugin'].map(p => spawnSync(process.execPath, [import.meta.filename, file, OUT, p], { stdio: 'inherit' }).status).some(Boolean) ? 1 : 0);
process.argv.splice(2, 1);                         // browser.mjs reads the folder and the part there
const { browser, errors, js, sleep, check, size, shot, go, at, touch, picture, still, boot, finish } = await import('./browser.mjs');
const PACKAGE = await readFile(file);
browser.serve['/builds.json'] = JSON.stringify({ builds: [{ id: 'real', title: 'Rockbox', date: '2026-12-22', kind: 'release',
  source: 'https://example.com/', files: { yp3: { url: 'real.tar.xz', size: PACKAGE.length } } }] });
browser.serve['/real.tar.xz'] = PACKAGE;

try {
  await size(390, 844, 3, true); await go('?player=yp3');
  const p = { up: await at('.pad', .5, .1), down: await at('.pad', .5, .9), left: await at('.pad', .1, .5), right: await at('.pad', .9, .5), select: await at('.pad'), between: await at('.pad', .5 - .43 * Math.SQRT1_2, .5 - .43 * Math.SQRT1_2) };
  const along = f => ({ x: p.select.x - (p.right.x - p.select.x) * Math.sin(f * Math.PI / 2), y: p.select.y + (p.down.y - p.select.y) * Math.cos(f * Math.PI / 2) });
  const press = async (name, ms = 120) => { await touch('touchStart', p[name]); await sleep(ms); await touch('touchEnd'); await sleep(300); return still(); };
  const upAndLeft = async (later, slide) => {
    await touch('touchStart', p.up); await sleep(later);
    if (slide) { await touch('touchStart', p.up, p.down); for (let i = 1; i <= 6; i++) { await sleep(12); await touch('touchMove', p.up, along(i / 6)); } } else await touch('touchStart', p.up, p.left);
    await sleep(200); await touch('touchEnd');
  };
  const ways = { 'both at once': async () => { await touch('touchStart', p.up, p.left); await sleep(150); await touch('touchEnd'); },
    'the second 60 ms later': () => upAndLeft(60), '200 ms later': () => upAndLeft(200), '600 ms later': () => upAndLeft(600),
    'the second sliding along the rim from Down': () => upAndLeft(100, true),
    'Left first, then Up': async () => { await touch('touchStart', p.left); await sleep(100); await touch('touchStart', p.left, p.up); await sleep(200); await touch('touchEnd'); },
    'one lifted before the other': async () => { await touch('touchStart', p.up, p.left); await sleep(150); await touch('touchEnd', p.up); await sleep(150); await touch('touchEnd'); },
    'one thumb between them': () => press('between') };

  if (PART === 'home') {
  await boot(); await shot('chords-welcome');
  const welcome = await picture(); await ways['both at once'](); const home = await still();
  check('Up + Left leaves the welcome screen', home !== welcome);
  for (const [name, way] of Object.entries(ways)) {
    let good = 0;
    for (let i = 0; i < 5; i++) {
      const inside = await press('select');
      await way(); await sleep(300);
      if (inside !== home && await still() === home) good++; else { await shot('chords-failed'); await ways['both at once'](); await still(); }
    }
    check(`Home from Files, ${name}: ${good} of 5`, good === 5);
  }
  // A thumb that rolls inwards from Down stays on Down: no long press of the center
  const menu = await press('down'); await press('up');
  await touch('touchStart', p.down); for (let i = 1; i <= 6; i++) { await sleep(12); await touch('touchMove', { x: p.down.x, y: p.down.y + (p.select.y - p.down.y) * i / 6 }); }
  const held = () => js(`[...document.querySelectorAll('.pad [data-key].down')].map(e => e.dataset.key).join()`);
  const rolled = await held(); await touch('touchEnd');
  check('a thumb rolling from Down to the center still holds Down', rolled === 'down' && menu !== home, rolled);
  await touch('touchStart', p.select); await sleep(100); const middle = await held(); await touch('touchMove', p.right); const out = await held(); await touch('touchEnd');
  check('one that began at the center presses it, and Right further out', middle === 'select' && out === 'right', [middle, out]);
  await sleep(300); for (let i = 0; i < 6 && await still() !== home; i++) { await ways['both at once'](); await sleep(300); }
  const files = await press('select'), context = await press('select', 900); await shot('chords-long');
  check('a long press of the center opens the context menu', files !== home && context !== files);

  }
  if (PART === 'plugin') {
  // Rock88 says how to leave it, then has its menu, its film, and by Center + Up its menu again
  await go('?player=yp3&open=demos/rock88'); await boot(14000);
  const menu88 = await press('down'); await press('select'); await sleep(1500);
  const film = await picture(); await shot('chords-film'); await sleep(1500);
  const later = await picture(); check('a film runs', film !== menu88 && later !== film, [film === menu88, film === later]);
  await touch('touchStart', p.select); await sleep(80); await touch('touchStart', p.select, p.up); await sleep(1500); await touch('touchEnd');
  const back = await still(); await shot('chords-plugin');
  check("Center + Up, held, brings a plugin's menu", back === menu88);
  }
  check('no errors in the console', !errors.length, errors);
} catch (e) { browser.failed++; console.log('FAIL', e, errors); }
await finish();
