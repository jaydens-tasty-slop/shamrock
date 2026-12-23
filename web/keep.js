// "Without a connection" in the picker: keeping builds in this browser, one or
// every player's, what is kept, and how much room there is.
import { PLAYERS } from './players.js';
import { idOf, isFull, remove, shelf, take } from './shelf.js';
import { startsOffline } from './offline.js';

const $ = id => document.getElementById(id);
const MB = bytes => (bytes / 1e6).toFixed(1);
const GB = bytes => bytes >= 1e9 ? `${(bytes / 1e9).toFixed(1)} GB` : `${Math.round(bytes / 1e6)} MB`;
const nameOf = b => b.commit ? `${b.branch} ${b.commit.slice(0, 10)}` : b.title;

let page = null;        // { list, builds(), current(), play(build, playerId, full) }
let running = null;     // the AbortController of what is being fetched
let asked = null;       // the kept build whose Delete was tapped once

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
  const full = $('keep-full').checked && !!build.files[playerId].full;
  return { build, playerId, full, file: fileOf(build, playerId, full) };
};
// The newest build of every player
const newest = () => Object.keys(PLAYERS).flatMap(id => {
  const build = page.builds().find(b => b.files[id]);
  return build ? [wants(build, id)] : [];
});

function say(text) { $('keep-note').textContent = text; $('keep-note').hidden = !text; }

async function room() {
  const { usage = 0, quota = 0 } = await navigator.storage?.estimate?.().catch(() => ({})) ?? {};
  return { used: usage, free: Math.max(0, quota - usage), known: !!quota };
}

const FULL = "There isn't enough room for it. Delete a kept build, or free some space on this device.";

async function keep(all) {
  if (running) return;
  running = new AbortController();
  const { signal } = running;
  say('');
  // while the tap counts: some browsers ask the person
  await navigator.storage?.persist?.().catch(() => false);
  const lock = await navigator.wakeLock?.request('screen').catch(() => null);  // a sleeping phone stops the download
  try {
    const have = await shelf(), gotOf = w => have.find(e => e.id === idOf(w.file))?.got ?? 0;
    const need = all.reduce((sum, w) => sum + w.file.size - gotOf(w), 0), { free, known } = await room();
    if (known && need > free) throw Object.assign(new Error(FULL), { name: 'QuotaExceededError' });
    for (const [i, w] of all.entries()) {
      const show = got => {
        $('keep-what').textContent = `${PLAYERS[w.playerId].title}${all.length > 1 ? `, ${i + 1} of ${all.length}` : ''}: ${MB(got)} of ${MB(w.file.size)} MB`;
        $('keep-bar').value = got / w.file.size;
      };
      show(0);
      render();
      await take({ ...w, address: new URL(w.file.url, page.list), keep: true, signal, onProgress: show });
      render();
    }
    if (!await startsOffline()) say("The builds are kept, but this browser won't start the page without a connection.");
  } catch (e) {
    if (signal.aborted) say('Stopped. What is here so far stays; the same button goes on with it.');
    else if (isFull(e)) say(FULL);
    else if (e.name === 'InvalidStateError' || e.name === 'UnknownError') say("This browser doesn't let the page keep builds. That is so in a private window.");
    else say(`${e.message} What is here so far stays; the same button goes on with it.`);
    console.warn('Keeping stopped:', e);
  } finally {
    running = null;
    lock?.release().catch(() => {});
    render();
  }
}

function row(e) {
  const li = document.createElement('li'), about = document.createElement('div'), title = document.createElement('b'), small = document.createElement('small');
  title.textContent = `${PLAYERS[e.playerId]?.title ?? e.playerId} · ${nameOf(e.build)}`;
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
    await remove(e.id).catch(err => say(`It couldn't be deleted: ${err.message}`));
    render();
  });
  return li;
}

let turn = 0;
async function render() {
  const mine = ++turn;
  const [all, space, persistent] = await Promise.all([shelf(), room(), navigator.storage?.persisted?.().catch(() => false)]);
  if (mine !== turn) return;            // a newer one is on its way
  const kept = all.filter(e => e.keep), whole = w => kept.some(e => e.whole && e.id === idOf(w.file));
  const { build, playerId } = page.current() ?? {}, one = build?.files[playerId] && wants(build, playerId), six = newest();
  const begun = list => list.some(w => kept.some(e => e.id === idOf(w.file)));
  $('keep-one').hidden = !one;
  if (one) {
    $('keep-one').textContent = whole(one) ? `${PLAYERS[playerId].title}, ${nameOf(build)}: kept` : `Keep this ${PLAYERS[playerId].title} build (${MB(one.file.size)} MB)`;
    $('keep-one').disabled = !!running || whole(one);
  }
  const left = six.filter(w => !whole(w));
  $('keep-all').hidden = six.length < 2;
  $('keep-all').textContent = left.length ? `${begun(six) ? 'Go on: keep' : 'Keep'} the newest for all ${six.length} players (${MB(left.reduce((s, w) => s + w.file.size - (kept.find(e => e.id === idOf(w.file))?.got ?? 0), 0))} MB)` : `The newest for all ${six.length} players: kept`;
  $('keep-all').disabled = !!running || !left.length;
  $('keep-full').disabled = !!running;
  $('keep-progress').hidden = !running;
  $('kept').replaceChildren(...kept.map(row));
  $('keep-room').textContent = (space.known ? `This page uses ${GB(space.used)} here; ${GB(space.free)} more would fit. ` : '') +
    (persistent ? 'What is kept stays until you delete it.' : 'The browser may clear it when this device runs out of space.');
}
export const showKeeping = () => { if (page) render(); };

export function setUpKeeping(p) {
  page = p;
  const installed = matchMedia('(display-mode: standalone)').matches || navigator.standalone === true;
  $('install-first').hidden = installed || navigator.standalone === undefined;      // only Apple's phones and tablets have it
  $('keep-full').addEventListener('change', render);
  $('keep-one').addEventListener('click', () => { const { build, playerId } = page.current(); keep([wants(build, playerId)]); });
  $('keep-all').addEventListener('click', () => keep(newest()));
  $('keep-stop').addEventListener('click', () => running?.abort());
}
