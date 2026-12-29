/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A Rockbox release package (.tar.xz: MANIFEST, flash/<offset>.bin, card/...)
 * turned into the player's flash and a FAT32 card. */
#ifndef SHAMROCK_PACKAGE_H
#define SHAMROCK_PACKAGE_H
#include <stddef.h>
#include <stdint.h>
#include "sdcard.h"

struct package {
    char target[32], version[64], title[128];   /* from MANIFEST (the YP3-T28M's
                                                 * target: "yp3t28m") */
    uint8_t *flash;                 /* 0xff where the package has nothing */
    uint32_t flash_size, flash_used;    /* nothing from there on */
    struct sdcard *card;
};
/* Give it the file in any pieces; NULL from a call means fine, otherwise what
 * is wrong with the file, for a person. */
struct package_reader;
struct package_reader *package_begin(uint32_t flash_size, uint64_t card_bytes);
const char *package_feed(struct package_reader *r, const uint8_t *data, size_t n);
/* One more file for the card, after the package's own. */
const char *package_add(struct package_reader *r, const char *path, const uint8_t *data,
                        size_t n);
bool package_has(struct package_reader *r, const char *path);
/* A setting as in config.cfg ("bluetooth: on"), which the player has at each start. */
void package_setting(struct package_reader *r, const char *line);
/* The player starts with that plugin ("apps/clock"), or with the
 * file browser in that folder of them ("games/sgt_puzzles/"), in place of its main menu,
 * after all of the package. file: what it opens, by its path on the card, or "". */
const char *package_open(struct package_reader *r, const char *plugin, const char *file);
/* Finishes the card and hands everything over; the reader is gone. */
const char *package_end(struct package_reader *r, struct package *out);
#endif
