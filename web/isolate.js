// Registers sw.js and reloads once, on the first visit, so the page itself is
// served with its headers. Resolves to whether the page is isolated.
export async function isolate() {
  const KEY = 'shamrock-isolate';
  if (self.crossOriginIsolated) { sessionStorage.removeItem(KEY); return true; }
  if (!('serviceWorker' in navigator)) return false;
  try {
    const reg = await navigator.serviceWorker.register('sw.js');
    if (sessionStorage.getItem(KEY)) return false;      // reloaded already: don't loop
    const w = reg.active || reg.waiting || reg.installing;
    if (w.state !== 'activated')
      await new Promise(done => w.addEventListener('statechange', () => w.state === 'activated' && done()));
    sessionStorage.setItem(KEY, '1');
    location.reload();
    return new Promise(() => {});
  } catch (e) {
    console.warn('No cross-origin isolation:', e);
    return false;
  }
}
