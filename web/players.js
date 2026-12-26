// Every player the page can show, as data. To add one: a screen size, a body
// color and its keys. The page builds the skin from this; nothing else in it
// knows one player from another.
//
// screen: its pixels, and its diagonal in inches for "Real size". guess: not
//         measured or stated for this player.
// pad:    a d-pad ring with a center key. Its corners press both neighbors.
// above:  the two keys over the ring's shoulders, as on the player's front.
// keys:   the other keys, shown under the ring, in their order on the player.
// combos: one-tap buttons for key chords, or for a long hold (hold: ms).
// keyboard: KeyboardEvent.code -> key names.
// status: what the list says about the player's Rockbox, unless it is released.
//         Such a player is in the list once there is a build for it.
// runs:   the player it is for the emulator, for another flavor of one; name: what
//         to call that player where the text is about the device.
// realMips: full speed in million instructions/s, if measured, for "% of real".

const VOLUME = { Equal: ['volup'], NumpadAdd: ['volup'], PageUp: ['volup'],
                 Minus: ['voldown'], NumpadSubtract: ['voldown'], PageDown: ['voldown'] };

export const PLAYERS = {
  'yp3': {
    title: 'YP3',
    screen: { width: 128, height: 160, inches: 1.8, guess: true },
    touch: false,
    body: { color: '#25272d', edge: '#3a3d46', radius: 26 },
    pad: { up: 'M', down: 'VOL', left: '⏮', right: '⏭', center: '⏯' },
    combos: [
      { label: 'Home', keys: ['up', 'left'], hint: 'Up + Left' },
      { label: 'Files', keys: ['select', 'up'], hint: 'Center + Up, in Now Playing' },
      { label: 'Stop', keys: ['select', 'down'], hint: 'Center + Down, in Now Playing' },
    ],
    keyboard: { ArrowUp: ['up'], ArrowDown: ['down'], ArrowLeft: ['left'], ArrowRight: ['right'],
                Enter: ['select'], Space: ['select'], Escape: ['up', 'left'], KeyH: ['up', 'left'] },
    help: 'Arrows, Enter for the center key, Esc for Home.',
  },
  'yp3-t28m': {
    title: 'YP3-T28M',
    screen: { width: 240, height: 320, inches: 2.8 },
    touch: true,
    body: { color: '#1b1c20', edge: '#4a4d55', radius: 22 },
    keys: [
      { key: 'power', label: 'Power' },
      { key: 'volup', label: 'Vol +' },
      { key: 'voldown', label: 'Vol −' },
    ],
    keyboard: { ...VOLUME, KeyP: ['power'], End: ['power'] },
    help: 'Click the screen to touch it. + and − for volume, P for Power.',
  },
  'yp4': {
    title: 'YP4',
    status: 'in development, not released',
    screen: { width: 240, height: 296, inches: 2.01 },
    touch: false,
    body: { color: '#23262b', edge: '#4c525c', radius: 24 },
    pad: { up: '▲', down: '▼', left: '◀', right: '▶', center: '⏯' },
    above: [
      { key: 'menu', label: 'M', name: 'Menu' },
      { key: 'back', label: 'Back' },
    ],
    keyboard: { ArrowUp: ['up'], ArrowDown: ['down'], ArrowLeft: ['left'], ArrowRight: ['right'],
                Enter: ['select'], Space: ['select'], Escape: ['menu'], KeyH: ['menu'],
                KeyM: ['menu'], Backspace: ['back'] },
    help: 'Arrows, Enter for the center key, Esc or M for Home, Backspace Back: held in Now Playing, it stops.',
  },
  'm7': {
    title: 'M7',
    status: 'in development, not released',
    screen: { width: 128, height: 160, inches: 1.8, guess: true },
    touch: false,
    body: { color: '#33373c', edge: '#6a7078', radius: 18 },
    pad: { up: '▲', down: '▼', left: '◀', right: '▶', center: '⏯' },
    above: [
      { key: 'menu', label: 'M', name: 'Menu' },
      { key: 'back', label: 'Back' },
    ],
    keys: [
      { key: 'power', label: 'Power' },
      { key: 'volup', label: 'Vol +' },
      { key: 'voldown', label: 'Vol −' },
    ],
    keyboard: { ...VOLUME, ArrowUp: ['up'], ArrowDown: ['down'], ArrowLeft: ['left'],
                ArrowRight: ['right'], Enter: ['select'], Space: ['select'],
                Escape: ['menu'], KeyH: ['menu'], KeyM: ['menu'],
                Backspace: ['back'], KeyP: ['power'], End: ['power'] },
    help: 'Arrows, Enter for the center key, Esc or M for Home, Backspace Back (held in Now Playing: stop), + and − volume, P Power.',
  },
  'd30': {
    title: 'D30',
    status: 'in development, not released',
    screen: { width: 240, height: 296, inches: 2, guess: true },
    touch: true,
    body: { color: '#26262c', edge: '#55555f', radius: 22 },
    keys: [
      { key: 'power', label: 'Power' },
      { key: 'voldown', label: 'Vol −' },
      { key: 'volup', label: 'Vol +' },
    ],
    keyboard: { ...VOLUME, Backspace: ['power'], Escape: ['power'], KeyP: ['power'], End: ['power'] },
    help: 'Click the screen to touch it. + and − for volume, Esc or P for Power: a tap is Back, held Home.',
  },
  'ts17': {
    title: 'TS17',
    screen: { width: 128, height: 160, inches: 1.8, guess: true },
    touch: false,
    body: { color: '#2b2a2e', edge: '#55525c', radius: 24 },
    pad: { up: 'M', down: '↩', left: '⏮', right: '⏭', center: '⏯' },
    keys: [
      { key: 'volup', label: 'Vol +' },
      { key: 'voldown', label: 'Vol −' },
      { key: 'power', label: 'Power' },
    ],
    keyboard: { ...VOLUME, ArrowUp: ['up'], ArrowDown: ['down'], ArrowLeft: ['left'],
                ArrowRight: ['right'], Enter: ['select'], Space: ['select'], Escape: ['power'],
                KeyH: ['power'], KeyP: ['power'], End: ['power'] },
    help: 'Arrows, Enter for the center key, + and − volume, Esc or P for Power: a tap is Home.',
  },
  'ts28': {
    title: 'TS28',
    screen: { width: 240, height: 320, inches: 2.5, guess: true },
    touch: true,
    body: { color: '#22303a', edge: '#4b6170', radius: 22 },
    keys: [
      { key: 'back', label: 'Back' },
      { key: 'play', label: '⏯', name: 'Play' },
      { key: 'menu', label: 'M', name: 'Menu' },
      { key: 'volup', label: 'Vol +' },
      { key: 'voldown', label: 'Vol −' },
      { key: 'power', label: 'Power' },
    ],
    keyboard: { ...VOLUME, Backspace: ['back'], Escape: ['back'], Enter: ['play'], Space: ['play'],
                KeyM: ['menu'], KeyP: ['power'], End: ['power'] },
    help: 'Click the screen to touch it. Esc is Back, Enter Play, M Menu, + and − volume, P Power.',
  },
};

// The touch players' other flavor: the same player, but with a card of its own
for (const id of ['yp3-t28m', 'ts28']) {
  const { title } = PLAYERS[id];
  PLAYERS[id + '-vanilla'] = {
    ...PLAYERS[id], runs: id, name: title, title: `${title}, vanilla touch`,
    status: `the same ${title} with Rockbox's own touch and themes, without our additions`,
  };
}
