/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdlib.h>
#include <string.h>
#include "panel.h"

struct panel *panel_new(unsigned width, unsigned height, unsigned col_offset,
                        unsigned row_offset, bool normal_inverted)
{
    struct panel *p = calloc(1, sizeof *p);
    p->width = width;
    p->height = height;
    p->col_offset = col_offset;
    p->row_offset = row_offset;
    p->normal_inverted = normal_inverted;
    p->pixels = calloc(width * height, 2);
    panel_reset(p);
    return p;
}

void panel_free(struct panel *p)
{
    free(p->pixels);
    free(p);
}

void panel_reset(struct panel *p)
{
    p->on = false;
    p->asleep = true;
    p->inverted = false;
    p->changed = true;
    p->command = 0;
    p->nargs = 0;
    p->x0 = p->x = p->y0 = p->y = 0;
    p->x1 = p->col_offset + p->width - 1;
    p->y1 = p->row_offset + p->height - 1;
    p->high = -1;
}

void panel_command(struct panel *p, uint8_t command)
{
    p->command = command;
    p->nargs = 0;
    p->high = -1;
    switch (command) {
    case 0x01: panel_reset(p); break;
    case 0x10: p->asleep = true; p->changed = true; break;
    case 0x11: p->asleep = false; p->changed = true; break;
    case 0x20: p->inverted = false; p->changed = true; break;
    case 0x21: p->inverted = true; p->changed = true; break;
    case 0x28: p->on = false; p->changed = true; break;
    case 0x29: p->on = true; p->changed = true; break;
    case 0x2c: p->x = p->x0; p->y = p->y0; break;
    }
}

static void pixel(struct panel *p, uint16_t v)
{
    unsigned x = p->x - p->col_offset, y = p->y - p->row_offset;
    if (x < p->width && y < p->height)
        p->pixels[y * p->width + x] = v;
    if (++p->x > p->x1) {
        p->x = p->x0;
        if (++p->y > p->y1)
            p->y = p->y0;
    }
}

void panel_data(struct panel *p, const uint8_t *b, unsigned n)
{
    if (p->command == 0x2c || p->command == 0x3c) {
        for (unsigned i = 0; i < n; i++) {
            if (p->high < 0) {
                p->high = b[i];
            } else {
                pixel(p, (uint16_t)(p->high << 8 | b[i]));
                p->high = -1;
            }
        }
        p->changed = true;
        return;
    }
    for (unsigned i = 0; i < n; i++)
        if (p->nargs < sizeof p->args)
            p->args[p->nargs++] = b[i];
    if (p->nargs >= 4 && (p->command == 0x2a || p->command == 0x2b)) {
        unsigned a = p->args[0] << 8 | p->args[1], z = p->args[2] << 8 | p->args[3];
        if (p->command == 0x2a) {
            p->x0 = p->x = a;
            p->x1 = z;
        } else {
            p->y0 = p->y = a;
            p->y1 = z;
        }
    }
}

void panel_view(const struct panel *p, uint16_t *out)
{
    unsigned n = p->width * p->height;
    if (!p->on || p->asleep) {
        memset(out, 0, n * 2);
        return;
    }
    uint16_t flip = p->inverted == p->normal_inverted ? 0 : 0xffff;
    for (unsigned i = 0; i < n; i++)
        out[i] = p->pixels[i] ^ flip;
}
