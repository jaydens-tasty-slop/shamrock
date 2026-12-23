// A stand-in with the real emulator's interface (docs/interface.md): a test picture
// that shows its keys and touches, and a tone while a key is held.
import { PLAYERS } from '../players.js';

export async function createEmulator({ player, file, onAudio, onStatus, onExit }) {
  const { width: W, height: H } = PLAYERS[player].screen;
  for (let i = 1; i <= 5; i++) {
    onStatus({ stage: 'Unpacking', progress: i / 5 });
    await new Promise(r => setTimeout(r, 60));
  }
  const canvas = document.createElement('canvas');
  canvas.width = W; canvas.height = H;
  const g = canvas.getContext('2d', { willReadFrequently: true });
  const pixels = new Uint16Array(W * H), keys = new Set(), touches = new Map();
  const RATE = 44100, CHUNK = 20;
  let running = true, ms = 0, last = performance.now(), n = 0, phase = 0, due = 0;

  const timer = setInterval(() => {
    const now = performance.now(), dt = Math.min(now - last, 200);
    last = now;
    if (!running) return;
    ms += dt * 0.6;                       // pretend to run at 60 %
    for (due += dt; due >= CHUNK; due -= CHUNK) {
      const s = new Int16Array(2 * RATE * CHUNK / 1000);
      for (let i = 0; i < s.length; i += 2) {
        s[i] = s[i + 1] = keys.size ? 4000 * Math.sin(phase) : 0;
        phase += 2 * Math.PI * 440 / RATE;
      }
      onAudio(s, RATE);
    }
  }, 10);

  return {
    frame() {
      if (!running) return null;
      n++;
      g.fillStyle = '#101318'; g.fillRect(0, 0, W, H);
      ['#fff', '#ff0', '#0ff', '#0f0', '#f0f', '#f00', '#00f'].forEach((c, i) => {
        g.fillStyle = c; g.fillRect(Math.round(i * W / 7), 14, Math.ceil(W / 7), 26);
      });
      // One-pixel stripes: uneven widths here mean the scaling isn't whole-number.
      for (let x = 0; x < W; x += 2) { g.fillStyle = '#ddd'; g.fillRect(x, 42, 1, 10); }
      g.strokeStyle = '#6cf'; g.strokeRect(.5, .5, W - 1, H - 1);
      g.fillStyle = '#8f8'; g.fillRect((n * 2) % (W - 12), H - 16, 12, 12);
      g.fillStyle = '#fff'; g.font = '10px monospace';
      g.fillText('TEST PICTURE', 6, 11);
      g.fillText(file.name.slice(0, 20), 6, 66);
      g.fillText('keys: ' + ([...keys].join(' ') || '-'), 6, 82);
      g.fillText('touch: ' + ([...touches.values()].map(t => t.join(',')).join(' ') || '-'), 6, 98);
      for (const [x, y] of touches.values()) {
        g.strokeStyle = '#fc2'; g.beginPath(); g.arc(x, y, 14, 0, 7); g.stroke();
      }
      const d = g.getImageData(0, 0, W, H).data;
      for (let i = 0, j = 0; i < pixels.length; i++, j += 4)
        pixels[i] = (d[j] & 0xf8) << 8 | (d[j + 1] & 0xfc) << 3 | d[j + 2] >> 3;
      return { width: W, height: H, pixels, cornerRadius: player === 'yp4' ? 64 : 0 };
    },
    key(name, down) { down ? keys.add(name) : keys.delete(name); },
    touch(id, x, y, down) { down ? touches.set(id, [x, y]) : touches.delete(id); },
    stats: () => ({ instructions: ms * 56000, guestMs: ms, idleMs: 0, underruns: 0, percent: 100 }),
    saveCard: async () => [],
    pause() { running = false; },
    resume() { running = true; },
    stop() { clearInterval(timer); onExit({ reason: 'stopped' }); },
  };
}

export async function speedTest() {
  await new Promise(r => setTimeout(r, 300));
  return { arithmetic: 81, filter: 58, branches: 43 };
}
