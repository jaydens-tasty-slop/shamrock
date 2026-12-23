/* SPDX-License-Identifier: GPL-2.0-or-later */
/* One player running one package: what the web worker and the headless
 * program both drive. */
#ifndef SHAMROCK_SESSION_H
#define SHAMROCK_SESSION_H
#include "cpu.h"
#include "package.h"

struct session {
    struct package package;
    struct machine *m;
    struct cpu *cpu;
};
/* NULL, or what is wrong with the package, for a person. Takes the package
 * over in both cases. */
const char *session_start(struct session *s, const char *player, struct package *p,
                          int64_t wall_epoch);
void session_free(struct session *s);
/* Runs to guest time `until` (ns); true while the player is on. A reboot
 * happens inside. */
bool session_run(struct session *s, uint64_t until);
/* Why it is off, for a person. */
const char *session_end_reason(const struct session *s);
/* The most any player here has. */
extern const uint32_t session_flash_size;
#endif
