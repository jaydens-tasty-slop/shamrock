// SPDX-License-Identifier: GPL-2.0-or-later
// This device's microphone, for a player that records: open only while its
// converter runs. What it hears goes to the emulator and nowhere else.

const GRACE_MS = 1000;          // a player that stops for less keeps it
const AT_ONCE_MS = 500;         // refused so soon, nobody was asked
const session = navigator.audioSession, phone = session && navigator.maxTouchPoints > 1;
// An iPhone plays through its earpiece while a page records without echo
// cancellation (WebKit bug 326286). Elsewhere the sound is taken as it is.
const echo = new URLSearchParams(location.search).get('echo');
const SOUND = { echoCancellation: echo ? echo === 'on' : !!phone, noiseSuppression: false, autoGainControl: false };

// The kind of sound is the whole page's: with two players on it (two.html), the
// other one may still record.
let home = window;
try { if (parent.document) home = parent; } catch { /* another site's page */ }
export function playbackOnly() {
  if (session && !home.microphones) session.type = 'playback';      // also with the ring switch on silent
}

// context(): a promise of the page's AudioContext with audio-worklet.js. feed(samples, rate).
// show(text, allow): a line for the person, '' for none; allow: a button's work, or null.
export function createMicrophone({ context, feed, show }) {
  let wanted = false, held = false, turn = 0;   // turn: what an earlier one still waits for is void
  let open = null, busy = false, closing = 0;

  async function begin(tapped) {
    const mine = ++turn, now = () => mine === turn, began = performance.now();
    let stream = null;
    busy = true;
    show('');
    const asking = setTimeout(() => now() && show('The player wants to record. The sound stays on this device.'), AT_ONCE_MS);
    home.microphones = (home.microphones ?? 0) + 1;
    if (session) session.type = 'auto';         // before it opens: 'playback' forbids it
    try {
      if (!navigator.mediaDevices?.getUserMedia) throw new Error('none here');
      stream = await navigator.mediaDevices.getUserMedia({ audio: SOUND });
      const audio = await context();
      if (!now()) throw new Error('too late');
      if (session) session.type = 'play-and-record';
      const [track] = stream.getAudioTracks();
      const from = audio.createMediaStreamSource(stream), node = new AudioWorkletNode(audio, 'microphone', { outputChannelCount: [1] });
      node.port.onmessage = ({ data }) => feed(data, audio.sampleRate);
      from.connect(node).connect(audio.destination);        // it says nothing there, but runs
      open = { stream, from, node, audio };
      track.onended = () => { end(); show('The microphone was taken away: the player records silence.'); };
      show('');
      reroute(audio);
    } catch (e) {
      for (const t of stream?.getTracks() ?? []) t.stop();
      leave();
      if (!now()) return;
      const never = await navigator.permissions?.query({ name: 'microphone' }).then(p => p.state === 'denied', () => false);
      if (!now()) return;
      const unasked = e.name === 'NotAllowedError' && !tapped && !never && performance.now() - began < AT_ONCE_MS + 200;
      if (unasked) show('This app wants the microphone. The sound stays on this device.', () => begin(true));
      else show('No microphone: the player records silence.');
      console.info('No microphone:', e.name, e.message);
    } finally {
      clearTimeout(asking);
      if (now()) busy = false;
    }
  }
  function leave() {
    home.microphones--;
    playbackOnly();
  }
  // Safari keeps a running context's old route and loudness (WebKit bug 218012)
  function reroute(audio) {
    if (phone) audio.suspend().then(() => audio.resume()).catch(() => {});
  }
  function end() {
    turn++;
    busy = false;
    show('');
    if (!open) return;
    const { stream, from, node, audio } = open;
    open = null;
    node.port.onmessage = null;
    node.port.postMessage('stop');
    from.disconnect(); node.disconnect();
    for (const t of stream.getTracks()) { t.onended = null; t.stop(); }
    feed(new Int16Array(0), 0);
    leave();
    reroute(audio);
  }
  function look(atOnce) {
    clearTimeout(closing);
    if (wanted && !held) { if (!open && !busy) begin(false); }
    else if (atOnce) end();
    else closing = setTimeout(end, GRACE_MS);
  }
  return {
    // the player listens, or no longer; gone: it is switched off
    want(on, gone = false) {
      if (gone) held = false;
      if (on !== wanted || gone) { wanted = on; look(gone); }
    },
    // it is paused: nothing listens meanwhile
    hold(on) { held = on; if (on || wanted) look(true); },
  };
}
