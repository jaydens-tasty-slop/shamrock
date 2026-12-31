// The microphone in the page: the browser's own plays a tone, and Rockbox records it.
//   node test/microphone.mjs YP3-PACKAGE [screenshot folder]
// With PLAYWRIGHT set (test/webkit.mjs), WebKit too: it has no microphone here, and says so.
import { readFile, writeFile } from 'node:fs/promises';
import { createRequire } from 'node:module';
import path from 'node:path';
import { HZ, LEVEL, toneFile } from './tone.mjs';
const [PACKAGE, OUT = ''] = process.argv.slice(2);
process.argv.splice(2, 2, OUT, 'microphone');

process.env.CHROMIUM_FLAGS = `--use-fake-device-for-media-stream --use-file-for-fake-audio-capture=${await toneFile()}`;
const { browser, cdp, js, sleep, until, check, size, shot, go, tap, boot, errors, finish } = await import('./browser.mjs');

const body = await readFile(PACKAGE);
browser.serve['/dev.tar.xz'] = body;
browser.serve['/builds.json'] = JSON.stringify({ builds: [{ id: 'dev', title: 'dev', date: '2026-12-29', kind: 'dev', source: 'https://example.com/',
  files: { yp3: { url: 'dev.tar.xz', size: body.length } } }] });
// What the page asks the browser for, what becomes of it, and what is on the card. The
// player starts in its recording screen, which listens at once.
const SETTINGS = ['start in screen: recording', 'rec source: mic', 'rec format: wave', 'backlight timeout: on', 'backlight timeout plugged: on'];
await cdp('Page.addScriptToEvaluateOnNewDocument', { source: `
  self.asked = []; self.strict = false;
  const query = navigator.permissions.query.bind(navigator.permissions);
  navigator.permissions.query = p => strict ? Promise.resolve({ state: 'prompt' }) : query(p); self.tracks = []; self.card = new Map();
  const ask = navigator.mediaDevices.getUserMedia.bind(navigator.mediaDevices);
  navigator.mediaDevices.getUserMedia = async want => { asked.push(want); if (self.strict) throw new DOMException('as on an iPhone, without a tap', 'NotAllowedError'); const s = await ask(want); tracks.push(...s.getTracks()); return s; };
  self.Worker = class extends Worker { constructor(...a) { super(...a); this.addEventListener('message', ({ data: m }) => { for (const c of m.changes ?? []) card.set(c.index, c.bytes); }); }
    postMessage(m, ...a) { if (m.type === 'start') m.settings = ${JSON.stringify(SETTINGS)}; super.postMessage(m, ...a); } };` });
const live = () => js(`tracks.filter(t => t.readyState === 'live').length`);
const line = () => js(`document.getElementById('mic').hidden ? '' : document.getElementById('mic-text').textContent`);
const key = async (name, ms = 90) => {
  for (const type of ['keyDown', 'keyUp']) { await cdp('Input.dispatchKeyEvent', { type, code: name, key: name }); await sleep(ms); }
  await sleep(300);
};
const permit = setting => cdp('Browser.setPermission', { permission: { name: 'microphone' }, setting, origin: new URL(browser.base).origin });
// The newest recording, in base64: a new card's files are in one piece
const recording = () => js(`(async () => {
  const CHUNK = 65536, all = [...card.keys()].sort((a, b) => a - b);
  for (const i of all.reverse()) for (let at = 0; at < CHUNK; at += 512) {
    const b = card.get(i), w = String.fromCharCode(...b.subarray(at, at + 12));
    if (!w.startsWith('RIFF') || !w.endsWith('WAVE')) continue;
    const size = new DataView(b.buffer, b.byteOffset + at).getUint32(4, true) + 8, out = new Uint8Array(size);
    for (let n = 0, k = i, from = at; n < size; k++, from = 0) { const c = card.get(k)?.subarray(from) ?? new Uint8Array(CHUNK - from); out.set(c.subarray(0, size - n), n); n += c.length; }
    const url = await new Promise(r => { const f = new FileReader(); f.onload = () => r(f.result); f.readAsDataURL(new Blob([out])); });
    return url.slice(url.indexOf(',') + 1);
  }
  return '';
})()`);

