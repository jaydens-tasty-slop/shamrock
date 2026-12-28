/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdlib.h>
#include <string.h>
#include "sdcard.h"

enum { IDLE, READY, IDENT, STBY, TRAN };
#define RCA 0x1234u
#define READY_FOR_DATA (1u << 8)
#define APP_CMD (1u << 5)
#define OUT_OF_RANGE (1u << 31)

struct sdcard *sdcard_new(uint64_t bytes)
{
    struct sdcard *c = calloc(1, sizeof *c);
    c->blocks = (uint32_t)(bytes >> 19 << 10);
    c->chunks = calloc(c->blocks / (SD_CHUNK / SD_BLOCK), sizeof *c->chunks);
    c->written = calloc(c->blocks / (SD_CHUNK / SD_BLOCK), 1);
    return c;
}

void sdcard_free(struct sdcard *c)
{
    if (!c)
        return;
    for (uint32_t i = 0; i < c->blocks / (SD_CHUNK / SD_BLOCK); i++)
        free(c->chunks[i]);
    free(c->chunks);
    free(c->written);
    free(c);
}

void sdcard_reset(struct sdcard *c)
{
    c->state = IDLE;
    c->app = false;
}

void sdcard_pull(struct sdcard *c, bool out)
{
    sdcard_reset(c);
    c->out = out;
}

void sdcard_swap(struct sdcard *c, struct sdcard *from)
{
    struct sdcard old = *c;
    *c = *from;
    c->state = old.state;
    c->app = old.app;
    c->out = old.out;
    *from = old;
    sdcard_free(from);
}

#define PER_CHUNK (SD_CHUNK / SD_BLOCK)

bool sdcard_read(struct sdcard *c, uint32_t lba, uint8_t *to)
{
    if (c->out || lba >= c->blocks)
        return false;
    const uint8_t *chunk = c->chunks[lba / PER_CHUNK];
    if (chunk)
        memcpy(to, chunk + lba % PER_CHUNK * SD_BLOCK, SD_BLOCK);
    else
        memset(to, 0, SD_BLOCK);
    return true;
}

bool sdcard_write(struct sdcard *c, uint32_t lba, const uint8_t *from)
{
    if (c->out || lba >= c->blocks)
        return false;
    uint8_t **chunk = &c->chunks[lba / PER_CHUNK];
    if (!*chunk && !(*chunk = calloc(1, SD_CHUNK)))
        return false;
    memcpy(*chunk + lba % PER_CHUNK * SD_BLOCK, from, SD_BLOCK);
    c->written[lba / PER_CHUNK] = 1;
    return true;
}

enum sd_response sdcard_command(struct sdcard *c, unsigned index, uint32_t arg,
                                uint32_t r[4])
{
    bool app = c->app;
    if (c->out)
        return index ? SD_NO_REPLY : SD_NONE;
    c->app = false;
    r[0] = c->state << 9 | READY_FOR_DATA;
    if (app && index == 41) {
        c->state = READY;
        r[0] = 0xc0ff8000u;         /* powered up, SDHC, 2.7-3.6 V */
        return SD_SHORT;
    }
    /* a card answers these only at its address, or once selected with it */
    if (((index == 9 || index == 13 || (index == 55 && c->state >= STBY)) &&
         (c->state < STBY || arg >> 16 != RCA)) ||
        ((index == 6 || index == 12 || (index >= 16 && index <= 25)) &&
         c->state != TRAN) || (index == 7 && c->state < STBY))
        return SD_NO_REPLY;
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
