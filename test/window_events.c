/* SPDX-License-Identifier: GPL-2.0-or-later */
/* For test/window.py: preloaded into shamrock-window, it hands SDL's events
 * out from a script, $WINDOW_EVENTS: "MS key SCANCODE 0|1", "MS mouse X Y
 * 0|1", "MS shot FILE.bmp" and "MS quit", MS since the first look for one. Its
 * sound card plays exactly at its rate, and what it gets goes to
 * $WINDOW_SOUND: the drivers without a card only keep time roughly. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <SDL.h>
#include <dlfcn.h>
#include <stdio.h>

static char shot[256];

int SDL_PollEvent(SDL_Event *e)
{
    static FILE *f;
    static char line[300];
    static Uint32 start;
    unsigned at, a, b, c;
    int used;
    if (!f) {
        f = fopen(SDL_getenv("WINDOW_EVENTS"), "r");
        start = SDL_GetTicks();
    }
    if (!*line && !fgets(line, sizeof line, f))
        return 0;
    if (sscanf(line, "%u %n", &at, &used) != 1 || SDL_GetTicks() - start < at)
        return 0;
    SDL_memset(e, 0, sizeof *e);
    if (sscanf(line + used, "key %u %u", &a, &b) == 2) {
        e->type = b ? SDL_KEYDOWN : SDL_KEYUP;
        e->key.keysym.scancode = a;
    } else if (sscanf(line + used, "mouse %u %u %u", &a, &b, &c) == 3) {
        static int held;
        e->type = !c ? SDL_MOUSEBUTTONUP : held ? SDL_MOUSEMOTION : SDL_MOUSEBUTTONDOWN;
        if (held && c) {
            e->motion.x = a, e->motion.y = b;
        } else {
            e->button.button = SDL_BUTTON_LEFT;
            e->button.x = a, e->button.y = b;
        }
        held = c;
    } else if (sscanf(line + used, "shot %255s", shot) == 1) {
        e->type = SDL_WINDOWEVENT;          /* has it draw */
    } else {
        e->type = SDL_QUIT;
    }
    *line = 0;
    return 1;
}

void SDL_RenderPresent(SDL_Renderer *r)
{
    if (*shot) {
        int w, h;
        SDL_GetRendererOutputSize(r, &w, &h);
        SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, w, h, 24, SDL_PIXELFORMAT_BGR24);
        SDL_RenderReadPixels(r, NULL, s->format->format, s->pixels, s->pitch);
        SDL_SaveBMP(s, shot);
        SDL_FreeSurface(s);
        *shot = 0;
    }
    ((void (*)(SDL_Renderer *))dlsym(RTLD_NEXT, "SDL_RenderPresent"))(r);
}

static FILE *sound;
static double sound_ends;           /* when what it has got will have been played, s */
static int sound_rate;

static double now(void) { return SDL_GetPerformanceCounter() / (double)SDL_GetPerformanceFrequency(); }

SDL_AudioDeviceID SDL_OpenAudioDevice(const char *name, int capture, const SDL_AudioSpec *want,
                                      SDL_AudioSpec *got, int changes)
{
    (void)name, (void)capture, (void)got, (void)changes;
    sound_rate = want->freq;
    if (!sound)
        sound = fopen(SDL_getenv("WINDOW_SOUND"), "wb");
    return 2;
}
void SDL_CloseAudioDevice(SDL_AudioDeviceID d) { (void)d; fflush(sound); }
void SDL_PauseAudioDevice(SDL_AudioDeviceID d, int pause) { (void)d, (void)pause; }

Uint32 SDL_GetQueuedAudioSize(SDL_AudioDeviceID d)
{
    double left = sound_ends - now();
    (void)d;
    return left > 0 ? (Uint32)(left * sound_rate) * 4 : 0;
}

int SDL_QueueAudio(SDL_AudioDeviceID d, const void *data, Uint32 n)
{
    (void)d;
    if (sound_ends < now())
        sound_ends = now();
    sound_ends += n / 4.0 / sound_rate;
    return fwrite(data, 1, n, sound) == n ? 0 : -1;
}
