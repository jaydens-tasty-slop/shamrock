/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A MIPI DCS panel taking RGB565, as every player here has. */
#ifndef SHAMROCK_PANEL_H
#define SHAMROCK_PANEL_H
#include <stdbool.h>
#include <stdint.h>

struct panel {
    unsigned width, height;         /* visible */
    unsigned corner_radius;         /* the glass has round corners; its pixels go on under them */
    unsigned col_offset, row_offset; /* the visible part in panel memory */
    bool normal_inverted;           /* INVON shows RGB565 as itself */
    uint16_t *pixels;               /* width * height, RGB565 */
    bool on, asleep, inverted, changed;
    bool tearing_out;               /* its TE output is on */
    uint64_t te_period_ns, te_high_ns;
    /* vertical scroll: scroll_rows from scroll_top on show panel memory
     * from row scroll_start on; the rest stays */
    unsigned scroll_top, scroll_rows, scroll_start;
    /* its TE comes as the last row of its memory has been shown: earlier by
     * the rows scrolled if that row scrolls with them, else at the blank
     * (TS28, measured 2026-12-24 by its scan line at the edge) */
    bool te_scrolls;
    uint8_t command, args[16];
    unsigned nargs;
    unsigned x0, x1, y0, y1, x, y;
    int high;                       /* first byte of a pixel, or -1 */
    const uint64_t *now;            /* the player's clock */
    uint64_t first_change, last_change;     /* since `changed` was last cleared */
    bool writing;                   /* the window isn't full yet */
    bool scrolled;                  /* and the rows that come into view not written yet */
};

struct panel *panel_new(const uint64_t *now, unsigned width, unsigned height, unsigned col_offset,
                        unsigned row_offset, bool normal_inverted);
void panel_reset(struct panel *p);
void panel_command(struct panel *p, uint8_t command);
void panel_data(struct panel *p, const uint8_t *bytes, unsigned n);
/* When in a refresh the TE output rises */
uint64_t panel_te_at(const struct panel *p);
/* The TE output: high while the panel is between two refreshes. */
bool panel_in_blank(const struct panel *p, uint64_t now_ns);
/* When to look for the next picture, one in each of the panel's refreshes and none
 * half written; now or earlier: at once. TAKEN: when the last was; UINT64_MAX:
 * nothing has changed since. */
uint64_t panel_picture_at(const struct panel *p, uint64_t taken);
/* What a person sees, RGB565, into out. */
void panel_view(const struct panel *p, uint16_t *out);
void panel_free(struct panel *p);
#endif
