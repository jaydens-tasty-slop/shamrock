/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "fat32.h"
#include "package.h"
#include "xz/xz.h"

#define TAR_BLOCK 512u
#define TOO_MUCH_TEXT 65536u

enum into { SKIP, TO_FLASH, TO_CARD, TO_TEXT };

struct package_reader {
    struct package p;
    struct fat32 *fat;
    struct xz_dec *xz;              /* NULL: a plain tar */
    bool started, xz_done, tar_done, has_flash;
    const char *error;
    /* tar */
    uint8_t header[TAR_BLOCK];
    unsigned header_n;
    uint64_t left, padding;         /* of the entry under way */
    enum into into;
    uint32_t flash_at;
    char *text;                     /* MANIFEST, or a long name */
    size_t text_n;
    char text_kind;                 /* 'M', 'L' or 'x' */
    char *long_name;
    char settings[1024];            /* for fixed.cfg */
};

struct package_reader *package_begin(uint32_t flash_size, uint64_t card_bytes)
{
    struct package_reader *r = calloc(1, sizeof *r);
    xz_crc32_init();
    xz_crc64_init();
    r->p.flash_size = flash_size;
    r->p.flash = malloc(flash_size);
    memset(r->p.flash, 0xff, flash_size);
    r->p.card = sdcard_new(card_bytes);
    r->fat = fat32_new(r->p.card);
    return r;
}

static void manifest_value(const char *text, const char *key, char *to, size_t room)
{
    size_t k = strlen(key);
    for (const char *line = text; line && *line; line = strchr(line, '\n')) {
        line += *line == '\n';
        if (!strncmp(line, key, k) && line[k] == '=') {
            size_t n = strcspn(line + k + 1, "\n");
            if (n >= room)
                n = room - 1;
            memcpy(to, line + k + 1, n);
            to[n] = 0;
            return;
        }
    }
}

static void text_done(struct package_reader *r)
{
    char *t = r->text;
    t[r->text_n] = 0;
    r->text = NULL;
    if (r->text_kind == 'M') {
        manifest_value(t, "target", r->p.target, sizeof r->p.target);
        /* rockslop's target is a family's: "yp3" for the YP3-T28M as well,
         * whose packages name it as their one board */
        char boards[64] = "";
        manifest_value(t, "boards", boards, sizeof boards);
        if (!strcmp(boards, "yp3-t28m"))
            strcpy(r->p.target, "yp3t28m");
        manifest_value(t, "version", r->p.version, sizeof r->p.version);
        manifest_value(t, "title", r->p.title, sizeof r->p.title);
    } else {
        free(r->long_name);
        r->long_name = NULL;
        if (r->text_kind == 'L') {
            r->long_name = t;
            return;
        }
        /* pax records: "LEN key=value\n" */
        for (size_t at = 0; at < r->text_n; ) {
            char *rest;
            size_t len = strtoul(t + at, &rest, 10);
            if (!len || at + len > r->text_n)
                break;
            if (!strncmp(rest, " path=", 6))
                r->long_name = strndup(rest + 6, t + at + len - 1 - (rest + 6));
            at += len;
        }
    }
    free(t);
}

static uint64_t octal(const uint8_t *p, unsigned n)
{
    uint64_t v = 0;
    for (; n && (*p == ' ' || (*p >= '0' && *p <= '7')); p++, n--)
        if (*p != ' ')
            v = v * 8 + (*p - '0');
    return v;
}

static void start_text(struct package_reader *r, char kind)
{
    if (r->left > TOO_MUCH_TEXT) {
        r->error = "This package is damaged (a name or MANIFEST is too long).";
        return;
    }
    r->into = TO_TEXT;
    r->text_kind = kind;
    r->text = malloc(r->left + 1);
    r->text_n = 0;
}

