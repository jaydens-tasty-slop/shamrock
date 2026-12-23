// Drives the page in headless Chromium at iPhone 12 size with the fake
// emulator: node test/page.mjs [screenshot folder]. No packages needed.
// The parts run at the same time, each in its own browser.
import { spawn } from 'node:child_process';

const OUT = process.argv[2] || '', PART = process.argv[3];
if (!PART) {
  const codes = await Promise.all(['layout', 'input', 'touch', 'picker', 'wide', 'speed'].map(p => new Promise(done =>
    spawn(process.execPath, [import.meta.filename, OUT, p], { stdio: 'inherit' }).on('exit', done))));
  process.exit(codes.some(c => c) ? 1 : 0);
}
const { browser, errors, cdp, js, sleep, until, check, size, shot, go, at, touch, tap, finish } = await import('./browser.mjs');
// Keys stay down for a while even after a quick tap, so wait for them to go up.
const log = async () => { await sleep(120); return js('window.__log.splice(0).join(" ")'); };
// Records what the page sends to the emulator, through the fake's own keys.
const spy = `(async()=>{window.__log=[];const S=Set.prototype,a=S.add,d=S.delete;const N=['up','down','left','right','select','power','volup','voldown','menu','back','play'];
 S.add=function(k){if(N.includes(k)&&!this.has(k))__log.push('+'+k);return a.call(this,k)};S.delete=function(k){if(N.includes(k)&&this.has(k))__log.push('-'+k);return d.call(this,k)};
 const M=Map.prototype,s=M.set,m=M.delete;M.set=function(k,v){if((k===0||k===1)&&Array.isArray(v)&&v.length===2)__log.push('t'+k+':'+v);return s.call(this,k,v)};M.delete=function(k){if((k===0||k===1)&&this.has(k))__log.push('u'+k);return m.call(this,k)}})()`;
const geometry = () => js(`(()=>{const c=document.getElementById('screen'),r=c.getBoundingClientRect(),k=document.getElementById('controls').getBoundingClientRect();return {scale:r.width*devicePixelRatio/c.width,scaleY:r.height*devicePixelRatio/c.height,w:r.width,h:r.height,gap:k.top-r.bottom,bottom:innerHeight-k.bottom,left:r.left,right:innerWidth-r.right,small:[...document.querySelectorAll('#controls .key, header button:not([hidden])')].filter(b=>{const q=b.getBoundingClientRect();return q.width<44||q.height<44}).length,scroll:document.documentElement.scrollHeight>innerHeight||document.documentElement.scrollWidth>innerWidth}})()`);

