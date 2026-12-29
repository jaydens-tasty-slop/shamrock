// Every player the page can show, as data. To add one: a screen size, a body
// color and its keys. The page builds the skin from this; nothing else in it
// knows one player from another.
//
// screen: its pixels, and its diagonal in inches for "Real size". guess: not
//         measured or stated for this player.
// pad:    a d-pad ring with a center key. Its corners press both neighbors.
// above:  the two keys over the ring's shoulders, as on the player's front.
// keys:   the other keys, which sit on the player's sides, in their order there.
// side:   which side of the ring a key goes on in the page.
// keyboard: KeyboardEvent.code -> key names.
// help:   the same for people: [keys, what they do].
// tips:   what isn't written on the keys: [what, how].
// runs:   for a flavor of a player: the player it is. The list of players leaves
//         it out; its builds are among that player's, under the name in flavor.
// realMips: full speed in million instructions/s, if measured, for "% of real".

const VOLUME = { Equal: ['volup'], NumpadAdd: ['volup'], PageUp: ['volup'],
                 Minus: ['voldown'], NumpadSubtract: ['voldown'], PageDown: ['voldown'] };

// from the edges of the glass
const SWIPES = [['Back', 'Swipe in from the left'], ['Home', 'Swipe up from below'], ['Now Playing', 'Swipe down from above']];

