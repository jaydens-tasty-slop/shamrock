/* SPDX-License-Identifier: GPL-2.0-or-later */
/* GDB's remote protocol, the packets that GDB and VS Code use with a
 * Cortex-M4. Rockbox's threads are GDB's, by the thread table that GDB itself
 * finds in the ELF file (qSymbol), and its plugins and codecs are GDB's shared
 * libraries: the server stops at the core's loaders to learn which one went
 * where. Written after reading about mini-gdbstub's source: see THIRD-PARTY.md. */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include "cpu.h"
#include "gdb.h"

#define ARRAY(a) (sizeof(a) / sizeof(a)[0])
#define PACKET   4096
#define SLICE_NS 2000000                /* how long it can miss a Ctrl-C */
#define SIGINT_  2
#define SIGTRAP_ 5
#define SIGSEGV_ 11

/* struct thread_entry of Rockbox's thread-internal.h for these players. */
enum { THREADS = 32, T_LR = 32, T_SP = 36, T_START = 40, T_STACK = 44, T_NAME = 48,
       T_ID = 92, T_STATE = 146, T_STACK_SIZE = 148, STATES = 6 };

/* What the server wants to know from the ELF file, in the order it asks. */
enum { S_THREADS, S_LC_OPEN, S_CODEC_LOAD, S_CODEC_HEADER, SYMBOLS };
static const char *const symbols[SYMBOLS] = {
    "__threads", "lc_open", "codec_load_file", "c_hdr"
};
enum { NAME = 48, LOAD_ADDR = 8 /* in struct lc_header */ };

struct gdb {
    struct session *s;
    const char *(*monitor)(char *line);
    bool (*meanwhile)(void);            /* NULL: nothing */
    int listener, client;               /* -1: none */
    bool stopped, no_ack, step;
    bool ends;                          /* once GDB lets it go on */
    bool new_library;                   /* that is why it stopped */
    char in[PACKET + 8];
    unsigned in_n;
    char out[2 * PACKET + 8];
    unsigned out_n;
    uint32_t symbol[SYMBOLS];           /* their addresses; 0: not known */
    struct {
        uint32_t back;                  /* where the loader returns to; 0: none */
        bool codec;
        char name[NAME];
    } loading[4];
    struct { uint32_t at; char name[NAME]; } library[4];
    uint32_t user_break[4];             /* GDB's own at the server's places */
    unsigned selected;                  /* the thread g and G are for */
};

/* The registers as GDB numbers them, in the order of the g packet. */
static const char target_xml[] =
    "<?xml version=\"1.0\"?><!DOCTYPE target SYSTEM \"gdb-target.dtd\"><target>"
    "<architecture>armv7e-m</architecture>"
    "<osabi>none</osabi>"       /* a GDB for Linux takes it for Linux otherwise */
    "<feature name=\"org.gnu.gdb.arm.m-profile\">"
    "<reg name=\"r0\" bitsize=\"32\"/><reg name=\"r1\" bitsize=\"32\"/>"
    "<reg name=\"r2\" bitsize=\"32\"/><reg name=\"r3\" bitsize=\"32\"/>"
    "<reg name=\"r4\" bitsize=\"32\"/><reg name=\"r5\" bitsize=\"32\"/>"
    "<reg name=\"r6\" bitsize=\"32\"/><reg name=\"r7\" bitsize=\"32\"/>"
    "<reg name=\"r8\" bitsize=\"32\"/><reg name=\"r9\" bitsize=\"32\"/>"
    "<reg name=\"r10\" bitsize=\"32\"/><reg name=\"r11\" bitsize=\"32\"/>"
    "<reg name=\"r12\" bitsize=\"32\"/>"
    "<reg name=\"sp\" bitsize=\"32\" type=\"data_ptr\"/><reg name=\"lr\" bitsize=\"32\"/>"
    "<reg name=\"pc\" bitsize=\"32\" type=\"code_ptr\"/><reg name=\"xpsr\" bitsize=\"32\"/>"
    "</feature><feature name=\"org.gnu.gdb.arm.m-system\">"
    "<reg name=\"msp\" bitsize=\"32\" type=\"data_ptr\"/>"
    "<reg name=\"psp\" bitsize=\"32\" type=\"data_ptr\"/>"
    "<reg name=\"primask\" bitsize=\"32\"/><reg name=\"basepri\" bitsize=\"32\"/>"
    "<reg name=\"faultmask\" bitsize=\"32\"/><reg name=\"control\" bitsize=\"32\"/>"
    "</feature><feature name=\"org.gnu.gdb.arm.vfp\">"
