/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "window.h"

struct window *window_open(struct session *s, const char *player, unsigned scale,
                           const char **error)
{
    (void)s, (void)player, (void)scale;
    *error = "this program has no window: make window builds build/shamrock-window";
    return NULL;
}
void window_close(struct window *w) { (void)w; }
bool window_turn(struct window *w) { return !w; }
void window_pace(struct window *w) { (void)w; }
void window_sound(struct window *w, const int16_t *stereo, unsigned frames, unsigned rate)
{
    (void)w, (void)stereo, (void)frames, (void)rate;
}
