// Every player the page can show, as data. To add one: a screen size, a body
// color and its keys. The page builds the skin from this; nothing else in it
// knows one player from another.
//
// pad:    a d-pad ring with a center key. Its corners press both neighbors.
// left / right: rows of side keys, shown under the screen.
// combos: one-tap buttons for key chords, or for a long hold (hold: ms).
// keyboard: KeyboardEvent.code -> key names.
// status: what the page says about the player's Rockbox, unless it is released.
// shortestPress: ms a tapped key stays down, for firmware that looks less often.
// realMips: full speed in million instructions/s, if measured, for "% of real".

const VOLUME = { Equal: ['volup'], NumpadAdd: ['volup'], PageUp: ['volup'],
                 Minus: ['voldown'], NumpadSubtract: ['voldown'], PageDown: ['voldown'] };

export const PLAYERS = {
  'yp3': {
    title: 'YP3',
    screen: { width: 128, height: 160 },
    touch: false,
    body: { color: '#25272d', edge: '#3a3d46', radius: 26 },
    pad: { up: 'M', down: '−', left: '⏮', right: '⏭', center: '⏯' },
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
    screen: { width: 240, height: 320 },
    touch: true,
    body: { color: '#1b1c20', edge: '#4a4d55', radius: 22 },
    keys: [
      { key: 'power', label: 'Power' },
      { key: 'voldown', label: 'Vol −' },
      { key: 'volup', label: 'Vol +' },
    ],
    keyboard: { ...VOLUME, KeyP: ['power'], End: ['power'] },
    help: 'Click the screen to touch it. + and − for volume, P for Power.',
  },
  'yp4': {
    title: 'YP4',
    status: 'in development, not released',
    screen: { width: 240, height: 296 },
    touch: false,
    body: { color: '#23262b', edge: '#4c525c', radius: 24 },
    pad: { up: '▲', down: '▼', left: '⏮', right: '⏭', center: '⏯' },
    keys: [
      { key: 'menu', label: 'M', name: 'Menu' },
      { key: 'back', label: 'Back' },
    ],
    combos: [
      { label: 'Home', keys: ['up', 'left'], hint: 'Up + Left' },
      { label: 'Files', keys: ['select', 'up'], hint: 'Center + Up, in Now Playing' },
      { label: 'Stop', keys: ['select', 'down'], hint: 'Center + Down, in Now Playing' },
    ],
    keyboard: { ArrowUp: ['up'], ArrowDown: ['down'], ArrowLeft: ['left'], ArrowRight: ['right'],
                Enter: ['select'], Space: ['select'], Escape: ['up', 'left'], KeyH: ['up', 'left'],
                KeyM: ['menu'], Backspace: ['back'] },
    help: 'Arrows, Enter for the center key, Esc for Home, M Menu, Backspace Back.',
  },
  'm7': {
    title: 'M7',
    status: 'in development, not released',
    screen: { width: 128, height: 160 },
    touch: false,
    body: { color: '#33373c', edge: '#6a7078', radius: 18 },
    pad: { up: '▲', down: '▼', left: '⏮', right: '⏭', center: '⏯' },
    keys: [
      { key: 'menu', label: 'M', name: 'Menu' },
      { key: 'back', label: 'Back' },
      { key: 'power', label: 'Power' },
      { key: 'voldown', label: 'Vol −' },
      { key: 'volup', label: 'Vol +' },
    ],
    combos: [       // the touch keys report one at a time
      { label: 'Home', keys: ['volup', 'left'], hint: 'Vol + and Left' },
      { label: 'Files', keys: ['power', 'volup'], hint: 'Power + Vol +, in Now Playing' },
      { label: 'Stop', keys: ['power', 'voldown'], hint: 'Power + Vol −, in Now Playing' },
    ],
    keyboard: { ...VOLUME, ArrowUp: ['up'], ArrowDown: ['down'], ArrowLeft: ['left'],
                ArrowRight: ['right'], Enter: ['select'], Space: ['select'],
                Escape: ['volup', 'left'], KeyH: ['volup', 'left'], KeyM: ['menu'],
                Backspace: ['back'], KeyP: ['power'], End: ['power'] },
    help: 'Arrows, Enter for the center key, Esc for Home, M Menu, Backspace Back, + and − volume, P Power.',
    shortestPress: 120,     // it reads the touch keys every 100 ms
  },
  'ts17': {
    title: 'TS17',
    screen: { width: 128, height: 160 },
    touch: false,
    body: { color: '#2b2a2e', edge: '#55525c', radius: 24 },
    pad: { up: 'M', down: '↩', left: '⏮', right: '⏭', center: '⏯' },
    keys: [
      { key: 'voldown', label: 'Vol −' },
      { key: 'volup', label: 'Vol +' },
      { key: 'power', label: 'Power' },
    ],
    keyboard: { ...VOLUME, ArrowUp: ['up'], ArrowDown: ['down'], ArrowLeft: ['left'],
                ArrowRight: ['right'], Enter: ['select'], Space: ['select'], Escape: ['power'],
                KeyH: ['power'], KeyP: ['power'], End: ['power'] },
    help: 'Arrows, Enter for the center key, + and − volume, Esc or P for Power: a tap is Home.',
  },
  'ts28': {
    title: 'TS28',
    screen: { width: 240, height: 320 },
    touch: true,
    body: { color: '#22303a', edge: '#4b6170', radius: 22 },
    keys: [
      { key: 'back', label: 'Back' },
      { key: 'play', label: '⏯', name: 'Play' },
      { key: 'menu', label: 'M', name: 'Menu' },
      { key: 'voldown', label: 'Vol −' },
      { key: 'volup', label: 'Vol +' },
      { key: 'power', label: 'Power' },
    ],
    keyboard: { ...VOLUME, Backspace: ['back'], Escape: ['back'], Enter: ['play'], Space: ['play'],
                KeyM: ['menu'], KeyP: ['power'], End: ['power'] },
    help: 'Click the screen to touch it. Esc is Back, Enter Play, M Menu, + and − volume, P Power.',
  },
};
