// Quick presses that reach the emulator's worker late, as after a hiccup of the
// phone: the player still sees each for as long as it was held.
// node test/keys.mjs PACKAGE.tar.xz (a YP3's)
import { readFile } from 'node:fs/promises';

const ROUNDS = 12, HELD = 80;
const sleep = ms => new Promise(done => setTimeout(done, ms));
let send, picture = '', failure;
globalThis.onmessage = null;                    // the worker sets it
globalThis.postMessage = m => {
  if (m.type === 'error' || m.type === 'exit') failure = m.message ?? m.reason;
  if (m.frame) picture = Buffer.from(m.frame.pixels.buffer).toString('latin1');
};
globalThis.fetch = async url => new Response(await readFile(url));
await import('../web/emu/worker.js');
send = data => globalThis.onmessage({ data });

// Down LATE ms after the finger, up in time
async function press(names, late) {
  const at = performance.now();
  await sleep(late);
  for (const name of names) send({ type: 'key', name, down: true, at });
  await sleep(at + HELD - performance.now());
  for (const name of names) send({ type: 'key', name, down: false, at: at + HELD });
  await sleep(700);
}

await send({ type: 'start', player: 'yp3', file: { bytes: await readFile(process.argv[2]) }, epoch: 1766430000 });
await sleep(9000);
await press(['up', 'left'], 0);                 // closes a new card's welcome screen
const home = picture;
let opened = 0, back = 0;
for (let i = 0; i < ROUNDS && !failure; i++) {
  await press(['select'], 0);
  opened += picture !== home;
  await press(['up', 'left'], 50 + i % 3 * 10);
  back += picture === home;
  if (picture !== home) await press(['up', 'left'], 0);
}
const ok = !failure && opened === ROUNDS && back === ROUNDS;
console.log(`keys: ${ok ? 'ok  ' : 'FAIL'} ${back} of ${ROUNDS} late presses of Home seen${opened === ROUNDS ? '' : `, ${opened} lists opened`}${failure ? ': ' + failure : ''}`);
process.exit(ok ? 0 : 1);
