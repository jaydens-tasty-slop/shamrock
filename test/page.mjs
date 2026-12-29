// Drives the page in headless Chromium at iPhone 12 size with the fake
// emulator: node test/page.mjs [screenshot folder]. No packages needed.
// The parts run at the same time, each in its own browser.
import { spawn } from 'node:child_process';
import { createHash, randomBytes } from 'node:crypto';
import { readFile } from 'node:fs/promises';
import { version } from './server.mjs';

const OUT = process.argv[2] || '', PART = process.argv[3];
if (!PART) {
  const codes = await Promise.all(['layout', 'input', 'touch', 'picker', 'wide', 'real', 'speed', 'keep', 'offline'].map(p => new Promise(done =>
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
const geometry = () => js(`(()=>{const c=document.getElementById('screen'),r=c.getBoundingClientRect(),keys=[...document.querySelectorAll('#controls .key, .pad')].map(b=>b.getBoundingClientRect()),k={top:Math.min(...keys.map(b=>b.top)),bottom:Math.max(...keys.map(b=>b.bottom))};return {scale:r.width*devicePixelRatio/c.width,scaleY:r.height*devicePixelRatio/c.height,w:r.width,h:r.height,gap:innerHeight>innerWidth?k.top-r.bottom:0,bottom:innerHeight-k.bottom,left:r.left,right:innerWidth-r.right,small:[...document.querySelectorAll('#controls .key, header button:not([hidden])')].filter(b=>{const q=b.getBoundingClientRect();return q.width<44||q.height<44}).length,scroll:document.documentElement.scrollHeight>innerHeight||document.documentElement.scrollWidth>innerWidth}})()`);

try {
  await size(390, 844, 3, true);
  if (PART === 'layout') {
  await go('?fake');
  check('first visit reloads exactly once', browser.pageLoads === 2, browser.pageLoads);
  await go('?fake'); check('later visits do not reload', browser.pageLoads === 3, browser.pageLoads);

  // 844 is the whole screen; about 664 is left inside Safari's bars.
  for (const h of [844, 664])
    for (const p of ['yp3', 'yp3-t28m', 'yp4', 'm7', 'd30', 'ts17', 'ts28', 'ts28-vanilla']) {
      await size(390, h, 3, true); await go('?fake&player=' + p);
      const g = await geometry();
      check(`${p} at 390x${h}: whole or half scale ${g.scale}, fits, no scroll, thumb-sized keys`,
        Math.abs(2 * g.scale - Math.round(2 * g.scale)) < .002 && Math.abs(g.scaleY - g.scale) < .001 && g.gap >= 0 && g.bottom >= 0 && g.left >= 0 && g.right >= 0 && !g.small && !g.scroll, g);
      await tap('#start'); await until(`document.getElementById('start').hidden`, 'running'); await sleep(1300);
      await shot(`${p}-${h}`);
    }

  }
  if (PART === 'input') {
  await size(390, 844, 3, true); await go('?fake&player=yp3'); await js(spy);
  await tap('#start'); await until(`document.getElementById('start').hidden`, 'running'); await log();
  await touch('touchStart', await at('.pad', .5, .1)); await touch('touchMove', await at('.pad', .1, .5)); await touch('touchEnd');
  let l = await log(); check('sliding on the pad moves from Up to Left', !l.includes('+left -left -up') && /^\+up (-up \+left|\+left -up) -left$/.test(l), l);
  await touch('touchStart', await at('.pad', .2, .2)); await touch('touchEnd');
  const upLeft = /^\+up \+left (-up -left|-left -up)$/;      // timers let go of them in either order
  l = await log(); check('a thumb between them, at the rim, presses Up and Left', upLeft.test(l), l);
  const c = await at('.pad', .5, .5), u = await at('.pad', .5, .1);
  await touch('touchStart', c); await touch('touchStart', c, u); await touch('touchEnd');
  l = await log(); check('two fingers: center, then Up', /^\+select \+up (-up -select|-select -up)$/.test(l), l);
  await cdp('Input.dispatchKeyEvent', { type: 'keyDown', code: 'ArrowDown', key: 'ArrowDown' }); await cdp('Input.dispatchKeyEvent', { type: 'keyUp', code: 'ArrowDown', key: 'ArrowDown' });
  l = await log(); check('keyboard Down', l === '+down -down', l);
  await touch('touchStart', u); await js(`dispatchEvent(new Event('blur'))`); await touch('touchEnd');
  l = await log(); check('losing focus lets go', l === '+up -up', l);
  // the speed: nothing, but a word that it is too slow (the stand-in runs at 60 %), and the figures on request
  await until(`!document.getElementById('slow').hidden`, 'the word that it is slow', 12);
  check('no figures unless asked for', await js(`document.getElementById('speed').textContent === ''`)); await shot('slow');
  await js(`document.getElementById('show-speed').click()`); await sleep(2200);
  // The worklet alone: a 440 Hz tone at 22050 Hz in odd-sized chunks must come out at 440 Hz and full level.
  const tone = await js(`(async()=>{const o=new OfflineAudioContext(2,24000,48000);await o.audioWorklet.addModule('audio-worklet.js');
    const n=new AudioWorkletNode(o,'player',{numberOfInputs:0,outputChannelCount:[2]});n.connect(o.destination);let p=0;
    for(let c=0;c<23;c++){const s=new Int16Array(2*333);for(let i=0;i<333;i++){s[2*i]=16384*Math.sin(p);s[2*i+1]=-s[2*i];p+=2*Math.PI*440/22050}n.port.postMessage({samples:s,rate:22050})}
    await new Promise(r=>setTimeout(r,200));const b=await o.startRendering(),L=b.getChannelData(0),R=b.getChannelData(1);
    let up=0,max=0,step=0,mirror=0;for(let i=2400;i<14400;i++){if(L[i-1]<0&&L[i]>=0)up++;max=Math.max(max,Math.abs(L[i]));step=Math.max(step,Math.abs(L[i]-L[i-1]));mirror=Math.max(mirror,Math.abs(L[i]+R[i]))}return{hz:up*4,max,step,mirror}})()`);
  check('sound: right pitch, level and channels, no clicks', Math.abs(tone.hz - 440) <= 4 && Math.abs(tone.max - .5) < .02 && tone.step < .032 && tone.mirror < .001, tone);
  // Thumbs meant for one key: 4,000 presses spread around the five labels (12 px, twice what
  // studies of phone keyboards find) must not press two, nor may a slide along the rim.
  const astray = await js(`(()=>{let seed=7;const random=()=>(seed=(seed*16807)%2147483647)/2147483647,normal=()=>Math.sqrt(-2*Math.log(random()))*Math.cos(2*Math.PI*random());
    const pad=document.querySelector('.pad'),r=pad.getBoundingClientRect(),cx=r.x+r.width/2,cy=r.y+r.height/2,R=r.width/2;
    const down=()=>[...pad.querySelectorAll('.down')].map(e=>e.dataset.key).sort().join('+'),out={two:0,wrong:0,slid:new Set()};let capture=pad.setPointerCapture;pad.setPointerCapture=()=>{};pad.hasPointerCapture=()=>true;
    const send=(type,x,y)=>pad.dispatchEvent(new PointerEvent(type,{pointerId:77,clientX:x,clientY:y,bubbles:true,cancelable:true}));
    const at={up:[0,-.85],down:[0,.85],left:[-.85,0],right:[.85,0],select:[0,0]};
    for(let i=0;i<4000;i++){const k=Object.keys(at)[i%5],x=cx+at[k][0]*R+12*normal(),y=cy+at[k][1]*R+12*normal();if(Math.hypot(x-cx,y-cy)>R)continue;send('pointerdown',x,y);const d=down();if(d.includes('+'))out.two++;else if(d!==k)out.wrong++;send('pointerup',x,y)}
    send('pointerdown',cx,cy-.85*R);for(let a=0;a<=360;a+=3){send('pointermove',cx+.85*R*Math.sin(a*Math.PI/180),cy-.85*R*Math.cos(a*Math.PI/180));out.slid.add(down())}send('pointerup',cx,cy);
    delete pad.setPointerCapture;delete pad.hasPointerCapture;return{two:out.two,wrong:out.wrong,slid:[...out.slid].join()}})()`);
  check(`ordinary presses never press two keys: ${astray.two} of 4000, ${astray.wrong} the wrong one`, !astray.two && astray.wrong < 40, astray);
  check('nor does a thumb that slides around the ring', astray.slid === 'up,right,down,left', astray);
  await log();
  const sp = await js(`document.getElementById('speed').textContent`); check('speed readout: ' + sp, /^\d+ M instr\/s · (5\d|6\d)% speed · \d+ fps$/.test(sp), sp);

  }
  if (PART === 'touch') {
  await size(390, 844, 3, true); await go('?fake&player=ts28'); await tap('#start'); await until(`document.getElementById('start').hidden`, 'running');
  const where = () => js(`(r=>[r.x,r.y,r.width].join())(document.getElementById('screen').getBoundingClientRect())`), before = await where();
  await js(`(()=>{document.getElementById('slow').hidden=false;const n=document.getElementById('card-note');n.hidden=false;n.textContent='A word about the card'})()`); await shot('note');
  check('nothing moves for a word on the page', await where() === before); await tap('#card-note'); check('a tap takes it away', await js(`document.getElementById('card-note').hidden`));
  await size(390, 844, 3, true);
  await go('?fake&build=test-dev&player=yp3-t28m'); await js(spy); await tap('#start'); await until(`document.getElementById('start').hidden`, 'running'); await log();
  const a = await at('#screen', .25, .5), b = await at('#screen', .75, .25);
  await touch('touchStart', a); await touch('touchStart', a, b); await touch('touchEnd'); await sleep(200);
  const l = await log(); check('touch: panel pixels, two fingers', /^t0:(59|60),(159|160) .*t1:(179|180),(79|80)/.test(l) && l.includes('u0') && l.includes('u1'), l);
  }
  if (PART === 'picker') {
  // The three sheets
  const inside = id => js(`(d=>({open:d.open,scrolls:d.scrollHeight>d.clientHeight,small:[...d.querySelectorAll('button:not([hidden]),a.src,summary')].filter(b=>b.getClientRects().length).map(b=>b.getBoundingClientRect()).filter(r=>r.width<44||r.height<44).length}))(document.getElementById('${id}'))`);
  const words = id => js(`document.getElementById('${id}').textContent`), close = id => js(`document.getElementById('${id}').close()`);
  const f = { url: 'small.bin', size: 1.6e6, full: { url: 'big.bin', size: 4.2e6 } }, build = (id, date, kind, players, more) => ({ id, title: 'Rockbox ' + id, date, kind, source: 'https://example.com/' + id, files: Object.fromEntries(players.map(p => [p, f])), ...more });
  const dev = { branch: 'master', commit: '0123456789abcdef' }, ALL = ['yp3', 'yp3-t28m', 'yp4', 'm7', 'd30', 'ts17', 'ts28'];
  const list = [build('d3', '2026-12-28', 'dev', ALL, { ...dev, note: 'Covers in every theme' }), build('d2', '2026-12-27', 'dev', [...ALL, 'ts28-vanilla', 'yp3-t28m-vanilla'], dev),
    build('r2', '2026-12-22', 'release', ['yp3', 'ts17']), build('d1', '2025-12-20', 'dev', ALL, dev), build('r1', '2025-12-18', 'release', ['yp3'])];
  const serve = b => { browser.serve['/fake/builds.json'] = JSON.stringify({ builds: b }); };
  browser.serve['/fake/small.bin'] = Buffer.alloc(1.6e6); browser.serve['/fake/big.bin'] = Buffer.alloc(4.2e6);
  serve(list);
  await go('?fake&player=yp3'); await js(`document.head.insertAdjacentHTML('beforeend', '<style>html{--top:47px!important;--bottom:34px!important}</style>')`);
  await tap('#start'); await until(`document.getElementById('start').hidden`, 'running');
  await tap('#open-players'); check('a sheet pauses', await js(`document.getElementById('player-sheet').open && document.getElementById('start-title').textContent==='Paused'`)); await sleep(200); await shot('players');
  let s = await inside('player-sheet'); check('the players need no scrolling on an iPhone 12, and have room for a thumb', !s.scrolls && !s.small, s);
  const offered = () => js(`[...document.querySelectorAll('#players [data-player]')].map(b=>b.dataset.player+(b.textContent.includes('in development')?'*':'')).join()`);
  check('players only, no flavors; one without a release is in development', await offered() === 'yp3,yp3-t28m*,yp4*,m7*,d30*,ts17,ts28*', await offered());
  check('no ring around Close after a touch', await js(`document.activeElement.id==='players-title' && getComputedStyle(document.activeElement).outlineStyle==='none'`));
  await tap('#player-sheet .close'); await sleep(100); check('closed, the player goes on', await js(`document.getElementById('start').hidden`));
  await tap('#pause'); await tap('#open-players'); await tap('#players [data-player=yp3]'); check('the same player changes nothing; a paused one stays so', await words('start-title') === 'Paused');

  await tap('#open-players'); await tap('#players [data-player=ts28]'); await sleep(100);
  check('a tap switches to its newest and closes', await words('build-name') === 'TS28' && await words('build-sub') === 'Dev · 28 Dec' && !await js(`!!document.querySelector('dialog[open]')`), await words('build-sub'));
  await tap('#open-picker'); await sleep(200); await shot('builds'); s = await inside('picker'); check('its builds need no scrolling either', !s.scrolls && !s.small, s);
  const rows = id => js(`[...document.querySelectorAll('#${id} li')].map(l=>l.innerText.replace(/\\s+/g,' ').trim())`);
  let r = await rows('list-dev'); check('one row for the newest and one for the vanilla flavor', r.length === 2 && r[0].startsWith('Dev build, 28 Dec Covers in every theme 1.6 MB') && r[1].startsWith('Vanilla, 27 Dec Rockbox\'s own touch'), r);
  check('the older ones are folded away', await words('old-dev').then(t => t.includes('20 Dec 2025')) && !await js(`document.querySelector('#devs details').open`) && (await js(`document.querySelector('#devs summary').textContent`)) === '2 older');
  check('the list says not to flash them', (await js(`document.getElementById('devs').textContent`)).includes("don't flash"));
  check('every one leads to its source', await js(`[...document.querySelectorAll('#picker li:not(.none)')].every(l=>l.querySelector('.src').href.startsWith('https://example.com/'))`));
  await js(`document.getElementById('keep-full').click()`); r = await rows('list-dev'); check('with everything: one choice for them all', r.length === 2 && r.every(x => x.includes('4.2 MB')), r);
  await tap('#list-dev li:nth-child(2) a'); await sleep(100);
  check('the vanilla flavor has a link of its own', await js(`location.search.includes('build=d2') && location.search.includes('player=ts28-vanilla') && location.search.includes('full')`) && await words('build-name') === 'TS28' && await words('build-sub') === 'Vanilla · 27 Dec', [await js('location.search'), await words('build-sub')]);
  await tap('#start'); await until(`document.getElementById('start').hidden`, 'running'); check('and runs as that player', await js(`document.getElementById('screen').width === 240`));
  await tap('#open-players'); await tap('#players [data-player=yp3]'); await sleep(100); check('a player with a release starts with that', await words('build-sub') === 'Release · 22 Dec', await words('build-sub'));
  await tap('#open-players'); await tap('#players [data-player=ts28]'); await sleep(100); check('and each player has the build it was left with', await words('build-sub') === 'Vanilla · 27 Dec' && await js(`location.search.includes('full')`), await words('build-sub'));
  await go('?fake&build=d2&player=ts28-vanilla'); check('the old links to it work', await words('build-sub') === 'Vanilla · 27 Dec');
  serve(list.map(b => ({ ...b, files: Object.fromEntries(Object.entries(b.files).filter(([p]) => p !== 'm7')) }))); await go('?fake&player=yp3'); await tap('#open-players');
  check('a player is offered once there is a build for it', !(await offered()).includes('m7'), await offered()); await close('player-sheet');
  await go('?fake&build=d1&player=yp3'); await tap('#open-picker'); check('the build in use shows, even an older one', await js(`document.querySelector('#devs details').open && document.querySelector('#old-dev [aria-current]')?.textContent.includes('20 Dec 2025')`));

  for (const [p, t, how] of [['yp3', 'Keys', 'Up + Left together'], ['ts28', 'Swipes', 'Swipe up from below'], ['ts17', 'Keys', 'Tap Power']]) {
    await go('?fake&player=' + p); await tap('#open-more'); check(`${p}: More says what isn't on its keys`, await words('tips-title') === t && (await words('tips')).includes(how)); s = await inside('more-sheet'); check('with room for a thumb', !s.small, s);
  }
  await shot('more'); delete browser.serve['/fake/builds.json'];
  await go('?fake&build=nope'); check('a removed build says so', await js(`document.getElementById('start-title').textContent==='That build is gone'`));
  await go('?fake&build=__proto__&player=constructor'); check('odd links are harmless', await js(`document.getElementById('build-name').textContent==='YP3'`));
  await js(`(()=>{const d=new DataTransfer();d.items.add(new File(['x'],'mine.tar.xz'));const i=document.getElementById('file');i.files=d.files;i.dispatchEvent(new Event('change'))})()`); await sleep(150);
  check('open a file', await js(`document.getElementById('build-sub').textContent==='mine.tar.xz'`));

  }
  if (PART === 'speed') {
  for (const h of [844, 664]) {
    await size(390, h, 3, true); await go('?fake');
    await tap('#open-more'); await js(`document.getElementById('speed-test').click()`); await until(`document.querySelectorAll('.result').length === 3`, 'results'); await sleep(100);
    check(`${h}: the result fits on the screen`, await js(`(()=>{const d=document.getElementById('speed-dialog'),r=d.getBoundingClientRect();return r.top>=0&&r.bottom<=innerHeight&&d.scrollHeight<=d.clientHeight+1})()`));
    const text = await js(`document.getElementById('speed-dialog').innerText`);
    check(`${h}: three numbers and the browser`, ['81', '58', '43', '77%', 'Chrome'].every(s => text.includes(s)), text);
    await shot('speed-' + h);
  }
  await js(`document.getElementById('close-speed').click()`);
  await tap('#start'); await until(`document.getElementById('start').hidden`, 'running');
  check('the header shows the whole build', await js(`(s=>s.textContent==='Release · 22 Dec'&&s.parentElement.scrollWidth<=s.parentElement.clientWidth)(document.getElementById('build-sub'))`));
  await shot('running-header');
  await tap('#open-more'); await js(`document.getElementById('speed-test').click()`); await until(`document.querySelectorAll('.result').length === 3`, 'results');
  check('while a build runs, the test has it paused', await js(`document.getElementById('speed-dialog').open && !document.getElementById('more-sheet').open && document.getElementById('start-title').textContent === 'Paused'`));
  await js(`document.getElementById('close-speed').click()`); await sleep(100); check('and it goes on afterwards', await js(`document.getElementById('start').hidden`));
  const names = await js(`(async()=>{const m=await import('./speed-test.js');return m.browserName('Mozilla/5.0 (iPhone; CPU iPhone OS 18_6 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/26.1 Mobile/15E148 Safari/604.1')})()`);
  check('an iPhone is named', names === 'Safari 26.1, iOS 18.6', names);
  }
  // Builds are random bytes here; the fake emulator starts with anything.
  const builds = (names, list, as = '') => {
    for (const [n, size] of Object.entries(names)) browser.serve[`${list}/${n}.bin`] = randomBytes(size);
    const file = n => ({ url: n + '.bin', size: browser.serve[`${list}/${n}.bin`].length, sha256: createHash('sha256').update(browser.serve[`${list}/${n}.bin`]).digest('hex') });
    return { id: 'b1', title: 'Rockbox dev', date: '2026-12-23', kind: 'dev', source: 'https://example.com/', branch: 'master', commit: '0123456789ab',
      files: { yp3: { ...file('yp3' + as), full: file(`yp3${as}-full`) }, yp4: { ...file('yp4' + as), full: file(`yp4${as}-full`) } } };
  };
  const text = id => js(`document.getElementById('${id}').textContent`);
  const kept = () => js(`[...document.querySelectorAll('#kept li')].map(l=>l.textContent.replace(/\\s+/g,' ').trim())`);
  const idle = () => until(`document.getElementById('keep-progress').hidden`, 'the end of keeping');
  const inRow = () => js(`(b=>b.dataset.state+': '+b.innerText.trim())(document.querySelector('#list-dev .keep'))`), keepRow = () => js(`document.querySelector('#list-dev .keep').click()`);
  const sheet = async id => { await js(`for(const d of document.querySelectorAll('dialog[open]'))d.close()`); await js(`document.getElementById('${id}').click()`); await sleep(300); };
  if (PART === 'keep') {
    const one = builds({ yp3: 3.5e6, 'yp3-full': 5e6, yp4: 2.2e6, 'yp4-full': 2.5e6 }, '/fake');
    const list = b => { browser.serve['/fake/builds.json'] = JSON.stringify({ builds: b }); };
    list([one]);
    await go('?fake&player=yp3'); await sheet('open-more');
    check('it says what there is to keep', (await text('keep-all')) === 'Keep all' && (await text('keep-all-what')) === 'Quick copies, 5.7 MB', [await text('keep-all'), await text('keep-all-what')]);
    check('no iPhone advice elsewhere', await js(`document.getElementById('install-first').hidden`));
    await sheet('open-picker'); check('a build is kept in its row', await inRow() === 'away: Keep', await inRow());
    browser.cut['/fake/yp3.bin'] = 2.5e6;               // breaks off once, and goes on by itself
    await keepRow(); await sleep(200); await idle(); await sleep(200);
    check('a download that breaks off goes on where it was', browser.ranges.length === 1 && browser.ranges[0] >= 1e6, browser.ranges);
    let k = await kept(); check('and is kept', k.length === 1 && k[0].includes('Quick copy · 3.5 MB') && await inRow() === 'kept: Kept', [k, await inRow()]);
    await sheet('open-more'); check('one of two: the rest', await text('keep-all') === 'Keep all' && await text('keep-all-what') === 'Quick copies, 2.2 MB to go', await text('keep-all-what'));
    await js(`document.getElementById('kept-all').open=true;document.getElementById('kept').scrollIntoView()`); await shot('kept');

    // stopped by hand, and the page closed: what came so far stays, and says so
    browser.cut['/fake/yp4.bin'] = 1.5e6; browser.ranges.length = 0;
    await js(`document.getElementById('keep-all').click()`); await until(`document.getElementById('keep-what').textContent.includes('1.5 of')`, 'part of it');     // 1.0 may be just short of a stored piece
    await js(`document.getElementById('keep-stop').click()`); await idle(); await sleep(200);
    k = await kept(); check('a stopped download says it is not finished', k.some(x => x.includes('YP4') && x.includes('Not finished: 1.0 of 2.2 MB') && !x.includes('Play')), k);
    await go('?fake&player=yp4'); await sheet('open-picker'); check('in its row too', await inRow() === 'begun: Continue', await inRow());
    await sheet('open-more'); check('and the button goes on with it', await text('keep-all') === 'Continue', await text('keep-all'));
    browser.ranges.length = 0;
    await js(`document.getElementById('keep-all').click()`); await sleep(200); await idle(); await sleep(200);
    check('from there after a reload too', browser.ranges.length === 1 && browser.ranges[0] === 1 << 20, browser.ranges);
    k = await kept(); check('both are kept', k.length === 2 && k.every(x => x.includes('Play')) && await text('keep-all') === 'All kept', k);
    const next = { ...builds({ yp3b: 1.5e6, 'yp3b-full': 1.6e6, yp4b: 1.2e6, 'yp4b-full': 1.3e6 }, '/fake', 'b'), id: 'b2', date: '2026-12-24' };
    list([next, one]); await go('?fake&player=yp4'); await sheet('open-more'); check('newer ones are out: an update', await text('keep-all') === 'Update' && await text('keep-all-what') === 'Quick copies, 2.7 MB', [await text('keep-all'), await text('keep-all-what')]);
    list([one]); await go('?fake&player=yp4'); await sheet('open-picker');

    // a damaged download never counts
    browser.serve['/fake/yp4-full.bin'][99] ^= 1;
    await js(`(()=>{const c=document.getElementById('keep-full');c.checked=true;c.dispatchEvent(new Event('change',{bubbles:true}))})()`); await sleep(200);
    await keepRow(); await sleep(200); await idle(); await sleep(200);
    k = await kept(); check('a damaged download is thrown away', k.length === 2 && (await text('keep-note')).includes('damaged') && await js(`!document.getElementById('row-note').hidden`), [k, await text('keep-note')]);

    // gone from the page: still here
    list([]);
    await go('?fake&player=yp4'); browser.requests.length = 0;
    await tap('#start'); await until(`document.getElementById('start').hidden`, 'running');
    check('a kept build outlives the list, and starts without a download', !browser.requests.some(r => r.endsWith('.bin')), browser.requests);
    await sheet('open-picker'); await keepRow(); await sleep(100); check('Kept, tapped, asks', await inRow() === 'kept: Delete?', await inRow());
    await sheet('open-more');
    await js(`document.querySelector('#kept .delete').click()`); await sleep(200);
    check('Delete asks first', (await kept()).length === 2);
    await js(`document.querySelector('#kept .delete').click()`); await until(`document.querySelectorAll('#kept li').length < 2`, 'the build deleted');
    k = await kept(); check('then deletes', k.length === 1, k);

    // no room
    list([one]); browser.serve['/fake/yp4-full.bin'][99] ^= 1;
    await go('?fake&player=yp4'); await js(`navigator.storage.estimate=async()=>({usage:9e6,quota:10e6})`); await sheet('open-more');
    await js(`(()=>{const c=document.getElementById('keep-full');c.checked=true;c.dispatchEvent(new Event('change',{bubbles:true}))})()`); await sleep(200);
    await js(`document.getElementById('keep-all').click()`); await sleep(200); await idle(); await sleep(200);
    check('no room: it says so', (await text('keep-note')).startsWith("There isn't enough room"), await text('keep-note'));
    check('and how much there is', (await text('keep-room')).includes('uses 9 MB here; 1 MB more'), await text('keep-room'));
    await js(`document.getElementById('keeping').scrollIntoView()`); await shot('keep-full');
    errors.length = 0;          // those failures are in the console
  }
  if (PART === 'offline') {
    const list = builds({ yp3: 1.5e6, 'yp3-full': 1.6e6, yp4: 1.2e6, 'yp4-full': 1.3e6 }, '');
    browser.serve['/builds.json'] = JSON.stringify({ builds: [list] });
    browser.serve['/version.js'] = version();
    await go('?player=yp4'); await js(`document.getElementById('open-picker').click();document.getElementById('list-dev').querySelector('a').click()`);
    browser.down = true;
    await go(''); check('the page starts without a connection, with the last build', await js(`document.getElementById('build-name').textContent==='YP4' && document.getElementById('build-sub').textContent==='Dev · 23 Dec'`), [await text('build-name'), await text('build-sub')]); await shot('offline-first');
    await tap('#start'); await until(`document.getElementById('start').classList.contains('error')`, 'an error');
    check('a build that is not here says why', /connection/i.test(await text('start-sub')), await text('start-sub'));
    browser.down = false;

    // a new version waits for the next visit, and is all there or not there
    const css = await readFile(new URL('../web/style.css', import.meta.url), 'utf8');
    const old = version(), id = /"version": "(\w+)"/.exec(old)[1], css2 = css + '/* new */';
    const hash = t => createHash('sha256').update(t).digest('hex');
    browser.serve['/version.js'] = old.replace(id, 'second').replace(hash(css), hash(css2));
    const names = () => js(`caches.keys().then(k=>k.filter(x=>x.startsWith('shell-')).join())`);
    const update = () => js(`navigator.serviceWorker.getRegistration().then(r=>r.update()).then(()=>1,()=>0)`);
    await go(''); await update(); await sleep(1500);
    await go(''); check('a half-published version is not taken', await js(`fetch('style.css').then(r=>r.text()).then(t=>!t.includes('/* new */'))`) && (await names()).includes(id), await names());
    browser.serve['/style.css'] = css2; browser.serve['/version.js'] += '\n';
    await update(); await sleep(1500);
    check('a new version waits while the page is open', await js(`fetch('style.css').then(r=>r.text()).then(t=>!t.includes('/* new */'))`));
    // At once, or when the browser has let the old one go: then the page is
    // usable meanwhile, and loads again before a player starts.
    await go(''); check('the page is there while it changes over', true);
    await until(`caches.keys().then(k=>k.filter(x=>x.startsWith('shell-')).join()==='shell-second')`, 'the new version', 45);
    await until(`navigator.serviceWorker.controller?.state==='activated'`, 'its worker');
    check('the next visit has it', await js(`fetch('style.css').then(r=>r.text()).then(t=>t.includes('/* new */'))`) && await names() === 'shell-second', await names());
    check('still isolated', await js('crossOriginIsolated'));

    // and late for sure: another tab's request keeps the old worker busy
    browser.serve['/version.js'] = browser.serve['/version.js'].replace('second', 'third');
    await update(); await sleep(1500);
    browser.held = '/held';
    const { targetId } = await cdp('Target.createTarget', { url: browser.base + 'held' }); await sleep(300);
    await go('?player=yp4');
    check('the page goes on with the old version', (await names()).includes('shell-second'), await names());
    browser.release(); await until(`caches.keys().then(k=>!k.includes('shell-second'))`, 'the change', 45); await sleep(300);
    await cdp('Target.closeTarget', { targetId });
    await tap('#start'); await until(`document.getElementById('start-title').textContent.startsWith('Updated. Tap again')`, 'the word of it');
    check('Start loads the page again and says so', (await text('start-sub')).length > 0 && await js('crossOriginIsolated')); await shot('updated');
    errors.length = 0;
  }
  if (PART === 'wide') {
  await size(844, 390, 3, true); await go('?fake&player=yp3'); await sleep(200); let g = await geometry();
  check('phone on its side fits', Math.abs(g.scale - Math.round(g.scale)) < .001 && !g.scroll && g.bottom >= 0, g); await tap('#start'); await sleep(700); await shot('landscape');
  for (const p of ['yp3', 'yp4', 'm7', 'd30', 'ts17', 'ts28']) { await size(1280, 800, 1, false); await go('?fake&player=' + p); await sleep(200); g = await geometry(); check(`desktop ${p} fits, scale ${g.scale}`, g.scale > 1 && Number.isInteger(g.scale) && !g.scroll && g.bottom >= 0, g); await js(`document.getElementById('start').click()`); await sleep(1500); await shot('desktop-' + p);
    const glass = await js(`(()=>{const r=parseFloat(getComputedStyle(document.getElementById('screen')).borderRadius)||0;return {radius:r*devicePixelRatio,hidden:document.getElementById('glass').hidden}})()`);
    check(`${p}'s corners`, p === 'yp4' ? glass.radius === 64 * g.scale && !glass.hidden : !glass.radius && glass.hidden, glass);
    if (p === 'yp4') {
      const off = await js(`(()=>{document.getElementById('corners').click();return getComputedStyle(document.getElementById('screen')).borderRadius})()`);
      check('the whole picture on request', off === '0px', off); await shot('desktop-yp4-whole');
      await go('?fake&player=yp4'); check('and it stays so', !await js(`document.getElementById('corners').checked`));
    }
  }
  }
  if (PART === 'real') {
  // The screens at their real size; an iPhone 12 has 460 pixels an inch, 3 to a CSS pixel.
  const SIZES = { yp3: [128, 160, 1.8], 'yp3-t28m': [240, 320, 2.8], yp4: [240, 296, 2.01], m7: [128, 160, 1.8], ts17: [128, 160, 1.8], ts28: [240, 320, 2.5] };
  const device = async (iPhone, width, height, dpr, screenWidth = width, screenHeight = height) => {
    await cdp('Emulation.setUserAgentOverride', { userAgent: iPhone ? 'Mozilla/5.0 (iPhone; CPU iPhone OS 18_5 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/18.5 Mobile/15E148 Safari/604.1' : 'Mozilla/5.0 (X11; Linux x86_64) Chrome/140.0' });
    await size(width, height, dpr, true);
    await cdp('Emulation.setDeviceMetricsOverride', { width, height, deviceScaleFactor: dpr, mobile: true, screenWidth, screenHeight }); };
  const is = async () => js(`(()=>{const r=document.getElementById('screen').getBoundingClientRect(),a=document.documentElement;return {w:r.width,h:r.height,scroll:a.scrollHeight>innerHeight||a.scrollWidth>innerWidth,controls:innerHeight-document.getElementById('controls').getBoundingClientRect().bottom,note:!document.getElementById('size-note').hidden}})()`);
  const wants = (p, perInch) => SIZES[p].slice(0, 2).map(v => v * SIZES[p][2] * perInch / Math.hypot(SIZES[p][0], SIZES[p][1]));
  const right = (g, p, perInch) => { const [w, h] = wants(p, perInch); return Math.abs(g.w - w) < .5 && Math.abs(g.h - h) < .5; };
  await device(true, 390, 844, 3); await go('?fake&player=yp3-t28m');
  await js(`document.getElementById('open-more').click();document.getElementById('real-size').scrollIntoView({block:'center'})`); await sleep(100); await tap('#real-size'); await shot('real-picker');
  check('an iPhone needs no card', await js(`document.getElementById('real-size').checked && !document.getElementById('card-dialog').open`));
  for (const p of Object.keys(SIZES)) {
    await go('?fake&player=' + p); await sleep(200); const g = await is();
    check(`${p}: ${g.w.toFixed(0)} by ${g.h.toFixed(0)} CSS pixels, kept over a visit`, right(g, p, 460 / 3) && !g.scroll && g.controls >= 0 && !g.note, [g, wants(p, 460 / 3)]);
    await tap('#start'); await sleep(500); await shot('real-' + p);
  }
  await go('?fake&player=ts28'); await tap('#start'); await sleep(500); await js(spy);
  await touch('touchStart', await at('#screen', 200.5 / 240, 300.5 / 320)); await sleep(60); await touch('touchEnd');
  const log_ = await log(); check('a finger is where it points', log_.startsWith('t0:200,300'), log_);
  check('no word of the mini on an iPhone 12', await js(`document.getElementById('real-mini').hidden`));
  await device(true, 375, 812, 3); await go('?fake&player=yp4'); await sleep(200);
  check('where it may be a mini, a word of Adjust', !await js(`document.getElementById('real-mini').hidden`) && right(await is(), 'yp4', 152.7));
  await device(true, 339, 734, 3, 390, 844); await go('?fake&player=yp4'); await sleep(200);
  check('a page shown at 115% has it smaller', right(await is(), 'yp4', 460 / 3 / (390 / 339)), await is());
  await device(true, 844, 340, 3, 390, 844); await go('?fake&player=yp3-t28m'); await sleep(200); const wide = await is();
  check('it says where there is no room', wide.note && wide.w < wants('yp3-t28m', 460 / 3)[0], wide); await shot('real-no-room');

  await js('localStorage.clear()'); await device(false, 412, 915, 2.625); await go('?fake&player=yp4'); await sleep(200); const before = await is();
  const click = id => js(`document.getElementById('${id}').click()`), open = () => js(`document.getElementById('card-dialog').open`);
  await click('real-size'); await sleep(100); check('another display asks for a card', await open()); await shot('real-card');
  await js(`document.querySelector('#card-dialog [data-answer=""]').click()`); await sleep(100);
  check('and stays as it was without', !await open() && !await js(`document.getElementById('real-size').checked`) && (await is()).w === before.w);
  await click('real-size'); await sleep(100);
  const card = () => js(`(()=>{const r=document.getElementById('card-outline').getBoundingClientRect();return {w:r.width,h:r.height,x:r.x,y:r.y}})()`);
  const first = await card(), low = { x: 206, y: first.y + first.h - 4 };
  await touch('touchStart', low); for (const d of [20, 40, 60]) await touch('touchMove', { x: low.x, y: low.y + d }); await touch('touchEnd');
  const larger = await card();
  check('the outline follows the finger, in the card\'s shape', Math.abs(larger.y + larger.h - first.y - first.h - 60) < 1 && Math.abs(larger.h / larger.w - 85.6 / 53.98) < .02, [first, larger]);
  await click('card-smaller'); await click('card-larger');
  await js(`document.querySelector('#card-dialog [data-answer="fits"]').click()`); await sleep(100);
  const perInch = larger.h / (85.6 / 25.4), fitted = await is();
  check('the screen has the size the card gave', right(fitted, 'yp4', perInch), [fitted, perInch]);
  await go('?fake&player=yp4'); await sleep(200); check('and keeps it', right(await is(), 'yp4', perInch));
  await click('real-size'); await sleep(50); check('off again: as before', (await is()).w === before.w);
  }
  check('no errors in the console', !errors.length, errors);
} catch (e) { browser.failed++; console.log('FAIL', e, errors); }
await finish();
