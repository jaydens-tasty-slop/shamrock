/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdlib.h>
#include <string.h>
#include "panel.h"

struct panel *panel_new(const uint64_t *now, unsigned width, unsigned height, unsigned col_offset,
                        unsigned row_offset, bool normal_inverted)
{
    struct panel *p = calloc(1, sizeof *p);
    p->now = now;
    p->width = width;
    p->height = height;
    p->col_offset = col_offset;
    p->row_offset = row_offset;
    p->normal_inverted = normal_inverted;
    p->te_period_ns = 17000000;     /* measured on the YP3-T28M, about */
    p->te_high_ns = 1000000;
    p->pixels = calloc(width * height, 2);
    panel_reset(p);
    return p;
}

void panel_free(struct panel *p)
{
    free(p->pixels);
    free(p);
}

static void change(struct panel *p)
{
    p->last_change = *p->now;
    if (!p->changed)
        p->first_change = p->last_change;
    p->changed = true;
}

void panel_reset(struct panel *p)
{
    p->on = false;
    p->asleep = true;
    p->inverted = false;
    p->tearing_out = false;
    p->scroll_rows = 0;
    p->writing = p->scrolled = false;
    change(p);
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
    case 0x10: p->asleep = true; change(p); break;
    case 0x11: p->asleep = false; change(p); break;
    case 0x20: p->inverted = false; change(p); break;
    case 0x21: p->inverted = true; change(p); break;
    case 0x28: p->on = false; change(p); break;
    case 0x29: p->on = true; change(p); break;
    case 0x34: p->tearing_out = false; break;
    case 0x35: p->tearing_out = true; break;
    case 0x2c: p->x = p->x0; p->y = p->y0; p->writing = true; break;
    }
}

static void pixel(struct panel *p, uint16_t v)
{
    unsigned x = p->x - p->col_offset, y = p->y - p->row_offset;
    if (x < p->width && y < p->height)
        p->pixels[y * p->width + x] = v;
    if (++p->x > p->x1) {
        p->x = p->x0;
        if (++p->y > p->y1) {
            p->y = p->y0;
            p->writing = p->scrolled = false;
        }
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
        change(p);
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
    } else if (p->nargs == 6 && p->command == 0x33) {
        p->scroll_top = p->args[0] << 8 | p->args[1];
        p->scroll_rows = p->args[2] << 8 | p->args[3];
        p->scroll_start = p->scroll_top;
        change(p);
    } else if (p->nargs == 2 && p->command == 0x37) {
        p->scroll_start = p->args[0] << 8 | p->args[1];
        p->scrolled = true;
        change(p);
    }
}

uint64_t panel_te_at(const struct panel *p)
{
    if (!p->te_scrolls || p->scroll_top + p->scroll_rows < p->height ||
        p->scroll_start <= p->scroll_top)
        return 0;
    return p->te_period_ns - (p->scroll_start - p->scroll_top) * p->te_period_ns *
           9 / 10 / p->height;
}

bool panel_in_blank(const struct panel *p, uint64_t now_ns)
{
    return p->tearing_out &&
           (now_ns + p->te_period_ns - panel_te_at(p)) % p->te_period_ns < p->te_high_ns;
}

/* A picture is often drawn in several windows, one right after the other. After a
 * scroll Rockbox waits for the blank before it writes the new rows. */
#define BETWEEN_WINDOWS_NS  500000
#define AFTER_SCROLL_NS     3000000

uint64_t panel_picture_at(const struct panel *p, uint64_t taken)
{
    if (!p->changed)
        return UINT64_MAX;
    uint64_t refresh = (taken / p->te_period_ns + 1) * p->te_period_ns;
    uint64_t whole = p->last_change + (p->scrolled ? AFTER_SCROLL_NS : BETWEEN_WINDOWS_NS);
    /* a player that never stops drawing: at the end of a window, or in the end anywhere */
    if (p->writing)
        whole = p->first_change + 4 * p->te_period_ns;
    else if (p->last_change > p->first_change + p->te_period_ns)
        whole = p->last_change;
    return whole > refresh ? whole : refresh;
}

/* The visible row whose pixels row y shows. */
static unsigned shown_row(const struct panel *p, unsigned y)
{
    unsigned row = y + p->row_offset - p->scroll_top;
    if (row >= p->scroll_rows || p->scroll_start < p->scroll_top)
        return y;
    row = (row + p->scroll_start - p->scroll_top) % p->scroll_rows;
    row += p->scroll_top - p->row_offset;
    return row < p->height ? row : y;
}

void panel_view(const struct panel *p, uint16_t *out)
{
    if (!p->on || p->asleep) {
        memset(out, 0, p->width * p->height * 2);
        return;
    }
    uint16_t flip = p->inverted == p->normal_inverted ? 0 : 0xffff;
    for (unsigned y = 0; y < p->height; y++) {
        const uint16_t *from = p->pixels + shown_row(p, y) * p->width;
        for (unsigned x = 0; x < p->width; x++)
            *out++ = from[x] ^ flip;
    }
}
