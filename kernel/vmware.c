/* VMware: its display adapter, SVGA II, which can change mode at any time
 * (the BIOS only sets one at boot), and the channel the VMware Tools use to
 * talk with the host, over which the host says how large its window is, so
 * that the screen fits the window. On other machines neither is found and
 * nothing here does anything. */

#include "k.h"

static inline void outl(u16 port, u32 v) { __asm__ volatile("outl %0, %1" : : "a"(v), "Nd"(port)); }
static inline u32 inl(u16 port) { u32 v; __asm__ volatile("inl %1, %0" : "=a"(v) : "Nd"(port)); return v; }

static u32 pci_read(int bus, int dev, int off)
{
    outl(0xCF8, 0x80000000u | bus << 16 | dev << 11 | (off & 0xFC));
    return inl(0xCFC);
}

static void pci_write(int bus, int dev, int off, u32 v)
{
    outl(0xCF8, 0x80000000u | bus << 16 | dev << 11 | (off & 0xFC));
    outl(0xCFC, v);
}

/* ---- the display adapter ---- */

enum {
    R_ID = 0, R_ENABLE = 1, R_WIDTH = 2, R_HEIGHT = 3, R_MAX_WIDTH = 4, R_MAX_HEIGHT = 5,
    R_BPP = 7, R_PITCH = 12, R_FB_START = 13, R_FB_OFFSET = 14, R_VRAM_SIZE = 15,
    R_MEM_START = 18, R_MEM_SIZE = 19, R_CONFIG_DONE = 20, R_SYNC = 21, R_BUSY = 22,
};
#define SVGA_ID_2 0x90000002u
#define F_MIN 0                         /* the first registers of the command queue */
#define F_MAX 1
#define F_NEXT 2
#define F_STOP 3
#define QUEUE_START 4096                /* where the commands start, past every register */
#define CMD_UPDATE 1

static u16 io;                          /* 0: no such adapter */
static u64 fb_start, vram;
static volatile u32 *queue;
static int on;                          /* it has taken over from the mode the BIOS set */
static int max_w, max_h;

static u32 reg(int r) { outl(io, r); return inl(io + 1); }
static void set(int r, u32 v) { outl(io, r); outl(io + 1, v); }

/* Wait until the host has done every command in the queue. */
static void sync(void)
{
    set(R_SYNC, 1);
    for (int i = 0; i < 100000000 && reg(R_BUSY); i++)
        ;
}

static void command(const u32 *w, int n)
{
    u32 next = queue[F_NEXT], stop = queue[F_STOP];
    u32 room = next >= stop ? queue[F_MAX] - next + stop - queue[F_MIN] : stop - next;
    if (room <= (u32)n * 4 + 4) {
        sync();
        next = queue[F_NEXT];
    }
    for (int i = 0; i < n; i++) {
        queue[next / 4] = w[i];
        next += 4;
        if (next >= queue[F_MAX])
            next = queue[F_MIN];
    }
    queue[F_NEXT] = next;               /* the whole command at once: the host may be reading */
}

int svga_init(void)
{
    for (int bus = 0; bus < 256 && !io; bus++)
        for (int dev = 0; dev < 32; dev++) {
            if (pci_read(bus, dev, 0) != (0x0405u << 16 | 0x15AD))
                continue;
            u32 bar0 = pci_read(bus, dev, 0x10);
            if (!(bar0 & 1))
                continue;
            pci_write(bus, dev, 0x04, pci_read(bus, dev, 0x04) | 3);    /* ports and memory */
            io = bar0 & 0xFFFC;
            break;
        }
    if (!io)
        return 0;
    set(R_ID, SVGA_ID_2);
    if (reg(R_ID) != SVGA_ID_2) {
        io = 0;
        return 0;
    }
    fb_start = reg(R_FB_START);
    vram = reg(R_VRAM_SIZE);
    queue = (volatile u32 *)(u64)reg(R_MEM_START);
    u32 size = reg(R_MEM_SIZE);
    max_w = reg(R_MAX_WIDTH);
    max_h = reg(R_MAX_HEIGHT);
    if (!fb_start || !queue || size < 2 * QUEUE_START || fb_start + vram > 0x100000000UL ||
        (u64)queue + size > 0x100000000UL) {
        io = 0;                         /* not where the page tables reach */
        return 0;
    }
    return 1;
}