static void entry(struct package_reader *r)
{
    const uint8_t *h = r->header;
    char path[300];
    char type = h[156];

    if (!h[0]) {
        r->tar_done = true;
        return;
    }
    if (memcmp(h + 257, "ustar", 5)) {
        r->error = "This isn't a Rockbox package (.tar.xz).";
        return;
    }
    r->left = octal(h + 124, 12);
    r->padding = (TAR_BLOCK - r->left % TAR_BLOCK) % TAR_BLOCK;
    r->into = SKIP;
    if (type == 'L' || type == 'x') {
        start_text(r, type);
        return;
    }
    if (r->long_name)
        snprintf(path, sizeof path, "%s", r->long_name);
    else if (h[345] && !memcmp(h + 257, "ustar\0", 6))
        snprintf(path, sizeof path, "%.155s/%.100s", h + 345, h);
    else
        snprintf(path, sizeof path, "%.100s", h);
    free(r->long_name);
    r->long_name = NULL;
    const char *name = !strncmp(path, "./", 2) ? path + 2 : path;

    if (type == '5') {
        if (!strncmp(name, "card/", 5) && name[5])
            fat32_add_dir(r->fat, name + 5);
    } else if (type == '0' || type == 0) {
        if (!strcmp(name, "MANIFEST")) {
            start_text(r, 'M');
        } else if (!strncmp(name, "flash/", 6)) {
            r->flash_at = strtoul(name + 6, NULL, 0);
            if (r->flash_at + r->left > r->p.flash_size)
                r->error = "This package's firmware doesn't fit this player's flash.";
            else if (r->flash_at + r->left > r->p.flash_used)
                r->p.flash_used = r->flash_at + r->left;
            r->into = TO_FLASH;
            r->has_flash = true;
        } else if (!strncmp(name, "card/", 5)) {
            r->into = TO_CARD;
            if (!fat32_add_file(r->fat, name + 5))
                r->error = "This package's files don't fit the card.";
        }
    }
}

static void tar_feed(struct package_reader *r, const uint8_t *d, size_t n)
{
    while (n && !r->error && !r->tar_done) {
        size_t take;
        if (!r->left && !r->padding) {
            take = TAR_BLOCK - r->header_n < n ? TAR_BLOCK - r->header_n : n;
            memcpy(r->header + r->header_n, d, take);
            r->header_n += take;
            if (r->header_n == TAR_BLOCK) {
                r->header_n = 0;
                entry(r);
            }
        } else if (r->left) {
            take = r->left < n ? r->left : n;
            if (r->into == TO_FLASH) {
                memcpy(r->p.flash + r->flash_at, d, take);
                r->flash_at += take;
            } else if (r->into == TO_CARD) {
                if (!fat32_write(r->fat, d, take))
                    r->error = "This package's files don't fit the card.";
            } else if (r->into == TO_TEXT) {
                memcpy(r->text + r->text_n, d, take);
                r->text_n += take;
            }
            r->left -= take;
            if (!r->left && r->into == TO_TEXT)
                text_done(r);
        } else {
            take = r->padding < n ? r->padding : n;
            r->padding -= take;
        }
        d += take;
        n -= take;
    }
}

const char *package_feed(struct package_reader *r, const uint8_t *data, size_t n)
{
    static uint8_t out[65536];
    struct xz_buf b = { .in = data, .in_size = n, .out = out, .out_size = sizeof out };

    if (!r->started && n) {
        r->started = true;
        if (data[0] == 0xfd)
            r->xz = xz_dec_init(XZ_DYNALLOC, 64u << 20);
    }
    if (!r->xz) {
        tar_feed(r, data, n);
        return r->error;
    }
    while (!r->error && !r->xz_done && (b.in_pos < b.in_size || b.out_pos == sizeof out)) {
        b.out_pos = 0;
        enum xz_ret ret = xz_dec_run(r->xz, &b);
        tar_feed(r, out, b.out_pos);
        if (ret == XZ_STREAM_END)
            r->xz_done = true;
        else if (ret != XZ_OK && ret != XZ_UNSUPPORTED_CHECK)
            r->error = ret == XZ_MEM_ERROR ? "Not enough memory to unpack this package."
                                           : "This package is damaged: download it again.";
    }
    return r->error;
}

