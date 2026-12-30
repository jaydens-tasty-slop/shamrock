# Page and emulator

One ES module, `web/emu/emulator.js`, plus the files beside it that it loads
itself (wasm, worker). The page never sees which CPU core is inside. The CPU
runs in a worker; the calls below are for the page's main thread.

```js
const emu = await createEmulator({ player, file: { name, bytes, once }, extras, open, card,
                                   settings, air, onAudio, onMicrophone, onStatus, onExit });
```

- `player`: `"yp3"`, `"yp3-t28m"`, `"yp4"`, `"m7"`, `"d30"`, `"ts17"` or `"ts28"`.
- `file`: the build as downloaded (a release `.tar.xz`, or a dev build's file
  in the same format), a Uint8Array and its name. The emulator unpacks it. `once`:
  the page doesn't need the bytes again, so they are moved to the worker, not copied.
- `extras`: null, or more files for the card: `{ bytes, files: [{ path, size, type, needs }] }`,
  `bytes` holding them one after the other. A file is left out if the card lacks the file it
  `needs` (a book without Reader, a video without the Video Player), a `model` if the card has
  it already. A card with extras is another card: keep what `saveCard()` gives apart.
- `open`: null, or what the player starts with: `{ plugin, file }`, a plugin of the build as
  `"apps/clock"` (or a folder of them, `"games/sgt_puzzles/"`) and, if it opens one, a file by its path on the card. It is set up on the card, so don't keep that card.
- `card`: what `saveCard()` returned earlier for the same file, all of it, the
  newest of each `index`; or null for a fresh card: the build's own card files.
  The same file always unpacks to the same card.
- `settings`: null, or lines as in `config.cfg` that the player has at each start
  (`"bluetooth: on"`). They are on the card, so keep that card apart too.
- `air`: null, or this player's number among those in other frames and tabs, 1 to 255, for its
  Bluetooth address (`docs/bluetooth.md`). They reach each other through a BroadcastChannel,
  `shamrock-air`; a message `{ set: { delay, loss, distance } }` there sets what is between them all.
- `onStatus({ stage, progress })`: text and 0..1 while loading.
- `onExit({ reason })`: `"power off"`, or a crash or fault in words.
- `onAudio(samples, rate)`: interleaved stereo Int16Array, any chunk size and
  rate. The page buffers and resamples.
- `onMicrophone(on)`: the player begins or stops to listen to its microphone (its converter
  runs). The page opens this device's then, and only then: `web/microphone.js`.
- It rejects with an Error whose message can be shown to the user.

Methods:

- `frame()`: once per animation frame. `{ width, height, pixels, brightness, cornerRadius }`
  or null if nothing changed since the last call. Whole pictures only, at most one
  for each refresh of the player's panel; a slow page skips some. `pixels` is a Uint16Array of
  RGB565, valid until the next call; `brightness` 0..1, 0 is backlight off (a
  brightness change alone also returns a frame). `cornerRadius`: of the glass, in
  panel pixels, 0 for square corners. `pixels` has what the corners hide too.
- `key(name, down, at)`: physical keys: up, down, left, right, select, power,
  volup, voldown, menu, back, play. A player ignores the ones it doesn't have.
  Chords are two keys down. `at` as for `touch`.
- `touch(id, x, y, down, at)`: panel pixels, id 0 or 1. `at`: when it happened,
  on the clock of `performance.now()` (default: now). The player gets keys
  and touches as far apart as they happened, even if the page passes them on late.
- `stats()`: running totals `{ instructions, guestMs, idleMs, underruns }`, and
  `percent`: 100, or less while the host is too slow and the player's CPU runs
  slower for it (its clock, sound and screen keep their pace). `idleMs` is guest time the firmware slept: instructions / (guestMs - idleMs)
  is its working speed.
- `headset(on)`: a Bluetooth headset beside the player; `stats().headset` is 0 without it,
  1 while it waits, 2 linked, 3 playing. Its sound comes by `onAudio`.
- `microphone(samples, rate)`: what this device's microphone hears, a mono Int16Array of any size,
  as it comes; the buffer is moved. The player hears it some 30 ms later, or silence if nothing
  comes, and never more than 120 ms later: what a slow host can't keep up with is left out. Rate 0
  ends it.
- `pause()`, `resume()`, `stop()`.
- `saveCard()`: a promise of what was written to the card since the last call:
  `[{ index, bytes }]`, 64 KiB pieces. Often empty.

