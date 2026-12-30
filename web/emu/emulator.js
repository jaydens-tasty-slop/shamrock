// SPDX-License-Identifier: GPL-2.0-or-later
// The page's side of the emulator (docs/interface.md): everything happens in worker.js.

const SLOW_MS = 25;             // apart: fewer than 50 refreshes a second
const LONGEST_QUEUE = 60;       // refreshes

export async function createEmulator({ player, file, extras, open, card, settings, air, onAudio, onMicrophone, onStatus, onExit }) {
  const worker = new Worker(new URL('worker.js', import.meta.url), { type: 'module' });
  let totals = { instructions: 0, guestMs: 0, idleMs: 0, underruns: 0, percent: 100, headset: 0 };
  const pictures = [];          // not shown yet
  let asked = 0, waited = 0;
  let listens = false;
  let started = false, ended = false, saves = [];

  const end = reason => {
    if (ended) return;
    ended = true;
    onExit({ reason });
  };
  await new Promise((resolve, reject) => {
    worker.onerror = e => {
      const why = e.message || 'The emulator could not be loaded.';
      reject(new Error(why));
      if (started) end('emulator fault: ' + why);
      worker.terminate();
    };
    worker.onmessage = ({ data: m }) => {
      switch (m.type) {
        case 'status': onStatus({ stage: m.stage, progress: m.progress }); break;
        case 'ready': started = true; resolve(); break;
        case 'error':
          worker.terminate();
          reject(new Error(m.message));
          if (started) end('emulator fault: ' + m.message);
          break;
        case 'tick':
          totals = m.stats;
          if (m.listens !== listens) onMicrophone?.(listens = m.listens);
          if (m.frame) pictures.push(m.frame);
          if (m.audio) onAudio(m.audio, m.rate);
          break;
        case 'exit': end(m.reason); break;
        case 'card': saves.shift()?.(m.changes); break;
      }
    };
    worker.postMessage({ type: 'start', player, file, extras, open, card, settings, air,
      // the player's clock shows local time
      epoch: Math.floor(Date.now() / 1000) - new Date().getTimezoneOffset() * 60 },
      [file.once && file.bytes.buffer, extras?.bytes.buffer].filter(Boolean));     // moved, not copied: they are large
  });

  return {
    // Called at each refresh of this device's screen. Two pictures can come between
    // two of them: the second waits, or the movement would jump. Not for long, and not
    // where the screen is slower than the player's.
    frame() {
      const now = performance.now(), slow = now - asked > SLOW_MS;
      asked = now;
      waited = pictures.length > 1 ? waited + 1 : 0;
      if (slow || waited > LONGEST_QUEUE || pictures.length > 2) pictures.splice(0, pictures.length - 1);
      return pictures.shift() ?? null;
    },
    key(name, down, at = performance.now()) { worker.postMessage({ type: 'key', name, down, at }); },
    touch(id, x, y, down, at = performance.now()) { worker.postMessage({ type: 'touch', id, x, y, down, at }); },
    // a Bluetooth headset beside the player; stats().headset: 1 it waits, 2 linked, 3 it plays
    headset(on) { worker.postMessage({ type: 'headset', on }); },
    // What this device's microphone hears, 16-bit mono as it comes; rate 0: that is all
    microphone(samples, rate) { worker.postMessage({ type: 'microphone', samples, rate }, [samples.buffer]); },
    stats: () => totals,
    pause() { worker.postMessage({ type: 'pause' }); },
    resume() { worker.postMessage({ type: 'resume' }); },
    stop() { worker.terminate(); end('stopped'); },
    saveCard: () => new Promise(resolve => {
      saves.push(resolve);
      worker.postMessage({ type: 'saveCard' });
    }),
  };
}

// How fast the CPU core runs here, in millions of instructions a second:
// { arithmetic, filter, branches }. Takes about 6 s; stop or pause a running
// player first, or both are slower.
export function speedTest() {
  const worker = new Worker(new URL('worker.js', import.meta.url), { type: 'module' });
  return new Promise((resolve, reject) => {
    worker.onerror = e => reject(new Error(e.message || 'The emulator could not be loaded.'));
    worker.onmessage = ({ data: m }) => {
      if (m.type === 'error') reject(new Error(m.message));
      if (m.type === 'speed') {
        const [arithmetic, filter, branches] = m.results;
        resolve({ arithmetic, filter, branches });
      }
    };
    worker.postMessage({ type: 'speedTest' });
  }).finally(() => worker.terminate());
}
