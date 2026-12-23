/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdarg.h>
#include <stdio.h>
#include "machine.h"

void machine_log(struct machine *m, const char *fmt, ...)
{
    char line[256];
    va_list ap;
    if (!m->log)
        return;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    m->log(m->ctx, line);
}
