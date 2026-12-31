// Keeping builds in this browser for a start without a connection: one (the
// build sheet) or every player's newest, the test music, what is kept and how
// much room there is (More).
import { PLAYERS, nameOf as playerName } from './players.js';
import { idOf, isFull, remove, shelf, take } from './shelf.js';
import { startsOffline } from './offline.js';

const $ = id => document.getElementById(id);
const MB = bytes => (bytes / 1e6).toFixed(1);
const GB = bytes => bytes >= 1e9 ? `${(bytes / 1e9).toFixed(1)} GB` : `${Math.round(bytes / 1e6)} MB`;
const nameOf = b => b.commit ? `${b.branch} ${b.commit.slice(0, 10)}` : b.title;

let page = null;        // { list, builds(), current(), play(build, playerId, full), extras(), restart() }
let running = null;     // the AbortController of what is being fetched
let fetching = null;    // { id, got } of that
let have = [];          // what is on the shelf
let asked = null;       // the kept build whose Delete was tapped once
let changed = () => {};
export const onKept = f => { changed = f; };

// Whether builds are wanted with everything, not as the quick copy
export const everything = () => $('keep-full').checked;

// A build's file: { is: 'running', 'kept', 'begun' or 'away', got, busy }
export function stateOf(file) {
  const id = idOf(file), e = have.find(e => e.id === id && e.keep);
  if (fetching?.id === id) return { is: 'running', got: fetching.got, busy: true };
  return { is: e?.whole ? 'kept' : e?.got ? 'begun' : 'away', got: e?.got ?? 0, busy: !!running };
}
export const keepBuild = what => keep([what]);
export const removeBuild = async file => { await remove(idOf(file)).catch(notDeleted); render(); };
export const stopKeeping = () => running?.abort();
const notDeleted = e => say(`It couldn't be deleted: ${e.message}`);

// The test files (the list's extras) are kept like a build of no player.
export const asBuild = extras => ({ build: { id: 'extras', title: 'Test files' }, playerId: null, full: false, file: extras });
// Deletes the test files, all or all but EXTRAS: an earlier version's, which nothing shows any more
export async function removeExtras(extras) {
  for (const e of await shelf()) if (!e.playerId && e.id !== (extras && idOf(extras))) await remove(e.id);
}
const EXTRAS = 'shamrock-extras';
export const extrasOn = () => { try { return localStorage.getItem(EXTRAS) === 'on'; } catch { return false; } };
const setExtras = on => { try { on ? localStorage.setItem(EXTRAS, 'on') : localStorage.removeItem(EXTRAS); } catch { /* not kept, then */ } };

// The build list with the kept builds that are no longer in it
export function withKept(builds, kept) {
  const all = builds.map(b => ({ ...b, files: { ...b.files } }));
  for (const e of kept) {
    let b = all.find(b => b.id === e.build.id);
    if (!b) all.push(b = { ...e.build, files: {} });
    const listed = b.files[e.playerId];
    if (listed && [listed, listed.full].some(f => f && idOf(f) === e.id)) continue;
    const file = { url: e.url, size: e.size, sha256: e.sha256 };
    if (!listed) b.files[e.playerId] = e.full ? { ...file, full: file } : file;
    else if (e.full) listed.full = file;
  }
  return all.sort((a, b) => a.date < b.date ? 1 : a.date > b.date ? -1 : 0);
}

const fileOf = (build, playerId, full) => full && build.files[playerId].full || build.files[playerId];
const wants = (build, playerId) => {
  const full = everything() && !!build.files[playerId].full;
  return { build, playerId, full, file: fileOf(build, playerId, full) };
};
// The newest build of every player
const newest = () => Object.keys(PLAYERS).flatMap(id => {
  const build = page.builds().find(b => b.files[id]);
  return build ? [wants(build, id)] : [];
});

function say(text) { for (const id of ['keep-note', 'row-note']) { $(id).textContent = text; $(id).hidden = !text; } }

async function room() {
  const { usage = 0, quota = 0 } = await navigator.storage?.estimate?.().catch(() => ({})) ?? {};
  return { used: usage, free: Math.max(0, quota - usage), known: !!quota };
}

const FULL = "There isn't enough room for it. Delete a kept build, or free some space on this device.";

// Resolves to whether all of them are kept.
async function keep(all) {
  if (running) return false;
  running = new AbortController();
  const { signal } = running;
  say('');
  // while the tap counts: some browsers ask the person
  await navigator.storage?.persist?.().catch(() => false);
  const lock = await navigator.wakeLock?.request('screen').catch(() => null);  // a sleeping phone stops the download
  try {
    const here = await shelf(), gotOf = w => here.find(e => e.id === idOf(w.file))?.got ?? 0;
    const need = all.reduce((sum, w) => sum + w.file.size - gotOf(w), 0), { free, known } = await room();
    if (known && need > free) throw Object.assign(new Error(FULL), { name: 'QuotaExceededError' });
    for (const [i, w] of all.entries()) {
      const show = got => {
        $('keep-what').textContent = `${w.playerId ? playerName(w.playerId) : w.build.title}${all.length > 1 ? `, ${i + 1} of ${all.length}` : ''}: ${MB(got)} of ${MB(w.file.size)} MB`;
        $('keep-bar').value = got / w.file.size;
        fetching = { id: idOf(w.file), got };
        if (Math.floor(100 * got / w.file.size) !== percent) { percent = Math.floor(100 * got / w.file.size); changed(percent); }
      };
      let percent = -1;
      show(0);
      render();
      await take({ ...w, address: new URL(w.file.url, page.list), keep: true, signal, onProgress: show });
      render();
    }
    if (!await startsOffline()) say("The builds are kept, but this browser won't start the page without a connection.");
    return true;
  } catch (e) {
    if (signal.aborted) say('Stopped. What is here so far stays; the same button goes on with it.');
    else if (isFull(e)) say(FULL);
    else if (e.name === 'InvalidStateError' || e.name === 'UnknownError') say("This browser doesn't let the page keep builds. That is so in a private window.");
    else say(`${e.message} What is here so far stays; the same button goes on with it.`);
    console.warn('Keeping stopped:', e);
    return false;
  } finally {
    running = fetching = null;
    $('keep-progress').hidden = true;
    lock?.release().catch(() => {});
    render();
  }
}

