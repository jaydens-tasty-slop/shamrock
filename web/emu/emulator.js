// SPDX-License-Identifier: GPL-2.0-or-later
// The page's side of the emulator (docs/interface.md): everything happens in worker.js.

export async function createEmulator({ player, file, card, onAudio, onStatus, onExit }) {
  const worker = new Worker(new URL('worker.js', import.meta.url), { type: 'module' });
  let latest = null, totals = { instructions: 0, guestMs: 0, idleMs: 0, underruns: 0 };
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
          if (m.frame) latest = m.frame;
          if (m.audio) onAudio(m.audio, m.rate);
          break;
        case 'exit': end(m.reason); break;
        case 'card': saves.shift()?.(m.changes); break;
      }
    };
    worker.postMessage({ type: 'start', player, file, card,
      // the player's clock shows local time
      epoch: Math.floor(Date.now() / 1000) - new Date().getTimezoneOffset() * 60 });
  });

  return {
    frame() {
      const f = latest;
      latest = null;
      return f;
    },
    key(name, down) { worker.postMessage({ type: 'key', name, down }); },
    touch(id, x, y, down) { worker.postMessage({ type: 'touch', id, x, y, down }); },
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
