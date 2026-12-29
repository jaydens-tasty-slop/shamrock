// The page on a host too slow for the player: the player's CPU gets slower, its
// clock doesn't. node test/slow.mjs PLAYER PACKAGE.tar.xz
import { readFile } from 'node:fs/promises';

const [player, file] = process.argv.splice(2, 2);
process.argv[3] = 'slow ' + player;
const { browser, errors, js, sleep, check, size, go, tap, until, finish } = await import('./browser.mjs');
// Guest instructions a second, at most: well under what booting asks for. The
// YP3's chip runs from slow flash, so it asks for less.
const HOST = player === 'ts28' ? 8e6 : 3e6;
const PACKAGE = await readFile(file);
browser.serve['/builds.json'] = JSON.stringify({ builds: [{ id: 'dev', title: 'Rockbox', date: '2026-12-22', kind: 'dev',
  branch: 'master', commit: '0123456789abcdef', source: 'https://example.com/', files: { [player]: { url: 'dev.tar.xz', size: PACKAGE.length } } }] });
browser.serve['/dev.tar.xz'] = PACKAGE;
const worker = await readFile(new URL('../web/emu/worker.js', import.meta.url), 'utf8');
const slow = worker.replace('x = (await load()).instance.exports;', `x = { ...(await load()).instance.exports };
  const run = x.run;
  x.run = ms => {
    const from = x.instructions(), began = performance.now(), on = run(ms);
    const until = began + (x.instructions() - from) / ${HOST} * 1000;
    while (performance.now() < until);
    return on;
  };`);
if (slow === worker) throw new Error('worker.js no longer starts as this test expects');
browser.serve['/emu/worker.js'] = slow;

try {
  await size(390, 844, 3, true);
  await go('?player=' + player);
  await js(`document.getElementById('show-speed').click()`);
  await tap('#start');
  await until(`document.getElementById('start').hidden`, 'started');
  const seen = [];
  for (let s = 0; s < 30; s++) {
    await sleep(1000);
    const [, speed, cpu] = (await js(`document.getElementById('speed').textContent`)).match(/(\d+)% speed(?: · CPU (\d+)%)?/) ?? [];
    if (speed) seen.push([+speed, +(cpu ?? 100)]);
  }
  const lowest = Math.min(...seen.map(s => s[1])), clock = seen.map(s => s[0]).sort((a, b) => a - b);
  check('the CPU gets slower: ' + lowest + '%', lowest < 80);
  check('the clock keeps its pace: ' + clock[clock.length >> 1] + '%', clock[clock.length >> 1] >= 95, seen.join(' '));
  check('it is back at full speed once the menu is still', seen.slice(-3).every(s => s[1] === 100), seen.join(' '));
  check('no errors in the console', !errors.length, errors);
  if (process.env.SEEN) console.log(seen.join(' '));
} catch (e) { browser.failed++; console.log('slow: FAIL', e, errors); }
await finish();
