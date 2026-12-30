# SPDX-License-Identifier: GPL-2.0-or-later
# make: the headless program, build/shamrock. make window: the same with a
# window (SDL2), build/shamrock-window. make wasm: web/emu/shamrock.wasm,
# with emcc on the PATH or in a container (EMCC_RUN).
CORE = session cpu decode fpu machine panel sdcard musb sl6801 yp3 yp3t28m cst726 yp4 m7 d30 lark larkusb larkbt btc air headset sbc tengsen i2c ft5x06 rda5807 mic package fat32 bench \
       xz/xz_crc32 xz/xz_crc64 xz/xz_dec_lzma2 xz/xz_dec_stream
CFLAGS = -std=gnu11 -O2 -g -Wall -Wextra -ffp-contract=off
DEFS = -DXZ_USE_CRC64 -Iemu -Iemu/xz
HEADERS = $(wildcard emu/*.h emu/xz/*.h)
EMSDK = docker.io/emscripten/emsdk:4.0.10
EMCC_RUN ?= podman run --rm -v $(CURDIR):/src -w /src $(EMSDK)

PROGRAM = $(CORE:%=build/%.o) build/gdb.o build/usbhost.o build/usbip.o build/headless.o
build/shamrock: $(PROGRAM) build/no_window.o
	$(CC) -o $@ $^ -lm
window: build/shamrock-window
build/shamrock-window: $(PROGRAM) build/window.o
	$(CC) -o $@ $^ $$(pkg-config --libs sdl2) -lm
build/window.o: DEFS += $$(pkg-config --cflags sdl2)
build/%.o: emu/%.c $(HEADERS)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(DEFS) -c -o $@ $<

build/test-musb: test/musb.c build/musb.o build/usbhost.o
	$(CC) $(CFLAGS) $(DEFS) -o $@ $^

build/test-btc: test/btc.c emu/btc.c emu/air.c emu/headset.c emu/sbc.c $(HEADERS)
	$(CC) $(CFLAGS) $(DEFS) -fsanitize=address,undefined -fno-sanitize-recover=undefined \
	    -o $@ $(filter %.c,$^) -lm

# the CPU core alone, for test/cpu_vs_qemu.py
build/cputest: test/cputest.c build/cpu.o build/decode.o build/fpu.o
	$(CC) $(CFLAGS) $(DEFS) -o $@ $^ -lm

# `make wasm` calls make again where emcc is, for a few files at a time
wasm:
	$(EMCC_RUN) make -j4 web/emu/shamrock.wasm
EMFLAGS = -std=gnu11 -O3 -Wall -Wextra -Wno-attributes -ffp-contract=off
web/emu/shamrock.wasm: $(CORE:%=build/wasm/%.o) build/wasm/web.o
	emcc $(EMFLAGS) -sSTANDALONE_WASM --no-entry -sALLOW_MEMORY_GROWTH \
	    -sINITIAL_MEMORY=64MB -sMAXIMUM_MEMORY=512MB -o $@ $^
build/wasm/%.o: emu/%.c $(HEADERS)
	@mkdir -p $(@D)
	emcc $(EMFLAGS) $(DEFS) -c -o $@ $<

# the speed test's guest code
CROSS = arm-none-eabi-
bench-code: test/bench_code.c
	@mkdir -p build
	$(CROSS)gcc -mcpu=cortex-m4 -mthumb -O2 -nostdlib -ffreestanding -ffunction-sections \
	    -T test/bench_code.ld -o build/bench_code.elf $<
	$(CROSS)objcopy -O binary build/bench_code.elf build/bench_code.bin
	(echo '/* Made from test/bench_code.c by make bench-code. */'; \
	 echo 'static const uint8_t bench_code[] = {'; \
	 od -An -v -tx1 build/bench_code.bin | sed 's/ \(..\)/0x\1,/g'; echo '};') > emu/bench_code.h

clean:
	rm -rf build
.PHONY: window wasm bench-code clean
