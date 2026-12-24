// The player's screen as large as it is in the hand. A page isn't told how many
// pixels an inch of its display has: iPhones are known by their screens, and
// on anything else, or to correct that, an outline is fitted to a bank card.
const $ = id => document.getElementById(id);
const ON = 'shamrock-real-size', FITTED = 'shamrock-pixels-per-inch';
const CARD = { width: 85.6 / 25.4, height: 53.98 / 25.4 };        // inches

// CSS pixels an inch, by the screen in CSS pixels and device pixels per CSS
// pixel. MINI is the 5.8" iPhones; the 12 and 13 mini say the same and have
// 165, which only the card tells.
const MINI = '375x812@3';
const IPHONES = { [MINI]: 152.7, '390x844@3': 153.3, '393x852@3': 153.3, '402x874@3': 153.3, '420x912@3': 153.3,
  '414x896@3': 152.7, '428x926@3': 152.7, '430x932@3': 153.3, '440x956@3': 153.3, '414x736@3': 153.7,
  '414x896@2': 163, '375x667@2': 163, '320x568@2': 163 };

const read = key => { try { return localStorage.getItem(key); } catch { return null; } };
const write = (key, value) => { try { value === null ? localStorage.removeItem(key) : localStorage.setItem(key, value); } catch { /* for this visit */ } };

const iPhone = () => /iPhone/.test(navigator.userAgent);
const short = () => Math.min(screen.width, screen.height), long = () => Math.max(screen.width, screen.height);
// How much larger the browser shows the page: Safari on an iPhone tells it only
// by the page's width; elsewhere devicePixelRatio has it.
const zoom = () => iPhone() ? (innerWidth < innerHeight ? short() : long()) / innerWidth : devicePixelRatio;

let on = read(ON) === 'on', fitted = Number(read(FITTED)) || 0;       // at zoom 1
const model = () => iPhone() ? `${short()}x${long()}@${Math.round(devicePixelRatio)}` : '';
const known = () => IPHONES[model()] ?? 0;
const pixelsPerInch = () => (fitted || known()) / zoom();

// CSS pixels for one of the player's, or 0 where the page picks the size.
export function realScale({ width, height, inches }) {
  return on ? pixelsPerInch() * inches / Math.hypot(width, height) : 0;
}

// Fits the outline: resolves once the dialog is closed.
let perInch = 0;
function outline() {
  const upright = innerWidth < innerHeight, [w, h] = upright ? [CARD.height, CARD.width] : [CARD.width, CARD.height];
  $('card-outline').style.width = `${w * perInch}px`;
  $('card-outline').style.height = `${h * perInch}px`;
}
const resize = by => { perInch = Math.min(400, Math.max(40, perInch + by)); outline(); };
function fit() {
  perInch = pixelsPerInch() || (matchMedia('(pointer: coarse)').matches ? 155 : 96);       // phones and tablets: about
  $('card-known').hidden = !known();
  outline();
  $('card-dialog').showModal();
  return new Promise(done => $('card-dialog').addEventListener('close', () => done($('card-dialog').returnValue), { once: true }));
}

export function setUpRealSize(changed) {
  const box = $('real-size');
  const show = () => { box.checked = on; $('real-adjust').hidden = !on; $('real-mini').hidden = !on || !!fitted || model() !== MINI; };
  const adjust = async () => {
    const answer = await fit();
    if (answer === 'fits') fitted = perInch * zoom();
    if (answer === 'known') fitted = 0;
    if (answer) write(FITTED, fitted || null);
    return !!pixelsPerInch();
  };
  box.addEventListener('change', async () => {
    on = box.checked && (!!pixelsPerInch() || await adjust());
    write(ON, on ? 'on' : null);
    show(); changed();
  });
  $('real-adjust').addEventListener('click', async () => { await adjust(); show(); changed(); });

  // Down is larger, by twice the way: the outline grows from its middle.
  const area = $('card-area');
  let y = null;
  area.addEventListener('pointerdown', e => { e.preventDefault(); area.setPointerCapture(e.pointerId); y = e.clientY; });
  area.addEventListener('pointermove', e => {
    if (y === null) return;
    resize((e.clientY - y) * 2 / (innerWidth < innerHeight ? CARD.width : CARD.height)); y = e.clientY;
  });
  for (const type of ['pointerup', 'pointercancel']) area.addEventListener(type, () => { y = null; });
  $('card-smaller').addEventListener('click', () => resize(-.5));
  $('card-larger').addEventListener('click', () => resize(.5));
  for (const b of $('card-dialog').querySelectorAll('[data-answer]')) b.addEventListener('click', () => $('card-dialog').close(b.dataset.answer));
  $('card-dialog').addEventListener('cancel', () => { $('card-dialog').returnValue = ''; });
  addEventListener('resize', () => $('card-dialog').open && outline());
  show();
}
