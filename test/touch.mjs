// A build for a touch player in the page, used by touch:
// node test/touch.mjs PLAYER PACKAGE.tar.xz [screenshot folder]
import { readFile } from 'node:fs/promises';
import { PLAYERS } from '../web/players.js';

const [player, file] = process.argv.splice(2, 2);          // browser.mjs reads the folder there
process.argv[3] = 'touch';
const { browser, errors, js, sleep, check, size, shot, go, at, touch, tap, picture, still, boot, finish } = await import('./browser.mjs');
browser.bar = 26;
const PACKAGE = await readFile(file);
browser.serve['/builds.json'] = JSON.stringify({ builds: [{ id: 'dev', title: 'Rockbox', date: '2026-12-22', kind: 'dev',
  branch: 'master', commit: '0123456789abcdef', source: 'https://example.com/', files: { [player]: { url: 'dev.tar.xz', size: PACKAGE.length } } }] });
browser.serve['/dev.tar.xz'] = PACKAGE;

// The middle of the title, of Settings in the main menu, and of a row in its list, and
// where a drag starts. The D30's title has no arrow: its Power key goes back, to
// the main menu with Settings in ROW.
// The vanilla flavour has Rockbox's own theme, whose rows are as high as its font asks.
const [TITLE, SETTINGS, AGAIN, ROW, LOW] = { d30: [20, 245, 122, 122, 240], 'ts28-vanilla': [38, 251, 198, 92, 270],
  'yp3-t28m-vanilla': [30, 219, 219, 78, 270] }[player] ?? [34, 212, 212, 98, 270], ARROW = player !== 'd30';
// Panel coordinates to the page's
const on = (x, y) => at('#screen', (x + .5) / PLAYERS[player].screen.width, (y + .5) / PLAYERS[player].screen.height);
// The picture once it has changed from what it was and is still again.
async function answer(before) {
  for (let i = 0; i < 40 && await picture() === before; i++) await sleep(100);
  return still();
}
async function tapAt(x, y) { const before = await picture(); await touch('touchStart', await on(x, y)); await sleep(90); await touch('touchEnd'); return answer(before); }
// Swipes from the edges are in test/gestures.py: they need a lift without a rest,
// which a browser on a busy PC can't promise.
async function stroke(x, y, x2, y2, hold = 0) {
  const before = await picture(), from = await on(x, y), to = await on(x2, y2), ms = 120;
  await touch('touchStart', from);
  await sleep(40);                  // a finger lands before it moves; the T28M looks every 20 ms
  const began = Date.now();
  const sent = [];                  // not waited for: that would leave gaps in the stroke
  for (let part = 0; part < 1;) {
    await sleep(8);
    part = Math.min(1, (Date.now() - began) / ms);
    sent.push(touch('touchMove', { x: from.x + (to.x - from.x) * part, y: from.y + (to.y - from.y) * part }));
  }
  if (hold) await sleep(hold);
  await Promise.all([...sent, touch('touchEnd')]);
  return answer(before);
}
const power = async before => { await tap('#controls .key'); return answer(before); };

try {
  await size(390, 844, 3, true);
  await go('?player=' + player);
  const from = await js(`document.querySelector('#list-dev [aria-current]').textContent`);
  check('the list says what it was built from: ' + from, from.includes('master 0123456789'));
  await boot(8000); await shot('touch-1-welcome');
  await tapAt(90, TITLE);              // closes a new card's welcome screen; on the menu's title, nothing
  await shot('touch-2-home');
  const home = await picture();
  const inside = await tapAt(120, SETTINGS); await shot('touch-3-settings');
  check('a tap opens a row', inside !== home);
  check('the screen is lit', await js(`+getComputedStyle(document.getElementById('screen')).opacity > .5`));
  const back = await (ARROW ? tapAt(18, TITLE) : power(inside)); await shot('touch-4-back');
  // the menu again, with the row that was opened marked
  check(ARROW ? 'a tap on the title goes back' : 'Power goes back', back !== inside && await tapAt(120, AGAIN) === inside);
  const deeper = await tapAt(120, ROW); await shot('touch-5-deeper');
  await stroke(120, LOW, 120, LOW - 120, 300); await shot('touch-6-drag');
  check('a drag scrolls the list', await picture() !== deeper);
  await tap('.controls .key, #controls button'); await sleep(1500); await shot('touch-7-power');
  check('no errors in the console', !errors.length, errors);
} catch (e) { browser.failed++; console.log('touch: FAIL', e, errors); await shot('touch-failed'); }
await finish();
