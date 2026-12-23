// A YP3-T28M build in the page, used by touch:
// node test/touch.mjs PACKAGE.tar.xz [screenshot folder]
import { readFile } from 'node:fs/promises';

const file = process.argv[2];
process.argv.splice(2, 1);          // browser.mjs reads the folder there
process.argv[3] = 'touch';
const { browser, errors, js, sleep, check, size, shot, go, at, touch, tap, picture, still, boot, finish } = await import('./browser.mjs');
browser.bar = 26;
const PACKAGE = await readFile(file);
browser.serve['/builds.json'] = JSON.stringify({ builds: [{ id: 'dev', title: 'Rockbox', date: '2026-12-22', kind: 'dev',
  branch: 'master', commit: '0123456789abcdef', source: 'https://example.com/', files: { 'yp3-t28m': { url: 'dev.tar.xz', size: PACKAGE.length } } }] });
browser.serve['/dev.tar.xz'] = PACKAGE;

// Panel coordinates (240x320) to the page's
const on = (x, y) => at('#screen', (x + .5) / 240, (y + .5) / 320);
// The picture once it has changed from what it was and is still again.
async function answer(before) {
  for (let i = 0; i < 40 && await picture() === before; i++) await sleep(100);
  return still();
}
async function tapAt(x, y) { const before = await picture(); await touch('touchStart', await on(x, y)); await sleep(90); await touch('touchEnd'); return answer(before); }
// Quick, as a finger is: from the bottom edge only a fast stroke is Home.
async function stroke(x, y, x2, y2, hold = 0) {
  const before = await picture(), from = await on(x, y), to = await on(x2, y2), began = Date.now(), ms = 150;
  await touch('touchStart', from);
  for (let part = 0; part < 1;) {
    await sleep(8);
    part = Math.min(1, (Date.now() - began) / ms);
    await touch('touchMove', { x: from.x + (to.x - from.x) * part, y: from.y + (to.y - from.y) * part });
  }
  await sleep(hold);
  await touch('touchEnd');
  return answer(before);
}

try {
  await size(390, 844, 3, true);
  await go('?player=yp3-t28m');
  const note = await js(`document.getElementById('dev-note').textContent`);
  check('it says what it was built from: ' + note, note.includes('master 0123456789') && note.includes("emulator only, don't flash"));
  await boot(12000); await shot('touch-1-welcome');
  await tapAt(90, 36);              // closes a new card's welcome screen; on the menu's title, nothing
  await shot('touch-2-home');
  const home = await picture();
  const inside = await tapAt(120, 212); await shot('touch-3-settings');
  check('a tap opens a row', inside !== home);
  const back = await stroke(3, 160, 170, 160); await shot('touch-4-back');
  // the menu again, with the row that was opened marked
  check('a swipe in from the left edge goes back', back !== inside && await tapAt(120, 212) === inside);
  const deeper = await tapAt(120, 98); await shot('touch-5-deeper');
  await stroke(120, 270, 120, 150, 300); await shot('touch-6-drag');
  check('a drag scrolls the list', await picture() !== deeper);
  check('a swipe up from the bottom edge goes home', await stroke(120, 317, 120, 120) === back);
  await shot('touch-7-home');
  await tap('.controls .key, #controls button'); await sleep(1500); await shot('touch-8-power');
  check('no errors in the console', !errors.length, errors);
} catch (e) { browser.failed++; console.log('touch: FAIL', e, errors); await shot('touch-failed'); }
await finish();
