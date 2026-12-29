// Two players on one page (web/two.html) find each other by Bluetooth and play Pong.
//   node test/two.mjs PACKAGE [screenshot folder]
// PACKAGE: of a TS28 dev build with HAVE_BT_LINK (test/players.py's package_of).
import { readFile } from 'node:fs/promises';
const [PACKAGE, OUT = ''] = process.argv.slice(2);
process.argv.splice(2, 2, OUT, 'two');
const { browser, cdp, js, sleep, until, check, size, shot, errors, finish } = await import('./browser.mjs');

const body = await readFile(PACKAGE);
browser.serve['/dev.tar.xz'] = body;
browser.serve['/builds.json'] = JSON.stringify({ builds: [{ id: 'dev', title: 'dev', date: '2026-12-29', kind: 'dev', source: 'https://example.com/',
  files: { ts28: { url: 'dev.tar.xz', size: body.length } } }] });
const frame = n => `document.querySelectorAll('iframe')[${n}]`;
// A point of a player's panel, on the page
const at = (n, x, y) => js(`(()=>{const f=${frame(n)},o=f.getBoundingClientRect(),c=f.contentDocument.getElementById('screen').getBoundingClientRect();
  return {x:o.x+c.x+${x}/240*c.width,y:o.y+c.y+${y}/320*c.height}})()`);
const touch = (type, ...p) => cdp('Input.dispatchTouchEvent', { type, touchPoints: p });
const tap = async (n, x, y) => { await touch('touchStart', await at(n, x, y)); await sleep(60); await touch('touchEnd'); await sleep(500); };
const link = () => js(`document.getElementById('link').textContent`);
const picture = n => js(`(()=>{const c=${frame(n)}.contentDocument.getElementById('screen'),d=c.getContext('2d').getImageData(0,0,c.width,c.height).data;let h=0;for(const v of d)h=h*31+v|0;return h})()`);

try {
  await size(390, 844, 3, true);
  await cdp('Page.navigate', { url: `${browser.base}two.html?build=dev&player=ts28&open=bluetooth/btpong` });
  for (const n of [0, 1]) await until(`${frame(n)}.contentDocument.querySelector('.embed:not(.loading) #start-title').textContent === 'Tap to start'`, 'ready');
  await shot('two-start');
  for (const n of [0, 1]) await tap(n, 120, 160);
  for (const n of [0, 1]) await until(`${frame(n)}.contentDocument.getElementById('start').hidden`, 'started', 60);
  // the one that calls taps the name that was found; both are in the room then
  await until(`document.getElementById('link').textContent === 'Not linked'`, 'Bluetooth is on', 30);
  await sleep(9000);
  await shot('two-lobby');
  for (let i = 0; i < 10 && !(await link()).startsWith('Linked'); i++) { await tap(0, 120, 78); await sleep(3000); }
  check('linked', (await link()).startsWith('Linked'));
  await sleep(1500);
  await shot('two-room');
  await tap(0, 120, 297);
  await sleep(4000);
  const before = [await picture(0), await picture(1)];
  for (let i = 0; i < 4; i++) {
    await touch('touchStart', await at(i % 2, 60, 290));
    for (let x = 60; x <= 180; x += 10) { await touch('touchMove', await at(i % 2, x, 290)); await sleep(16); }
    await touch('touchEnd');
    await sleep(300);
  }
  await shot('two-pong');
  check('the ball moves on both', await picture(0) !== before[0] && await picture(1) !== before[1]);
  const packets = +(await link()).match(/\d+/)[0];
  check('the players talk', packets > 40, packets);
  console.log(await link());
  // out of range: the link is lost
  await js(`(()=>{const e=document.getElementById('distance');e.value=70;e.dispatchEvent(new Event('input'))})()`);
  await until(`document.getElementById('link').textContent === 'Not linked'`, 'the link is lost', 15);
  await sleep(1500);
  await shot('two-lost');
  await js(`(()=>{const e=document.getElementById('distance');e.value=1;e.dispatchEvent(new Event('input'))})()`);
  await until(`document.getElementById('link').textContent.startsWith('Linked')`, 'linked again', 30);
  await sleep(1000);
  await shot('two-again');
} catch (e) { check('it went through', false, e.message); }
check('no errors', !errors.length, errors);
await finish();
