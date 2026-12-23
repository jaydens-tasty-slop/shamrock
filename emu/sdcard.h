/* SPDX-License-Identifier: GPL-2.0-or-later */
/* An SDHC card in memory. Only the parts written to take memory; the rest
 * reads as zeros. */
#ifndef SHAMROCK_SDCARD_H
#define SHAMROCK_SDCARD_H
#include <stdbool.h>
#include <stdint.h>

#define SD_BLOCK 512u
#define SD_CHUNK 65536u
struct sdcard {
    uint32_t blocks;
    uint8_t **chunks;               /* SD_CHUNK bytes each, or NULL */
    uint8_t *written;               /* per chunk: changed since the caller
                                       cleared it */
    bool app;                       /* the next command is an ACMD */
    unsigned state;                 /* CURRENT_STATE of the R1 status */
};
enum sd_response { SD_NONE, SD_SHORT, SD_LONG, SD_NO_REPLY };

/* The size is rounded down to the 512 KiB an SDHC card counts in. */
struct sdcard *sdcard_new(uint64_t bytes);
void sdcard_free(struct sdcard *c);
void sdcard_reset(struct sdcard *c);
/* Runs a command. r[0] is a short reply; a long one is r[0..3], bits 127:96
 * first. Data commands only check the address: the controller then moves
 * the blocks. */
enum sd_response sdcard_command(struct sdcard *c, unsigned index, uint32_t arg,
                                uint32_t r[4]);
/* One block; false past the end. */
bool sdcard_read(struct sdcard *c, uint32_t lba, uint8_t *to);
bool sdcard_write(struct sdcard *c, uint32_t lba, const uint8_t *from);
#endif