try {
  await size(390, 844, 3, true);
  if (PART === 'layout') {
  await go('?fake');
  check('first visit reloads exactly once', browser.pageLoads === 2, browser.pageLoads);
  await go('?fake'); check('later visits do not reload', browser.pageLoads === 3, browser.pageLoads);

  // 844 is the whole screen; about 664 is left inside Safari's bars.
  for (const h of [844, 664])
    for (const p of ['yp3', 'yp3-t28m', 'yp4', 'm7', 'ts17', 'ts28']) {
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
  const upLeft = /^\+up \+left (-up -left|-left -up)$/;      // timers let go of them in either order
  l = await log(); check('the corner presses Up and Left', upLeft.test(l), l);
  await tap('.combos .key'); l = await log(); check('Home presses Up and Left', upLeft.test(l), l);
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

  const noteOf = async q => { await go(q); return js(`(n => n.hidden ? '' : n.textContent)(document.getElementById('dev-note'))`); };
  for (const p of ['YP4', 'M7']) {
    const note = await noteOf('?fake&player=' + p.toLowerCase());
    check(`${p}: the page says it isn't released`, note.startsWith(p + ': in development, not released. '), note);
  }
  check('a released player has no such note', await noteOf('?fake&player=yp3') === '');
  await go('?fake&build=nope'); check('a removed build says so', await js(`document.getElementById('start-title').textContent==='That build is gone'`));
  await go('?fake&build=__proto__&player=constructor'); check('odd links are harmless', await js(`document.getElementById('build-name').textContent==='YP3'`));
  await js(`(()=>{const d=new DataTransfer();d.items.add(new File(['x'],'mine.tar.xz'));const i=document.getElementById('file');i.files=d.files;i.dispatchEvent(new Event('change'))})()`); await sleep(150);
  check('open a file', await js(`document.getElementById('build-sub').textContent==='mine.tar.xz'`));

  }
  if (PART === 'speed') {
  for (const h of [844, 664]) {
    await size(390, h, 3, true); await go('?fake');
    check(`${h}: says it is an early test`, await js(`document.getElementById('early').getBoundingClientRect().width > 0`));
    await tap('#speed-test'); await until(`document.querySelectorAll('.result').length === 3`, 'results'); await sleep(100);
    check(`${h}: the result fits on the screen`, await js(`(()=>{const d=document.getElementById('speed-dialog'),r=d.getBoundingClientRect();return r.top>=0&&r.bottom<=innerHeight&&d.scrollHeight<=d.clientHeight+1})()`));
    const text = await js(`document.getElementById('speed-dialog').innerText`);
    check(`${h}: three numbers and the browser`, ['81', '58', '43', '77%', 'Chrome'].every(s => text.includes(s)), text);
    await shot('speed-' + h);
  }
  await js(`document.getElementById('close-speed').click()`);
  await tap('#start'); await until(`document.getElementById('start').hidden`, 'running');
  check('the header shows the whole date', await js(`(()=>{const s=document.getElementById('build-sub'),r=document.createRange();r.setStart(s.firstChild,0);r.setEnd(s.firstChild,10);return s.textContent.startsWith('2026-')&&r.getBoundingClientRect().right<=s.getBoundingClientRect().right})()`));
  await shot('running-header');
  await tap('#open-picker'); await js(`document.getElementById('picker-speed-test').click()`); await until(`document.querySelectorAll('.result').length === 3`, 'results');
  check('the speed test is in the picker while a build runs', await js(`document.getElementById('speed-dialog').open && !document.getElementById('picker').open && document.getElementById('start-title').textContent === 'Paused'`));
  const names = await js(`(async()=>{const m=await import('./speed-test.js');return m.browserName('Mozilla/5.0 (iPhone; CPU iPhone OS 18_6 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/26.1 Mobile/15E148 Safari/604.1')})()`);
  check('an iPhone is named', names === 'Safari 26.1, iOS 18.6', names);
  }
  if (PART === 'wide') {
  await size(844, 390, 3, true); await go('?fake&player=yp3'); await sleep(200); let g = await geometry();
  check('phone on its side fits', Math.abs(g.scale - Math.round(g.scale)) < .001 && !g.scroll && g.bottom >= 0, g); await tap('#start'); await sleep(700); await shot('landscape');
  for (const p of ['yp3', 'yp4', 'm7', 'ts17', 'ts28']) { await size(1280, 800, 1, false); await go('?fake&player=' + p); await sleep(200); g = await geometry(); check(`desktop ${p} fits, scale ${g.scale}`, g.scale > 1 && Number.isInteger(g.scale) && !g.scroll && g.bottom >= 0, g); await js(`document.getElementById('start').click()`); await sleep(1500); await shot('desktop-' + p);
    const glass = await js(`(()=>{const r=parseFloat(getComputedStyle(document.getElementById('screen')).borderRadius)||0;return {radius:r*devicePixelRatio,hidden:document.getElementById('glass').hidden}})()`);
    check(`${p}'s corners`, p === 'yp4' ? glass.radius === 64 * g.scale && !glass.hidden : !glass.radius && glass.hidden, glass);
    if (p === 'yp4') {
      const off = await js(`(()=>{document.getElementById('corners').click();return getComputedStyle(document.getElementById('screen')).borderRadius})()`);
      check('the whole picture on request', off === '0px', off); await shot('desktop-yp4-whole');
      await go('?fake&player=yp4'); check('and it stays so', !await js(`document.getElementById('corners').checked`));
    }
  }
  }
  check('no errors in the console', !errors.length, errors);
} catch (e) { browser.failed++; console.log('FAIL', e, errors); }
await finish();
