// Headless Chromium and a web server for the page's tests. No packages needed.
import { spawn } from 'node:child_process';
import { createServer } from 'node:http';
import { readFile, writeFile, mkdir, mkdtemp, rm } from 'node:fs/promises';
import path from 'node:path';

const WEB = path.resolve(import.meta.dirname, '../web'), OUT = process.argv[2] || '', PART = process.argv[3] || '';
// serve: files that stand in for the ones in web/, by path ('/builds.json').
export const browser = { failed: 0, pageLoads: 0, serve: {}, requests: [], sent: 0, bar: 12 };
const TYPES = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.json': 'application/json', '.svg': 'image/svg+xml', '.wasm': 'application/wasm' };
const srv = createServer(async (q, r) => {
  const p = decodeURIComponent(new URL(q.url, 'http://x').pathname);
  browser.requests.push(p);
  if (p === '/sub/') browser.pageLoads++;
  try {
    const name = p.replace(/^\/sub/, '').replace(/\/$/, '/index.html'), f = path.join(WEB, name);
    const body = browser.serve[name] ?? await readFile(f);
    browser.sent += body.length;
    r.writeHead(200, { 'Content-Type': TYPES[path.extname(f)] || 'application/octet-stream' }).end(body);
  } catch { r.writeHead(404).end(); }
}).listen(0, '127.0.0.1');
await new Promise(r => srv.on('listening', r));
const BASE = `http://127.0.0.1:${srv.address().port}/sub/`;     // under a folder, as a Pages project site could be
await mkdir(path.join(WEB, '../build'), { recursive: true });
const prof = await mkdtemp(path.join(WEB, '../build/chromium-'));     // up to 200 MB: not in /tmp
const chrome = spawn('chromium', ['--headless=new', '--disable-gpu', '--hide-scrollbars', '--remote-debugging-port=0', `--user-data-dir=${prof}`, 'about:blank']);
const wsUrl = await new Promise(r => { let s = ''; chrome.stderr.on('data', d => { s += d; const m = s.match(/ws:\/\/\S+/); if (m) r(m[0]); }); });
const ws = new WebSocket(wsUrl); await new Promise(r => ws.onopen = r);
let id = 0, session; const waiting = new Map(), errors = [];
ws.onmessage = ({ data }) => {
  const m = JSON.parse(data);
  if (m.id) { const [ok, no] = waiting.get(m.id); m.error ? no(new Error(m.error.message)) : ok(m.result); }
  if (m.method === 'Runtime.exceptionThrown') errors.push(m.params.exceptionDetails.exception?.description);
  if (m.method === 'Runtime.consoleAPICalled' && ['error', 'warning'].includes(m.params.type)) errors.push(m.params.args.map(a => a.value ?? a.description).join(' '));
};
const cdp = (method, params = {}) => new Promise((ok, no) => { waiting.set(++id, [ok, no]); ws.send(JSON.stringify({ id, method, params, sessionId: session })); });
const { targetId } = await cdp('Target.createTarget', { url: 'about:blank' });
session = (await cdp('Target.attachToTarget', { targetId, flatten: true })).sessionId;
await cdp('Page.enable'); await cdp('Runtime.enable');
const js = async e => { const r = await cdp('Runtime.evaluate', { expression: e, awaitPromise: true, returnByValue: true }); if (r.exceptionDetails) throw new Error(r.exceptionDetails.exception.description); return r.result.value; };
const sleep = ms => new Promise(r => setTimeout(r, ms));
const until = async (e, what) => { for (let i = 0; i < 400; i++) { if (await js(e).catch(() => 0)) return; await sleep(50); } throw new Error('timed out: ' + what); };
const check = (what, ok, got = '') => { if (!ok) browser.failed++; console.log(`${PART}: ${ok ? 'ok  ' : 'FAIL'} ${what}${ok ? '' : ' ' + JSON.stringify(got)}`); };
const size = (width, height, deviceScaleFactor, mobile) => Promise.all([cdp('Emulation.setDeviceMetricsOverride', { width, height, deviceScaleFactor, mobile }), cdp('Emulation.setTouchEmulationEnabled', { enabled: mobile, maxTouchPoints: 5 })]);
const shot = async name => { if (OUT) await writeFile(path.join(OUT, name + '.png'), Buffer.from((await cdp('Page.captureScreenshot')).data, 'base64')); };
const go = async q => { await cdp('Page.navigate', { url: BASE + q }); await sleep(300); await until(`crossOriginIsolated && !document.getElementById('start').hidden && document.getElementById('start-title').textContent !== ''&& document.getElementById('build-sub').textContent.length > 0 && document.getElementById('controls').children.length > 0`, 'page ready ' + q); };
const at = (sel, fx = .5, fy = .5) => js(`(()=>{const r=document.querySelector(${JSON.stringify(sel)}).getBoundingClientRect();return {x:r.x+r.width*${fx},y:r.y+r.height*${fy}}})()`);
const touch = (type, ...pts) => cdp('Input.dispatchTouchEvent', { type, touchPoints: pts.map((p, i) => ({ id: i, ...p })) });
const tap = async sel => { await touch('touchStart', await at(sel)); await touch('touchEnd'); await sleep(80); };

// A number for the picture, without the status bar's clock (BAR rows).
const picture = () => js(`(()=>{const c=document.getElementById('screen'),bar=${browser.bar},d=c.getContext('2d').getImageData(0,bar,c.width,c.height-bar).data;let h=0;for(const v of d)h=h*31+v|0;return h})()`);
// Waits until the picture has been the same for half a second.
async function still() {
  let last = await picture(), same = 0;
  for (let i = 0; i < 100 && same < 5; i++) {
    await sleep(100);
    const now = await picture();
    same = now === last ? same + 1 : 0;
    last = now;
  }
  return last;
}
async function boot(ms = 4000) {
  const began = Date.now();
  await tap('#start');
  await until(`document.getElementById('start').hidden`, 'started');
  console.log(`${PART}: started after ${Date.now() - began} ms`);
  await sleep(ms);
  await still();
}

export async function finish() {
  chrome.kill(); srv.close(); srv.closeAllConnections();
  await new Promise(r => chrome.on('exit', r));
  await rm(prof, { recursive: true, force: true, maxRetries: 5 });
  console.log(`${PART}: ` + (browser.failed ? `${browser.failed} failed` : 'all passed'));
  process.exit(browser.failed ? 1 : 0);
}
export { errors, cdp, js, sleep, until, check, size, shot, go, at, touch, tap, picture, still, boot, OUT, PART };
