/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "session.h"

static const struct player {
    const char *name, *target;      /* here, and in a package's MANIFEST */
    uint32_t flash_size;
    struct machine *(*create)(uint8_t *flash, uint32_t size, struct sdcard *card);
} players[] = {
    { "yp3", "yp3", 2u << 20, yp3_new },
    { "yp3-c", "yp3", 2u << 20, yp3c_new },
    { "yp3-a2", "yp3", 2u << 20, yp3a2_new },
    { "yp3-t28m", "yp3t28m", 2u << 20, yp3t28m_new },
    { "yp4", "yp4", 4u << 20, yp4_new },
    { "m7", "m7", 4u << 20, m7_new },
    { "d30", "d30", 4u << 20, d30_new },
    { "ts17", "ts17", 4u << 20, ts17_new },
    { "ts28", "ts28", 4u << 20, ts28_new },
};
const uint32_t session_flash_size = 4u << 20;

const char *session_start(struct session *s, const char *player, struct package *p,
                          int64_t wall_epoch)
{
    static char error[160];
    const struct player *found = NULL;

    memset(s, 0, sizeof *s);
    for (size_t i = 0; i < sizeof players / sizeof *players; i++)
        if (!strcmp(players[i].name, player))
            found = &players[i];
    if (!found)
        snprintf(error, sizeof error, "Shamrock can't run this player yet.");
    else if (p->target[0] && strcmp(p->target, found->target))
        snprintf(error, sizeof error, "This package is for another player (%s).",
                 p->target);
    else if (p->flash_used > found->flash_size)
        snprintf(error, sizeof error, "This firmware doesn't fit this player's flash "
                 "(%u of %u KiB).", (p->flash_used + 1023) / 1024, found->flash_size / 1024);
    else
        error[0] = 0;
    if (error[0]) {
        free(p->flash);
        sdcard_free(p->card);
        return error;
    }
    s->package = *p;
    s->m = found->create(p->flash, found->flash_size, p->card);
    s->m->wall_epoch = wall_epoch;
    s->cpu = cpu_new(s->m);
    return NULL;
}

void session_free(struct session *s)
{
    if (s->cpu)
        cpu_free(s->cpu);
    if (s->m)
        machine_free(s->m);
    memset(s, 0, sizeof *s);
}

bool session_run(struct session *s, uint64_t until)
{
    while (s->m->now < until && !s->m->stop) {
        cpu_run(s->cpu, until);
        if (cpu_halted(s->cpu, NULL))
            return true;
        if (s->m->stop == STOP_REBOOT) {
            machine_reset(s->m);
            cpu_reset(s->cpu);
        }
    }
    return !s->m->stop;
}

const char *session_end_reason(const struct session *s)
{
    switch (s->m->stop) {
    case RUNNING:
    case STOP_REBOOT:           return "running";
    case STOP_POWER_OFF:        return "power off";
    case STOP_DOWNLOAD_MODE:    return "download mode";
    case STOP_WATCHDOG:         return "the watchdog reset the player";
    case STOP_FAULT:            return "the firmware crashed";
    }
    return "";
}
