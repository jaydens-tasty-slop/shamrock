/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdlib.h>
#include "sdcard.h"

enum { IDLE, READY, IDENT, STBY, TRAN };
#define RCA 0x1234u
#define READY_FOR_DATA (1u << 8)
#define APP_CMD (1u << 5)
#define OUT_OF_RANGE (1u << 31)

struct sdcard *sdcard_new(uint8_t *data, uint32_t bytes)
{
    struct sdcard *c = calloc(1, sizeof *c);
    c->data = data;
    /* the CSD counts in 512 KiB */
    c->blocks = bytes / SD_BLOCK / 1024 * 1024;
    return c;
}

void sdcard_reset(struct sdcard *c)
{
    c->state = IDLE;
    c->app = false;
}

uint8_t *sdcard_block(struct sdcard *c, uint32_t lba)
{
    return lba < c->blocks ? c->data + (size_t)lba * SD_BLOCK : NULL;
}

enum sd_response sdcard_command(struct sdcard *c, unsigned index, uint32_t arg,
                                uint32_t r[4])
{
    bool app = c->app;
    c->app = false;
    r[0] = c->state << 9 | READY_FOR_DATA;
    if (app && index == 41) {
        c->state = READY;
        r[0] = 0xc0ff8000u;         /* powered up, SDHC, 2.7-3.6 V */
        return SD_SHORT;
    }
    switch (index) {
    case 0:
        sdcard_reset(c);
        return SD_NONE;
    case 2:
        c->state = IDENT;
        r[0] = 0x00534853u; r[1] = 0x484d524bu;     /* "SH" "SHMRK" */
        r[2] = 0x10000000u; r[3] = 0x01018c01u;
        return SD_LONG;
    case 3:
        c->state = STBY;
        r[0] = RCA << 16 | IDENT << 9 | READY_FOR_DATA;
        return SD_SHORT;
    case 7:
        c->state = arg >> 16 == RCA ? TRAN : STBY;
        return SD_SHORT;
    case 8:
        r[0] = arg & 0xfffu;
        return SD_SHORT;
    case 9: {
        uint32_t size = c->blocks / 1024 - 1;       /* C_SIZE, bits 69:48 */
        r[0] = 0x400e0032u;
        r[1] = 0x5b590000u | size >> 16;
        r[2] = size << 16 | 0x7f80u;
        r[3] = 0x0a400001u;
        return SD_LONG;
    }
    case 55:
        c->app = true;
        r[0] |= APP_CMD;
        return SD_SHORT;
    case 17: case 18: case 24: case 25:
        if (arg >= c->blocks)
            r[0] |= OUT_OF_RANGE;
        return SD_SHORT;
    case 6: case 12: case 13: case 16:
        return SD_SHORT;
    }
    return SD_NO_REPLY;
}
