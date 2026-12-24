// Opens every demo (tools/demos.py) with the build its page would take: does the
// plugin show? The emulator itself, without a browser; a picture of each is written.
//   node test/demos.mjs [SITE] [FOLDER]    SITE: an address (https://.../), else web/
import { mkdir, readFile, writeFile } from 'node:fs/promises';
import path from 'node:path';

const site = process.argv[2]?.startsWith('http') ? process.argv[2].replace(/\/*$/, '/') : null;
const OUT = process.argv[site ? 3 : 2] ?? path.join(import.meta.dirname, '../build/demos');
const get = async name => {
  if (!site) return readFile(path.join(import.meta.dirname, '../web', name));
  const r = await fetch(site + name);
  if (!r.ok) throw new Error(`${name}: ${r.status}`);
  return Buffer.from(await r.arrayBuffer());
};
const CARD_MIB = 1024, BOOT_MS = 20000, SOME = .01;    // of the picture
const wasm = await WebAssembly.compile(await get('emu/shamrock.wasm'));
const demos = JSON.parse(await get('demo/demos.json')), { builds } = JSON.parse(await get('builds.json'));
const files = {};
const once = name => files[name] ??= get(name);

// The screen after the start, with the plugin or without one
async function shown({ player, build, open, extras }) {
  const file = await once(builds.find(b => b.id === build).files[player].url);
  const { exports: x } = await WebAssembly.instantiate(wasm, {
    env: { emscripten_notify_memory_growth() {} },
    wasi_snapshot_preview1: new Proxy({}, { get: () => () => 52 }) });
  x._initialize?.();
  const mem = (p, n) => new Uint8Array(x.memory.buffer, p, n);
  const put = bytes => { const p = x.shamrock_alloc(bytes.length); mem(p, bytes.length).set(bytes); return p; };
  const name = s => put(Buffer.from(s + '\0'));
  const check = p => { if (p) { const b = mem(p, 200); throw new Error(Buffer.from(b.subarray(0, b.indexOf(0))).toString()); } };
  x.load_begin(CARD_MIB);
  for (let at = 0; at < file.length; at += 1 << 20) {
    const piece = file.subarray(at, at + (1 << 20)), p = put(piece);
    check(x.load_feed(p, piece.length));
    x.shamrock_dealloc(p);
  }
  if (extras) {
    let at = 0;
    const all = await once(extras.url);
    for (const f of extras.files) check(x.load_add(name(f.path), put(all.subarray(at, at += f.size)), f.size));
  }
  if (open) check(x.load_open(name(open.plugin), name(open.file ?? '')));
  check(x.start(name(player), Math.floor(Date.now() / 1000)));
  for (let ms = 1000; ms <= BOOT_MS; ms += 1000) if (!x.run(ms)) check(x.end_reason());
  const width = x.width(), height = x.height(), p = x.frame();
  if (!p) throw new Error('nothing was drawn');
  return { width, height, light: x.brightness(), pixels: new Uint16Array(x.memory.buffer, p, width * height).slice() };
}

await mkdir(OUT, { recursive: true });
const plain = {};
let failed = 0, none = 0;
for (const [name, demo] of Object.entries(demos)) {
  if (!demo.player) { none++; console.log(`demos: --   ${name}: no release has it`); continue; }
  let wrong = '';
  try {
    const menu = await (plain[demo.player + demo.build] ??= shown({ ...demo, open: null, extras: null }));
    const s = await shown(demo);
    const rgb = Buffer.alloc(s.pixels.length * 3);
    s.pixels.forEach((v, i) => rgb.set([(v >> 11) * 255 / 31, (v >> 5 & 63) * 255 / 63, (v & 31) * 255 / 31], i * 3));
    await writeFile(path.join(OUT, `${name}.ppm`), Buffer.concat([Buffer.from(`P6\n${s.width} ${s.height}\n255\n`), rgb]));
    if (!s.light) wrong = 'the screen is dark';
    else if (s.pixels.filter(v => v !== s.pixels[0]).length < SOME * s.pixels.length) wrong = 'the screen is empty';
    else if (s.pixels.filter((v, i) => v !== menu.pixels[i]).length < SOME * s.pixels.length) wrong = 'the main menu, not the plugin';
  } catch (e) { wrong = e.message; }
  failed += !!wrong;
  console.log(`demos: ${wrong ? 'FAIL' : 'ok  '} ${name}: ${demo.player}, ${demo.build}${wrong ? `: ${wrong}` : ''}`);
}
console.log(`demos: ${failed ? `${failed} failed` : 'all passed'}, ${none} without a release`);
process.exit(failed ? 1 : 0);