function row(e) {
  const li = document.createElement('li'), about = document.createElement('div'), title = document.createElement('b'), small = document.createElement('small');
  title.textContent = `${playerName(e.playerId)} · ${nameOf(e.build)}`;
  small.textContent = e.whole ? `${e.full ? 'With everything' : 'Quick copy'} · ${MB(e.size)} MB` : `Not finished: ${MB(e.got)} of ${MB(e.size)} MB`;
  about.append(title, small);
  li.append(about);
  const button = (text, cls, run) => {
    const b = document.createElement('button');
    b.type = 'button'; b.className = cls; b.textContent = text;
    b.addEventListener('click', run);
    li.append(b);
  };
  const build = page.builds().find(b => b.id === e.build.id && b.files[e.playerId]);
  if (e.whole && build) button('Play', 'play', () => page.play(build, e.playerId, e.full));
  button(asked === e.id ? 'Sure?' : 'Delete', 'delete', async () => {
    if (asked !== e.id) { asked = e.id; render(); return; }
    asked = null;
    await remove(e.id).catch(notDeleted);
    render();
  });
  return li;
}

let turn = 0;
async function render() {
  const mine = ++turn;
  const [all, space, persistent] = await Promise.all([shelf(), room(), navigator.storage?.persisted?.().catch(() => false)]);
  if (mine !== turn) return;            // a newer one is on its way
  have = all;
  renderExtras(all);
  const kept = all.filter(e => e.keep && e.playerId), whole = w => kept.some(e => e.whole && e.id === idOf(w.file)), every = newest();
  const left = every.filter(w => !whole(w)), begun = every.some(w => kept.some(e => e.id === idOf(w.file)));
  const partly = left.some(w => kept.some(e => e.got && e.id === idOf(w.file)));
  const older = left.every(w => kept.some(e => e.whole && e.playerId === w.playerId));      // of all that are missing
  $('keep-all').textContent = !left.length ? 'All kept' : partly ? 'Continue' : older ? 'Update' : 'Keep all';
  $('keep-all').disabled = !!running || !left.length;
  $('keep-all-what').textContent = `${everything() ? 'With everything' : 'Quick copies'}, ${MB(left.length ? left.reduce((s, w) => s + w.file.size - (kept.find(e => e.id === idOf(w.file))?.got ?? 0), 0) : every.reduce((s, w) => s + w.file.size, 0))} MB${begun && left.length ? ' to go' : ''}`;
  $('copy').disabled = !!running;
  $('keep-progress').hidden = !running;
  $('kept-all').hidden = !kept.length;
  $('kept-what').textContent = `${kept.length} kept, ${MB(kept.reduce((s, e) => s + e.got, 0))} MB`;
  $('kept').replaceChildren(...kept.map(row));
  $('keep-room').textContent = (space.known ? `Shamrock uses ${GB(space.used)} here; ${GB(space.free)} more would fit. ` : '') +
    (persistent ? 'What is kept stays until you delete it.' : 'The browser may clear it when this device runs out of space.');
  changed();
}
function renderExtras(all) {
  const extras = page.extras(), here = extras && all.find(e => e.id === idOf(extras)), on = extrasOn();
  $('extras').hidden = !extras;
  $('extras-credits').parentElement.hidden = !extras;
  if (!extras) return;
  $('extras-credits').href = new URL(extras.credits, page.list);
  const { build, playerId } = page.current() ?? {};     // a card without the Video Player gets no videos
  $('extras').querySelector('b').textContent = build?.files[playerId]?.videos && extras.files.some(f => f.type === 'video') ? 'Test music, books and videos' : 'Test music and books';
  $('extras-add').textContent = on ? 'On' : 'Add';
  $('extras-add').hidden = on && !!here?.whole;
  $('extras-what').textContent = on ? "On every player's card" : here?.whole ? 'Here, but not on the cards' : `Nine formats and covers, ${MB(extras.size - (here?.got ?? 0))} MB. The player starts again, with another card.`;
  $('extras-add').disabled = !!running;
  $('extras-remove').hidden = !here && !on;
  $('extras-remove').disabled = !!running;
}

export const showKeeping = () => { if (page) render(); };

export function setUpKeeping(p) {
  page = p;
  const installed = matchMedia('(display-mode: standalone)').matches || navigator.standalone === true;
  $('install-first').hidden = installed || navigator.standalone === undefined;      // only Apple's phones and tablets have it
  $('copy').addEventListener('change', render);
  $('keep-all').addEventListener('click', () => keep(newest()));
  $('extras-add').addEventListener('click', async () => {
    if (!await keep([asBuild(page.extras())])) return;
    await removeExtras(page.extras()).catch(notDeleted);
    setExtras(true);
    page.restart();
  });
  $('extras-remove').addEventListener('click', async () => {
    const was = extrasOn();
    setExtras(false);
    await removeExtras().catch(err => say(`They couldn't be deleted: ${err.message}`));
    if (was) page.restart(); else render();
  });
  $('keep-stop').addEventListener('click', () => running?.abort());
}
