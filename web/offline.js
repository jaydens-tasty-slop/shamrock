// The page's side of sw.js: the headers, the page's own files without a
// connection, and new versions of them.

const settled = worker => new Promise(done => {
  const look = () => ['activated', 'redundant'].includes(worker.state) && done();
  worker.addEventListener('statechange', look);
  look();
});

// Registers sw.js. Reloads once on the first visit, so the page itself is
// served with its headers, and once when a new version has been waiting: this
// runs before a player starts. Resolves to whether the page is isolated.
export async function goOffline() {
  const KEY = 'shamrock-reloaded';
  if (!('serviceWorker' in navigator)) return !!self.crossOriginIsolated;
  try {
    const reg = await navigator.serviceWorker.register('sw.js', { updateViaCache: 'none' });
    const again = sessionStorage.getItem(KEY);         // reloaded already: don't loop
    if (reg.waiting && !again) {
      const next = reg.waiting;
      next.postMessage('take over');
      await settled(next);
    } else if (self.crossOriginIsolated) {
      sessionStorage.removeItem(KEY);
      return true;
    } else {
      if (again) return false;
      await settled(reg.installing || reg.waiting || reg.active);
    }
    sessionStorage.setItem(KEY, '1');
    location.reload();
    return new Promise(() => {});
  } catch (e) {
    console.warn('No service worker:', e);
    return !!self.crossOriginIsolated;
  }
}

// Whether this page would start without a connection
export const startsOffline = async () =>
  !!navigator.serviceWorker?.controller && (await self.caches?.keys() ?? []).some(k => k.startsWith('shell-'));