export const PLAYERS = {
  'yp3': {
    title: 'YP3',
    screen: { width: 128, height: 160, inches: 1.8, guess: true },
    touch: false,
    body: { color: '#25272d', edge: '#3a3d46', radius: 26 },
    pad: { up: 'M', down: 'VOL', left: '⏮', right: '⏭', center: '⏯' },
    keyboard: { ArrowUp: ['up'], ArrowDown: ['down'], ArrowLeft: ['left'], ArrowRight: ['right'],
                Enter: ['select'], Space: ['select'], Escape: ['up', 'left'], KeyH: ['up', 'left'] },
    help: [['Arrows', 'The ring'],
           ['Enter', 'Center'],
           ['Esc', 'Home: Up + Left'],
           ['Enter + ↑', 'Files, in Now Playing'],
           ['Enter + ↓', 'Stop, in Now Playing']],
    tips: [['Home', 'Up + Left together, or press the ring where they meet'],
           ['Files', 'Center + Up, in Now Playing'],
           ['Stop', 'Center + Down, in Now Playing']],
  },
  'yp3-t28m': {
    title: 'YP3-T28M',
    screen: { width: 240, height: 320, inches: 2.8 },
    touch: true,
    body: { color: '#1b1c20', edge: '#4a4d55', radius: 22 },
    keys: [
      { key: 'power', label: 'Power', side: 'left' },
      { key: 'volup', label: 'Vol +', side: 'right' },
      { key: 'voldown', label: 'Vol −', side: 'right' },
    ],
    keyboard: { ...VOLUME, KeyP: ['power'], End: ['power'] },
    help: [['Mouse', 'Touch the screen'],
           ['+ −', 'Volume'],
           ['P', 'Power']],
    tips: SWIPES,
  },
  'yp4': {
    title: 'YP4',
    screen: { width: 240, height: 296, inches: 2.01 },
    touch: false,
    body: { color: '#23262b', edge: '#4c525c', radius: 24 },
    pad: { up: '▲', down: '▼', left: '◀', right: '▶', center: '⏯' },
    above: [
      { key: 'menu', label: 'M', name: 'Menu', side: 'left' },
      { key: 'back', label: 'Back', side: 'right' },
    ],
    keyboard: { ArrowUp: ['up'], ArrowDown: ['down'], ArrowLeft: ['left'], ArrowRight: ['right'],
                Enter: ['select'], Space: ['select'], Escape: ['menu'], KeyH: ['menu'],
                KeyM: ['menu'], Backspace: ['back'] },
    help: [['Arrows', 'The ring'],
           ['Enter', 'Center'],
           ['Esc', 'Menu: home'],
           ['Backspace', 'Back; held in Now Playing, stop']],
    tips: [['Home', 'M'],
           ['Stop', 'Hold Back, in Now Playing']],
  },
  'm7': {
    title: 'M7',
    screen: { width: 128, height: 160, inches: 1.8, guess: true },
    touch: false,
    body: { color: '#33373c', edge: '#6a7078', radius: 18 },
    pad: { up: '▲', down: '▼', left: '◀', right: '▶', center: '⏯' },
    above: [
      { key: 'menu', label: 'M', name: 'Menu', side: 'left' },
      { key: 'back', label: 'Back', side: 'right' },
    ],
    keys: [
      { key: 'power', label: 'Power', side: 'left' },
      { key: 'volup', label: 'Vol +', side: 'right' },
      { key: 'voldown', label: 'Vol −', side: 'right' },
    ],
    keyboard: { ...VOLUME, ArrowUp: ['up'], ArrowDown: ['down'], ArrowLeft: ['left'],
                ArrowRight: ['right'], Enter: ['select'], Space: ['select'],
                Escape: ['menu'], KeyH: ['menu'], KeyM: ['menu'],
                Backspace: ['back'], KeyP: ['power'], End: ['power'] },
    help: [['Arrows', 'The ring'],
           ['Enter', 'Center'],
           ['Esc', 'Menu: home'],
           ['Backspace', 'Back; held in Now Playing, stop'],
           ['+ −', 'Volume'],
           ['P', 'Power']],
    tips: [['Home', 'M'],
           ['Stop', 'Hold Back, in Now Playing']],
  },
  'd30': {
    title: 'D30',
    screen: { width: 240, height: 296, inches: 1.8, guess: true },
    touch: true,
    body: { color: '#26262c', edge: '#55555f', radius: 22 },
    keys: [
      { key: 'power', label: 'Power', side: 'left' },
      { key: 'voldown', label: 'Vol −', side: 'right' },
      { key: 'volup', label: 'Vol +', side: 'right' },
    ],
    keyboard: { ...VOLUME, KeyP: ['power'], End: ['power'] },
    help: [['Mouse', 'Touch the screen'],
           ['+ −', 'Volume'],
           ['P', 'Power: a tap locks']],
    tips: [...SWIPES, ['Lock', 'Tap Power']],
  },
  'ts17': {
    title: 'TS17',
    bluetooth: true,            // in the emulator too
    screen: { width: 128, height: 160, inches: 1.8, guess: true },
    touch: false,
    body: { color: '#2b2a2e', edge: '#55525c', radius: 24 },
    pad: { up: 'M', down: '↩', left: '⏮', right: '⏭', center: '⏯' },
    keys: [
      { key: 'volup', label: 'Vol +', side: 'left' },
      { key: 'voldown', label: 'Vol −', side: 'left' },
      { key: 'power', label: 'Power', side: 'right' },
    ],
    keyboard: { ...VOLUME, ArrowUp: ['up'], ArrowDown: ['down'], ArrowLeft: ['left'],
                ArrowRight: ['right'], Enter: ['select'], Space: ['select'], Escape: ['power'],
                KeyH: ['power'], KeyP: ['power'], End: ['power'] },
    help: [['Arrows', 'The ring'],
           ['Enter', 'Center'],
           ['Esc', 'Power: a tap is home'],
           ['+ −', 'Volume']],
    tips: [['Home', 'Tap Power'],
           ['Off', 'Hold Power']],
  },
  'ts28': {
    title: 'TS28',
    bluetooth: true,
    screen: { width: 240, height: 320, inches: 2.5, guess: true },
    touch: true,
    body: { color: '#22303a', edge: '#4b6170', radius: 22 },
    keys: [
      { key: 'back', label: 'Back', side: 'left' },
      { key: 'play', label: '⏯', name: 'Play', side: 'left' },
      { key: 'menu', label: 'M', name: 'Menu', side: 'left' },
      { key: 'volup', label: 'Vol +', side: 'right' },
      { key: 'voldown', label: 'Vol −', side: 'right' },
      { key: 'power', label: 'Power', side: 'right' },
    ],
    keyboard: { ...VOLUME, Backspace: ['back'], Escape: ['back'], Enter: ['play'], Space: ['play'],
                KeyM: ['menu'], KeyP: ['power'], End: ['power'] },
    help: [['Mouse', 'Touch the screen'],
           ['Esc', 'Back'],
           ['Enter', 'Play'],
           ['M', 'Menu'],
           ['+ −', 'Volume'],
           ['P', 'Power']],
    tips: SWIPES,
  },
};

// The touch players' other flavor: the same player, but with a card of its own
for (const id of ['yp3-t28m', 'ts28'])
  PLAYERS[id + '-vanilla'] = { ...PLAYERS[id], runs: id, tips: [],
    flavor: { title: 'Vanilla', about: "Rockbox's own touch and themes, without our additions" } };

// The player itself, for one of its flavors
export const deviceOf = id => PLAYERS[id].runs ?? id;
// A player's flavors, itself first
export const flavorsOf = id => Object.keys(PLAYERS).filter(f => deviceOf(f) === deviceOf(id));
// "TS28", or "TS28 vanilla" for a flavor of it
export const nameOf = id => PLAYERS[id] ? PLAYERS[id].title + (PLAYERS[id].flavor ? ' ' + PLAYERS[id].flavor.title.toLowerCase() : '') : id;