#define D(n) "<reg name=\"d" #n "\" bitsize=\"64\" type=\"ieee_double\"/>"
    D(0) D(1) D(2) D(3) D(4) D(5) D(6) D(7) D(8) D(9) D(10) D(11) D(12) D(13) D(14) D(15)
#undef D
    "<reg name=\"fpscr\" bitsize=\"32\"/></feature></target>";
enum { D0 = REG_S0, FPSCR = D0 + 16, REGISTERS };       /* GDB's numbers: d0 is one */

/* ---- packets ---- */
static void hang_up(struct gdb *g)
{
    if (g->client >= 0)
        close(g->client);
    g->client = -1;
    g->stopped = false;
    g->in_n = 0;
    cpu_debug(g->s->cpu, false);
}

static void send_all(struct gdb *g, const char *p, size_t n)
{
    while (n && g->client >= 0) {
        ssize_t sent = send(g->client, p, n, MSG_NOSIGNAL);
        if (sent > 0) {
            p += sent;
            n -= sent;
        } else if (errno == EAGAIN || errno == EINTR) {
            poll(&(struct pollfd){ g->client, POLLOUT, 0 }, 1, 1000);
        } else {
            hang_up(g);
        }
    }
}

static void say(struct gdb *g, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void say(struct gdb *g, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(g->out + g->out_n, sizeof g->out - g->out_n, fmt, ap);
    va_end(ap);
    g->out_n += n;
    if (g->out_n >= sizeof g->out)
        g->out_n = sizeof g->out - 1;
}

static void say_hex(struct gdb *g, const void *data, size_t n)
{
    for (const uint8_t *p = data; n--; p++)
        say(g, "%02x", *p);
}

/* Sends what was said. */
static void answer(struct gdb *g)
{
    uint8_t sum = 0;
    char end[4];
    for (unsigned i = 0; i < g->out_n; i++)
        sum += (uint8_t)g->out[i];
    snprintf(end, sizeof end, "#%02x", sum);
    send_all(g, "$", 1);
    send_all(g, g->out, g->out_n);
    send_all(g, end, 3);
    g->out_n = 0;
}

static unsigned from_hex(const char *p, uint8_t *to, unsigned room)
{
    unsigned n = 0, byte;
    while (n < room && sscanf(p + n * 2, "%2x", &byte) == 1 && p[n * 2 + 1])
        to[n++] = byte;
    return n;
}

/* ---- Rockbox's threads: GDB's number is the slot + 1 ---- */
static uint32_t word(struct gdb *g, uint32_t addr)
{
    uint8_t *p = guest_ptr(g->s->m, addr, 4);
    uint32_t v = 0;
    if (p)
        memcpy(&v, p, 4);
    return v;
}

/* The thread's entry in RAM; 0: none, or the kernel hasn't begun. */
static uint32_t thread_at(struct gdb *g, unsigned thread)
{
    if (!g->symbol[S_THREADS] || !thread || thread > THREADS)
        return 0;
    uint32_t at = word(g, g->symbol[S_THREADS] + (thread - 1) * 4);
    uint8_t *state = guest_ptr(g->s->m, at + T_STATE, 1);
    return at && state && *state && *state < STATES &&
           (word(g, at + T_ID) & 255) == thread - 1 ? at : 0;
}

/* The one whose stack is in use: the kernel's own note is already the next
 * thread's, or nobody's, while it switches and while it is idle. */
static unsigned running(struct gdb *g)
{
    struct cpu *c = g->s->cpu;
    uint32_t sp = cpu_get(c, REG_CONTROL) & 2 || cpu_get(c, REG_XPSR) & 511
                  ? cpu_get(c, REG_PSP) : cpu_get(c, REG_SP);
    for (unsigned t = 1; t <= THREADS; t++) {
        uint32_t at = thread_at(g, t);
        /* a full stack ends at its size, an empty one begins there */
        if (at && sp - word(g, at + T_STACK) - 1 < word(g, at + T_STACK_SIZE))
            return t;
    }
    return 1;                           /* before there are any: "the" thread */
}

/* false: not known for a thread that waits (switch_thread() saves r4-r11,
 * sp and lr, where it goes on). */
static bool thread_register(struct gdb *g, unsigned thread, unsigned n, uint32_t *v)
{
    uint32_t at = thread == running(g) ? 0 : thread_at(g, thread);
    if (!at) {
        *v = cpu_get(g->s->cpu, n);
        return true;
    }
    uint32_t start = word(g, at + T_START);
    switch (n) {
    case 4: case 5: case 6: case 7: case 8: case 9: case 10: case 11:
        *v = word(g, at + (n - 4) * 4);
        return true;
    case REG_SP: *v = word(g, at + T_SP); return true;
    case REG_LR: case REG_PC:
        *v = (start ? start : word(g, at + T_LR)) & (n == REG_PC ? ~1u : ~0u);
        return true;
    case REG_XPSR: *v = 1u << 24; return true;
    }
    return false;
}

static void say_register(struct gdb *g, unsigned n)
{
    uint32_t v[2];
    bool known, pair = n >= D0 && n < FPSCR;
    unsigned at = n < D0 ? n : pair ? D0 + (n - D0) * 2 : (unsigned)REG_FPSCR;
    known = thread_register(g, g->selected, at, &v[0]);
    if (pair)
        thread_register(g, g->selected, at + 1, &v[1]);
    if (known)
        say_hex(g, v, pair ? 8 : 4);
    else
        say(g, pair ? "xxxxxxxxxxxxxxxx" : "xxxxxxxx");
}

/* The hex digits used; 0: none left. Only the running thread's are changed. */
static unsigned set_register(struct gdb *g, unsigned n, const char *hex)
{
    uint32_t v[2];
    unsigned bytes = n >= D0 && n < FPSCR ? 8 : 4;
    unsigned at = n < D0 ? n : bytes == 8 ? D0 + (n - D0) * 2 : (unsigned)REG_FPSCR;
    if (from_hex(hex, (uint8_t *)v, bytes) == bytes) {
        cpu_set(g->s->cpu, at, v[0]);
        if (bytes == 8)
            cpu_set(g->s->cpu, at + 1, v[1]);
    } else if (*hex != 'x') {
        return 0;
    }
    return bytes * 2;
}

static void say_threads(struct gdb *g)
{
    say(g, "<threads>");
    for (unsigned t = 1, now = running(g); t <= THREADS; t++) {
        uint32_t at = thread_at(g, t);
        if (!at && t != now)
            continue;
        const char *name = at ? (char *)guest_ptr(g->s->m, word(g, at + T_NAME), 24) : NULL;
        say(g, "<thread id=\"%x\" name=\"", t);
        for (unsigned i = 0; name && i < 24 && name[i] >= ' '; i++)
            if (!strchr("<>&\"#$}*", name[i]) && !(name[i] & 0x80))
                say(g, "%c", name[i]);
        say(g, "\"/>");
    }
    say(g, "</threads>");
}

/* ---- plugins and codecs ---- */
/* Where the server itself stops the player. */
static bool server_break(struct gdb *g, uint32_t at)
{
    if (!at)
        return false;
    for (unsigned i = 0; i < ARRAY(g->loading); i++)
        if (g->loading[i].back == at)
            return true;
    return at == g->symbol[S_LC_OPEN] || at == g->symbol[S_CODEC_LOAD];
}

static uint32_t *user_break(struct gdb *g, uint32_t at)
{
    for (unsigned i = 0; i < ARRAY(g->user_break); i++)
        if (g->user_break[i] == at)
            return &g->user_break[i];
    return NULL;
}

/* A loader begins: lc_open(path, ...) or codec_load_file(name, ...). Its
 * file.rock is the build's file.elf; a codec in flash has another, /xip/file.elf
 * under GDB's sysroot. */
static void load_begins(struct gdb *g, bool codec)
{
    struct cpu *c = g->s->cpu;
    uint32_t at = cpu_get(c, 0), back = cpu_get(c, REG_LR) & ~1u;
    unsigned i = 0, n = 0;
    char path[260];
    while (i < ARRAY(g->loading) && g->loading[i].back && g->loading[i].back != back)
        i++;
    if (i == ARRAY(g->loading))
        return;
    while (n < sizeof path - 1 && cpu_read(c, at + n, (uint8_t *)&path[n], 1) && path[n])
        n++;
    path[n] = 0;
    char *name = strrchr(path, '/'), *dot = strrchr(path, '.');
    name = name ? name + 1 : path;
    if (dot > name)
        *dot = 0;
    for (char *p = name; *p; p++)
        if (*p < ' ' || strchr("<>&\"", *p))
            return;
    snprintf(g->loading[i].name, NAME, "%s%.36s.elf", codec ? "/xip/" : "", name);
    g->loading[i].codec = codec;
    if (!g->loading[i].back)
        cpu_break(c, back, true);
    g->loading[i].back = back;
}

/* The loader is back; true: GDB's list has changed. A codec that
 * codec_load_file() found in flash has its header there, not where its RAM
 * begins; one from a file came by lc_open(). */
static bool load_ended(struct gdb *g, uint32_t back)
{
    struct cpu *c = g->s->cpu;
    uint32_t header = cpu_get(c, 0), at;
    unsigned i = 0;
    while (g->loading[i].back != back)
        i++;
    g->loading[i].back = 0;
    if (!user_break(g, back))
        cpu_break(c, back, false);
    if (g->loading[i].codec)
        header = header ? 0 : word(g, g->symbol[S_CODEC_HEADER]);
    if (!header || !(at = word(g, header + LOAD_ADDR)) ||
        (g->loading[i].codec && at == header))
        return false;
    unsigned n = 0;
    while (n < ARRAY(g->library) - 1 && g->library[n].at && g->library[n].at != at)
        n++;
    if (g->library[n].at == at && !strcmp(g->library[n].name, g->loading[i].name))
        return false;
    g->library[n].at = at;
    strcpy(g->library[n].name, g->loading[i].name);
    return true;
}

/* At one of the server's places, before its instruction runs. */
static bool at_server_break(struct gdb *g, uint32_t pc)
{
    if (pc == g->symbol[S_LC_OPEN] || pc == g->symbol[S_CODEC_LOAD]) {
        load_begins(g, pc == g->symbol[S_CODEC_LOAD]);
        return false;
    }
    return load_ended(g, pc);
}

static void say_libraries(struct gdb *g)
{
    say(g, "<library-list>");
    for (unsigned i = 0; i < ARRAY(g->library) && g->library[i].at; i++)
        say(g, "<library name=\"%s\"><segment address=\"0x%x\"/></library>",
            g->library[i].name, g->library[i].at);
    say(g, "</library-list>");
}

/* ---- what the player did ---- */
static void say_stop(struct gdb *g)
{
    struct cpu_watch hit;
    enum cpu_halt halt = cpu_halted(g->s->cpu, &hit);

    g->selected = running(g);
    say(g, "T%02x", halt == HALT_FAULT || g->s->m->stop == STOP_FAULT ? SIGSEGV_ :
        halt == HALT_NONE && !g->new_library ? SIGINT_ : SIGTRAP_);
    if (halt == HALT_WATCH)
        say(g, "%s:%x;", !hit.read ? "watch" : hit.write ? "awatch" : "rwatch", hit.addr);
    if (g->new_library)
        say(g, "library:;");
    g->new_library = false;
    say(g, "thread:%x;", g->selected);
}

static void halted(struct gdb *g)
{
    g->stopped = true;
    g->step = false;
    say_stop(g);
    answer(g);
}

/* ---- what the debugger asks ---- */
static void part_of(struct gdb *g, const char *text, size_t n, const char *range)
{
    unsigned from = 0, want = 0;
    sscanf(range, "%x,%x", &from, &want);
    if (from > n)
        from = n;
    if (want > PACKET - 1)
        want = PACKET - 1;
    if (want > n - from)
        want = n - from;
    say(g, "%c%.*s", from + want < n ? 'm' : 'l', (int)want, text + from);
}

/* As part_of(), of what was said. */
static void part_of_said(struct gdb *g, const char *range)
{
    char text[THREADS * 64 + 32];
    size_t n = g->out_n < sizeof text ? g->out_n : sizeof text;
    memcpy(text, g->out, n);
    g->out_n = 0;
    part_of(g, text, n, range);
}

static void know(struct gdb *g, unsigned symbol, uint32_t value)
{
    bool code = symbol == S_LC_OPEN || symbol == S_CODEC_LOAD;
    if (code)
        value &= ~1u;
    if (code && g->symbol[symbol])
        cpu_break(g->s->cpu, g->symbol[symbol], false);
    g->symbol[symbol] = value;
    if (code && value)
        cpu_break(g->s->cpu, value, true);
}

static void query(struct gdb *g, char *p)
{
    char *colon;
    if (!strncmp(p, "qSupported", 10)) {
        say(g, "PacketSize=%x;QStartNoAckMode+;qXfer:features:read+;"
            "qXfer:threads:read+;qXfer:libraries:read+;vContSupported+", PACKET);
    } else if (!strncmp(p, "qXfer:features:read:target.xml:", 31)) {
        part_of(g, target_xml, sizeof target_xml - 1, p + 31);
    } else if (!strncmp(p, "qXfer:threads:read::", 20)) {
        say_threads(g);
        part_of_said(g, p + 20);
    } else if (!strncmp(p, "qXfer:libraries:read::", 22)) {
        say_libraries(g);
        part_of_said(g, p + 22);
    } else if (!strncmp(p, "qSymbol:", 8)) {
        /* "qSymbol::": it has some; then "qSymbol:VALUE:NAME" for each */
        unsigned i = 0;
        char name[32] = "";
        if ((colon = strchr(p + 8, ':')))
            from_hex(colon + 1, (uint8_t *)name, sizeof name - 1);
        while (*name && i < SYMBOLS && strcmp(name, symbols[i++])) {}
        if (*name)
            know(g, i - 1, strtoul(p + 8, NULL, 16));
        if (i < SYMBOLS) {
            say(g, "qSymbol:");
            say_hex(g, symbols[i], strlen(symbols[i]));
        } else {
            say(g, "OK");
        }
    } else if (!strncmp(p, "qRcmd,", 6)) {
        char line[128];
        unsigned n = from_hex(p + 6, (uint8_t *)line, sizeof line - 1);
        line[n] = 0;
        const char *e = g->monitor(line);
        if (e) {
            say_hex(g, e, strlen(e));
            say_hex(g, "\n", 1);
        } else {
            say(g, "OK");
        }
    } else if (!strcmp(p, "qC")) {
        say(g, "QC%x", running(g));
    } else if (!strncmp(p, "qAttached", 9)) {
        say(g, "1");                    /* leaving GDB leaves the player running */
    }
}

/* Z and z: TYPE,ADDR,SIZE */
static void breakpoint(struct gdb *g, const char *p, bool on)
{
    struct cpu *c = g->s->cpu;
    unsigned type, addr, size;
    if (sscanf(p, "%x,%x,%x", &type, &addr, &size) != 3 || type > 4)
        return;                         /* an empty answer: not known */
    addr &= type < 2 ? ~1u : ~0u;
    uint32_t *user = type < 2 && addr ? user_break(g, addr) : NULL;
    bool ours = type < 2 && server_break(g, addr), ok = true;
    if (user && !on)
        *user = 0;
    if (ours && on && !user) {
        user = user_break(g, 0);
        ok = user;
        if (ok)
            *user = addr;
    } else if (!ours) {
        ok = type < 2 ? cpu_break(c, addr, on)
                      : cpu_watch(c, (struct cpu_watch){ addr, size, type != 2, type != 3 }, on);
    }
    say(g, ok ? "OK" : "E0e");
}

static void memory(struct gdb *g, char *p, unsigned n)
{
    uint8_t data[PACKET];
    unsigned addr = 0, size = 0;
    char what = *p, *text = strchr(p, ':');
    sscanf(p + 1, "%x,%x", &addr, &size);
    if (what == 'm') {
        if (size > (PACKET - 1) / 2)
            size = (PACKET - 1) / 2;
        if (cpu_read(g->s->cpu, addr, data, size))
            say_hex(g, data, size);
        else
            say(g, "E0e");
        return;
    }
    unsigned got = 0;
    if (text && what == 'M') {
        got = from_hex(text + 1, data, sizeof data);
    } else if (text) {
        for (char *t = text + 1; t < p + n; t++)
            data[got++] = *t == '}' && t + 1 < p + n ? *++t ^ 0x20 : *t;
    }
    say(g, text && got == size && cpu_write(g->s->cpu, addr, data, size) ? "OK" : "E0e");
}

/* Goes on; the answer comes when it halts. */
static void resume(struct gdb *g, bool step)
{
    g->stopped = false;
    g->step = step;
}

static void packet(struct gdb *g, char *p, unsigned n)
{
    unsigned number;
    char *text;
    switch (*p) {
    case '?': say_stop(g); break;
    case 'q': query(g, p); break;
    case 'Q':
        if (!strcmp(p, "QStartNoAckMode")) {
            say(g, "OK");
            answer(g);
            g->no_ack = true;
            return;
        }
        break;
    case 'g':
        for (unsigned i = 0; i < REGISTERS; i++)
            say_register(g, i);
        break;
    case 'G': {
        unsigned used = 1;
        for (unsigned i = 0; i < REGISTERS && (used = set_register(g, i, p + 1)); i++)
            p += used;
        say(g, used ? "OK" : "E16");
        break;
    }
    case 'p':
        number = strtoul(p + 1, NULL, 16);
        if (number < REGISTERS)
            say_register(g, number);
        else
            say(g, "E16");
        break;
    case 'P':
        number = strtoul(p + 1, &text, 16);
        say(g, number < REGISTERS && *text == '=' && g->selected == running(g) &&
               set_register(g, number, text + 1) ? "OK" : "E16");
        break;
    case 'm': case 'M': case 'X': memory(g, p, n); break;
    case 'Z': case 'z': breakpoint(g, p + 1, *p == 'Z'); break;
    case 'H':
        number = strtol(p + 2, NULL, 16);
        if (p[1] == 'g')
            g->selected = (int)number > 0 ? number : running(g);
        say(g, "OK");
        break;
    case 'T':
        number = strtoul(p + 1, NULL, 16);
        say(g, thread_at(g, number) || number == running(g) ? "OK" : "E16");
        break;
    case 'v':
        if (!strcmp(p, "vCont?")) {
            say(g, "vCont;c;C;s;S");
            break;
        }
        if (strncmp(p, "vCont;", 6))
            break;
        /* the first action is the one for the thread that runs, or for all */
        resume(g, (p[6] | 0x20) == 's');
        return;
    case 'c': case 'C': resume(g, false); return;
    case 's': case 'S': resume(g, true); return;
    case 'D':
        say(g, "OK");
        answer(g);
        hang_up(g);
        return;
    case 'k': hang_up(g); return;
    }
    answer(g);
}

/* Takes the whole packets out of what has come in. */
static void take_packets(struct gdb *g)
{
    unsigned at = 0;
    while (at < g->in_n && g->client >= 0) {
        char *p = g->in + at, *end;
        if (*p == 3 && !g->stopped) {
            halted(g);
        } else if (*p == '$') {
            end = memchr(p, '#', g->in_n - at);
            if (!end || end + 2 >= g->in + g->in_n)
                break;
            uint8_t sum = 0;
            unsigned want = 256;
            for (char *q = p + 1; q < end; q++)
                sum += (uint8_t)*q;
            char digits[3] = { end[1], end[2], 0 };
            sscanf(digits, "%x", &want);
            at = end + 3 - g->in;
            if (!g->no_ack)
                send_all(g, sum == want ? "+" : "-", 1);
            if (sum == want) {
                *end = 0;
                packet(g, p + 1, end - p - 1);
            }
            continue;
        }
        at++;
    }
    if (g->client < 0)
        return;
    g->in_n -= at;
    memmove(g->in, g->in + at, g->in_n);
}

void gdb_poll(struct gdb *g)
{
    if (g->client < 0) {
        g->client = accept(g->listener, NULL, NULL);
        if (g->client < 0)
            return;
        int on = 1;
        setsockopt(g->client, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
        fcntl(g->client, F_SETFL, O_NONBLOCK);
        g->no_ack = false;
        g->stopped = true;              /* GDB expects that of a target it connects to */
        cpu_debug(g->s->cpu, true);
        g->step = false;
        for (unsigned i = S_LC_OPEN; i < SYMBOLS; i++)
            g->symbol[i] = 0;
        memset(g->loading, 0, sizeof g->loading);
        memset(g->library, 0, sizeof g->library);
        memset(g->user_break, 0, sizeof g->user_break);
        g->selected = running(g);
        return;
    }
    if (g->in_n == sizeof g->in)
        g->in_n = 0;                    /* no packet is this long */
    ssize_t n = recv(g->client, g->in + g->in_n, sizeof g->in - g->in_n, 0);
    if (n > 0) {
        g->in_n += n;
        take_packets(g);
    } else if (!n || (errno != EAGAIN && errno != EINTR)) {
        hang_up(g);
    }
}

void gdb_meanwhile(struct gdb *g, bool (*meanwhile)(void)) { g->meanwhile = meanwhile; }

void gdb_wait(struct gdb *g)
{
    while (g->client < 0 && (!g->meanwhile || g->meanwhile())) {
        poll(&(struct pollfd){ g->listener, POLLIN, 0 }, 1, g->meanwhile ? 20 : -1);
        gdb_poll(g);
    }
}

bool gdb_connected(const struct gdb *g) { return g->client >= 0; }

int gdb_fd(const struct gdb *g) { return g->client >= 0 ? g->client : g->listener; }

/* Does what the debugger asks, for as long as it has the player halted. */
static void obey(struct gdb *g)
{
    struct pollfd p = { gdb_fd(g), POLLIN, 0 };
    while (poll(&p, 1, !g->stopped ? 0 : g->meanwhile ? 20 : -1) > 0 || g->stopped) {
        gdb_poll(g);
        p.fd = gdb_fd(g);
        if (g->stopped && g->meanwhile && !g->meanwhile()) {
            g->meanwhile = NULL;
            g->ends = true;
        }
    }
}

void gdb_run(struct gdb *g, uint64_t until)
{
    struct session *s = g->s;
    while (s->m->now < until && !s->m->stop) {
        obey(g);
        if (g->ends)
            break;
        uint64_t slice = s->m->now + SLICE_NS;
        uint32_t pc = g->client >= 0 ? cpu_get(s->cpu, REG_PC) : 0;
        bool ours = server_break(g, pc);
        if (ours && at_server_break(g, pc)) {
            g->new_library = true;
            halted(g);
            continue;
        }
        if (ours || g->step)
            cpu_step(s->cpu);
        session_run(s, slice < until ? slice : until);
        if (g->client < 0)
            continue;
        enum cpu_halt halt = cpu_halted(s->cpu, NULL);
        pc = cpu_get(s->cpu, REG_PC);
        if (halt && !(halt == HALT_STEP && !g->step) &&
            !(halt == HALT_BREAK && server_break(g, pc) && !user_break(g, pc)))
            halted(g);
    }
    if (s->m->stop == STOP_FAULT && g->client >= 0) {
        halted(g);                      /* a last look */
        obey(g);
    }
    if ((s->m->stop || g->ends) && g->client >= 0) {
        say(g, s->m->stop == STOP_FAULT ? "X%02x" : "W%02x",
            s->m->stop == STOP_FAULT ? SIGSEGV_ : 0);
        answer(g);
        hang_up(g);
    }
}

struct gdb *gdb_open(struct session *s, unsigned port, uint32_t threads,
                     const char *(*monitor)(char *line))
{
    struct sockaddr_in at = { .sin_family = AF_INET, .sin_port = htons(port),
                              .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    int on = 1, f = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    setsockopt(f, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    if (f < 0 || bind(f, (struct sockaddr *)&at, sizeof at) || listen(f, 1)) {
        if (f >= 0)
            close(f);
        return NULL;
    }
    struct gdb *g = calloc(1, sizeof *g);
    g->s = s;
    g->monitor = monitor;
    g->symbol[S_THREADS] = threads;
    g->listener = f;
    g->client = -1;
    return g;
}

void gdb_close(struct gdb *g)
{
    hang_up(g);
    close(g->listener);
    free(g);
}
