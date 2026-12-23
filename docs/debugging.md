# Debugging Rockbox with GDB

`build/shamrock` has a GDB server: GDB's own remote protocol on 127.0.0.1, one debugger at a
time, off unless asked for. No change to the image, no probe, no JTAG. While GDB has the player
halted its time stands still: no timeout, no watchdog, no gap in the sound.

## With arb

    arb yp3-emu gdb build/yp3/rockbox.elf
    arb ts28-emu gdb build/ts28/rockbox.elf --open demos/cube -- -ex 'break cube_rotate' -ex continue

(`yp3t28m-emu`, `yp4-emu`, `m7-emu`, `ts17-emu` for the other players; a dev build, whose
`rockbox-full.tar` or `rockbox.zip` beside the ELF is its card.) That boots the build, halts it
before its first instruction and gives you GDB:

    (gdb) break plugin_start            a plugin that isn't loaded yet: say its name all the same
    (gdb) continue
    ^C                                  halts the player
    (gdb) info threads                  Rockbox's threads, by their names
    (gdb) thread 5
    (gdb) backtrace                     where that one waits
    (gdb) info sharedlibrary            the plugin and the codec in memory now
    (gdb) watch current_tick            who writes it?
    (gdb) monitor key select down       presses a key; then `up`
    (gdb) monitor touch 0 120 80 down   finger 0 at 120,80
    (gdb) detach                        the player goes on without you

Breakpoints (128) work in RAM and in flash alike, watchpoints (16) also for reads (`rwatch`,
`awatch`). A crash halts at the instruction that did it, before Rockbox's panic screen;
`continue` goes on to that screen. `x` and `print` reach the devices' registers too: some of
those change when they are read.

`--window` shows the player in a window as well, with its keys, touch and sound (`make window`
first). It works on while GDB has the player halted: closing it ends the player when GDB next
lets it go on.

The player runs at its own pace; `--fast` lets it run as fast as the PC can.

It takes the first GDB that starts here and knows ARM: the toolchain's `arm-none-eabi-gdb`,
`gdb-multiarch`, or `gdb` (Arch Linux's knows every processor). To name one:

    [targets.yp3-emu]
    gdb = "/usr/bin/gdb"

## With VS Code

`arb yp3-emu gdb build/yp3/rockbox.elf --serve` starts the player and waits, on port 3333, for
as many sessions as you like, one after the other; Ctrl-C there ends it. In Rockbox's
`.vscode/launch.json`, with Microsoft's C/C++ extension:

    {
        "name": "Rockbox in Shamrock",
        "type": "cppdbg",
        "request": "launch",
        "program": "${workspaceFolder}/build/yp3/rockbox.elf",
        "cwd": "${workspaceFolder}",
        "MIMode": "gdb",
        "miDebuggerPath": "/usr/bin/gdb",
        "miDebuggerServerAddress": "127.0.0.1:3333",
        "targetArchitecture": "arm",
        "setupCommands": [
            { "text": "source ${workspaceFolder}/build/emu-runs/session-shell/yp3-emu/gdb.init" }
        ]
    }

`gdb.init`, which arb writes, tells GDB where the plugins' and codecs' symbols are. (The
commands VS Code sends have been tried with GDB alone, not from VS Code itself.)

## Without arb

    build/shamrock yp3 package=rockbox.tar gdb=3333     # waits for GDB, then: run 1000, ...
    gdb rockbox.elf -ex 'set sysroot BUILD/lib/rbcodec/codecs' \
        -ex 'set solib-search-path BUILD/apps/plugins:BUILD/lib/rbcodec/codecs' \
        -ex 'target remote 127.0.0.1:3333'

Time passes only during the program's `run`. `gdb PORT` on its command line does the same later.

## Good to know

- A watchpoint sees what the processor does, not what the hardware writes by DMA (the card's
  data, sound being recorded).
- Plugins and codecs are GDB's shared libraries. The server sees `lc_open()` and
  `codec_load_file()` return, so a plugin that was open before GDB came isn't in the list:
  connect first, or add it with `add-symbol-file cube.elf`.
- A plugin that has ended stays in the list until another one takes its place.
- Of a thread that waits, only r4-r11, sp, lr and pc are known: the rest wasn't saved.
- Every instruction is slower while a watchpoint is set, and only then.
- Rockbox is built with -Os or -O2: `next` jumps about, and some variables are "optimized out".
