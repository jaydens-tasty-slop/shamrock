// Two players on one page: each is the slim view (?embed) in a frame, with a card of
// its own. They reach each other over the air (emu/worker.js), which this page sets.
const $ = id => document.getElementById(id);
const asked = new URLSearchParams(location.search);
const names = ['Left player', 'Right player'];

$('back').href = './' + (asked.has('build') ? '?' + new URLSearchParams([...asked].filter(([k]) => k !== 'player2')) : '');
for (const as of [1, 2]) {
  const q = new URLSearchParams(asked), frame = document.createElement('iframe');
  if (as === 2 && q.has('player2')) q.set('player', q.get('player2'));
  q.delete('player2');
  q.set('embed', ''); q.set('as', as);
  frame.src = './?' + q;
  frame.title = names[as - 1];
  frame.allow = 'autoplay; cross-origin-isolated; microphone';
  document.querySelector('main').append(frame);
}

const air = new BroadcastChannel('shamrock-air');
const units = { distance: 'm', loss: '%', delay: 'ms' };
const set = () => {
  for (const [id, unit] of Object.entries(units)) $(id).nextElementSibling.textContent = `${$(id).value} ${unit}`;
  air.postMessage({ set: Object.fromEntries(Object.keys(units).map(id => [id, +$(id).value])) });
};
for (const id of Object.keys(units)) $(id).addEventListener('input', set);
set();

const states = [];
air.onmessage = ({ data: m }) => {
  if (m.new) set();
  if (!m.state) return;
  states[m.state.number - 1] = m.state;
  const [a, b] = states;
  if (!a || !b) return;
  $('link').textContent = !a.on || !b.on ? `Bluetooth is off on the ${!a.on && !b.on ? 'players' : (a.on ? names[1] : names[0]).toLowerCase()}`
    : a.links && b.links ? `Linked: ${a.sent + b.sent} packets, ${a.repeated + b.repeated} repeated` : 'Not linked';
};
