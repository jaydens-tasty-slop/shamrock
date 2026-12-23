/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A MIPI DCS panel taking RGB565, as every player here has. */
#ifndef SHAMROCK_PANEL_H
#define SHAMROCK_PANEL_H
#include <stdbool.h>
#include <stdint.h>

struct panel {
    unsigned width, height;         /* visible */
    unsigned col_offset, row_offset; /* the visible part in panel memory */
    bool normal_inverted;           /* INVON shows RGB565 as itself */
    uint16_t *pixels;               /* width * height, RGB565 */
    bool on, asleep, inverted, changed;
    uint8_t command, args[16];
    unsigned nargs;
    unsigned x0, x1, y0, y1, x, y;
    int high;                       /* first byte of a pixel, or -1 */
};

struct panel *panel_new(unsigned width, unsigned height, unsigned col_offset,
                        unsigned row_offset, bool normal_inverted);
void panel_reset(struct panel *p);
void panel_command(struct panel *p, uint8_t command);
void panel_data(struct panel *p, const uint8_t *bytes, unsigned n);
/* What a person sees, RGB565, into out. */
void panel_view(const struct panel *p, uint16_t *out);
void panel_free(struct panel *p);
#endif
