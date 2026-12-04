/* Interrupts, timer, keyboard, serial port, PC speaker. */

#include "k.h"

volatile u64 ticks;
volatile u8 break_flag;
void (*fault_hook)(void);

/* ---- serial port (COM1): mirrors the console, and accepts typed input ---- */

#define COM1 0x3F8

void serial_init(void)
{
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x80);
    outb(COM1 + 0, 0x01);               /* 115200 baud */
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x03);               /* 8N1 */
    outb(COM1 + 2, 0xC7);
    outb(COM1 + 4, 0x03);
}

void serial_putc(char c)
{
    for (int i = 0; i < 100000 && !(inb(COM1 + 5) & 0x20); i++)
        ;
    outb(COM1, c);
}

/* ---- key queue ---- */

static volatile u8 keys[256];
static volatile u8 khead, ktail;

static void key_push(u8 c)
{
    if ((u8)(khead + 1) != ktail)
        keys[khead++] = c;
}

int key_poll(void)
{
    if (khead == ktail)
        return 0;
    return keys[ktail++];
}

int getkey(void)
{
    for (;;) {
        int c = key_poll();
        if (c)
            return c;
        halt();
    }
}

void key_flush(void)
{
    ktail = khead;
}

static void serial_poll(void)
{
    while (inb(COM1 + 5) & 1) {
        u8 c = inb(COM1);
        if (c == '\r')
            c = '\n';
        if (c == 0x7F)
            c = '\b';
        if (c == 3)
            break_flag = 1;
        if (c)
            key_push(c);
    }
}

/* ---- keyboard (PS/2, scancode set 1) ---- */

static char map_base[2][0x58], map_shift[2][0x58], map_altgr[2][0x58];
static int layout, shift, ctrl, altgr, caps, e0;

/* \1 marks a key with no ASCII character. */
static void row(char *m, int start, const char *s)
{
    for (; *s; s++)
        m[start++] = *s == 1 ? 0 : *s;
}

static void maps_init(void)
{
    /* US QWERTY */
    row(map_base[0], 0x02, "1234567890-=");
    row(map_shift[0], 0x02, "!@#$%^&*()_+");
    row(map_base[0], 0x10, "qwertyuiop[]");
    row(map_shift[0], 0x10, "QWERTYUIOP{}");
    row(map_base[0], 0x1E, "asdfghjkl;'`");
    row(map_shift[0], 0x1E, "ASDFGHJKL:\"~");
    row(map_base[0], 0x2B, "\\zxcvbnm,./");
    row(map_shift[0], 0x2B, "|ZXCVBNM<>?");
    map_base[0][0x56] = '\\';
    map_shift[0][0x56] = '|';

    /* French AZERTY */
    row(map_base[1], 0x02, "&\1\"'(-\1_\1\1)=");
    row(map_shift[1], 0x02, "1234567890\1+");
    row(map_altgr[1], 0x02, "\1~#{[|`\\^@]}");
    row(map_base[1], 0x10, "azertyuiop^$");
    row(map_shift[1], 0x10, "AZERTYUIOP\1\1");
    row(map_base[1], 0x1E, "qsdfghjklm\1\1");
    row(map_shift[1], 0x1E, "QSDFGHJKLM%\1");
    row(map_base[1], 0x2B, "*wxcvbn,;:!");
    row(map_shift[1], 0x2B, "\1WXCVBN?./\1");
    map_base[1][0x56] = '<';
    map_shift[1][0x56] = '>';

    for (int l = 0; l < 2; l++) {
        map_base[l][0x01] = map_shift[l][0x01] = 27;
        map_base[l][0x0E] = map_shift[l][0x0E] = '\b';
        map_base[l][0x0F] = map_shift[l][0x0F] = '\t';
        map_base[l][0x1C] = map_shift[l][0x1C] = '\n';
        map_base[l][0x39] = map_shift[l][0x39] = ' ';
    }
}

void kbd_layout(int fr)
{
    layout = fr ? 1 : 0;
}

static void scancode(u8 sc)
{
    if (sc == 0xE0) {
        e0 = 1;
        return;
    }
    int down = !(sc & 0x80);
    sc &= 0x7F;

    if (e0) {
        e0 = 0;
        if (sc == 0x38)
            altgr = down;
        else if (sc == 0x1D)
            ctrl = down;
        else if (down && sc == 0x48)
            key_push(KEY_UP);
        else if (down && sc == 0x50)
            key_push(KEY_DOWN);
        else if (down && sc == 0x4B)
            key_push(KEY_LEFT);
        else if (down && sc == 0x4D)
            key_push(KEY_RIGHT);
        else if (down && sc == 0x1C)
            key_push('\n');
        else if (down && sc == 0x35)
            key_push('/');
        return;
    }

    if (sc == 0x2A || sc == 0x36) {
        shift = down;
        return;
    }
    if (sc == 0x1D) {
        ctrl = down;
        return;
    }
    if (sc == 0x3A) {
        if (down)
            caps ^= 1;
        return;
    }
    if (!down || sc >= 0x58)
        return;

    char c = altgr ? map_altgr[layout][sc] : shift ? map_shift[layout][sc] : map_base[layout][sc];
    if (caps) {
        if (c >= 'a' && c <= 'z')
            c -= 32;
        else if (c >= 'A' && c <= 'Z')
            c += 32;
    }
    if (ctrl && (c == 'c' || c == 'C')) {
        break_flag = 1;
        c = 3;
    }
    if (c)
        key_push(c);
}

