# Shamrock

An emulator that boots our real Rockbox firmware images, in the browser and
headless. It models only what our own drivers use, worked out from those
drivers and from measurements on the players. No stock firmware and no boot
ROM: it starts the Rockbox image directly.

- `docs/interface.md`: what the web page and the emulator say to each other.
- `web/`: the page (plain HTML, CSS and JS).

Licence: GPL-2.0-or-later, like Rockbox.
