/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "fat32.h"

#define CLUSTER_BLOCKS  8u          /* 4 KiB */
#define CLUSTER         (CLUSTER_BLOCKS * SD_BLOCK)
#define RESERVED        32u
#define END             0x0fffffffu
#define DATE            0x5b8cu     /* 2025-12-12: any valid date */

struct node {
    char *name;
    bool dir;
    uint32_t first, size;
    struct node *child, *last, *next, *parent;
};

struct fat32 {
    struct sdcard *card;
    uint32_t fat_blocks, data, clusters, next;
    uint32_t *fat;
    struct node root, *file;
    uint32_t tail;                  /* the open file's last cluster */
    uint8_t block[SD_BLOCK];        /* its last, partial block */
    bool ok;
};

struct fat32 *fat32_new(struct sdcard *card)
{
    struct fat32 *f = calloc(1, sizeof *f);
    f->card = card;
    f->clusters = (card->blocks - RESERVED) / CLUSTER_BLOCKS;
    f->fat_blocks = ((f->clusters + 2) * 4 + SD_BLOCK - 1) / SD_BLOCK;
    f->data = RESERVED + 2 * f->fat_blocks;
    f->clusters = (card->blocks - f->data) / CLUSTER_BLOCKS;
    f->fat = calloc(f->fat_blocks, SD_BLOCK);
    f->fat[0] = 0x0ffffff8u;
    f->fat[1] = END;
    f->next = 2;
    f->root.dir = true;
    f->ok = true;
    return f;
}

static uint32_t allocate(struct fat32 *f, uint32_t after)
{
    if (f->next >= f->clusters + 2) {
        f->ok = false;
        return 0;
    }
    f->fat[f->next] = END;
    if (after)
        f->fat[after] = f->next;
    return f->next++;
}

static uint32_t block_of(const struct fat32 *f, uint32_t cluster)
{
    return f->data + (cluster - 2) * CLUSTER_BLOCKS;
}

static struct node *child(const struct node *at, const char *name, size_t len)
{
    struct node *n = at->child;
    while (n && (strlen(n->name) != len || strncasecmp(n->name, name, len)))
        n = n->next;
    return n;
}

static struct node *add(struct fat32 *f, const char *path, bool dir)
{
    struct node *at = &f->root, *n;
    while (*path == '/')
        path++;
    while (*path) {
        size_t len = strcspn(path, "/");
        n = child(at, path, len);
        if (!n) {
            n = calloc(1, sizeof *n);
            n->name = strndup(path, len);
            n->dir = dir || path[len];
            n->parent = at;
            if (at->last)
                at->last->next = n;
            else
                at->child = n;
            at->last = n;
        }
        at = n;
        path += len;
        while (*path == '/')
            path++;
    }
    return at;
}

/* The open file's partial block. */
static void flush(struct fat32 *f)
{
    struct node *n = f->file;
    uint32_t in_block = n ? n->size % SD_BLOCK : 0;
    if (in_block) {
        memset(f->block + in_block, 0, SD_BLOCK - in_block);
        sdcard_write(f->card, block_of(f, f->tail) + n->size % CLUSTER / SD_BLOCK,
                     f->block);
    }
    f->file = NULL;
}

bool fat32_has(struct fat32 *f, const char *path)
{
    const struct node *at = &f->root;
    while (at && *(path += strspn(path, "/"))) {
        size_t len = strcspn(path, "/");
        at = child(at, path, len);
        path += len;
    }
    return at;
}

bool fat32_add_dir(struct fat32 *f, const char *path)
{
    add(f, path, true);
    return f->ok;
}

bool fat32_add_file(struct fat32 *f, const char *path)
{
    flush(f);
    f->file = add(f, path, false);
    if (f->file->dir)               /* the name is a directory's already */
        f->ok = false;
    f->file->first = f->file->size = 0;
    f->tail = 0;
    return f->ok;
}

bool fat32_write(struct fat32 *f, const uint8_t *data, size_t n)
{
    struct node *file = f->file;
    while (n && f->ok) {
        uint32_t at = file->size % SD_BLOCK, take = SD_BLOCK - at;
        if (file->size % CLUSTER == 0) {
            f->tail = allocate(f, f->tail);
            if (!file->first)
                file->first = f->tail;
            if (!f->ok)
                break;
        }
        if (take > n)
            take = n;
        memcpy(f->block + at, data, take);
        if (at + take == SD_BLOCK)
            sdcard_write(f->card, block_of(f, f->tail) +
                         file->size % CLUSTER / SD_BLOCK, f->block);
        file->size += take;
        data += take;
        n -= take;
    }
    return f->ok;
}

/* ---- directories ---- */
struct out {
    uint8_t *data;
    size_t n, room;
};

static uint8_t *entry(struct out *o)
{
    if (o->n == o->room) {
        o->room = o->room ? o->room * 2 : CLUSTER;
        o->data = realloc(o->data, o->room);
        memset(o->data + o->n, 0, o->room - o->n);
    }
    o->n += 32;
    return o->data + o->n - 32;
}

static void put16(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; }
static void put32(uint8_t *p, uint32_t v) { put16(p, v); put16(p + 2, v >> 16); }

static void short_entry(struct out *o, const char name[11], const struct node *n,
                        uint32_t first)
{
    uint8_t *e = entry(o);
    memcpy(e, name, 11);
    e[11] = n->dir ? 0x10 : 0x20;
    put16(e + 16, DATE);
    put16(e + 18, DATE);
    put16(e + 20, first >> 16);
    put16(e + 24, DATE);
    put16(e + 26, first);
    put32(e + 28, n->dir ? 0 : n->size);
}

