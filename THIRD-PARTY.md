# Other people's work in here

- `emu/xz/`: XZ Embedded, by Lasse Collin and Igor Pavlov, under the BSD Zero
  Clause License (0BSD). From https://github.com/tukaani-project/xz-embedded,
  unchanged.
- `web/emu/shamrock.wasm`, when built, contains parts of Emscripten's C library
  (musl and dlmalloc), under the MIT licence and CC0:
  https://github.com/emscripten-core/emscripten.

## Emulators Shamrock learned from

Shamrock's code was written for it, by Claude, but not in a clean room: source
and documents of the emulators below were read first, on the day the processor
core was begun (2026-12-22) or the day the debugger was. Treat Shamrock as a
work derived from them. It is GPL-2.0-or-later as a whole, which the licences
of all the code that was read allow.

- **QEMU** 11.1.4, https://www.qemu.org, and its WebAssembly fork
  https://github.com/ktock/qemu-wasm. QEMU as a whole is GPL-2.0; its files
  carry their own terms. Read: the board file `hw/arm/stm32vldiscovery.c`
  (MIT, Copyright (c) 2021 Alexandre Iooss, Copyright (c) 2014 Alistair
  Francis), the property list in `hw/arm/armv7m.c` (GPL, Copyright (c)
  2006-2007 CodeSourcery), and parts of the fork's `tcg/wasm32` files
  (GPL-2.0-or-later, Copyright (c) 2009, 2011, 2016 Stefan Weil; MIT, Copyright
  (c) 2018 SiFive, Inc, 2008-2009 Arnaud Patard, 2009 Aurelien Jarno, 2008
  Fabrice Bellard, 2009, 2011 Stefan Weil). The YP3's hardware first ran as a
  machine inside QEMU, and QEMU's results are what `test/cpu_vs_qemu.py`
  compares the processor with. Its ARM translator was not opened.
- **rsemu** 0.0.4, https://github.com/KarpelesLab/rsemu, MIT, Copyright (c)
  2026 Karpeles Lab Inc. Read: the description, the list of public functions
  and the run loop of its Cortex-M core (`src/cpu/arm/v7m/mod.rs`), and its
  STM32F407 machine file.
- **zmu**, https://github.com/jjkt/zmu, Apache-2.0. Read: its README, build
  files and CoreMark script; it was built and timed. None of its processor's
  source was opened.
- **mini-gdbstub**, https://github.com/RinHizakura/mini-gdbstub, MIT, Copyright
  (c) 2022 RinHizakura. Read: `gdbstub.h`, `gdbstub.c`, `conn.c` and parts of
  the rest, summarised, before `emu/gdb.c` was written.

## The Bluetooth headset's decoder

- **SBC library of BlueZ**, http://www.bluez.org, LGPL-2.1-or-later, Copyright (C)
  2004-2010 Marcel Holtmann, 2004-2005 Henryk Ploetz, 2005-2008 Brad Midgley, 2008-2010
  Nokia Corporation, 2012-2013 Intel Corporation. Read: its encoder, as it is in Rockbox's
  port (`firmware/bluetooth/sbc_enc.c`), before `emu/sbc.c` was written. The tables there
  are taken from it; treat the file as derived from the library.
- The controller (`emu/btc.c`) and the headset were written after Rockbox's own stack
  (`firmware/bluetooth`, GPL-2.0-or-later) and the Bluetooth specifications. No other
  controller's or emulator's source was read for them.

The MIT licence, for the parts above that are under it:

> Permission is hereby granted, free of charge, to any person obtaining a copy
> of this software and associated documentation files (the "Software"), to deal
> in the Software without restriction, including without limitation the rights
> to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
> copies of the Software, and to permit persons to whom the Software is
> furnished to do so, subject to the following conditions:
>
> The above copyright notice and this permission notice shall be included in all
> copies or substantial portions of the Software.
>
> THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
> IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
> FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
> AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
> LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
> OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
> SOFTWARE.

## Packages

The Rockbox packages the site offers are Rockbox builds, GPL-2.0-or-later, with
the licences of what they contain in their `.rockbox/licenses` folder. Each
one's source is linked from the build picker.
