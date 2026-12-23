# Page and emulator

The emulator is one ES module, `web/emu/shamrock.js`, plus the files beside
it that it loads itself (wasm, worker). The page never sees which CPU core is
inside. Everything below runs on the page's main thread; the CPU runs in a
worker.

```js
import { start, players } from "./emu/shamrock.js";

const emu = await start({
  player: "yp3",            // a key of `players`
  bundle: arrayBuffer,      // a .shamrock bundle: flash image + card files
  card: arrayBuffer|null,   // a saved card (emu.saveCard()) instead of the bundle's
  onFrame(rgba, w, h) {},   // Uint8ClampedArray, w*h*4, valid during the call; at most
                            // one per animation frame, only when the screen changed
  onBacklight(level) {},    // 0 (off) .. 100
  onStats(s) {},            // once a second, see below
  onLog(text) {},           // the firmware's log and the emulator's own notes
  onStop(reason) {},        // "off" | "crash: ..." | "stopped"
});

emu.key("up", true);        // press; false releases. Names: players[p].keys
emu.touch(x, y, down);      // panel pixels, players with a touch panel only
emu.audio(audioContext);    // from the tap that starts sound: returns an AudioNode,
                            // not yet connected. Until then the sound is dropped
emu.speed(mhz);             // cap on the emulated CPU, null: the player's own
emu.pause(true);
await emu.saveCard();       // ArrayBuffer: the card as it is now
emu.stop();
```

`players` describes each player without starting it:

```js
{ yp3: { name: "YP3", width: 128, height: 160, touch: false,
         keys: ["up", "down", "left", "right", "select"] },
  yp3t28m: { name: "YP3-T28M", width: 240, height: 320, touch: true, keys: [...] },
  ts28: { name: "TS28", width: 240, height: 320, touch: true, keys: [...] } }
```

`onStats`:

```js
{ mips: 71.2,       // million guest instructions a second, wall clock, while busy
  realtime: 0.98,   // guest seconds per wall second (1 = keeps up)
  idle: 0.40 }      // share of guest time the firmware slept
```

Notes for the page:

- Expect SharedArrayBuffer: serve the page cross-origin isolated (the service
  worker that adds COOP/COEP). If the chosen core turns out not to need it,
  this line goes.
- `start` rejects with an Error whose message can be shown to the user.
- One emulator at a time; `stop()` frees everything.
- `.shamrock` bundles come from `tools/bundle.py`. "Open a file" for a release
  `.tar.xz` goes through the same `bundle` argument: the emulator tells the
  two apart.
