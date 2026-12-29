// A small drawing of a player from its data in players.js: its body, screen and
// keys, all players to one scale. No picture of a real one is used.
const NS = 'http://www.w3.org/2000/svg';
const PER_INCH = 34, RIM = 5;           // a wide rim and side keys, or they'd vanish at this size
const RING = 15, KEY = 9;

export function drawPlayer({ screen, body, touch, pad, above, keys = [] }) {
  const inch = PER_INCH * screen.inches / Math.hypot(screen.width, screen.height);
  const w = screen.width * inch, h = screen.height * inch, chin = touch ? 11 : 2 * RING + 14;
  const W = w + 2 * RIM, H = h + RIM + chin, x = W / 2, ring = h + RIM + chin / 2 + 1;
  const svg = document.createElementNS(NS, 'svg');
  const add = (name, at) => { const e = document.createElementNS(NS, name); for (const [k, v] of Object.entries(at)) e.setAttribute(k, v); svg.append(e); };
  svg.setAttribute('viewBox', `-3 -1 ${W + 6} ${H + 2}`);
  svg.setAttribute('width', W + 6); svg.setAttribute('height', H + 2);
  svg.setAttribute('aria-hidden', 'true');
  for (const [side, at] of [['left', -2.5], ['right', W - 1.5]])
    keys.filter(k => k.side === side).forEach((_, i) => add('rect', { x: at, y: 14 + i * (KEY + 4), width: 4, height: KEY, rx: 1.5, fill: body.edge }));
  add('rect', { width: W, height: H, rx: Math.min(body.radius / 3, 9), fill: body.color, stroke: body.edge, 'stroke-width': 1.5 });
  if (touch) add('rect', { x: 2, y: 2, width: W - 4, height: H - 4, rx: 5, fill: '#050706' });          // glass all over
  add('rect', { x: RIM, y: RIM, width: w, height: h, rx: 1.5, fill: touch ? '#101b15' : '#070b09' });
  // a list on it, its first line marked
  for (let i = 0; i < 4; i++) add('rect', { x: RIM + 4, y: RIM + 6 + i * 8, width: i ? (w - 8) * [.7, .55, .8][i - 1] : w - 8, height: 4, rx: 1.5, fill: i ? '#3c5145' : '#4ecb7a' });
  if (pad) {
    add('circle', { cx: x, cy: ring, r: RING, fill: '#ffffff12', stroke: body.edge });
    add('circle', { cx: x, cy: ring, r: 5.5, fill: body.color, stroke: body.edge });
  }
  if (above) for (const at of [RIM, W - RIM - 7]) add('rect', { x: at, y: h + RIM + 3, width: 7, height: 4, rx: 2, fill: body.edge });
  return svg;
}