The module also exports `speedTest()`: how fast the CPU core runs in this
browser, `{ arithmetic, filter, branches }` in millions of instructions a
second, after about 6 s. The YP3 at 64 MHz needs about 56 (docs/cpu-core.md). Pause a running
player first.

## Links

- `?build=ID&player=PLAYER`: that build. `build=latest`: the player's newest, a dev build or
  a release. `&full`: with everything, not the quick copy.
- `&open=apps/clock`: the player starts with that plugin, by its path under
  `/.rockbox/rocks` without `.rock`, or in that folder with a `/` at the end
  (`games/sgt_puzzles/`); quitting it leads to the main menu. The card is new each
  time. It works with every build that has the plugin; without it the page says so.
- `&embed`: the player and its keys alone, for an `<iframe>` in any site's page. 340 x 600
  pixels hold every player. Nothing but the page and the build list is loaded before the tap.
  A player that is to record there needs `allow="microphone"` on the `<iframe>`.
- `&echo=on` or `off`: the browser's echo cancellation on the microphone. Without it, on for an
  iPhone or iPad, whose playback would move to the earpiece, and off elsewhere.

- `two.html` with the same `build`, `player` and `open`: two players side by side. `&player2=`: the
  right one, if it is another. In its frames `&as=1` and `&as=2` give each its own card.

## Demos

`/demo/NAME` opens one plugin, and `/demo/NAME?embed` is the same for a frame: for links from
other sites, which need no change when a build, a path or an option here does.
`tools/demos.py` holds the table and writes the pages when the site is published. Each takes the
first of its players whose newest *release* has the plugin; if there is none, its page says so
and leads to the full emulator. An unknown name is a 404. `/demo/demos.json` says what each
name opens now.

A demo has the player, a line on its keys, Restart and a link to the full emulator. It has its
own copy of the page's files (`/demo/page/`), as the service worker of an earlier visit would
give it old ones. Its card is thrown away and its build isn't kept, so what a visitor keeps
here stays as it is. A name stays once a site links to it. `test/demos.mjs [SITE]` opens them
all: one that fails stops a push, and is a warning when the workflow is started by hand for new builds.

## Build list

`web/builds.json`, written by `tools/builds.py`: `{ builds: [{ id, title, date,
kind, source, note, files }] }`; a dev build has `branch` and `commit` too. `note`, if there is
one, is what is new in a few words (`--note`, up to 80 characters); without it the list shows nothing there. `files` has
one entry per player, `{ url, size, full: { url, size } }`: the page starts with
the small package at `url` (`tools/slim.py`) and offers `full`. Both have a `sha256`: a
download counts only if it matches. `videos`: true if the build has the Video Player. `extras`,
beside `builds`: test music, books and videos in one file (`tools/builds.py extras`),
`{ url, size, sha256, credits, files }`; `tools/test_videos.py` makes the videos. `testFiles`, if it
is there, goes before `extras`, which is then the version before, for a page that doesn't know
`testFiles`. Its `start` is that version's `{ size, sha256 }`: the file begins with it, and a page that
has kept it fetches only the rest. Both end in .xz, which they are not, because GitHub Pages sends
that type as it is.

A dev build is `tools/dev_build.py`'s, published by `tools/publish_dev.sh` as a
prerelease of this repository with the archive of its exact source. The newest
two stay, and an older one with a player's last package (`tools/dev_releases.sh`);
the site takes those (`tools/fetch-dev.sh`). A touch player's vanilla flavour (`--flavour vanilla`:
Rockbox's own touch and themes) is in the list as a player of its own, `ts28-vanilla` or
`yp3-t28m-vanilla`, so that the two don't share a card; the page shows it as a build of the TS28 or
the YP3-T28M (`flavor` in `web/players.js`).

The page works two things out from the list: a player none of whose builds is a release is "in
development", and a player is offered once there is a build for it. A tap on a player goes on with the
build it was left with, else its newest release, else its newest dev build.

## Without a connection

`tools/version.py`, run last before the site is published, writes `web/version.js`: the page's
own files and their checksums. `web/sw.js` keeps them as one version and serves them from there;
a new version is fetched whole beside it and takes over at the next visit, before a player
starts. A checkout has no `version.js`, and there every file comes from the server.

Builds are in IndexedDB (`web/shelf.js`), in 1 MB pieces, so a broken download goes on. What
someone keeps (`web/keep.js`) stays until they delete it, also when it is no longer in the list.