try {
  await size(1000, 800, 1, false);
  await go('?build=dev&player=yp3');
  await boot(7000);
  check('nothing is asked for at the start', await js('asked.length') === 0);

  await key('Escape');
  await until('asked.length === 1', 'asked');
  // on a busy PC the refusal takes longer than the page waits with "wants to record"
  await until(`!document.getElementById('mic').hidden && !document.getElementById('mic-text').textContent.includes('wants to record')`, 'refused');
  check('refused by a person: a line, and no button', (await line()).startsWith('No microphone') && await js(`document.getElementById('mic-allow').hidden`), await line());
  await shot('mic-refused');
  const pause = () => js(`document.getElementById('pause').click()`);
  await pause();
  check('paused: the line goes', await line() === '');

  // Safari refuses at once, and asks nobody, until there is a tap
  await js('strict = true');
  await pause();
  await until(`!document.getElementById('mic-allow').hidden`, 'the strip');
  check('refused without a tap: the strip', (await line()).startsWith('This app wants the microphone. The sound stays on this device'), await line());
  await shot('mic-allow');
  check('the sound as it is', await js(`(({ echoCancellation: e, noiseSuppression: n, autoGainControl: g }) => !e && !n && !g)(asked[0].audio)`));
  await permit('granted');
  await js(`strict = false; document.getElementById('mic-allow').click()`);
  await until(`tracks.some(t => t.readyState === 'live')`, 'the microphone');
  await sleep(1500);
  check('it listens, and the strip has gone', await live() === 1 && await line() === '', await line());
  await shot('mic-on');

  // Ten seconds recorded
  await key('Enter');
  await sleep(10000);
  await shot('mic-recording');
  await key('ArrowLeft', 1200);
  await sleep(1500);
  await pause();
  await until('card.size > 0', 'the card');
  await sleep(1000);
  check('paused: the microphone is off', await live() === 0);
  const got = Buffer.from(await recording(), 'base64');
  if (OUT) await writeFile(path.join(OUT, 'page.wav'), got);
  const x = new Int16Array(got.length / 2 - 22);
  for (let i = 0; i < x.length; i++) x[i] = got.readInt16LE(44 + i * 2);
  const rate = got.length > 44 ? got.readUInt32LE(24) : 1, n = x.length / 2, seconds = n / rate;
  // the tone's level in each 10 ms, and how often it goes up through 0
  const part = rate / 100, levels = [];
  let ups = 0, first = 0, last = 0;
  for (let at = 0; at + part <= n; at += part) {
    let sum = 0;
    for (let i = at; i < at + part; i++) sum += x[i * 2] ** 2;
    levels.push(Math.sqrt(2 * sum / part) / LEVEL);
  }
  for (let i = 1; i < n; i++) if (x[i * 2 - 2] < 0 && x[i * 2] >= 0) { last = i; first ||= i; ups++; }
  const hz = (ups - 1) * rate / (last - first), low = Math.min(...levels), high = Math.max(...levels);
  console.log(`microphone: ${seconds.toFixed(2)} s, ${hz.toFixed(2)} Hz, each 10 ms at ${low.toFixed(3)} to ${high.toFixed(3)} of the level`);
  check('recorded whole: no gap, its pitch, its level', seconds > 9.5 && Math.abs(hz - HZ) < 5 && low > .9 && high < 1.1, [seconds, hz, low, high]);

  // On again, then out of the screen: the browser's sign goes out
  await tap('#start');
  await until(`tracks.some(t => t.readyState === 'live')`, 'on again');
  await key('ArrowLeft', 1200);
  await until(`!tracks.some(t => t.readyState === 'live')`, 'off after the screen', 8);
  check('off once the player no longer listens', await live() === 0);
  await shot('mic-off');

  // On an iPhone, as far as another browser can say: the kind of sound allows a
  // microphone before it is asked for, and is back for music after it
  await size(390, 844, 3, true);
  await cdp('Page.addScriptToEvaluateOnNewDocument', { source: `
    self.kinds = []; Object.defineProperty(navigator, 'audioSession', { value: { set type(t) { kinds.push(t); } } });` });
  await go('?build=dev&player=yp3');
  await boot(7000);
  await key('Escape');
  await until(`tracks.some(t => t.readyState === 'live')`, 'the microphone');
  await sleep(1000);
  await key('ArrowLeft', 1200);
  await until(`!tracks.some(t => t.readyState === 'live')`, 'off', 8);
  const kinds = await js('kinds.join()');
  check("the iPhone's kinds of sound", kinds === 'playback,auto,play-and-record,playback', kinds);
  check('and its echo cancellation, which keeps the loudspeaker', await js('asked[0].audio.echoCancellation'));
  check('the sound goes on', await js(`document.getElementById('start').hidden`));
} catch (e) { check('it went through', false, e.message); }
check('no errors', !errors.length, errors);
if (process.env.PLAYWRIGHT) {
  const { webkit } = createRequire(import.meta.url)(process.env.PLAYWRIGHT);
  const other = await webkit.launch();
  try {
    const page = await other.newPage({ viewport: { width: 390, height: 844 }, hasTouch: true, isMobile: true });
    await page.addInitScript(settings => {
      self.Worker = class extends Worker { postMessage(m, ...a) { if (m.type === 'start') m.settings = settings; super.postMessage(m, ...a); } };
    }, SETTINGS);
    await page.goto(browser.base + '?build=dev&player=yp3');
    await page.waitForFunction(() => document.getElementById('start-title').textContent === 'Tap to start');
    await page.click('#start');
    await page.waitForFunction(() => document.getElementById('start').hidden, null, { timeout: 60000 });
    await page.waitForTimeout(11000);
    await page.keyboard.press('Escape', { delay: 100 });
    await page.waitForFunction(() => !document.getElementById('mic').hidden, null, { timeout: 10000 });
    await page.waitForTimeout(1000);
    const said = await page.textContent('#mic-text');
    if (OUT) await page.screenshot({ path: path.join(OUT, 'mic-webkit.png') });
    console.log(`microphone: WebKit: "${said}"`);
    check('WebKit says it', /microphone/i.test(said), said);
    const clock = () => page.evaluate(() => { const c = document.getElementById('screen'); return c.getContext('2d').getImageData(0, 0, c.width, c.height).data.reduce((h, v) => h * 31 + v | 0, 0); });
    const before = await clock();
    await page.keyboard.press('Enter', { delay: 100 });
    await page.waitForTimeout(3000);
    check('and the player goes on, recording silence', await clock() !== before);
  } catch (e) { check('WebKit went through', false, e.message); }
  await other.close();
}
await finish();
