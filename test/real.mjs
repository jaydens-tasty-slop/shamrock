// The page with the real emulator and a real release (web/builds.json):
// node test/real.mjs [screenshot folder]. The parts run at the same time.
import { spawn, spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { readFile } from 'node:fs/promises';
import path from 'node:path';

const OUT = process.argv[2] || '', PART = process.argv[3];
const ROOT = path.resolve(import.meta.dirname, '..');
if (!PART) {
  const made = spawnSync('python3', [path.join(ROOT, 'test/real_package.py')], { stdio: 'inherit' });
  if (made.status) process.exit(1);
  const codes = await Promise.all(['keys', 'sound', 'file', 'card', 'speed', 'list', 'offline'].map(p => new Promise(done =>
    spawn(process.execPath, [import.meta.filename, OUT, p], { stdio: 'inherit' }).on('exit', done))));
  process.exit(codes.some(c => c) ? 1 : 0);
}
const { browser, errors, js, sleep, until, check, size, shot, go, at, touch, tap, picture, still, boot, finish } = await import('./browser.mjs');
const { version } = await import('./server.mjs');
const PACKAGE = await readFile(path.join(ROOT, 'build/real.tar.xz'));
browser.serve['/builds.json'] = JSON.stringify({ builds: [{ id: 'real', title: 'Rockbox', date: '2026-12-22', kind: 'release',
  source: 'https://example.com/', files: { yp3: { url: 'real.tar.xz', size: PACKAGE.length } } }] });
browser.serve['/real.tar.xz'] = PACKAGE;

const PAD = { up: [.5, .1], down: [.5, .9], left: [.1, .5], right: [.9, .5], select: [.5, .5] };
async function press(...names) {
  const points = [];
  for (const n of names) points.push(await at('.pad', ...PAD[n]));
  await touch('touchStart', ...points); await sleep(120); await touch('touchEnd');
  return still();
}
const home = () => press('up', 'left');
// Counts the sound the page hands to its player, by listening on the way.
const listen = `(()=>{window.__sound=[];const p=MessagePort.prototype,o=p.postMessage;p.postMessage=function(m,...r){if(m?.samples)__sound.push([m.rate,m.samples.slice()]);return o.call(this,m,...r)}})()`;
const heard = () => js(`(()=>{const all=__sound.splice(0);let frames=0,ups=0,max=0,last=0,rate=0;for(const [r,s] of all){rate=r;for(let i=0;i<s.length;i+=2){const v=s[i];if(last<0&&v>=0)ups++;last=v;max=Math.max(max,Math.abs(v));frames++}}return{rate,frames,max,hz:frames?ups*rate/frames:0}})()`);

// Test files for the card, of which the YP3 can use the first only.
if (PART === 'offline') {
  const sha256 = b => createHash('sha256').update(b).digest('hex'), text = Buffer.from('onetwo');
  browser.serve['/extras.bin'] = text;
  browser.serve['/version.js'] = version();
  browser.serve['/builds.json'] = JSON.stringify({ extras: { url: 'extras.bin', size: 6, sha256: sha256(text), credits: 'none', files: [
    { path: 'AAA/one.txt', size: 3, type: 'music' }, { path: 'BBB/two.epub', size: 3, type: 'book', needs: '.rockbox/rocks/apps/none.rock' }] },
  builds: [{ id: 'real', title: 'Rockbox', date: '2026-12-22', kind: 'release', source: 'https://example.com/',
    files: { yp3: { url: 'real.tar.xz', size: PACKAGE.length, sha256: sha256(PACKAGE) } } }] });
}

// The build list as it is published, not the test's own package.
if (PART === 'list') browser.serve = {};

try {
  await size(390, 844, 3, true);
  await go('?player=yp3');
  if (PART === 'keys') {
    await js(`document.getElementById('show-speed').click()`);
    await boot();
    await shot('real-welcome');
    const welcome = await picture(), menu = await home();
    await shot('real-menu');
    check('Home (two keys) leaves the welcome screen', menu !== welcome);
    const down = await press('down');
    check('Down moves', down !== menu);
    check('Up moves back', await press('up') === menu);
    check('Select opens Files', await press('select') !== menu);
    check('two fingers, Up and Left, are Home too', await press('up', 'left') === menu);
    await tap('#pause'); await sleep(200);
    const at1 = await picture(); await sleep(1500);
    check('Pause stops the picture', await picture() === at1 && await js(`document.getElementById('start-title').textContent === 'Paused'`));
    await tap('#start'); await sleep(300);
    const a = await still(), b = await press('down');
    check('it goes on after a pause', a !== b);
    await sleep(1500);
    const speed = await js(`document.getElementById('speed').textContent`);
    check('speed: ' + speed, /(9\d|10\d)% speed/.test(speed), speed);
  }
  if (PART === 'sound') {
    await js(listen);
    await boot(); await home();
    await press('select'); await shot('real-files');
    await touch('touchStart', await at('.pad')); await sleep(120); await touch('touchEnd');
    await sleep(3000); await heard(); await sleep(3000);
    const s = await heard();
    await shot('real-playing');
    check('a tone plays at the right pitch and speed', Math.abs(s.hz - 440) < 5 && s.frames > s.rate * 2.7 && s.frames < s.rate * 3.4 && s.max > 100, s);
    await tap('#pause'); await sleep(300); await heard(); await sleep(1000);
    check('Pause is silent', (await heard()).frames === 0);
    await tap('#start'); await sleep(500); await heard(); await sleep(2000);
    const again = await heard();
    check('it plays on after a pause', Math.abs(again.hz - 440) < 5 && again.frames > again.rate * 1.7, again);
  }
  if (PART === 'speed') {
    await boot();
    await tap('#open-more'); await js(`document.getElementById('speed-test').click()`); await sleep(500);
    for (let i = 0; i < 20 && !await js(`document.querySelectorAll('.result').length`); i++) await sleep(1000);
    const text = await js(`document.getElementById('speed-dialog').innerText`);
    check('the speed test answers: ' + text.split('\n').slice(1, 8).join(' '), await js(`document.querySelectorAll('.result').length === 3`), text);
    await shot('real-speed');
    await js(`document.getElementById('close-speed').click()`); await sleep(300);
    check('the player goes on afterwards', await js(`document.getElementById('start').hidden`));
  }
  if (PART === 'offline') {
    await tap('#open-picker'); await sleep(300);
    await tap('#list-release .keep');
    await until(`document.querySelector('#list-release .keep').dataset.state==='kept'&&document.getElementById('keep-progress').hidden`, 'the build kept', 60);
    browser.down = true;
    // Rockbox drops keys that come while it still draws its welcome screen
    const files = async () => { await go('?player=yp3'); await boot(); await sleep(1000); const first = await picture(), menu = await home(); return [first, menu, await press('select')]; };
    const [first, menu, without] = await files(); await shot('real-offline');
    check('a kept build runs without a connection', first !== menu && menu !== without);
    browser.down = false;
    await go('?player=yp3'); await tap('#open-more'); await sleep(300);
    await js(`document.getElementById('extras-add').click()`);
    await until(`!document.getElementById('more-sheet').open`, 'the test files');
    browser.down = true;
    const [, again, withFiles] = await files();
    check('test files are on the card, also without a connection', again === menu && withFiles !== without); await shot('real-offline-extras');
    errors.length = 0;
  }
  if (PART === 'list') {
    check('the start says how big the download is', /, \d+\.\d MB$/.test(await js(`document.getElementById('start-sub').textContent`)));
    await boot();
    console.log(`list: a first visit downloads ${(browser.sent / 1e6).toFixed(1)} MB`);
    check('a first visit stays under 10 MB', browser.sent < 10e6, browser.sent);
    await tap('#open-picker'); await sleep(200); await shot('real-list');
    await js(`document.getElementById('keep-full').click()`); await tap('#list-release a');
    check('everything can be had too', await js(`location.search.includes('full')`));
    await boot(); await home(); await shot('real-full');
    check('the full build boots', await js(`document.getElementById('start').hidden`));
  }
  if (PART === 'card') {
    const downloads = () => browser.requests.filter(r => r.endsWith('/real.tar.xz')).length;
    const pieces = () => js(`new Promise(ok=>{const o=indexedDB.open('shamrock',1);o.onupgradeneeded=()=>o.result.createObjectStore('pieces');o.onsuccess=()=>{const q=o.result.transaction('pieces').objectStore('pieces').count();q.onsuccess=()=>{o.result.close();ok(q.result)}}})`);
    await boot();
    const welcome = await picture();
    await home(); await press('down');
    await home(); await sleep(5000);
    await tap('#pause'); await sleep(500);
    const kept = await pieces();
    check(`the card is kept: ${kept} pieces`, kept > 0);
    await go('?player=yp3'); await boot(); await shot('real-kept');
    check('after a reload the welcome screen is not back', await picture() !== welcome);
    check('the build was downloaded once', downloads() === 1, downloads());
    await tap('#open-more'); await sleep(200); await shot('real-picker');
    await js(`document.getElementById('reset-card').scrollIntoView()`); await shot('real-picker-reset');
    await js(`document.getElementById('reset-card').click()`);
    check('Reset asks first', await js(`document.getElementById('more-sheet').open`) && await pieces() === kept);
    await js(`document.getElementById('reset-card').click()`);
    await until(`!document.getElementById('more-sheet').open`, 'the card reset');
    check('Reset erases it', await pieces() === 0);
    await boot();
    check('then it starts like new', await picture() === welcome);
  }
  if (PART === 'file') {
    await js(`(async()=>{const b=await(await fetch('real.tar.xz')).blob();const d=new DataTransfer();d.items.add(new File([b],'mine.tar.xz'));const i=document.getElementById('file');i.files=d.files;i.dispatchEvent(new Event('change'))})()`);
    await until(`document.getElementById('build-sub').textContent==='mine.tar.xz'`, 'file taken');
    await boot();
    check('a package from this device boots', await js(`document.getElementById('start').hidden`));
    await shot('real-file');
    await js(`(()=>{const d=new DataTransfer();d.items.add(new File(['not a package'],'notes.txt'));const i=document.getElementById('file');i.files=d.files;i.dispatchEvent(new Event('change'))})()`);
    await until(`document.getElementById('build-sub').textContent==='notes.txt'`, 'file taken');
    await tap('#start'); await until(`document.getElementById('start').classList.contains('error')`, 'an error');
    const why = await js(`document.getElementById('start-sub').textContent`);
    check('a wrong file says why: ' + why, why.length > 20);
    errors.length = 0;          // that error is also in the console
  }
  check('no errors in the console', !errors.length, errors);
} catch (e) { browser.failed++; console.log(`${PART}: FAIL`, e, errors); await shot('real-failed-' + PART); }
await finish();