/* ---- PC speaker ---- */

void snd(i64 hz)
{
    if (hz < 20 || hz > 20000) {
        outb(0x61, inb(0x61) & ~3);
        return;
    }
    u32 div = 1193182 / hz;
    outb(0x43, 0xB6);
    outb(0x42, div & 0xFF);
    outb(0x42, div >> 8);
    outb(0x61, inb(0x61) | 3);
}

/* ---- interrupts ---- */

struct iframe {
    u64 rip, cs, rflags, rsp, ss;
};

struct gate {
    u16 off_lo, sel;
    u8 ist, type;
    u16 off_mid;
    u32 off_hi, zero;
} __attribute__((packed));

static struct gate idt[256];

static void set_gate(int v, void *handler)
{
    u64 a = (u64)handler;
    idt[v] = (struct gate){a & 0xFFFF, 0x18, 0, 0x8E, (a >> 16) & 0xFFFF, a >> 32, 0};
}

static const char *const fault_names[32] = {
    [0] = "divide by zero", [3] = "breakpoint", [4] = "overflow", [5] = "bound range",
    [6] = "invalid opcode", [7] = "device not available", [8] = "double fault",
    [10] = "invalid TSS", [11] = "segment not present", [12] = "stack fault",
    [13] = "general protection", [14] = "page fault",
};

static void fault(u64 vec, struct iframe *f, u64 err)
{
    const char *name = fault_names[vec] ? fault_names[vec] : "fault";
    kprintf("\n*** CPU exception %d (%s) at %p, error code %x\n", vec, name, f->rip, err);
    if (!fault_hook) {
        kprintf("System halted.\n");
        for (;;)
            __asm__ volatile("cli; hlt");
    }
    /* Resume in the hook instead of the code that faulted. */
    f->rip = (u64)fault_hook;
    f->rsp = (f->rsp & ~15UL) - 8;
    f->rflags |= 0x200;
}

#define EXC(n) \
    __attribute__((interrupt)) static void exc##n(struct iframe *f) { fault(n, f, 0); }
#define EXC_ERR(n) \
    __attribute__((interrupt)) static void exc##n(struct iframe *f, u64 e) { fault(n, f, e); }

EXC(0) EXC(1) EXC(2) EXC(3) EXC(4) EXC(5) EXC(6) EXC(7)
EXC_ERR(8) EXC_ERR(10) EXC_ERR(11) EXC_ERR(12) EXC_ERR(13) EXC_ERR(14)

__attribute__((interrupt)) static void irq_timer(struct iframe *f)
{
    (void)f;
    ticks++;
    serial_poll();
    outb(0x20, 0x20);
}

__attribute__((interrupt)) static void irq_kbd(struct iframe *f)
{
    (void)f;
    scancode(inb(0x60));
    outb(0x20, 0x20);
}

__attribute__((interrupt)) static void irq_spurious(struct iframe *f)
{
    (void)f;
}

void hw_init(void)
{
    maps_init();

    set_gate(0, exc0);
    set_gate(1, exc1);
    set_gate(2, exc2);
    set_gate(3, exc3);
    set_gate(4, exc4);
    set_gate(5, exc5);
    set_gate(6, exc6);
    set_gate(7, exc7);
    set_gate(8, exc8);
    set_gate(10, exc10);
    set_gate(11, exc11);
    set_gate(12, exc12);
    set_gate(13, exc13);
    set_gate(14, exc14);
    set_gate(0x20, irq_timer);
    set_gate(0x21, irq_kbd);
    set_gate(0x27, irq_spurious);

    struct {
        u16 limit;
        u64 base;
    } __attribute__((packed)) idtr = {sizeof idt - 1, (u64)idt};
    __asm__ volatile("lidt %0" : : "m"(idtr));

    /* Remap the PICs to vectors 0x20-0x2F; enable the timer and the keyboard. */
    outb(0x20, 0x11);
    outb(0xA0, 0x11);
    outb(0x21, 0x20);
    outb(0xA1, 0x28);
    outb(0x21, 0x04);
    outb(0xA1, 0x02);
    outb(0x21, 0x01);
    outb(0xA1, 0x01);
    outb(0x21, 0xFC);
    outb(0xA1, 0xFF);

    /* Timer at 1000 Hz. */
    u32 div = 1193182 / 1000;
    outb(0x43, 0x36);
    outb(0x40, div & 0xFF);
    outb(0x40, div >> 8);

    while (inb(0x64) & 1)
        inb(0x60);

    __asm__ volatile("sti");
}
