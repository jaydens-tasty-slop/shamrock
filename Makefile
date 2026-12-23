# SPDX-License-Identifier: GPL-2.0-or-later
# make: the headless program, build/shamrock. make wasm: web/emu/shamrock.wasm,
# with emcc on the PATH or in a container (EMCC_RUN).
CORE = session cpu decode machine panel sdcard sl6801 yp3 package fat32 \
       xz/xz_crc32 xz/xz_crc64 xz/xz_dec_lzma2 xz/xz_dec_stream
CFLAGS = -std=gnu11 -O2 -g -Wall -Wextra
DEFS = -DXZ_USE_CRC64 -Iemu -Iemu/xz
HEADERS = $(wildcard emu/*.h emu/xz/*.h)
EMSDK = docker.io/emscripten/emsdk:4.0.10
EMCC_RUN ?= podman run --rm -v $(CURDIR):/src -w /src $(EMSDK)

build/shamrock: $(CORE:%=build/%.o) build/headless.o
	$(CC) -o $@ $^
build/%.o: emu/%.c $(HEADERS)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(DEFS) -c -o $@ $<

wasm: web/emu/shamrock.wasm
web/emu/shamrock.wasm: $(CORE:%=emu/%.c) emu/web.c $(HEADERS)
	$(EMCC_RUN) emcc -std=gnu11 -O3 -Wall -Wextra -Wno-attributes $(DEFS) \
	    -sSTANDALONE_WASM --no-entry -sALLOW_MEMORY_GROWTH -sINITIAL_MEMORY=64MB \
	    -sMAXIMUM_MEMORY=512MB -o $@ $(CORE:%=emu/%.c) emu/web.c

clean:
	rm -rf build
.PHONY: wasm clean
