/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "mic.h"

#define ROOM 16384u                 /* samples of live sound, a power of two */
#define SPARE_MS 15                 /* live sound left when the player has taken its part */
#define SPARE_MOST_MS 60
#define READY_MS 15                 /* and so much more before it begins */

struct mic {
    int16_t *file;                  /* NULL: live */
    unsigned length;
    unsigned rate;
    double at;                      /* the next sample: in the file, or past `taken` */
    uint64_t from, next;            /* guest time: the file's start; of `at` */
    /* live */
    int16_t live[ROOM];
    unsigned fed, taken;            /* they wrap */
    bool on;                        /* there was enough to begin with */
    unsigned spare_ms;
    unsigned least, since;          /* the least left over, in that many samples */
    double faster;                  /* taken so much faster than it came */
};

static uint32_t le(const uint8_t *p, unsigned bytes)
{
    uint32_t v = 0;
    while (bytes--)
        v = v << 8 | p[bytes];
    return v;
}

struct mic *mic_file(const uint8_t *wav, size_t n, uint64_t from, const char **error)
{
    unsigned channels = 0, rate = 0;
    if (n >= 12 && !memcmp(wav, "RIFF", 4) && !memcmp(wav + 8, "WAVE", 4)) {
        for (size_t at = 12; at + 8 <= n;) {
            const uint8_t *p = wav + at + 8;
            size_t size = le(wav + at + 4, 4), there = n - at - 8;
            if (!memcmp(wav + at, "fmt ", 4) && there >= 16 && le(p + 14, 2) == 16) {
                channels = le(p + 2, 2);
                rate = le(p + 4, 4);
            } else if (!memcmp(wav + at, "data", 4) && channels && rate) {
                unsigned length = (size < there ? size : there) / 2 / channels;
                if (!length)
                    break;
                struct mic *mic = calloc(1, sizeof *mic);
                mic->file = malloc(length * sizeof *mic->file);
                mic->length = length;
                mic->rate = rate;
                mic->from = from;
                mic->next = NEVER;
                for (unsigned i = 0; i < length; i++) {
                    int sum = 0;
                    for (unsigned c = 0; c < channels; c++)
                        sum += (int16_t)le(p + (i * channels + c) * 2, 2);
                    mic->file[i] = sum / (int)channels;
                }
                return mic;
            }
            if (size >= there)
                break;
            at += 8 + size + (size & 1);
        }
    }
    *error = "not a WAV file of 16-bit samples";
    return NULL;
}

struct mic *mic_live(void)
{
    struct mic *mic = calloc(1, sizeof *mic);
    mic->spare_ms = SPARE_MS;
    return mic;
}

void mic_free(struct mic *mic)
{
    if (mic)
        free(mic->file);
    free(mic);
}

bool mic_is_live(const struct mic *mic)
{
    return mic && !mic->file;
}

void mic_feed(struct mic *mic, const int16_t *mono, unsigned n, unsigned rate)
{
    if (rate != mic->rate) {
        mic->rate = rate;
        mic->on = false;
        mic->taken = mic->fed;
    }
    for (unsigned i = 0; i < n; i++)
        mic->live[mic->fed++ % ROOM] = mono[i];
    if (mic->fed - mic->taken > ROOM / 2)       /* nobody takes it */
        mic->taken = mic->fed - ROOM / 2;
}

static int16_t between(int16_t a, int16_t b, double part)
{
    return (int16_t)lrint(a + (b - a) * part);
}

static void hear_file(struct mic *mic, uint64_t at, int16_t *mono, unsigned n, unsigned rate)
{
    /* The next sample, unless time was left out: what a transfer's end is
     * rounded by must not add up. */
    uint64_t off = at > mic->next ? at - mic->next : mic->next - at;
    if (off > 100000) {
        mic->at = round(fmod((double)(int64_t)(at - mic->from) * 1e-9 * mic->rate, mic->length));
        if (mic->at < 0)                        /* a transfer that was under way */
            mic->at += mic->length;
    }
    for (unsigned i = 0; i < n; i++) {
        unsigned k = (unsigned)mic->at % mic->length;
        mono[i] = between(mic->file[k], mic->file[(k + 1) % mic->length], mic->at - floor(mic->at));
        mic->at += (double)mic->rate / rate;
        if (mic->at >= mic->length)
            mic->at -= mic->length;
    }
    mic->next = at + n * 1000000000ull / rate;
}

/* The sound comes by another clock than the player's, in pieces, and after a
 * hiccup there is more of it. So a little is kept, and what is left over each
 * second says whether to take it faster or slower: by .5 % at most, which
 * nobody hears. */
static void hear_live(struct mic *mic, int16_t *mono, unsigned n, unsigned rate)
{
    const unsigned ms = mic->rate / 1000, keep = (mic->spare_ms + READY_MS) * ms;
    unsigned i = 0;
    if (!mic->on && ms && mic->fed - mic->taken >= keep) {
        mic->on = true;
        mic->since = 0;
        mic->faster = 0;
        mic->taken = mic->fed - keep;
    }
    if (mic->fed - mic->taken > MIC_MOST_MS * ms)
        mic->taken = mic->fed - keep;
    for (; i < n && mic->on; i++) {
        if ((int)(mic->fed - mic->taken) < 2) { /* it ran dry: keep more from now on */
            mic->on = false;
            if (mic->spare_ms < SPARE_MOST_MS)
                mic->spare_ms += SPARE_MS;
            break;
        }
        mono[i] = between(mic->live[mic->taken % ROOM], mic->live[(mic->taken + 1) % ROOM], mic->at);
        mic->at += (double)mic->rate / rate * (1 + mic->faster);
        mic->taken += (unsigned)mic->at;
        mic->at -= floor(mic->at);
    }
    memset(mono + i, 0, (n - i) * sizeof *mono);
    if (!mic->on)
        return;
    int left = mic->fed - mic->taken;           /* below 0: by a sample */
    if (!mic->since || left < (int)mic->least)
        mic->least = left > 0 ? left : 0;
    mic->since += n;
    if (mic->since >= rate) {
        mic->faster = fmax(-.005, fmin(.005, ((double)mic->least / ms - mic->spare_ms) / 1000));
        mic->since = 0;
    }
}

void mic_hear(struct mic *mic, uint64_t at, int16_t *mono, unsigned n, unsigned rate)
{
    if (!mic)
        memset(mono, 0, n * sizeof *mono);
    else if (mic->file)
        hear_file(mic, at, mono, n, rate);
    else
        hear_live(mic, mono, n, rate);
}

void capture_done(struct machine *m, struct capture *c)
{
    unsigned frames = c->bytes / 2 / c->channels;
    uint8_t *to = guest_ptr(m, c->to, c->bytes);
    int16_t mono[256];
    for (unsigned done = 0; to && done < frames;) {
        unsigned n = frames - done < 256 ? frames - done : 256;
        mic_hear(m->mic, c->from + done * 1000000000ull / c->rate, mono, n, c->rate);
        for (unsigned i = 0; i < n; i++) {
            long v = lrintf((float)mono[i] * c->gain);
            int16_t loud = v > 32767 ? 32767 : v < -32768 ? -32768 : v;
            for (unsigned channel = 0; channel < c->channels; channel++, to += 2)
                memcpy(to, &loud, 2);
        }
        done += n;
    }
    guest_wrote(m, c->to, c->bytes);
    c->bytes = 0;
}
