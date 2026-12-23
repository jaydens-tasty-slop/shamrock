// Keeps what the player wrote to its card in this browser, for each build
// (docs/interface.md, saveCard). A build always unpacks to the same card, so
// only the changed pieces are kept.
const FORMAT = 1;               // raise it when the emulator lays cards out differently
const SAVE_EVERY = 3000;

export const done = request => new Promise((ok, no) => {
  request.onsuccess = () => ok(request.result);
  request.onerror = () => no(request.error);
});
export const finished = transaction => new Promise((ok, no) => {
  transaction.oncomplete = () => ok();
  transaction.onabort = transaction.onerror = () => no(transaction.error);
});

let database = null;
function open() {
  if (!database) {
    const request = indexedDB.open('shamrock', 1);
    request.onupgradeneeded = () => request.result.createObjectStore('pieces');
    database = done(request);
    database.catch(() => { database = null; });
  }
  return database;
}
const piecesOf = name => IDBKeyRange.bound([name, 0], [name, Infinity]);

// extras: the checksum of what else is on the card, if anything
export async function cardName(player, bytes, extras) {
  const hash = new Uint8Array(await crypto.subtle.digest('SHA-256', bytes));
  const hex = Array.from(hash.subarray(0, 12), b => b.toString(16).padStart(2, '0')).join('');
  return `${FORMAT}/${player}/${hex}${extras ? '+' + extras.slice(0, 16) : ''}`;
}

// The kept pieces, for createEmulator's `card`; null for a fresh card.
export async function loadCard(name) {
  const store = (await open()).transaction('pieces').objectStore('pieces');
  const [keys, values] = await Promise.all([done(store.getAllKeys(piecesOf(name))), done(store.getAll(piecesOf(name)))]);
  return keys.length ? keys.map(([, index], i) => ({ index, bytes: values[i] })) : null;
}

async function resetCard(name) {
  const transaction = (await open()).transaction('pieces', 'readwrite');
  transaction.objectStore('pieces').delete(piecesOf(name));
  await finished(transaction);
}

// Only one tab may write a card: resolves to a function that lets go of it, or
// null when another tab has it.
function claim(name) {
  if (!navigator.locks) return Promise.resolve(() => {});
  return new Promise(answer => {
    navigator.locks.request('card ' + name, { ifAvailable: true }, lock => {
      if (!lock) { answer(null); return; }
      return new Promise(release => answer(release));
    });
  });
}

// Saves a running emulator's card from time to time. onTrouble(text) is called
// once if the card can't be kept; what was kept before then stays whole.
export class CardKeeper {
  static async start(name, emu, onTrouble) {
    const keeper = new CardKeeper(name, emu, onTrouble);
    keeper.release = await claim(name);
    if (keeper.release) keeper.timer = setInterval(() => keeper.save(), SAVE_EVERY);
    else keeper.giveUp('This player is open in another tab, so changes made here are not kept.');
    return keeper;
  }

  constructor(name, emu, onTrouble) {
    Object.assign(this, { name, emu, onTrouble, saving: Promise.resolve(), over: false });
  }

  // One save at a time, each in one transaction.
  save() {
    if (!this.over) this.saving = this.saving.then(() => this.write()).catch(e => {
      console.warn('The card was not saved:', e);
      this.giveUp("This browser can't keep changes to the card.");
    });
    return this.saving;
  }

  async write() {
    if (this.over) return;
    const changed = await this.emu.saveCard();
    if (!changed.length || this.over) return;
    const transaction = (await open()).transaction('pieces', 'readwrite'), store = transaction.objectStore('pieces');
    for (const { index, bytes } of changed) store.put(bytes, [this.name, index]);
    await finished(transaction);
  }

  giveUp(why) {
    this.over = true;
    clearInterval(this.timer);
    this.onTrouble(why);
  }

  // Saves what is left and lets another tab have the card. A stopped worker
  // doesn't answer, so this doesn't wait for one.
  async stop({ keep = true } = {}) {
    clearInterval(this.timer);
    if (keep) await Promise.race([this.save(), new Promise(r => setTimeout(r, 2000))]);
    this.over = true;
    this.release?.();
  }

  async reset() {
    await this.saving;
    await this.stop({ keep: false });
    await resetCard(this.name);
  }
}