const char *package_add(struct package_reader *r, const char *path, const uint8_t *data,
                        size_t n)
{
    if (!r->error && (!fat32_add_file(r->fat, path) || !fat32_write(r->fat, data, n)))
        r->error = "The card is full.";
    return r->error;
}

bool package_has(struct package_reader *r, const char *path) { return fat32_has(r->fat, path); }

/* In fixed.cfg, as a new card without config.cfg gets the default theme */
void package_setting(struct package_reader *r, const char *line)
{
    size_t n = strlen(r->settings);
    if (snprintf(r->settings + n, sizeof r->settings - n, "%s\n", line) >=
        (int)(sizeof r->settings - n) && !r->error)
        r->error = "Those are too many settings.";
}

/* As a person sets it up: Start Screen is Plugin (settings), the plugin chosen for it
 * is in plugin.dat (open_plugin.h), and the welcome screen was seen. The light
 * stays on: who only looks presses no key. */
const char *package_open(struct package_reader *r, const char *plugin, const char *file)
{
    enum { NAME = 33, PATH = 261, ENTRY = 568 };        /* struct open_plugin_entry_t */
    enum { AT_LANG = 4, AT_CHECK = 8, AT_NAME = 12, AT_PATH = AT_NAME + NAME,
           AT_PARAM = AT_PATH + PATH };
    static const char light[] = "backlight timeout: on\nstart in screen: ";
    static char error[128];
    char setting[ENTRY + 64];
    uint8_t entry[ENTRY] = { 0xc5, 0x9d, 0x1c, 0x81 };  /* the hash of no name: any start */
    const uint32_t check = (ENTRY << 16) + AT_LANG + AT_CHECK + AT_NAME + AT_PATH + AT_PARAM;
    char *path = (char *)entry + AT_PATH;
    const char *name = strrchr(plugin, '/');
    if (r->error)
        return r->error;
    const bool folder = name && !name[1];
    if (snprintf(path, PATH, "/.rockbox/rocks/%s%s", plugin, folder ? "" : ".rock") >= PATH ||
        !package_has(r, path)) {
        snprintf(error, sizeof error, "This build has no plugin %s.", plugin);
        return r->error = error;
    }
    package_add(r, "/.rockbox/rocks/apps/welcome.seen", (const uint8_t *)r->p.version,
                strlen(r->p.version));
    if (folder) {
        snprintf(setting, sizeof setting, "%sfiles\nstart directory: %s", light, path);
        package_setting(r, setting);
        return r->error;
    }
    snprintf(setting, sizeof setting, "%splugin", light);
    package_setting(r, setting);
    snprintf((char *)entry + AT_PARAM, ENTRY - AT_PARAM, "%s", file);
    memset(entry + AT_LANG, 0xff, 4);                   /* no language entry: every build's */
    memcpy(entry + AT_CHECK, &check, sizeof check);
    snprintf((char *)entry + AT_NAME, NAME, "%s", name ? name + 1 : plugin);
    return package_add(r, "/.rockbox/rocks/plugin.dat", entry, sizeof entry);
}

const char *package_end(struct package_reader *r, struct package *out)
{
    if (r->settings[0])
        package_add(r, "/.rockbox/fixed.cfg", (const uint8_t *)r->settings, strlen(r->settings));
    const char *error = r->error;
    if (!error && (!r->tar_done || (r->xz && !r->xz_done)))
        error = "This package is incomplete: download it again.";
    if (!error && !r->has_flash)
        error = "This package has no firmware in it.";
    if (!fat32_finish(r->fat) && !error)
        error = "This package's files don't fit the card.";
    if (r->xz)
        xz_dec_end(r->xz);
    free(r->long_name);
    free(r->text);
    if (error) {
        free(r->p.flash);
        sdcard_free(r->p.card);
    } else {
        *out = r->p;
    }
    free(r);
    return error;
}
