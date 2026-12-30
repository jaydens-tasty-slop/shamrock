/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <SDL.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mic.h"
#include "panel.h"
#include "window.h"

#define FRAME_MS   16
#define LATE_NS    100000000ll      /* this far behind it starts afresh: a halt, a slow PC */
#define SOUND_MS   60               /* kept ready, against gaps */
#define SOUND_MAX_MS 250
#define MIC_RATE   48000
#define ARRAY(a) (sizeof(a) / sizeof(a)[0])

struct window {
    struct session *s;
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_Texture *texture, *corner;  /* corner: the top left one's cover, or NULL */
    bool corners;                   /* covered, as by the glass */
    uint16_t *pixels;
    unsigned brightness;
    Uint32 drawn_at;
    bool exposed, closed, touching;
    const char *home[2];            /* the keys that Esc and H are */
    SDL_AudioDeviceID sound;
    unsigned sound_rate;
    SDL_AudioDeviceID mic;          /* open while the player records */
    bool listening;
    int64_t ahead;                  /* guest time less the PC's, both in ns */
};

/* The PC's keys, as on the web page (players.js). A player leaves out the
 * names it doesn't have, so one table does for all. */
static const struct { SDL_Scancode code; const char *key[2]; } keyboard[] = {
    { SDL_SCANCODE_UP, { "up" } }, { SDL_SCANCODE_DOWN, { "down" } },
    { SDL_SCANCODE_LEFT, { "left" } }, { SDL_SCANCODE_RIGHT, { "right" } },
    { SDL_SCANCODE_RETURN, { "select", "play" } }, { SDL_SCANCODE_SPACE, { "select", "play" } },
    { SDL_SCANCODE_BACKSPACE, { "back" } }, { SDL_SCANCODE_M, { "menu", "m" } },
    { SDL_SCANCODE_P, { "power" } }, { SDL_SCANCODE_END, { "power" } },
    { SDL_SCANCODE_EQUALS, { "volup" } }, { SDL_SCANCODE_KP_PLUS, { "volup" } },
    { SDL_SCANCODE_PAGEUP, { "volup" } }, { SDL_SCANCODE_MINUS, { "voldown" } },
    { SDL_SCANCODE_KP_MINUS, { "voldown" } }, { SDL_SCANCODE_PAGEDOWN, { "voldown" } },
};
static const struct { const char *player, *key[2]; } homes[] = {
    { "yp3", { "up", "left" } }, { "yp3-c", { "m" } }, { "yp4", { "menu" } },
    { "m7", { "menu" } }, { "ts17", { "power" } }, { "ts28", { "back" } },
};

/* What the glass hides at the top left, smooth at any scale of the window */
static SDL_Texture *corner_cover(SDL_Renderer *renderer, unsigned radius)
{
    enum { FINE = 8 };
    int n = radius * FINE;
    uint32_t *argb = malloc((size_t)n * n * sizeof *argb);
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) {
            double out = hypot(n - x - .5, n - y - .5) - n + .5;    /* of the circle */
            argb[y * n + x] = (uint32_t)lround(255 * fmin(fmax(out, 0), 1)) << 24;
        }
    SDL_Texture *t = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888,
                                       SDL_TEXTUREACCESS_STATIC, n, n);
    if (t) {
        SDL_UpdateTexture(t, NULL, argb, n * sizeof *argb);
        SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(t, SDL_ScaleModeLinear);
    }
    free(argb);
    return t;
}

