/* SPDX-License-Identifier: GPL-2.0-or-later */
/* GDB's remote protocol on 127.0.0.1: one debugger, one player. */
#ifndef SHAMROCK_GDB_H
#define SHAMROCK_GDB_H
#include "session.h"

struct gdb;
/* threads: Rockbox's __threads; 0: asks GDB for it, which knows only after its
 * first stop. monitor: runs one of the program's own commands ("monitor key up down") and
 * answers NULL or what is wrong. NULL: the port is taken. */
struct gdb *gdb_open(struct session *s, unsigned port, uint32_t threads,
                     const char *(*monitor)(char *line));
/* What to do every 20 ms while the player is halted; its false: the
 * player ends when GDB lets it go on, and until then GDB can look around (it
 * doesn't bear a connection that ends meanwhile). */
void gdb_meanwhile(struct gdb *g, bool (*meanwhile)(void));
void gdb_close(struct gdb *g);
/* As session_run(); does what the debugger asks, and waits while it has the
 * player halted. */
void gdb_run(struct gdb *g, uint64_t until);
/* Until a debugger has connected; it has the player halted then. */
void gdb_wait(struct gdb *g);
bool gdb_connected(const struct gdb *g);
/* What there is to read from, for poll(), and what to do then: outside of
 * gdb_run() the player stands still, but the debugger gets its answers. */
int gdb_fd(const struct gdb *g);
void gdb_poll(struct gdb *g);
#endif
