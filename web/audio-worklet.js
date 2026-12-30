// Plays 16-bit stereo chunks of any size and rate, resampled to the output's.
class Player extends AudioWorkletProcessor {
  constructor() {
    super();
    this.q = []; this.frames = 0; this.pos = 0; this.primed = false;
    this.port.onmessage = ({ data }) => {
      if (data.flush) { this.q = []; this.frames = 0; this.pos = 0; this.primed = false; return; }
      this.rate = data.rate;
      this.q.push(data.samples);
      this.frames += data.samples.length >> 1;
      // More than half a second behind: drop the oldest, so sound keeps up with the picture.
      while (this.frames > this.rate / 2 && this.q.length > 1) this.drop();
    };
  }
  drop() { this.frames -= this.q.shift().length >> 1; this.pos = 0; }
  process(_, [out]) {
    const L = out[0], R = out[1] || out[0];
    if (!this.primed && this.frames > (this.rate || 44100) * 0.08) this.primed = true;
    if (!this.primed) return true;
    const step = this.rate / sampleRate;
    for (let i = 0; i < L.length; i++) {
      while (this.q.length && this.pos >= this.q[0].length >> 1) {
        const n = this.q[0].length >> 1;
        this.pos -= n; this.frames -= n; this.q.shift();
      }
      if (!this.q.length) { this.pos = 0; this.frames = 0; this.primed = false; break; }
      const a = this.q[0], k = Math.floor(this.pos), f = this.pos - k, last = 2 * k + 2 >= a.length;
      const b = last ? this.q[1] || a : a, bi = last ? (this.q[1] ? 0 : 2 * k) : 2 * k + 2;
      L[i] = (a[2 * k] + (b[bi] - a[2 * k]) * f) / 32768;
      R[i] = (a[2 * k + 1] + (b[bi + 1] - a[2 * k + 1]) * f) / 32768;
      this.pos += step;
    }
    return true;
  }
}
registerProcessor('player', Player);

// What the device's microphone hears, in pieces of 16-bit samples
const PIECE = 512;
class Microphone extends AudioWorkletProcessor {
  constructor() { super(); this.piece = new Int16Array(PIECE); this.n = 0; this.port.onmessage = () => { this.over = true; }; }
  process([[heard]]) {
    if (!heard || this.over) return !this.over;
    for (const v of heard) {
      this.piece[this.n++] = Math.max(-32768, Math.min(32767, Math.round(v * 32768)));
      if (this.n < PIECE) continue;
      this.port.postMessage(this.piece, [this.piece.buffer]);
      this.piece = new Int16Array(PIECE); this.n = 0;
    }
    return true;
  }
}
registerProcessor('microphone', Microphone);