static unsigned utf16(const char *s, uint16_t *out)
{
    unsigned n = 0;
    while (*s && n < 255) {
        uint32_t c = (uint8_t)*s++;
        int more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
        if (more)
            c &= 0x3f >> more;
        while (more-- && (*s & 0xc0) == 0x80)
            c = c << 6 | (*s++ & 0x3f);
        if (c >= 0x10000) {
            out[n++] = 0xd800 + ((c - 0x10000) >> 10);
            c = 0xdc00 + (c & 0x3ff);
        }
        out[n++] = c;
    }
    return n;
}

/* Long names always, with an 8.3 one that only has to be unique. */
static void named_entry(struct out *o, const struct node *n, unsigned index)
{
    static const uint8_t at[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
    uint16_t name[256];
    unsigned len = utf16(n->name, name), parts = (len + 12) / 13;
    char eight[16];
    uint8_t sum = 0;

    snprintf(eight, sizeof eight, "F%06XX   ", index & 0xffffff);
    const char *dot = strrchr(n->name, '.');
    for (int i = 0; dot && i < 3 && isalnum((unsigned char)dot[1 + i]); i++)
        eight[8 + i] = toupper((unsigned char)dot[1 + i]);
    for (int i = 0; i < 11; i++)
        sum = (uint8_t)((sum >> 1 | sum << 7) + (uint8_t)eight[i]);
    for (unsigned p = parts; p; p--) {
        uint8_t *e = entry(o);
        e[0] = p | (p == parts ? 0x40 : 0);
        e[11] = 0x0f;
        e[13] = sum;
        for (unsigned i = 0; i < 13; i++) {
            unsigned k = (p - 1) * 13 + i;
            put16(e + at[i], k < len ? name[k] : k == len ? 0 : 0xffff);
        }
    }
    short_entry(o, eight, n, n->first);
}

/* Children first, so their clusters are known. */
static void write_dir(struct fat32 *f, struct node *dir)
{
    struct out o = { 0 };
    unsigned index = 0;
    uint32_t tail;

    /* its own first cluster before that: "..", below, needs the parent's */
    dir->first = tail = allocate(f, 0);
    for (struct node *n = dir->child; n; n = n->next)
        if (n->dir)
            write_dir(f, n);
    if (dir->parent) {
        short_entry(&o, ".          ", dir, dir->first);
        short_entry(&o, "..         ", dir,
                    dir->parent->parent ? dir->parent->first : 0);
    } else {
        uint8_t *e = entry(&o);
        memcpy(e, "SHAMROCK   ", 11);
        e[11] = 8;
    }
    for (struct node *n = dir->child; n; n = n->next)
        named_entry(&o, n, index++);
    entry(&o);                      /* the end mark */
    for (size_t at = 0; at < o.n && f->ok; at += CLUSTER) {
        if (at)
            tail = allocate(f, tail);
        for (unsigned b = 0; b < CLUSTER_BLOCKS && f->ok; b++) {
            uint8_t block[SD_BLOCK] = { 0 };
            size_t from = at + b * SD_BLOCK;
            if (from < o.n)
                memcpy(block, o.data + from,
                       o.n - from < SD_BLOCK ? o.n - from : SD_BLOCK);
            sdcard_write(f->card, block_of(f, tail) + b, block);
        }
    }
    free(o.data);
}

static void free_children(struct node *n)
{
    for (struct node *c = n->child, *next; c; c = next) {
        next = c->next;
        free_children(c);
        free(c->name);
        free(c);
    }
}

bool fat32_finish(struct fat32 *f)
{
    uint8_t b[SD_BLOCK] = { 0xeb, 0x58, 0x90, 'S', 'H', 'A', 'M', 'R', 'O', 'C', 'K' };
    bool ok;

    flush(f);
    write_dir(f, &f->root);
    put16(b + 11, SD_BLOCK);
    b[13] = CLUSTER_BLOCKS;
    put16(b + 14, RESERVED);
    b[16] = 2;
    b[21] = 0xf8;
    put16(b + 24, 63);
    put16(b + 26, 255);
    put32(b + 32, f->card->blocks);
    put32(b + 36, f->fat_blocks);
    put32(b + 44, f->root.first);
    put16(b + 48, 1);
    put16(b + 50, 6);
    b[64] = 0x80;
    b[66] = 0x29;
    put32(b + 67, 0x5a4d5253u);
    memcpy(b + 71, "SHAMROCK   FAT32   ", 19);
    b[510] = 0x55;
    b[511] = 0xaa;
    sdcard_write(f->card, 0, b);
    sdcard_write(f->card, 6, b);
    memset(b, 0, sizeof b);
    put32(b, 0x41615252u);
    put32(b + 484, 0x61417272u);
    put32(b + 488, f->clusters + 2 - f->next);
    put32(b + 492, f->next);
    b[510] = 0x55;
    b[511] = 0xaa;
    sdcard_write(f->card, 1, b);
    sdcard_write(f->card, 7, b);
    /* only the used part: the rest of both tables is zeros */
    for (uint32_t i = 0; i < (f->next * 4 + SD_BLOCK - 1) / SD_BLOCK; i++)
        for (unsigned copy = 0; copy < 2; copy++)
            sdcard_write(f->card, RESERVED + copy * f->fat_blocks + i,
                         (const uint8_t *)f->fat + i * SD_BLOCK);
    memset(f->card->written, 0, f->card->blocks / (SD_CHUNK / SD_BLOCK));
    ok = f->ok;
    free_children(&f->root);
    free(f->fat);
    free(f);
    return ok;
}
