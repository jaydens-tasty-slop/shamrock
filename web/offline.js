// The page's side of sw.js: the headers, the page's own files without a
// connection, and new versions of them.

const TAKE_OVER = 3000;         // ms

// Resolves to whether the worker is in charge. The browser lets the old one
// finish what it is doing first, which can take minutes.
const settled = (worker, wait) => new Promise(done => {
  const look = () => worker.state === 'activated' ? done(true) : worker.state === 'redundant' && done(false);
  worker.addEventListener('statechange', look);
  look();
  if (wait) setTimeout(done, wait, false);
});

// Safari's engine drops a reload now and then when it is busy, and the page
// would stay empty: ask until it goes. The files come from sw.js, so soon.
export function reload() {
  location.reload();
  setInterval(() => location.reload(), 5000);
}

// Whether a new version took over after this page had loaded: what it loads
// from now on belongs to that one, so load the page again first.
let late = false;
export const outdated = () => late;

// Registers sw.js. Reloads once on the first visit, so the page itself is
// served with its headers, and once when a new version has been waiting: this
// runs before a player starts. A new version that isn't in charge soon has to
// wait for another visit. Resolves to whether the page is isolated.
export async function goOffline() {
  const KEY = 'shamrock-reloaded';
  if (!('serviceWorker' in navigator)) return !!self.crossOriginIsolated;
  try {
    const reg = await navigator.serviceWorker.register('sw.js', { updateViaCache: 'none' });
    const again = sessionStorage.getItem(KEY);         // reloaded already: don't loop
    if (reg.waiting && !again) {
      const next = reg.waiting;
      next.postMessage('take over');
      if (!await settled(next, TAKE_OVER) && self.crossOriginIsolated) {
        settled(next).then(() => { late = true; });
        return true;
      }
    } else if (self.crossOriginIsolated) {
      sessionStorage.removeItem(KEY);
      return true;
    } else {
      if (again) return false;
      await settled(reg.installing || reg.waiting || reg.active);
    }
    sessionStorage.setItem(KEY, '1');
    reload();
    return new Promise(() => {});
  } catch (e) {
    console.warn('No service worker:', e);
    return !!self.crossOriginIsolated;
  }
}

// Whether this page would start without a connection
export const startsOffline = async () =>
  !!navigator.serviceWorker?.controller && (await self.caches?.keys() ?? []).some(k => k.startsWith('shell-'));
