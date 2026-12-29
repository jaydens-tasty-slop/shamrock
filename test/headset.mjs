// Music from a player to the page's Bluetooth headset, by hand: Bluetooth on, search, connect, play.
//   node test/headset.mjs PACKAGE [screenshot folder]
// PACKAGE: a TS28 dev build or release. The song is one the test makes (ffmpeg).
import { readFile, mkdtemp, rm } from 'node:fs/promises';
import { execFileSync } from 'node:child_process';
import path from 'node:path';
const [PACKAGE, OUT = ''] = process.argv.slice(2);
process.argv.splice(2, 2, OUT, 'headset');
const { browser, cdp, js, sleep, until, check, size, shot, go, at, touch, tap, boot, errors, finish } = await import('./browser.mjs');

const dir = await mkdtemp(path.join(import.meta.dirname, '../build/headset-'));
execFileSync('ffmpeg', ['-v', 'error', '-f', 'lavfi', '-i', 'sine=440:d=60', '-metadata', 'title=A tone', '-af', 'volume=6', path.join(dir, 'a.mp3')]);
const body = await readFile(PACKAGE), song = await readFile(path.join(dir, 'a.mp3'));
await rm(dir, { recursive: true });
browser.serve['/dev.tar.xz'] = body;
browser.serve['/song.bin'] = song;
browser.serve['/builds.json'] = JSON.stringify({ builds: [{ id: 'dev', title: 'dev', date: '2026-12-29', kind: 'dev', source: 'https://example.com/',
  files: { ts28: { url: 'dev.tar.xz', size: body.length } } }],
  extras: { url: 'song.bin', size: song.length, credits: 'https://example.com/', files: [{ path: '/a.mp3', size: song.length, type: 'music' }] } });
// What goes to the loudspeaker: the loudest sample, and how many
await cdp('Page.addScriptToEvaluateOnNewDocument', { source: `window.heard = { most: 0, frames: 0 };
  const post = MessagePort.prototype.postMessage;
  MessagePort.prototype.postMessage = function (m, ...more) { if (m?.samples) { heard.frames += m.samples.length / 2; for (const v of m.samples) heard.most = Math.max(heard.most, v); } return post.call(this, m, ...more); };
  try { localStorage.setItem('shamrock-extras', 'on'); } catch {}` });
const on = (x, y) => at('#screen', x / 240, y / 320);
const press = async (x, y) => { await touch('touchStart', await on(x, y)); await sleep(80); await touch('touchEnd'); await sleep(900); };
const does = () => js(`document.getElementById('headset-does').textContent`);

try {
  await size(390, 844, 3, true);
  await go('?build=dev&player=ts28');
  await boot();
  await tap('#open-more');
  await js(`document.getElementById('headset').scrollIntoView({ block: 'center' })`);
  await tap('#headset');
  await sleep(600);
  await shot('headset-more');
  await tap('#more-sheet .close');
  await sleep(500);
  await press(120, 212);                    // Settings, Bluetooth, on, Scan and Connect
  await press(120, 168);
  await press(120, 80);
  await sleep(1500);
  await press(120, 168);
  await sleep(6000);
  await shot('headset-found');
  await press(120, 80);
  await sleep(4000);
  await shot('headset-connected');
  await press(20, 34);                      // back, back, Files, the song
  await press(20, 34);
  await press(120, 80);
  await shot('headset-files');
  await press(120, 80);
  await sleep(3000);
  await js('heard.most = heard.frames = 0');
  await sleep(5000);
  const heard = await js('heard');
  await shot('headset-plays');
  check('five seconds of sound come out', Math.abs(heard.frames / 44100 - 5) < .5, heard);
  check('it is no silence', heard.most > 100, heard);
  await tap('#open-more');
  await sleep(700);
  check('it comes from the headset', (await does()).startsWith('Playing'), await does());
} catch (e) { check('it went through', false, e.message); await shot('headset-failed'); }
check('no errors', !errors.length, errors);
await finish();