struct window *window_open(struct session *s, const char *player, unsigned scale,
                           const char **error)
{
    const struct panel *p = s->m->panel;
    char title[64];
    struct window *w = calloc(1, sizeof *w);
    w->s = s;
    if (!scale)
        scale = p->height < 320 ? 4 : 2;
    snprintf(title, sizeof title, "Shamrock: %s", player);
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");      /* Ctrl-C may be GDB's */
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) ||
        !(w->window = SDL_CreateWindow(title, SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED,
                                       p->width * scale, p->height * scale,
                                       SDL_WINDOW_RESIZABLE)) ||
        !(w->renderer = SDL_CreateRenderer(w->window, -1, 0)) ||
        !(w->texture = SDL_CreateTexture(w->renderer, SDL_PIXELFORMAT_RGB565,
                                         SDL_TEXTUREACCESS_STREAMING, p->width, p->height))) {
        *error = SDL_GetError();
        window_close(w);
        return NULL;
    }
    SDL_RenderSetLogicalSize(w->renderer, p->width, p->height);
    if (p->corner_radius)
        w->corner = corner_cover(w->renderer, p->corner_radius);
    w->corners = true;
    w->pixels = calloc(p->width * p->height, sizeof *w->pixels);
    w->exposed = true;
    for (unsigned i = 0; i < ARRAY(homes); i++)
        if (!strcmp(player, homes[i].player))
            memcpy(w->home, homes[i].key, sizeof w->home);
    return w;
}

void window_close(struct window *w)
{
    if (w->sound)
        SDL_CloseAudioDevice(w->sound);
    if (w->mic)
        SDL_CloseAudioDevice(w->mic);
    if (w->corner)
        SDL_DestroyTexture(w->corner);
    if (w->texture)
        SDL_DestroyTexture(w->texture);
    if (w->renderer)
        SDL_DestroyRenderer(w->renderer);
    if (w->window)
        SDL_DestroyWindow(w->window);
    SDL_Quit();
    free(w->pixels);
    free(w);
}

static void press(struct window *w, const char *const key[2], bool down)
{
    for (unsigned i = 0; i < 2 && key[i]; i++)
        w->s->m->key(w->s->m, key[i], down);
}

static void on_key(struct window *w, SDL_Scancode code, bool down)
{
    if (code == SDL_SCANCODE_C && down) {
        w->corners = !w->corners;
        w->exposed = true;
    }
    if (code == SDL_SCANCODE_ESCAPE || code == SDL_SCANCODE_H)
        press(w, w->home, down);
    for (unsigned i = 0; i < ARRAY(keyboard); i++)
        if (keyboard[i].code == code)
            press(w, keyboard[i].key, down);
}

/* The renderer has made x and y the panel's; a drag can leave it. */
static void on_mouse(struct window *w, int x, int y, bool down)
{
    struct machine *m = w->s->m;
    int right = m->panel->width - 1, bottom = m->panel->height - 1;
    if (!m->touch || (!down && !w->touching))
        return;
    w->touching = down;
    m->touch(m, 0, x < 0 ? 0 : x > right ? right : x, y < 0 ? 0 : y > bottom ? bottom : y, down);
}

static void draw(struct window *w)
{
    struct machine *m = w->s->m;
    if (!m->panel->changed && !w->exposed && w->brightness == m->brightness)
        return;
    m->panel->changed = w->exposed = false;
    w->brightness = m->brightness;
    w->drawn_at = SDL_GetTicks();
    panel_view(m->panel, w->pixels);
    /* a dim panel still reads well, as on the page */
    Uint8 light = lround(255 * pow(m->brightness / 100.0, 0.25));
    SDL_UpdateTexture(w->texture, NULL, w->pixels, m->panel->width * sizeof *w->pixels);
    SDL_SetTextureColorMod(w->texture, light, light, light);
    SDL_RenderClear(w->renderer);
    SDL_RenderCopy(w->renderer, w->texture, NULL, NULL);
    int r = m->panel->corner_radius, right = m->panel->width - r, bottom = m->panel->height - r;
    for (int i = 0; i < 4 && w->corner && w->corners; i++)
        SDL_RenderCopyEx(w->renderer, w->corner, NULL,
                         &(SDL_Rect){ i & 1 ? right : 0, i & 2 ? bottom : 0, r, r }, 0, NULL,
                         (i & 1 ? SDL_FLIP_HORIZONTAL : 0) | (i & 2 ? SDL_FLIP_VERTICAL : 0));
    SDL_RenderPresent(w->renderer);
}

