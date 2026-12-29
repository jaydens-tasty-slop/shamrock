// The sheets for the player and for its build. Both only show what there is and
// say what was chosen: the page (app.js) switches.
import { PLAYERS, deviceOf, flavorsOf } from './players.js';
import { drawPlayer } from './drawing.js';
import { everything, keepBuild, onKept, removeBuild, stateOf, stopKeeping } from './keep.js';

const $ = id => document.getElementById(id);
const MB = bytes => (bytes / 1e6).toFixed(1);
let page = null;        // { builds(), current(), switchTo(playerId), link(build, playerId, full), play(build, playerId, full) }

const make = (tag, props = {}, ...inside) => {
  const e = Object.assign(document.createElement(tag), props);
  e.append(...inside.filter(x => x !== null && x !== undefined && x !== ''));
  return e;
};
const icon = d => { const t = document.createElement('template'); t.innerHTML = `<svg viewBox="0 0 24 24" aria-hidden="true"><path d="${d}"/></svg>`; return t.content; };
const KEEP = 'M12 4v10M7.5 10l4.5 4.5 4.5-4.5M5 19h14', KEPT = 'M5 12.5l4.5 4.5L19 7.5';

// "28 Dec", with its year if that isn't this one
export function day(date) {
  const d = new Date(date + 'T12:00');
  return d.toLocaleDateString('en-GB', { day: 'numeric', month: 'short', ...d.getFullYear() !== new Date().getFullYear() && { year: 'numeric' } });
}
const kindOf = (b, playerId) => PLAYERS[playerId].flavor?.title ?? (b.kind === 'release' ? 'Release' : 'Dev');
// A build in the header: "Dev · 28 Dec"
export const shortName = (b, playerId) => `${kindOf(b, playerId)} · ${day(b.date)}`;

// ---- Players ----------------------------------------------------------------

function showPlayers() {
  const now = page.current().playerId, builds = page.builds();
  const has = (id, kind) => builds.some(b => (!kind || b.kind === kind) && flavorsOf(id).some(f => b.files[f]));
  // Those there is a build for; without a list of builds, all
  $('players').replaceChildren(...Object.entries(PLAYERS).filter(([id, p]) =>
    !p.runs && (!builds.length || id === deviceOf(now) || has(id))).map(([id, p]) => {
    const b = make('button', { type: 'button' }, drawPlayer(p), make('b', {}, p.title), make('small', {}, p.touch ? 'Touch' : 'Keys'), builds.length && !has(id, 'release') ? make('small', {}, 'in development') : null);
    b.dataset.player = id;
    if (id === deviceOf(now)) b.setAttribute('aria-current', 'true');
    b.addEventListener('click', () => {
      if (id !== deviceOf(now)) page.switchTo(id);
      $('player-sheet').close();
    });
    return make('li', {}, b);
  }));
}

// ---- Builds -----------------------------------------------------------------

let asked = null;       // the kept build whose Delete was tapped once

function keepButton(what) {
  const { file } = what, s = stateOf(file), b = make('button', { type: 'button', className: 'keep' });
  const show = (text, label, path) => { b.append(path ? icon(path) : '', make('small', {}, text)); b.setAttribute('aria-label', label); };
  b.dataset.state = s.is;
  if (s.is === 'running') {
    show(`${Math.floor(100 * s.got / file.size)}%`, 'Stop the download', 'M8 8h8v8H8z');
    b.addEventListener('click', stopKeeping);
  } else if (s.is === 'kept') {
    if (asked === file.url) { show('Delete?', 'Tap again to delete it from this device'); b.classList.add('delete'); }
    else show('Kept', 'Kept offline. Delete', KEPT);
    b.addEventListener('click', async () => {
      const sure = asked === file.url;
      asked = sure ? null : file.url;
      if (sure) await removeBuild(file); else showBuilds();
    });
  } else {
    show(s.is === 'begun' ? 'Continue' : 'Keep', `${s.is === 'begun' ? 'Continue keeping' : 'Keep'} it offline, ${MB(file.size)} MB`, KEEP);
    b.disabled = s.busy;
    b.addEventListener('click', () => keepBuild(what));
  }
  return b;
}

function row(b, playerId) {
  const f = b.files[playerId], full = everything() && !!f.full, file = full ? f.full : f, other = f.full && (full ? f : f.full);
  const { current, link } = page, now = current(), { flavor } = PLAYERS[playerId], s = stateOf(file);
  const about = [b.branch, b.commit?.slice(0, 10) ?? b.title.replace(/^Rockbox /, '')].filter(Boolean).join(' ');
  const size = s.is === 'begun' ? `${MB(s.got)} of ${MB(file.size)} MB here` : `${MB(file.size)} MB`;
  const a = make('a', { href: link(b, playerId, full) },
    make('b', {}, `${flavor?.title ?? (b.kind === 'release' ? 'Release' : 'Dev build')}, ${day(b.date)}`),
    b.note || flavor ? make('span', {}, b.note && !flavor ? b.note : flavor.about) : null,
    make('small', {}, `${size} · ${about}${other && stateOf(other).is === 'kept' ? ` · ${full ? 'quick copy' : 'everything'} kept` : ''}`));
  if (now.build === b && now.playerId === playerId) a.setAttribute('aria-current', 'true');
  a.addEventListener('click', e => {
    if (e.metaKey || e.ctrlKey || e.shiftKey) return;
    e.preventDefault();
    if (now.build !== b || now.playerId !== playerId || !!now.full !== full) page.play(b, playerId, full);
    else page.remember();
    $('picker').close();
  });
  const li = make('li', {}, a);
  if (b.source && /^https:/.test(b.source)) li.append(make('a', { className: 'src', href: b.source, target: '_blank', rel: 'noopener' }, 'Source'));
  li.append(keepButton({ build: b, playerId, full, file }));
  return li;
}

function showBuilds() {
  const now = page.current(), id = deviceOf(now.playerId), p = PLAYERS[id];
  $('picker-title').textContent = `${p.title} builds`;
  $('copy').hidden = !page.builds().some(b => flavorsOf(id).some(f => b.files[f]?.full));
  for (const kind of ['release', 'dev']) {
    const first = [], older = [];
    for (const f of flavorsOf(id)) page.builds().filter(b => b.kind === kind && b.files[f]).forEach((b, i) => (i ? older : first).push([b, f]));
    older.sort(([a], [b]) => a.date < b.date ? 1 : a.date > b.date ? -1 : 0);
    const old = $('old-' + kind), fold = old.parentElement;
    $('list-' + kind).replaceChildren(...first.length ? first.map(r => row(...r)) : [make('li', { className: 'none' }, `None for the ${p.title} yet`)]);
    old.replaceChildren(...older.map(r => row(...r)));
    fold.hidden = !older.length;
    fold.firstElementChild.textContent = `${older.length} older`;
    if (older.some(([b, f]) => b === now.build && f === now.playerId)) fold.open = true;
  }
}

export function setUpPicker(p) {
  page = p;
  $('copy').addEventListener('change', showBuilds);
  onKept(percent => {
    if (!$('picker').open) return;
    const running = percent && $('picker').querySelector('.keep[data-state=running] small');      // under a finger, perhaps
    if (running) running.textContent = `${percent}%`; else showBuilds();
  });
}
// What is on them is made anew each time they open
export const openPlayers = () => { showPlayers(); $('player-sheet').showModal(); };
export const openBuilds = () => { asked = null; for (const d of $('picker').querySelectorAll('details')) d.open = false; showBuilds(); $('picker').showModal(); };
