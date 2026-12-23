// Drives the page in headless Chromium at iPhone 12 size with the fake
// emulator: node test/page.mjs [screenshot folder]. No packages needed.
// The parts run at the same time, each in its own browser.
import { spawn } from 'node:child_process';
import { createServer } from 'node:http';
import { readFile, writeFile, mkdtemp, rm } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';

const WEB = path.resolve(import.meta.dirname, '../web'), OUT = process.argv[2] || '', PART = process.argv[3];
if (!PART) {
  const codes = await Promise.all(['layout', 'input', 'touch', 'picker', 'wide'].map(p => new Promise(done =>
    spawn(process.execPath, [import.meta.filename, OUT, p], { stdio: 'inherit' }).on('exit', done))));
  process.exit(codes.some(c => c) ? 1 : 0);
}
const TYPES = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.json': 'application/json', '.svg': 'image/svg+xml', '.wasm': 'application/wasm' };
let pageLoads = 0;
const srv = createServer(async (q, r) => {
  const p = decodeURIComponent(new URL(q.url, 'http://x').pathname);
  if (p === '/sub/') pageLoads++;
  try {
    const f = path.join(WEB, p.replace(/^\/sub/, '').replace(/\/$/, '/index.html'));
    const body = await readFile(f);
    r.writeHead(200, { 'Content-Type': TYPES[path.extname(f)] || 'application/octet-stream' }).end(body);
  } catch { r.writeHead(404).end(); }
}).listen(0, '127.0.0.1');
await new Promise(r => srv.on('listening', r));
const BASE = `http://127.0.0.1:${srv.address().port}/sub/`;     // under a folder, as a Pages project site could be
const prof = await mkdtemp(path.join(tmpdir(), 'shamrock-'));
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
const until = async (e, what) => { for (let i = 0; i < 100; i++) { if (await js(e).catch(() => 0)) return; await sleep(50); } throw new Error('timed out: ' + what); };
let failed = 0;
const check = (what, ok, got = '') => { if (!ok) failed++; console.log(`${PART}: ${ok ? 'ok  ' : 'FAIL'} ${what}${ok ? '' : ' ' + JSON.stringify(got)}`); };
const size = (width, height, deviceScaleFactor, mobile) => Promise.all([cdp('Emulation.setDeviceMetricsOverride', { width, height, deviceScaleFactor, mobile }), cdp('Emulation.setTouchEmulationEnabled', { enabled: mobile, maxTouchPoints: 5 })]);
const shot = async name => { if (OUT) await writeFile(path.join(OUT, name + '.png'), Buffer.from((await cdp('Page.captureScreenshot')).data, 'base64')); };
const go = async q => { await cdp('Page.navigate', { url: BASE + q }); await sleep(300); await until(`crossOriginIsolated && !document.getElementById('start').hidden && document.getElementById('start-title').textContent !== ''&& document.getElementById('build-sub').textContent.length > 0 && document.getElementById('controls').children.length > 0`, 'page ready ' + q); };
const at = (sel, fx = .5, fy = .5) => js(`(()=>{const r=document.querySelector(${JSON.stringify(sel)}).getBoundingClientRect();return {x:r.x+r.width*${fx},y:r.y+r.height*${fy}}})()`);
const touch = (type, ...pts) => cdp('Input.dispatchTouchEvent', { type, touchPoints: pts.map((p, i) => ({ id: i, ...p })) });
const tap = async sel => { await touch('touchStart', await at(sel)); await touch('touchEnd'); await sleep(80); };
const log = () => js('window.__log.splice(0).join(" ")');
// Records what the page sends to the emulator, through the fake's own keys.
const spy = `(async()=>{window.__log=[];const S=Set.prototype,a=S.add,d=S.delete;const N=['up','down','left','right','select','power','volup','voldown','menu','back','play'];
 S.add=function(k){if(N.includes(k)&&!this.has(k))__log.push('+'+k);return a.call(this,k)};S.delete=function(k){if(N.includes(k)&&this.has(k))__log.push('-'+k);return d.call(this,k)};
 const M=Map.prototype,s=M.set,m=M.delete;M.set=function(k,v){if((k===0||k===1)&&Array.isArray(v)&&v.length===2)__log.push('t'+k+':'+v);return s.call(this,k,v)};M.delete=function(k){if((k===0||k===1)&&this.has(k))__log.push('u'+k);return m.call(this,k)}})()`;
