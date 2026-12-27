# The player's USB

The players have their USB controller here (`emu/musb.c`; the TS17's and TS28's is
`emu/larkusb.c`), and Rockbox's own
driver and USB stack run on it unmodified: the player asks to be connected, answers a PC's
questions, and is a disk, or a serial port in a dev build. The other end of the cable is a
USB/IP server, the protocol Linux has for USB devices on other machines.

    build/shamrock yp3 package=FILE usbip=3240

It listens on 127.0.0.1 only, and only when asked to. With `usb=full` as well, the PC's port
has no high speed, like one behind an old hub. Without `usbip=` the cable leads to a
charger. The player's time passes only with `run`:

    key usb down        plugs the cable in; `key usb up` pulls it out
    run 5000            the player sees it, and is asked what it is
    usb                 ok ready: it can be attached
    run 20 usb          lets 20 ms pass, or less: until something happens on the USB

`usb` says `not connected`, `asking`, `ready` or `attached`. In the window
(`build/shamrock-window`) time passes by itself.

## A client

- `test/usb.py` holds a small one in Python, without the kernel and without root.
- Linux's own, as root, for a player in the window:

      modprobe vhci-hcd
      usbip attach -r 127.0.0.1 -b 1-1

  Linux then has a disk or a serial port like any other. This has run only in the virtual
  machine of `test/usb_linux.py`, which does what these two commands do.

The player's serial number is `SHAMROCK-` and its name. Rockbox gives none on these players;
the server adds it, so that nobody takes an emulated player for a real one.

## What it is like

- One packet at a time, each with its time on the bus. The YP4, M7 and D30 come up at high
  speed if their driver asks for it (POWER's HSENAB) and the port has it; no released
  Rockbox does so yet. There the receive count goes wrong now and then while the buffer may
  hold two packets, as on a real YP4: RXMAXP = 0x401 makes it hold one. All others run at full speed. An emulated YP3 is read at
  1.1 MB/s and written at 0.9 to 1.0 MB/s; a real one reached 1.0 and 0.9. The TS17 and the
  TS28 are high-speed devices; here they fall back to full speed, read at 0.7 to 0.8 MB/s and
  written at 0.3 MB/s. That says nothing about the players' own speed.
- A PC gives up on a question during enumeration after 5 s, resets the player and asks again,
  up to three times more.
- Unplugged in the middle of a transfer, the transfer ends there and the client is cut off.
- Not there: suspend (Rockbox's driver doesn't ask to be told), isochronous transfers (USB
  audio), and the boot ROM's download mode.
