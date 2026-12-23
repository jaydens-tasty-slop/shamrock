/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The player in a window: its screen, the keyboard as its keys, the mouse as a
 * finger, its sound. window.c (SDL2), or no_window.c in a build without. */
#ifndef SHAMROCK_WINDOW_H
#define SHAMROCK_WINDOW_H
#include "session.h"

struct window;
/* scale: window pixels per pixel, 0: a good one. NULL and *error: there is
 * none. */
struct window *window_open(struct session *s, const char *player, unsigned scale,
                           const char **error);
void window_close(struct window *w);
/* Draws what is new and passes on keys and touches; to be called often. false:
 * the person has closed it. */
bool window_turn(struct window *w);
/* Waits until the player is no longer ahead of the PC's clock. */
void window_pace(struct window *w);
void window_sound(struct window *w, const int16_t *stereo, unsigned frames, unsigned rate);
#endif
