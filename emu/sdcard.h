/* SPDX-License-Identifier: GPL-2.0-or-later */
/* An SDHC card over an image in memory. */
#ifndef SHAMROCK_SDCARD_H
#define SHAMROCK_SDCARD_H
#include <stdbool.h>
#include <stdint.h>

#define SD_BLOCK 512u
struct sdcard {
    uint8_t *data;
    uint32_t blocks;
    bool dirty;                     /* written to since the caller cleared it */
    bool app;                       /* the next command is an ACMD */
    unsigned state;                 /* CURRENT_STATE of the R1 status */
};
enum sd_response { SD_NONE, SD_SHORT, SD_LONG, SD_NO_REPLY };

struct sdcard *sdcard_new(uint8_t *data, uint32_t bytes);
void sdcard_reset(struct sdcard *c);
/* Runs a command. r[0] is a short reply; a long one is r[0..3], bits 127:96
 * first. Data commands only check the address: the controller then moves
 * the blocks with sdcard_block. */
enum sd_response sdcard_command(struct sdcard *c, unsigned index, uint32_t arg,
                                uint32_t r[4]);
/* One block, or NULL past the end. */
uint8_t *sdcard_block(struct sdcard *c, uint32_t lba);
#endif
