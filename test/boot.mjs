// Boots a build in the page with the real emulator, in headless Chromium at
// iPhone 12 size: node test/boot.mjs PLAYER [screenshot folder]. Needs
// web/emu/shamrock.wasm (make wasm) and web/builds.json (tools/builds.py).
import { spawn } from 'node:child_process';
import { createServer } from 'node:http';
import { readFile, writeFile, mkdtemp, rm } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';

const [PLAYER = 'yp3', OUT = ''] = process.argv.slice(2);
const WEB = path.resolve(import.meta.dirname, '../web');
const TYPES = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css',
                '.json': 'application/json', '.svg': 'image/svg+xml', '.wasm': 'application/wasm' };
const server = createServer(async (q, r) => {
  try {
    const f = path.join(WEB, decodeURIComponent(new URL(q.url, 'http://x').pathname).replace(/\/$/, '/index.html'));
    const body = await readFile(f);
    r.writeHead(200, { 'Content-Type': TYPES[path.extname(f)] || 'application/octet-stream' }).end(body);
  } catch { r.writeHead(404).end(); }
}).listen(0, '127.0.0.1');
await new Promise(r => server.on('listening', r));
const profile = await mkdtemp(path.join(tmpdir(), 'shamrock-'));
const chrome = spawn('chromium', ['--headless=new', '--disable-gpu', '--hide-scrollbars',
  '--autoplay-policy=no-user-gesture-required', '--mute-audio', '--remote-debugging-port=0',
  `--user-data-dir=${profile}`, 'about:blank']);
const url = await new Promise(r => { let s = ''; chrome.stderr.on('data', d => { s += d; const m = s.match(/ws:\/\/\S+/); if (m) r(m[0]); }); });
const ws = new WebSocket(url);
await new Promise(r => ws.onopen = r);
let id = 0, session;
const waiting = new Map(), errors = [];
ws.onmessage = ({ data }) => {
  const m = JSON.parse(data);
  if (m.id) { const [ok, no] = waiting.get(m.id); m.error ? no(new Error(m.error.message)) : ok(m.result); }
  if (m.method === 'Runtime.exceptionThrown') errors.push(m.params.exceptionDetails.exception?.description);
};
const cdp = (method, params = {}) => new Promise((ok, no) => {
  waiting.set(++id, [ok, no]);
  ws.send(JSON.stringify({ id, method, params, sessionId: session }));
});
const { targetId } = await cdp('Target.createTarget', { url: 'about:blank' });
session = (await cdp('Target.attachToTarget', { targetId, flatten: true })).sessionId;
await cdp('Page.enable'); await cdp('Runtime.enable');
await cdp('Emulation.setDeviceMetricsOverride', { width: 390, height: 844, deviceScaleFactor: 3, mobile: true });
const js = async expression => {
  const r = await cdp('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
  if (r.exceptionDetails) throw new Error(r.exceptionDetails.exception.description);
  return r.result.value;
};
const sleep = ms => new Promise(r => setTimeout(r, ms));
const shot = async name => { if (OUT) await writeFile(path.join(OUT, name + '.png'), Buffer.from((await cdp('Page.captureScreenshot')).data, 'base64')); };
const text = sel => js(`document.querySelector('${sel}').textContent`);
const key = (type, code) => cdp('Input.dispatchKeyEvent', { type, code, key: code });
let failed = 0;
const check = (what, ok, got = '') => { if (!ok) failed++; console.log(`${ok ? 'ok  ' : 'FAIL'} ${what} ${got}`); };
// how much of the picture differs from its first pixel
const drawn = () => js(`(() => { const c = document.getElementById('screen'), o = new OffscreenCanvas(c.width, c.height), g = o.getContext('2d');
  g.drawImage(c, 0, 0); const d = new Uint32Array(g.getImageData(0, 0, c.width, c.height).data.buffer);
  let n = 0; for (const p of d) n += p !== d[0]; return n / d.length; })()`);

try {
  await cdp('Page.navigate', { url: `http://127.0.0.1:${server.address().port}/?player=${PLAYER}` });
  for (let i = 0; i < 100 && !await js(`crossOriginIsolated && document.getElementById('build-sub')?.textContent.length > 0`).catch(() => 0); i++) await sleep(100);
  await sleep(500);
  const began = Date.now();
  await js(`document.getElementById('start').click()`);
  for (let i = 0; i < 300 && !await js(`document.getElementById('start').hidden`); i++) await sleep(100);
  check('the build loads', await js(`document.getElementById('start').hidden`), `${(Date.now() - began) / 1000} s, ${await text('#start-title')}`);
  await sleep(5000);
  await shot(PLAYER + '-boot');
  check('something is on the panel', await drawn() > .02, await drawn());
  if (PLAYER === 'yp3') {
    await key('keyDown', 'ArrowUp'); await key('keyDown', 'ArrowLeft'); await sleep(300);
    await key('keyUp', 'ArrowUp'); await key('keyUp', 'ArrowLeft'); await sleep(1500);
    await shot(PLAYER + '-menu');
    check('the menu opens', await drawn() > .1, await drawn());
  }
  check('speed readout', true, (await text('#speed')).replace('\n', ', '));
  check('no errors', !errors.length, errors.join('; '));
} catch (e) { failed++; console.log('FAIL', e, errors); }
chrome.kill(); server.close(); server.closeAllConnections();
await new Promise(r => chrome.on('exit', r));
await rm(profile, { recursive: true, force: true, maxRetries: 5 });
process.exit(failed ? 1 : 0);
