// The builds kept in this browser: pieces of 1 MB in a database, so a download
// that breaks off goes on where it was, and is only whole once its size and
// checksum are right. A build someone chose to keep stays until they delete
// it; of the others the last one played stays.
import { done, finished } from './card.js';

const PIECE = 1 << 20;
const TRIES = 5;

let database = null;
function open() {
  if (!database) {
    const request = indexedDB.open('shamrock-builds', 1);
    request.onupgradeneeded = () => {
      request.result.createObjectStore('builds', { keyPath: 'id' });
      request.result.createObjectStore('pieces');
    };
    database = done(request);
    database.catch(() => { database = null; });
  }
  return database;
}
const piecesOf = id => IDBKeyRange.bound([id, 0], [id, Infinity]);
const read = async (store, what) => done(what((await open()).transaction(store).objectStore(store)));
async function change(what) {
  const t = (await open()).transaction(['builds', 'pieces'], 'readwrite');
  what(t.objectStore('builds'), t.objectStore('pieces'));
  await finished(t);
}

// What a file of the build list is called here
export const idOf = f => f.sha256 ?? `${f.url}?size=${f.size}`;
// { id, build, playerId, full, name, size, sha256, got, whole, keep } of each
export const shelf = () => read('builds', s => s.getAll()).catch(() => []);
export const remove = id => change((builds, pieces) => { builds.delete(id); pieces.delete(piecesOf(id)); });

export const isFull = e => e?.name === 'QuotaExceededError' || e?.inner?.name === 'QuotaExceededError';
const hex = hash => Array.from(new Uint8Array(hash), b => b.toString(16).padStart(2, '0')).join('');
const right = async (bytes, { sha256 }) => !sha256 || hex(await crypto.subtle.digest('SHA-256', bytes)) === sha256;
const pause = ms => new Promise(r => setTimeout(r, ms));

class Wrong extends Error {}

// The pieces of ENTRY that are here, into BYTES. Resolves to where they end.
async function fill(bytes, { id, got }) {
  let at = 0;
  for (let n = 0; at < got; n++) {
    const piece = await read('pieces', s => s.get([id, n])).catch(() => null);
    if (!piece) break;
    bytes.set(new Uint8Array(piece), at);
    at += piece.byteLength;
  }
  return at;
}

// A file that is here whole and right, else null. into: where its bytes go
export async function fromShelf(file, into = new Uint8Array(file.size)) {
  const entry = await read('builds', s => s.get(idOf(file))).catch(() => null);
  return entry?.whole && await fill(into, entry) === file.size && await right(into.subarray(0, file.size), file) ? into : null;
}

// The rest of a file, from byte AT on, in pieces as they come.
async function* rest(address, at, size, signal) {
  let res = await fetch(address, { signal, headers: at ? { Range: `bytes=${at}-` } : {} });
  const range = res.headers.get('Content-Range') ?? '';
  // Not the part that was asked for: GitHub Pages counts a file's packed bytes if the browser takes gzip.
  if (res.status === 206 && (res.headers.get('Content-Encoding') || !range.startsWith(`bytes ${at}-`) || !range.endsWith(`/${size}`))) {
    res.body?.cancel().catch(() => {});
    res = await fetch(address, { signal, cache: 'no-store' });
  }
  if (!res.ok) throw new Wrong(`Couldn't download the build (${res.status}).`);
  let skip = at && res.status !== 206 ? at : 0;         // a server that sends it all again
  const reader = res.body.getReader();
  for (;;) {
    const { done: end, value } = await reader.read();
    if (end) return;
    const use = value.subarray(Math.min(skip, value.length));
    skip -= value.length - use.length;
    if (at + use.length > size) throw new Wrong('The download is not the build that was listed.');
    at += use.length;
    if (use.length) yield use;
  }
}

// The bytes of a build's file: from here if it is here, else downloaded, or
// the rest of it. keep: the user chose to keep it, so not finding room for it
// is an error; else it is only fetched again next time. aside: used if it is here, but
// not stored, so what is stays. One package is in
// memory at a time (once: the emulator may have it, nobody else needs it), and one download of a build at a time.
// A file may have a start, { size, sha256 }: an earlier version that it begins with. If that is here, only the rest
// is fetched. tries: how often without a byte before it gives up.
export const take = what => navigator.locks ? navigator.locks.request('build ' + idOf(what.file), () => fetchBuild(what)) : fetchBuild(what);

async function fetchBuild({ build, playerId, full, file, address, keep = false, aside = false, tries: most = TRIES, onProgress = () => {}, signal }) {
  const { files: _, ...about } = build;
  const id = idOf(file), name = file.url.split('/').pop();
  address = new URL(address);
  if (file.sha256) address.search = file.sha256.slice(0, 16);   // not an older file of the same name from a cache
  let entry = await read('builds', s => s.get(id)).catch(() => null);
  let stored = !aside;
  const store = async what => {
    if (!stored) return;
    try { await change(what); } catch (e) {
      stored = false;
      if (keep) throw e;
      console.warn('The build is not kept:', e);
    }
  };
  if (!entry) {
    entry = { id, build: about, playerId, full: !!full, name, url: file.url, size: file.size, sha256: file.sha256, got: 0, whole: false, keep };
    // of the builds nobody chose to keep, only this one stays
    const old = (await shelf()).filter(e => !e.keep);
    await store((builds, pieces) => {
      if (!keep) for (const e of old) { builds.delete(e.id); pieces.delete(piecesOf(e.id)); }
      builds.put(entry);
    });
  } else if (keep && !entry.keep) {
    entry.keep = true;
    await store(builds => builds.put(entry));
  }

  const bytes = new Uint8Array(file.size);
  let got = await fill(bytes, entry);
  if (got < entry.got) { entry.got = got; entry.whole = false; }
  let joined = false;
  onProgress(got);
  if (entry.whole) {
    if (await right(bytes, file)) return { name, bytes, once: true };
    got = entry.got = 0; entry.whole = false;           // damaged: from the start
  }
  if (!got && file.start && await fromShelf(file.start, bytes)) { joined = true; onProgress(got = file.start.size); }

  for (let tries = 0; got < file.size;) {
    const from = got;
    try {
      for await (const part of rest(address, got, file.size, signal)) {
        bytes.set(part, got);
        got += part.length;
        onProgress(got);
        while (got - entry.got >= PIECE || got === file.size && entry.got < got) {
          const at = entry.got, piece = bytes.slice(at, Math.min(at + PIECE, got)).buffer;
          entry.got += piece.byteLength;
          await store((builds, pieces) => { pieces.put(piece, [id, at / PIECE]); builds.put(entry); });
        }
      }
      if (got < file.size) throw new Error('The download was cut short.');
    } catch (e) {
      if (signal?.aborted || e instanceof Wrong || isFull(e) || keep && !stored) throw e;
      tries = got > from ? 1 : tries + 1;
      if (tries >= (keep || got ? most : navigator.onLine === false ? 1 : 2)) throw new Error(navigator.onLine === false ? 'No connection.' : 'The connection broke off.', { cause: e });
      await pause(500 * 2 ** tries);
    }
  }
  if (!await right(bytes, file)) {
    await remove(id).catch(() => {});
    if (joined) return fetchBuild({ build, playerId, full, file: { ...file, start: null }, address, keep, aside, tries: most, onProgress, signal });     // all of it, then
    throw new Error('The download was damaged, so it was thrown away.');
  }
  entry.whole = true;
  await store(builds => builds.put(entry));
  return { name, bytes, once: true };
}