const geometry = () => js(`(()=>{const c=document.getElementById('screen'),r=c.getBoundingClientRect(),k=document.getElementById('controls').getBoundingClientRect();return {scale:r.width*devicePixelRatio/c.width,scaleY:r.height*devicePixelRatio/c.height,w:r.width,h:r.height,gap:k.top-r.bottom,bottom:innerHeight-k.bottom,left:r.left,right:innerWidth-r.right,small:[...document.querySelectorAll('#controls .key, header button:not([hidden])')].filter(b=>{const q=b.getBoundingClientRect();return q.width<44||q.height<44}).length,scroll:document.documentElement.scrollHeight>innerHeight||document.documentElement.scrollWidth>innerWidth}})()`);

try {
  await size(390, 844, 3, true);
  if (PART === 'layout') {
  await go('?fake');
  check('first visit reloads exactly once', pageLoads === 2, pageLoads);
  await go('?fake'); check('later visits do not reload', pageLoads === 3, pageLoads);

  // 844 is the whole screen; about 664 is left inside Safari's bars.
  for (const h of [844, 664])
    for (const p of ['yp3', 'yp3-t28m', 'ts28']) {
      await size(390, h, 3, true); await go('?fake&player=' + p);
      const g = await geometry();
      check(`${p} at 390x${h}: whole scale ${g.scale}, fits, no scroll, thumb-sized keys`,
        Math.abs(g.scale - Math.round(g.scale)) < .001 && Math.abs(g.scaleY - g.scale) < .001 && g.gap >= 0 && g.bottom >= 0 && g.left >= 0 && g.right >= 0 && !g.small && !g.scroll, g);
      await tap('#start'); await until(`document.getElementById('start').hidden`, 'running'); await sleep(1300);
      await shot(`${p}-${h}`);
    }

  }
  if (PART === 'input') {
  await size(390, 844, 3, true); await go('?fake&player=yp3'); await js(spy);
  await tap('#start'); await until(`document.getElementById('start').hidden`, 'running'); await log();
  await touch('touchStart', await at('.pad', .5, .1)); await touch('touchMove', await at('.pad', .1, .5)); await touch('touchEnd');
  let l = await log(); check('sliding on the pad moves from Up to Left', l === '+up -up +left -left' || l === '+up +left -up -left', l);
  await touch('touchStart', await at('.pad', .18, .18)); await touch('touchEnd');
  l = await log(); check('the corner presses Up and Left', l === '+up +left -up -left', l);
  await tap('.combos .key'); l = await log(); check('Home presses Up and Left', l === '+up +left -up -left', l);
  const c = await at('.pad', .5, .5), u = await at('.pad', .5, .1);
  await touch('touchStart', c); await touch('touchStart', c, u); await touch('touchEnd');
  l = await log(); check('two fingers: center, then Up', /^\+select \+up (-up -select|-select -up)$/.test(l), l);
  await cdp('Input.dispatchKeyEvent', { type: 'keyDown', code: 'ArrowDown', key: 'ArrowDown' }); await cdp('Input.dispatchKeyEvent', { type: 'keyUp', code: 'ArrowDown', key: 'ArrowDown' });
  l = await log(); check('keyboard Down', l === '+down -down', l);
  await touch('touchStart', u); await js(`dispatchEvent(new Event('blur'))`); await touch('touchEnd');
  l = await log(); check('losing focus lets go', l === '+up -up', l);
  await sleep(1200);
  // The worklet alone: a 440 Hz tone at 22050 Hz in odd-sized chunks must come out at 440 Hz and full level.
  const tone = await js(`(async()=>{const o=new OfflineAudioContext(2,24000,48000);await o.audioWorklet.addModule('audio-worklet.js');
    const n=new AudioWorkletNode(o,'player',{numberOfInputs:0,outputChannelCount:[2]});n.connect(o.destination);let p=0;
    for(let c=0;c<23;c++){const s=new Int16Array(2*333);for(let i=0;i<333;i++){s[2*i]=16384*Math.sin(p);s[2*i+1]=-s[2*i];p+=2*Math.PI*440/22050}n.port.postMessage({samples:s,rate:22050})}
    await new Promise(r=>setTimeout(r,200));const b=await o.startRendering(),L=b.getChannelData(0),R=b.getChannelData(1);
    let up=0,max=0,step=0,mirror=0;for(let i=2400;i<14400;i++){if(L[i-1]<0&&L[i]>=0)up++;max=Math.max(max,Math.abs(L[i]));step=Math.max(step,Math.abs(L[i]-L[i-1]));mirror=Math.max(mirror,Math.abs(L[i]+R[i]))}return{hz:up*4,max,step,mirror}})()`);
  check('sound: right pitch, level and channels, no clicks', Math.abs(tone.hz - 440) <= 4 && Math.abs(tone.max - .5) < .02 && tone.step < .032 && tone.mirror < .001, tone);
  const sp = await js(`document.getElementById('speed').textContent`); check('speed readout: ' + sp.replace('\n', ', '), /^\d+ M instr\/s\n(5\d|6\d)% speed · \d+ fps$/.test(sp), sp);

  }
  if (PART === 'touch') {
  await size(390, 844, 3, true);
  await go('?fake&build=test-dev&player=yp3-t28m'); await js(spy); await tap('#start'); await until(`document.getElementById('start').hidden`, 'running'); await log();
  const a = await at('#screen', .25, .5), b = await at('#screen', .75, .25);
  await touch('touchStart', a); await touch('touchStart', a, b); await touch('touchEnd'); await sleep(200);
  const l = await log(); check('touch: panel pixels, two fingers', /^t0:(59|60),(159|160) .*t1:(179|180),(79|80)/.test(l) && l.includes('u0') && l.includes('u1'), l);
  }
  if (PART === 'picker') {
  await go('?fake&player=yp3'); await tap('#start'); await until(`document.getElementById('start').hidden`, 'running');
  await tap('#open-picker'); check('picker pauses', await js(`document.getElementById('picker').open && document.getElementById('start-title').textContent==='Paused'`)); await sleep(200);
  await shot('picker');
  await js(`document.querySelector('#list-dev a').click()`); await sleep(100);
  check('a dev build shows its warning and its link', await js(`!document.getElementById('dev-note').hidden && location.search.includes('build=test-dev') && location.search.includes('player=yp3')`), await js('location.search'));

  await go('?fake&build=nope'); check('a removed build says so', await js(`document.getElementById('start-title').textContent==='That build is gone'`));
  await go('?fake&build=__proto__&player=constructor'); check('odd links are harmless', await js(`document.getElementById('build-name').textContent==='YP3'`));
  await js(`(()=>{const d=new DataTransfer();d.items.add(new File(['x'],'mine.tar.xz'));const i=document.getElementById('file');i.files=d.files;i.dispatchEvent(new Event('change'))})()`); await sleep(150);
  check('open a file', await js(`document.getElementById('build-sub').textContent==='mine.tar.xz'`));

  }
  if (PART === 'wide') {
  await size(844, 390, 3, true); await go('?fake&player=yp3'); await sleep(200); let g = await geometry();
  check('phone on its side fits', Math.abs(g.scale - Math.round(g.scale)) < .001 && !g.scroll && g.bottom >= 0, g); await tap('#start'); await sleep(700); await shot('landscape');
  for (const p of ['yp3', 'ts28']) { await size(1280, 800, 1, false); await go('?fake&player=' + p); await sleep(200); g = await geometry(); check(`desktop ${p} fits, scale ${g.scale}`, Number.isInteger(g.scale) && !g.scroll && g.bottom >= 0, g); await js(`document.getElementById('start').click()`); await sleep(1500); await shot('desktop-' + p); }
  }
  check('no errors in the console', !errors.length, errors);
} catch (e) { failed++; console.log('FAIL', e, errors); }
chrome.kill(); srv.close(); srv.closeAllConnections(); await new Promise(r => chrome.on('exit', r)); await rm(prof, { recursive: true, force: true, maxRetries: 5 });
console.log(`${PART}: ` + (failed ? `${failed} failed` : 'all passed')); process.exit(failed ? 1 : 0);
