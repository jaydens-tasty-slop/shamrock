// Lets the page start without a connection, and adds the headers that
// SharedArrayBuffer (threads) needs and GitHub Pages can't send.
//
// version.js (tools/version.py) lists the page's own files. They are kept
// together, as one version, and served from there. A new version is fetched
// whole and checked before it takes over, when the page asks for it (offline.js)
// and not under a running player. Without version.js, as in a checkout, every
// file comes from the server.
try { importScripts('version.js'); } catch { /* a checkout */ }
const SHELL = self.SHELL, PREFIX = 'shell-', LISTS = 'lists';
const NAME = PREFIX + SHELL?.version;
const LIST_WAIT = 4000;         // ms for the server's build list, then the last one

function isolated(res) {
  if (res.type === 'opaque' || res.type === 'opaqueredirect' || res.status === 0) return res;
  const h = new Headers(res.headers);
  h.set('Cross-Origin-Opener-Policy', 'same-origin');
  h.set('Cross-Origin-Embedder-Policy', 'require-corp');
  h.set('Cross-Origin-Resource-Policy', 'same-origin');
  const empty = [204, 205, 304].includes(res.status);
  return new Response(empty ? null : res.body, { status: res.status, statusText: res.statusText, headers: h });
}

const hex = hash => Array.from(new Uint8Array(hash), b => b.toString(16).padStart(2, '0')).join('');

async function install() {
  const first = !(await caches.keys()).some(k => k.startsWith(PREFIX) && k !== NAME);
  if (!SHELL) {
    if (!first) throw new Error('version.js is missing');       // the kept version goes on
    return self.skipWaiting();
  }
  const cache = await caches.open(NAME);
  await Promise.all(Object.entries(SHELL.files).map(async ([path, sha256]) => {
    const res = await fetch(path, { cache: 'no-cache' });
    const body = await res.arrayBuffer();
    // a site in the middle of an update must not leave a mix of two versions
    if (!res.ok || hex(await crypto.subtle.digest('SHA-256', body)) !== sha256) throw new Error(`${path} is of another version`);
    await cache.put(path, isolated(new Response(body, { headers: { 'Content-Type': res.headers.get('Content-Type') } })));
  }));
  if (first) await self.skipWaiting();
}

async function activate() {
  if (SHELL) for (const k of await caches.keys()) if (k.startsWith(PREFIX) && k !== NAME) await caches.delete(k);
  await self.clients.claim();
}

// The newest list if the server answers soon, else the last one seen.
async function list(request) {
  const cache = await caches.open(LISTS), address = request.url.split('?')[0];
  const fresh = fetch(request).then(async res => {
    if (!res.ok) throw new Error(res.status);
    await cache.put(address, res.clone());
    return res;
  });
  const kept = await cache.match(address);
  if (!kept) return fresh;
  fresh.catch(() => {});
  const late = new Promise(done => setTimeout(done, LIST_WAIT, kept));
  return Promise.race([fresh.catch(() => kept), late]);
}

async function answer(request) {
  const root = new URL('./', location.href), url = new URL(request.url);
  const path = url.href.startsWith(root.href) ? url.pathname.slice(root.pathname.length) || 'index.html' : null;
  if (SHELL && path && Object.hasOwn(SHELL.files, path)) {
    const have = await (await caches.open(NAME)).match(path);
    if (have) return have;
  }
  if (SHELL && path === 'builds.json') return isolated(await list(request));
  return isolated(await fetch(request));
}

self.addEventListener('install', e => e.waitUntil(install()));
self.addEventListener('activate', e => e.waitUntil(activate()));
self.addEventListener('message', e => { if (e.data === 'take over') self.skipWaiting(); });
self.addEventListener('fetch', e => {
  const r = e.request;
  if (r.method !== 'GET' || new URL(r.url).origin !== location.origin) return;
  if (r.cache === 'only-if-cached' && r.mode !== 'same-origin') return;
  e.respondWith(answer(r));
});
