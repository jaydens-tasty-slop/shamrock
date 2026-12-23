/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Writes a FAT32 volume onto a card, file by file: data goes straight to the
 * card, directories and the allocation tables at the end. */
#ifndef SHAMROCK_FAT32_H
#define SHAMROCK_FAT32_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "sdcard.h"

struct fat32;
struct fat32 *fat32_new(struct sdcard *card);
/* A path from the card's root, '/' between names; missing directories are
 * made. add_file starts a file that write then fills. */
bool fat32_add_dir(struct fat32 *f, const char *path);
bool fat32_add_file(struct fat32 *f, const char *path);
bool fat32_write(struct fat32 *f, const uint8_t *data, size_t n);
bool fat32_has(struct fat32 *f, const char *path);
bool fat32_finish(struct fat32 *f);     /* and frees it */
#endif