/* Take the display at w x h, 32 bits a pixel. Returns 0 if it cannot. */
int svga_mode(int w, int h, u8 **fb, u64 *pitch)
{
    if (!io || w < 1 || h < 1 || w > max_w || h > max_h || (u64)w * h * 4 > vram)
        return 0;
    if (!on) {
        u32 size = reg(R_MEM_SIZE);
        if (size > 0x10000)
            size = 0x10000;
        queue[F_MIN] = QUEUE_START;
        queue[F_MAX] = size;
        queue[F_NEXT] = QUEUE_START;
        queue[F_STOP] = QUEUE_START;
    }
    set(R_WIDTH, w);
    set(R_HEIGHT, h);
    set(R_BPP, 32);
    set(R_ENABLE, 1);
    if (!on)
        set(R_CONFIG_DONE, 1);
    on = 1;
    *pitch = reg(R_PITCH);
    *fb = (u8 *)(fb_start + reg(R_FB_OFFSET));
    return 1;
}

/* Tell the host that these display pixels have changed. */
void svga_update(int x, int y, int w, int h)
{
    if (!on)
        return;
    u32 cmd[5] = {CMD_UPDATE, x, y, w, h};
    command(cmd, 5);
    set(R_SYNC, 1);                     /* start on it now, without waiting */
}

/* ---- the channel of the VMware Tools ---- */

#define MAGIC 0x564D5868u
#define PORT 0x5658
#define CMD_GETVERSION 10
#define CMD_MESSAGE 30
enum { M_OPEN, M_SENDSIZE, M_SENDPAYLOAD, M_RECVSIZE, M_RECVPAYLOAD, M_RECVSTATUS, M_CLOSE };
#define ST_SUCCESS 0x0001
#define ST_DORECV 0x0002
#define PROTO_TCLO 0x4F4C4354u          /* "TCLO": the host asks, the guest answers */
#define PROTO_RPCI 0x49435052u          /* "RPCI": the guest asks */
#define FLAG_COOKIE 0x80000000u

typedef struct {
    u32 ax, bx, cx, dx, si, di;
} Regs;

typedef struct {
    int open;
    u32 id, hi, lo;
} Chan;

static void backdoor(Regs *r)
{
    __asm__ volatile("inl %%dx, %%eax"
                     : "+a"(r->ax), "+b"(r->bx), "+c"(r->cx), "+d"(r->dx), "+S"(r->si), "+D"(r->di)
                     :
                     : "memory");
}

static Regs call(Chan *c, int type, u32 bx)
{
    Regs r = {MAGIC, bx, CMD_MESSAGE | (u32)type << 16, c->id << 16 | PORT, c->hi, c->lo};
    backdoor(&r);
    return r;
}

static int chan_open(Chan *c, u32 proto)
{
    for (int cookie = 1; cookie >= 0; cookie--) {
        Regs r = {MAGIC, proto | (cookie ? FLAG_COOKIE : 0), CMD_MESSAGE | M_OPEN << 16, PORT, 0, 0};
        backdoor(&r);
        if (r.cx >> 16 & ST_SUCCESS) {
            c->id = r.dx >> 16;
            c->hi = cookie ? r.si : 0;
            c->lo = cookie ? r.di : 0;
            c->open = 1;
            return 1;
        }
    }
    return 0;
}

static void chan_close(Chan *c)
{
    if (c->open)
        call(c, M_CLOSE, 0);
    c->open = 0;
}

static int chan_send(Chan *c, const char *s, int n)
{
    if (!(call(c, M_SENDSIZE, n).cx >> 16 & ST_SUCCESS))
        return 0;
    for (int i = 0; i < n; i += 4) {
        u32 w = 0;
        for (int k = 0; k < 4 && i + k < n; k++)
            w |= (u32)(u8)s[i + k] << 8 * k;
        if (!(call(c, M_SENDPAYLOAD, w).cx >> 16 & ST_SUCCESS))
            return 0;
    }
    return 1;
}

