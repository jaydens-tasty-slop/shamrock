// Two players on one page (web/two.html) with Rockie Talkie: what one's microphone
// hears comes out of the other.
//   node test/talkie.mjs PACKAGE [screenshot folder]
// PACKAGE: of a TS28 dev build with bluetooth/bttalkie.
import { readFile } from 'node:fs/promises';
import { HZ, toneFile } from './tone.mjs';
const [PACKAGE, OUT = ''] = process.argv.slice(2);
process.argv.splice(2, 2, OUT, 'talkie');
process.env.CHROMIUM_FLAGS = `--use-fake-device-for-media-stream --use-fake-ui-for-media-stream --use-file-for-fake-audio-capture=${await toneFile()}`;
const { browser, cdp, js, sleep, until, check, size, shot, errors, finish } = await import('./browser.mjs');

const body = await readFile(PACKAGE);
browser.serve['/dev.tar.xz'] = body;
browser.serve['/builds.json'] = JSON.stringify({ builds: [{ id: 'dev', title: 'dev', date: '2026-12-29', kind: 'dev', source: 'https://example.com/',
  files: { ts28: { url: 'dev.tar.xz', size: body.length } } }] });
// What each player plays: how loud, and how often it goes up through 0
await cdp('Page.addScriptToEvaluateOnNewDocument', { source: `
  self.played = []; self.tracks = [];
  if (navigator.mediaDevices) {
    const ask = navigator.mediaDevices.getUserMedia.bind(navigator.mediaDevices);
    navigator.mediaDevices.getUserMedia = async want => { const s = await ask(want); tracks.push(...s.getTracks()); return s; };
  }
  self.Worker = class extends Worker { constructor(...a) { super(...a); this.addEventListener('message', ({ data: m }) => {
    if (!m.audio) return;
    let sum = 0, ups = 0;
    for (let i = 2; i < m.audio.length; i += 2) { sum += m.audio[i] ** 2; ups += m.audio[i - 2] < 0 && m.audio[i] >= 0; }
    played.push({ at: performance.now(), n: m.audio.length / 2, sum, ups, rate: m.rate });
  }); } };` });
const frame = n => `document.querySelectorAll('iframe')[${n}]`;
const at = (n, x, y) => js(`(()=>{const f=${frame(n)},o=f.getBoundingClientRect(),c=f.contentDocument.getElementById('screen').getBoundingClientRect();
  return {x:o.x+c.x+${x}/240*c.width,y:o.y+c.y+${y}/320*c.height}})()`);
const touch = (type, ...p) => cdp('Input.dispatchTouchEvent', { type, touchPoints: p });
const tap = async (n, x, y, ms = 60) => { await touch('touchStart', await at(n, x, y)); await sleep(ms); await touch('touchEnd'); await sleep(500); };
const live = n => js(`${frame(n)}.contentWindow.tracks.filter(t => t.readyState === 'live').length`);
const link = () => js(`document.getElementById('link').textContent`);
const heard = (n, ms) => js(`(() => { const w = ${frame(n)}.contentWindow, from = w.performance.now() - ${ms}, p = w.played.filter(p => p.at > from);
  const all = k => p.reduce((s, p) => s + p[k], 0), n = all('n');
  return { level: n ? Math.sqrt(all('sum') / n * 2) : 0, hz: n ? all('ups') / n * p[0].rate : 0 }; })()`);

try {
  await size(390, 844, 3, true);
  await cdp('Page.navigate', { url: `${browser.base}two.html?build=dev&player=ts28&open=bluetooth/bttalkie` });
  for (const n of [0, 1]) await until(`${frame(n)}.contentDocument.querySelector('.embed:not(.loading) #start-title').textContent === 'Tap to start'`, 'ready');
  for (const n of [0, 1]) await tap(n, 120, 160);
  for (const n of [0, 1]) await until(`${frame(n)}.contentDocument.getElementById('start').hidden`, 'started', 60);
  await until(`document.getElementById('link').textContent === 'Not linked'`, 'Bluetooth is on', 30);
  await sleep(9000);
  await shot('talkie-lobby');
  for (let i = 0; i < 10 && !(await link()).startsWith('Linked'); i++) { await tap(0, 120, 78); await sleep(3000); }
  check('linked', (await link()).startsWith('Linked'));
  await sleep(3000);
  await shot('talkie-room');
  check('both listen to the microphone', await live(0) === 1 && await live(1) === 1);
  const names = ['left', 'right'];
  for (const n of [0, 1]) {
    await touch('touchStart', await at(n, 120, 101));       // held: it talks
    await sleep(3000);
    const there = await heard(1 - n, 1500), here = await heard(n, 1500);
    await shot(`talkie-${names[n]}`);
    await touch('touchEnd');
    await sleep(1500);
    const after = await heard(1 - n, 500);
    console.log(`talkie: ${names[n]} talks: ${there.hz.toFixed(1)} Hz at ${there.level.toFixed(0)} from the other; then ${after.level.toFixed(0)}`);
    check(`the ${names[n]} one talks, the other says it`, Math.abs(there.hz - HZ) < 10 && there.level > 200, there);
    check('not the one that talks, and nobody after it', here.level < 20 && after.level < 20, [here, after]);
  }
  // one is switched off: only its microphone goes
  await js(`${frame(0)}.src = 'about:blank'`);
  await sleep(500);
  check('the other one still listens', await live(1) === 1);
} catch (e) { check('it went through', false, e.message); }
check('no errors', !errors.length, errors);
await finish();
