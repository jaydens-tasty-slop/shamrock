# The players' Bluetooth

The TS17 and the TS28 have a Bluetooth controller here, so Rockbox's own driver and stack
run as they are, in a release too. Several players in one program, or in several frames or
tabs of a browser, are in range of each other, and there is a headset. No radio is involved:
nothing here reaches a real device. The other players have no Bluetooth here yet.

## Try it

On the page: *More*, *Bluetooth*. The headset there is found by a player whose Bluetooth is
on, and you hear what arrives at it. *Two players side by side* opens `two.html`: two players
with a card each and Bluetooth on, and sliders for what is between them. `&open=PLUGIN` in
its address starts both with a plugin, `&player2=ts17` makes the right one another
player. Two tabs work as well, but a hidden tab is paused, and a paused player hears nothing.

In the headless program, `and` starts another player beside the first:

    build/shamrock ts28 package=A "set=bluetooth: on" and ts28 package=B "set=bluetooth: on"

    run 7000            time passes for all of them, in steps of 2 ms
    player 2            the commands after it are for that one
    bluetooth           on connectable links=1 encrypted sent=1325 received=1312 repeated=0
    air loss 30         percent; `air distance 40`: metres; `air delay 20`: ms
    headset on          the headset; `headset`: what it got so far
    headset record F    its SBC frames; F.pcm: their sound
    headset press play  its buttons

The same commands do the same in every run, to the last byte.

- `test/players.py`: several dev builds in one emulator, for a test in Python: their shells,
  logs, touches, and their pictures side by side.
- `test/bluetooth.py BUILD BUILD`: Rockbox's test of the link between players (`bt stack
  link`, in builds with `HAVE_BT_LINK`), twice, and out of range. With `--rockbox SOURCE
  --games pong chat chess`, Rockbox's own test plays those.
- `test/headset.py BUILD`: pairs, plays three songs with covers, and listens.
- `node test/two.mjs PACKAGE`: Pong between two players on the page; `node test/headset.mjs
  PACKAGE`: from the menus to music in the headset there.

## What is there

`emu/larkbt.c` is the mailbox between the two processors: rings in shared memory, a
doorbell and an interrupt. The real controller runs on a second core, from files in the player's flash that belong to the
manufacturer. Shamrock has neither: where the flash is blank it puts files of the same names
without any code in them, and answers for that core, 270 ms after the reset as on a TS28.

`emu/btc.c` is the controller, by the Core Specification's HCI: what Rockbox's stack uses of
it, and "unknown command" for the rest. Inquiry with names and signal strength, paging,
Just Works pairing, link keys, ACL data with its six buffers, sniff, role switches, and the
reasons for which links end. It depends on nothing of the player, so another chip's
transport can be put before it.

`emu/air.c` carries what the controllers say to each other. A packet takes the slots a 2-DH
packet of its size takes, and 3 ms more. A lost one is sent again, as on a real link: it is
late, never gone, and after the supervision timeout the link is.

`emu/headset.c` is an A2DP sink with the controller under it and a decoder (`emu/sbc.c`). It counts the times it had nothing to play,
with 150 ms in store at the start.

## What it is like

- 500 messages each way between two TS28s take 3.4 to 4.7 s here and 2.6 to 2.8 s between real
  players; the round trip is 20 to 40 ms in both.
- How distance weakens the signal, and at what strength packets are lost, are guesses:
  whole to 16 m, nothing from 63 m.
- "Encrypted" is a state. Keys are compared, and a wrong one is refused, but nothing is
  enciphered. There is no pairing with a PIN or with six digits to compare.
- Not there: Bluetooth LE, SCO (calls), absolute volume at the headset, interference between
  links, and the controller's own bugs, of which the real one has some.
- In a browser the frames run by the device's clock, each for itself, so a run there is
  not repeatable. Players on two phones would need a connection between them (WebRTC, say):
  `air_out` and `air_in` in `emu/web.c` are where it would go.