/* Returns the length received (0: nothing waits), or -1 if the channel broke. */
static int chan_recv(Chan *c, char *buf, int max)
{
    Regs r = call(c, M_RECVSIZE, 0);
    if (!(r.cx >> 16 & ST_SUCCESS))
        return -1;
    if (!(r.cx >> 16 & ST_DORECV))
        return 0;
    if (r.dx >> 16 != M_SENDSIZE)
        return -1;
    int n = r.bx;
    if (n < 0 || n > max)
        return -1;
    for (int i = 0; i < n; i += 4) {
        r = call(c, M_RECVPAYLOAD, ST_SUCCESS);
        if (!(r.cx >> 16 & ST_SUCCESS) || r.dx >> 16 != M_SENDPAYLOAD)
            return -1;
        for (int k = 0; k < 4 && i + k < n; k++)
            buf[i + k] = r.bx >> 8 * k;
    }
    if (!(call(c, M_RECVSTATUS, ST_SUCCESS).cx >> 16 & ST_SUCCESS))
        return -1;
    return n;
}

static int is_vmware = -1;
static Chan tclo, rpci;
static char answer[48];                 /* what the host gets on the next poll */
static u64 next_poll;
static int fails;

/* A request to the host; its answer is not needed. */
static void ask(const char *s)
{
    char buf[64];
    if (!rpci.open && !chan_open(&rpci, PROTO_RPCI))
        return;
    if (!chan_send(&rpci, s, strlen(s)) || chan_recv(&rpci, buf, sizeof buf) < 0)
        chan_close(&rpci);
}

/* What Z can do, as the VMware Tools say it. */
static void capabilities(void)
{
    ask("tools.set.version 2147483647");                /* tools that the guest manages */
    ask("tools.capability.resolution_set 1");
    ask("tools.capability.resolution_server toolbox 1");
}

static int starts(const char *s, const char *word)
{
    u64 n = strlen(word);
    return !memcmp(s, word, n) && (s[n] == 0 || s[n] == ' ');
}

static const char *number(const char *s, i64 *v)
{
    *v = 0;
    while (*s == ' ')
        s++;
    if (*s < '0' || *s > '9')
        return NULL;
    while (*s >= '0' && *s <= '9' && *v < 100000)
        *v = *v * 10 + *s++ - '0';
    return s;
}

static void reply(const char *s)
{
    u64 n = strlen(s);
    memcpy(answer, s, n + 1 < sizeof answer ? n + 1 : sizeof answer);
    answer[sizeof answer - 1] = 0;
}

static void obey(const char *cmd, i64 *w, i64 *h)
{
    const char *p;
    reply("OK ");
    if (starts(cmd, "reset")) {
        reply("OK ATR toolbox");
        capabilities();
    } else if (starts(cmd, "Capabilities_Register")) {
        capabilities();
    } else if (starts(cmd, "Resolution_Set")) {
        if ((p = number(cmd + 14, w)) && number(p, h))
            return;
        *w = *h = 0;
        reply("ERROR Invalid arguments");
    } else if (!starts(cmd, "ping") && !starts(cmd, "Set_Option")) {
        reply("ERROR Unknown Command");
    }
}

/* Called by the window manager every frame. Sets *w and *h to the size the
 * host asks for, if it asked; returns 1 then. */
int vmware_poll(i64 *w, i64 *h)
{
    char cmd[256];
    *w = *h = 0;

    if (is_vmware < 0) {
        Regs r = {MAGIC, ~MAGIC, CMD_GETVERSION, PORT, 0, 0};
        backdoor(&r);
        is_vmware = r.bx == MAGIC;
    }
    if (!is_vmware || ticks < next_poll)
        return 0;
    next_poll = ticks + 100;

    if (!tclo.open) {
        if (fails > 20 || !chan_open(&tclo, PROTO_TCLO)) {
            fails++;
            next_poll = ticks + 2000;
            return 0;
        }
        answer[0] = 0;
    }
    /* The answer to the last command goes with the next poll. */
    for (int round = 0; round < 8; round++) {
        int n;
        if (!chan_send(&tclo, answer, strlen(answer)) || (n = chan_recv(&tclo, cmd, sizeof cmd - 1)) < 0) {
            chan_close(&tclo);
            fails++;
            return 0;
        }
        answer[0] = 0;
        fails = 0;
        if (n == 0)
            break;
        cmd[n] = 0;
        obey(cmd, w, h);
    }
    return *w > 0 && *h > 0;
}