/* The PC's microphone, for a player that hears it */
static void listen(struct window *w)
{
    struct machine *m = w->s->m;
    bool on = m->mic_on && mic_is_live(m->mic);
    if (on && !w->listening) {
        SDL_AudioSpec spec = { .freq = MIC_RATE, .format = AUDIO_S16SYS, .channels = 1,
                               .samples = 256 };
        w->mic = SDL_OpenAudioDevice(NULL, 1, &spec, NULL, 0);
        if (w->mic)
            SDL_PauseAudioDevice(w->mic, 0);
        else
            fprintf(stderr, "this PC's microphone: %s; the player records silence\n", SDL_GetError());
    } else if (!on && w->mic) {
        SDL_CloseAudioDevice(w->mic);
        w->mic = 0;
        if (mic_is_live(m->mic))
            mic_feed(m->mic, NULL, 0, 0);
    }
    w->listening = on;
    int16_t mono[1024];
    for (Uint32 n; w->mic && (n = SDL_DequeueAudio(w->mic, mono, sizeof mono));)
        mic_feed(m->mic, mono, n / sizeof *mono, MIC_RATE);
}

bool window_turn(struct window *w)
{
    listen(w);
    for (SDL_Event e; SDL_PollEvent(&e);) {
        switch (e.type) {
        case SDL_QUIT: w->closed = true; break;
        case SDL_WINDOWEVENT: w->exposed = true; break;
        case SDL_KEYDOWN:
        case SDL_KEYUP:
            if (!e.key.repeat)
                on_key(w, e.key.keysym.scancode, e.type == SDL_KEYDOWN);
            break;
        case SDL_MOUSEBUTTONDOWN:
        case SDL_MOUSEBUTTONUP:
            if (e.button.button == SDL_BUTTON_LEFT)
                on_mouse(w, e.button.x, e.button.y, e.type == SDL_MOUSEBUTTONDOWN);
            break;
        case SDL_MOUSEMOTION:
            if (w->touching)
                on_mouse(w, e.motion.x, e.motion.y, true);
            break;
        }
    }
    if (SDL_GetTicks() - w->drawn_at >= FRAME_MS)
        draw(w);
    return !w->closed;
}

void window_pace(struct window *w)
{
    int64_t clock = SDL_GetPerformanceCounter() * 1e9 / SDL_GetPerformanceFrequency();
    int64_t ahead = (int64_t)w->s->m->now - clock - w->ahead;
    if (ahead < -LATE_NS || ahead > LATE_NS)
        w->ahead += ahead;
    else if (ahead > 0)
        SDL_Delay(ahead / 1000000);
}

void window_sound(struct window *w, const int16_t *stereo, unsigned frames, unsigned rate)
{
    if (rate != w->sound_rate) {
        SDL_AudioSpec spec = { .freq = rate, .format = AUDIO_S16SYS, .channels = 2,
                               .samples = 512 };
        if (w->sound)
            SDL_CloseAudioDevice(w->sound);
        w->sound = SDL_OpenAudioDevice(NULL, 0, &spec, NULL, 0);
        w->sound_rate = rate;
        if (w->sound)
            SDL_PauseAudioDevice(w->sound, 0);
    }
    if (!w->sound)
        return;                     /* no sound on this PC: the picture goes on */
    unsigned ready = SDL_GetQueuedAudioSize(w->sound) / 4;
    if (!ready) {
        void *silence = calloc(rate * SOUND_MS / 1000, 4);
        SDL_QueueAudio(w->sound, silence, rate * SOUND_MS / 1000 * 4);
        free(silence);
    }
    if (ready < rate * SOUND_MAX_MS / 1000)     /* the two clocks drift apart */
        SDL_QueueAudio(w->sound, stereo, frames * 4);
}
