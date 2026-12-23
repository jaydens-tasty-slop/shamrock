// The card's saved changes, on shamrock.wasm itself: boots a package, lets the
// firmware write to its card, puts the changes on a fresh card and checks that
// both cards are the same. node test/card.mjs PACKAGE.tar.xz
import { readFile } from 'node:fs/promises';

const wasm = await WebAssembly.compile(await readFile(new URL('../web/emu/shamrock.wasm', import.meta.url)));
const file = await readFile(process.argv[2]);
const CHUNK = 65536, CARD_MIB = 1024;

async function boot(changes = []) {
  const { exports: x } = await WebAssembly.instantiate(wasm, {
    env: { emscripten_notify_memory_growth() {} },
    wasi_snapshot_preview1: new Proxy({}, { get: () => () => 52 }) });
  x._initialize?.();
  const mem = (p, n) => new Uint8Array(x.memory.buffer, p, n);
  const name = s => { const p = x.shamrock_alloc(s.length + 1); mem(p, s.length + 1).set(Buffer.from(s + '\0')); return p; };
  const p = x.shamrock_alloc(1 << 20);
  x.load_begin(CARD_MIB);
  for (let at = 0; at < file.length; at += 1 << 20) {
    const piece = file.subarray(at, at + (1 << 20));
    mem(p, piece.length).set(piece);
    if (x.load_feed(p, piece.length)) throw new Error('load');
  }
  // more files for the card, as web/emu/worker.js adds them
  const has = path => x.load_has(name(path));
  if (!has('.rockbox/ROCKS/games') || has('.rockbox/rocks/none') || has('extra')) throw new Error('load_has');
  mem(p, 3).set([1, 2, 3]);
  if (x.load_add(name('extra/a.bin'), p, 3) || !has('extra/a.bin')) throw new Error('load_add');
  if (x.start(name('yp3'), 1766430000)) throw new Error('start');
  for (const c of changes) { mem(p, CHUNK).set(c.bytes); x.card_restore(c.index, p); }
  return {
    x,
    run: ms => x.run(x.guest_ms() + ms),
    press(...keys) { for (const d of [1, 0]) { keys.forEach(k => x.key(name(k), d)); this.run(d ? 100 : 700); } },
    changes() { const l = []; for (let i = 0; (i = x.card_next_change(i)) >= 0; i++) l.push({ index: i, bytes: mem(x.card_chunk(i), CHUNK).slice() }); return l; },
    chunk(i) { const q = x.card_chunk(i); return q ? Buffer.from(mem(q, CHUNK)) : Buffer.alloc(CHUNK); },
  };
}
const [a, untouched] = await Promise.all([boot(), boot()]);
let failed = 0;
const check = (what, ok, got = '') => { if (!ok) failed++; console.log(`${ok ? 'ok  ' : 'FAIL'} ${what} ${got}`); };
check('a fresh card has no changes', untouched.changes().length === 0);
a.run(6000); a.press('up', 'left');
for (let i = 0; i < 9; i++) a.press('down');           // Shut Down, which saves the settings
a.press('select'); a.run(8000);
const saved = a.changes();
check('the firmware wrote to the card', saved.length > 0, `${saved.length} pieces`);
check('they are returned once', a.changes().length === 0);
const b = await boot(saved);
check('a restored card has no changes', b.changes().length === 0);
let differ = 0;
for (let i = 0; i < CARD_MIB * 16; i++) differ += !a.chunk(i).equals(b.chunk(i));
check('the restored card is the same', differ === 0, `${differ} pieces differ`);
b.run(6000);
check('it boots from the restored card', b.x.guest_ms() > 5999);
process.exit(failed ? 1 : 0);
