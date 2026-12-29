/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Written after A2DP 1.3, appendix B. The offsets and the filters' prototypes
 * are that document's tables, taken from Rockbox's encoder (sbc_enc.c, from
 * BlueZ's libsbc: THIRD-PARTY.md). */
#include <math.h>
#include <string.h>
#include "sbc.h"

static const int8_t offset4[4][4] = {
    { -1, 0, 0, 0 }, { -2, 0, 0, 1 }, { -2, 0, 0, 1 }, { -2, 0, 0, 1 },
};
static const int8_t offset8[4][8] = {
    { -2, 0, 0, 0, 0, 0, 0, 1 }, { -3, 0, 0, 0, 0, 0, 1, 2 },
    { -4, 0, 0, 0, 0, 0, 1, 2 }, { -4, 0, 0, 0, 0, 0, 1, 2 },
};
/* The first half and the middle: the other half mirrors it, but for the sign of
 * each first one of 2 * bands */
static const float half4[21] = {
    0, 5.36548976E-04, 1.49188357E-03, 2.73370904E-03, 3.83720193E-03, 3.89205149E-03,
    1.86581691E-03, -3.06012286E-03, 1.09137620E-02, 2.04385087E-02, 2.88757392E-02,
    3.21939290E-02, 2.58767811E-02, 6.13245186E-03, -2.88217274E-02, -7.76463494E-02,
    1.35593274E-01, 1.94987841E-01, 2.46636662E-01, 2.81828203E-01, 2.94315332E-01,
};
static const float half8[41] = {
    0, 1.56575398E-04, 3.43256425E-04, 5.54620202E-04, 8.23919506E-04, 1.13992507E-03,
    1.47640169E-03, 1.78371725E-03, 2.01182542E-03, 2.10371989E-03, 1.99454554E-03,
    1.61656283E-03, 9.02154502E-04, -1.78805361E-04, -1.64973098E-03, -3.49717454E-03,
    5.65949473E-03, 8.02941163E-03, 1.04584443E-02, 1.27472335E-02, 1.46525263E-02,
    1.59045603E-02, 1.62208471E-02, 1.53184106E-02, 1.29371806E-02, 8.85757540E-03,
    2.92408442E-03, -4.91578024E-03, -1.46404076E-02, -2.61098752E-02, -3.90751381E-02,
    -5.31873032E-02, 6.79989431E-02, 8.29847578E-02, 9.75753918E-02, 1.11196689E-01,
    1.23264548E-01, 1.33264415E-01, 1.40753505E-01, 1.45389847E-01, 1.46955068E-01,
};

static float window[2][80], turn[2][16][8];     /* 4 and 8 bands */

static void tables(void)
{
    if (window[1][40] != 0)
        return;
    for (unsigned w = 0; w < 2; w++) {
        const unsigned m = w ? 8 : 4;
        const float *half = w ? half8 : half4;
        for (unsigned i = 0; i < 10 * m; i++) {
            float c = i <= 5 * m ? half[i] : half[10 * m - i];
            if (i > 5 * m && i % (2 * m) == 0)
                c = -c;
            window[w][i] = c * -(float)m;
        }
        for (unsigned i = 0; i < 2 * m; i++)
            for (unsigned k = 0; k < m; k++)
                turn[w][i][k] = cosf((i + m / 2.f) * (k + .5f) * (float)M_PI / m);
    }
}

bool sbc_header(const uint8_t *p, unsigned n, struct sbc_frame *f)
{
    static const unsigned rates[] = { 16000, 32000, 44100, 48000 };
    if (n < 4 || p[0] != 0x9c)
        return false;
    f->rate = rates[p[1] >> 6];
    f->blocks = (p[1] >> 4 & 3) * 4 + 4;
    f->mode = p[1] >> 2 & 3;
    f->channels = f->mode == SBC_MONO ? 1 : 2;
    f->snr = p[1] & 2;
    f->bands = p[1] & 1 ? 8 : 4;
    f->pool = p[2];
    f->samples = f->blocks * f->bands;
    unsigned bits = f->mode == SBC_JOINT ? f->bands : 0;
    bits += f->blocks * f->pool * (f->mode == SBC_DUAL ? 2 : 1);
    f->bytes = 4 + f->bands * f->channels / 2 + (bits + 7) / 8;
    return f->bytes <= n && f->pool >= 2 && f->pool <= (f->mode < SBC_STEREO ? 16 : 32) * f->bands;
}

struct bits { const uint8_t *p; unsigned at; };
static unsigned take(struct bits *b, unsigned n)
{
    unsigned v = 0;
    for (; n; n--, b->at++)
        v = v << 1 | (b->p[b->at / 8] >> (7 - b->at % 8) & 1);
    return v;
}

/* The bits of each sample, for `channels` of them together from the one pool */
static void allocate(const struct sbc_frame *f, const uint8_t *header, uint8_t factor[][8],
                     uint8_t bits[][8], unsigned channels)
{
    const unsigned rate = header[1] >> 6;
    int need[2][8], most = 0, count = 0, slices = 0, level;
    for (unsigned c = 0; c < channels; c++)
        for (unsigned b = 0; b < f->bands; b++) {
            int sf = factor[c][b], n = sf;
            if (!f->snr && !sf) {
                n = -5;
            } else if (!f->snr) {
                n = sf - (f->bands == 8 ? offset8[rate][b] : offset4[rate][b]);
                if (n > 0)
                    n /= 2;
            }
            need[c][b] = n;
            if (n > most)
                most = n;
        }
    level = most + 1;
    do {
        level--;
        count += slices;
        slices = 0;
        for (unsigned c = 0; c < channels; c++)
            for (unsigned b = 0; b < f->bands; b++)
                slices += need[c][b] > level + 1 && need[c][b] < level + 16 ? 1 :
                          need[c][b] == level + 1 ? 2 : 0;
    } while (count + slices < (int)f->pool);
    if (count + slices == (int)f->pool) {
        count += slices;
        level--;
    }
    for (unsigned c = 0; c < channels; c++)
        for (unsigned b = 0; b < f->bands; b++) {
            int n = need[c][b] - level;
            bits[c][b] = n < 2 ? 0 : n > 16 ? 16 : n;
        }
    for (unsigned pass = 0; pass < 2; pass++)
        for (unsigned b = 0; b < f->bands; b++)
            for (unsigned c = 0; c < channels && count < (int)f->pool; c++) {
                uint8_t *n = &bits[c][b];
                if (!pass && *n >= 2 && *n < 16) {
                    ++*n;
                    count++;
                } else if (!pass && need[c][b] == level + 1 && (int)f->pool > count + 1) {
                    *n = 2;
                    count += 2;
                } else if (pass && *n < 16) {
                    ++*n;
                    count++;
                }
            }
}

static void synthesis(float *v, const float *band, unsigned m, int16_t *out)
{
    const unsigned w = m == 8;
    memmove(v + 2 * m, v, 18 * m * sizeof *v);
    for (unsigned i = 0; i < 2 * m; i++) {
        v[i] = 0;
        for (unsigned k = 0; k < m; k++)
            v[i] += turn[w][i][k] * band[k];
    }
    for (unsigned j = 0; j < m; j++) {
        float x = 0;
        for (unsigned i = 0; i < 5; i++)
            x += v[4 * m * i + j] * window[w][2 * m * i + j] +
                 v[4 * m * i + 3 * m + j] * window[w][2 * m * i + m + j];
        long y = lrintf(x);
        out[j * 2] = y > 32767 ? 32767 : y < -32768 ? -32768 : y;
    }
}

void sbc_decode(struct sbc *s, const uint8_t *p, const struct sbc_frame *f, int16_t *out)
{
    struct bits b = { p + 4, 0 };
    uint8_t factor[2][8], bits[2][8], joint = 0;
    tables();
    if (f->mode == SBC_JOINT)
        for (unsigned k = 0; k < f->bands; k++)
            joint |= take(&b, 1) << k;
    for (unsigned c = 0; c < f->channels; c++)
        for (unsigned k = 0; k < f->bands; k++)
            factor[c][k] = take(&b, 4);
    if (f->mode < SBC_STEREO)
        for (unsigned c = 0; c < f->channels; c++)
            allocate(f, p, factor + c, bits + c, 1);
    else
        allocate(f, p, factor, bits, 2);

    for (unsigned t = 0; t < f->blocks; t++, out += f->bands * 2) {
        float band[2][8];
        for (unsigned c = 0; c < f->channels; c++)
            for (unsigned k = 0; k < f->bands; k++) {
                float levels = (1u << bits[c][k]) - 1;
                band[c][k] = !bits[c][k] ? 0 : (2 << factor[c][k]) *
                             ((take(&b, bits[c][k]) * 2 + 1) / levels - 1);
            }
        for (unsigned k = 0; k < f->bands; k++)
            if (joint >> k & 1) {
                float sum = band[0][k], difference = band[1][k];
                band[0][k] = sum + difference;
                band[1][k] = sum - difference;
            }
        for (unsigned c = 0; c < f->channels; c++)
            synthesis(s->v[c], band[c], f->bands, out + c);
        for (unsigned j = 0; f->channels == 1 && j < f->bands; j++)
            out[j * 2 + 1] = out[j * 2];
    }
}
