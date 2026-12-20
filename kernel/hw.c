/* Interrupts, timer, keyboard, mouse, serial port, PC speaker. */

#include "k.h"

volatile u64 ticks;
volatile u8 attention;
volatile u8 hotkey;
volatile i64 mouse_x, mouse_y;
volatile u8 mouse_buttons, mouse_pressed, mouse_double;
volatile int mouse_wheel;
static int wheel_mouse;                 /* it sends a fourth byte, for the wheel */
void (*fault_hook)(void);
char fault_text[64];

/* ---- serial port (COM1): mirrors the console, and accepts typed input ---- */

#define COM1 0x3F8

static int serial_present;

void serial_init(void)
{
    /* No port answers with what was written to its scratch register. */
    outb(COM1 + 7, 0xA5);
    if (inb(COM1 + 7) != 0xA5)
        return;
    serial_present = 1;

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
    if (!serial_present)
        return;
    for (int i = 0; i < 100000 && !(inb(COM1 + 5) & 0x20); i++)
        ;
    outb(COM1, c);
}

static void serial_poll(void)
{
    while (serial_present && (inb(COM1 + 5) & 1)) {
        u8 c = inb(COM1);
        if (c == '\r')
            c = '\n';
        if (c == 0x7F)
            c = '\b';
        if (c == 3)
            key_break();
        if (c)
            key_post(c);
    }
}

/* ---- second serial port (COM2): files from another machine ----
 * What arrives waits in a ring until a program reads it with Com2In; none of
 * it goes to the keyboard. Bouderbala listens there for files sent from
 * Windows (tools/windows/z-send.ps1) or Linux (tools/zput.py). */

#define COM2 0x2F8
#define RING 32768

static u8 *ring;
static volatile u32 ring_head, ring_tail;
static int com2_present;

static void com2_init(void)
{
    outb(COM2 + 7, 0xA5);
    if (inb(COM2 + 7) != 0xA5)
        return;
    ring = kmalloc(RING);
    if (!ring)
        return;
    com2_present = 1;
    outb(COM2 + 1, 0x00);
    outb(COM2 + 3, 0x80);
    outb(COM2 + 0, 0x01);               /* 115200 baud */
    outb(COM2 + 1, 0x00);
    outb(COM2 + 3, 0x03);               /* 8N1 */
    outb(COM2 + 2, 0xC7);               /* FIFO on and emptied, interrupt at 14 bytes */
    outb(COM2 + 4, 0x0B);               /* DTR, RTS, and OUT2, which lets the interrupt out */
    outb(COM2 + 1, 0x01);               /* interrupt when data arrives */
}

/* From the interrupt of the port, and from the timer in case one was missed. */
static void com2_poll(void)
{
    while (com2_present && (inb(COM2 + 5) & 1)) {
        u8 c = inb(COM2);
        u32 next = (ring_head + 1) % RING;
        if (next != ring_tail) {        /* full: the sender's checksum will tell */
            ring[ring_head] = c;
            ring_head = next;
        }
    }
}

i64 com2_get(void)
{
    if (!com2_present || ring_tail == ring_head)
        return -1;
    u8 c = ring[ring_tail];
    ring_tail = (ring_tail + 1) % RING;
    return c;
}

i64 com2_put(const u8 *p, i64 n)
{
    if (!com2_present)
        return -1;
    for (i64 i = 0; i < n; i++) {
        for (int k = 0; k < 100000 && !(inb(COM2 + 5) & 0x20); k++)
            ;
        outb(COM2, p[i]);
    }
    return n;
}

i64 com2_read(u8 *p, i64 max)
{
    i64 n = 0;
    while (n < max && com2_present && ring_tail != ring_head) {
        p[n++] = ring[ring_tail];
        ring_tail = (ring_tail + 1) % RING;
    }
    return n;
}

i64 com2_ok(void) { return com2_present; }

/* ---- keyboard (PS/2, scancode set 1) ---- */

static char map_base[2][0x58], map_shift[2][0x58], map_altgr[2][0x58];
static int layout = 1, shift, ctrl, altgr, caps, e0;   /* AZERTY unless KbdUs */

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

volatile u8 key_down[128];

static void scancode(u8 sc)
{
    if (sc == 0xE0) {
        e0 = 1;
        return;
    }
    int down = !(sc & 0x80);
    sc &= 0x7F;
    key_down[sc] = down;

    if (e0) {
        e0 = 0;
        if (sc == 0x38)
            altgr = down;
        else if (sc == 0x1D)
            ctrl = down;
        else if (down && sc == 0x48)
            key_post(KEY_UP);
        else if (down && sc == 0x50)
            key_post(KEY_DOWN);
        else if (down && sc == 0x4B)
            key_post(KEY_LEFT);
        else if (down && sc == 0x4D)
            key_post(KEY_RIGHT);
        else if (down && sc == 0x47)
            key_post(KEY_HOME);
        else if (down && sc == 0x4F)
            key_post(KEY_END);
        else if (down && (sc == 0x49 || sc == 0x51) && shift && focus && !OWN_VIEW(focus) && !wm_veiled)
            con_scroll(focus, (sc == 0x49 ? 1 : -1) * (focus->rows - 1));      /* Shift+PgUp, PgDn */
        else if (down && sc == 0x49)
            key_post(KEY_PGUP);
        else if (down && sc == 0x51)
            key_post(KEY_PGDN);
        else if (down && sc == 0x53)
            key_post(KEY_DEL);
        else if (down && sc == 0x1C)
            key_post('\n');
        else if (down && sc == 0x35)
            key_post('/');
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
    if (sc >= 0x3B && sc <= 0x3E) {     /* F1-F4 belong to the window manager */
        input_mark();
        if (!wm_veiled)
            hotkey = sc;
        return;
    }
    if (sc >= 0x3F && sc <= 0x44) {     /* F5-F10 go to the program */
        key_post(KEY_F5 + sc - 0x3F);
        return;
    }

    char c = altgr ? map_altgr[layout][sc] : shift ? map_shift[layout][sc] : map_base[layout][sc];
    if (caps) {
        if (c >= 'a' && c <= 'z')
            c -= 32;
        else if (c >= 'A' && c <= 'Z')
            c += 32;
    }
    if (ctrl && (c == 'c' || c == 'C')) {
        key_break();
        c = 3;
    } else if (ctrl && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) {
        c &= 0x1F;                      /* Ctrl+S is 19, as on any terminal */
    }
    if (c)
        key_post(c);
}

/* ---- mouse (PS/2): packets of buttons and movement, three bytes, or four
 * with the wheel ---- */

static void ps2_wait_write(void)
{
    for (int i = 0; i < 100000 && (inb(0x64) & 2); i++)
        ;
}

static u8 ps2_read(void)
{
    for (int i = 0; i < 100000 && !(inb(0x64) & 1); i++)
        ;
    return inb(0x60);
}

static void mouse_command(u8 c)
{
    ps2_wait_write();
    outb(0x64, 0xD4);                   /* next byte goes to the mouse */
    ps2_wait_write();
    outb(0x60, c);
    ps2_read();                         /* acknowledge */
}

static void mouse_init(void)
{
    ps2_wait_write();
    outb(0x64, 0xA8);                   /* enable the mouse port */
    ps2_wait_write();
    outb(0x64, 0x20);                   /* read the controller configuration */
    u8 config = (ps2_read() | 0x02) & ~0x20;    /* interrupt on, clock on */
    ps2_wait_write();
    outb(0x64, 0x60);
    ps2_wait_write();
    outb(0x60, config);
    mouse_command(0xF6);                /* defaults */
    /* The knock that wakes the wheel: these three sample rates in a row, then
     * a mouse that has one says it is of type 3 (or 4, with more buttons). */
    static const u8 knock[] = {200, 100, 80};
    for (int i = 0; i < 3; i++) {
        mouse_command(0xF3);
        mouse_command(knock[i]);
    }
    mouse_command(0xF2);                /* which type are you? */
    u8 type = ps2_read();
    wheel_mouse = type == 3 || type == 4;
    mouse_command(0xF3);                /* back to the usual rate */
    mouse_command(100);
    mouse_command(0xF4);                /* start reporting */
}

static void mouse_byte(u8 b)
{
    static u8 packet[4];
    static int n;
    static u64 last;

    if (ticks - last > 50)              /* a packet arrives in one go: start afresh */
        n = 0;
    last = ticks;
    if (n == 0 && !(b & 0x08))          /* not the start of a packet */
        return;
    packet[n++] = b;
    if (n < 3 + wheel_mouse)
        return;
    n = 0;
    if (wheel_mouse) {
        int z = packet[3] & 0x0F;       /* four bits, signed */
        if (z) {
            mouse_wheel += z & 8 ? z - 16 : z;
            input_mark();
            wm_dirty = 1;
        }
    }
    if (packet[0] & 0xC0)               /* the movement overflowed */
        return;

    i64 x = mouse_x + packet[1] - (packet[0] & 0x10 ? 256 : 0);
    i64 y = mouse_y - (packet[2] - (packet[0] & 0x20 ? 256 : 0));
    u8 buttons = packet[0] & 7;

    mouse_x = x < 0 ? 0 : x >= screen_w ? screen_w - 1 : x;
    mouse_y = y < 0 ? 0 : y >= screen_h ? screen_h - 1 : y;
    if (packet[1] || packet[2] || buttons != mouse_buttons)
        input_mark();
    if (buttons & ~mouse_buttons & 1) {     /* a double click is told here, where no press is lost */
        static u64 press_at;
        static i64 press_x, press_y;
        if (ticks - press_at < 450 && mouse_x - press_x < 6 && press_x - mouse_x < 6 &&
            mouse_y - press_y < 6 && press_y - mouse_y < 6) {
            mouse_double = 1;
            press_at = 0;
        } else {
            press_at = ticks;
        }
        press_x = mouse_x;
        press_y = mouse_y;
    }
    mouse_pressed |= buttons & ~mouse_buttons;
    mouse_buttons = buttons;
    wm_dirty = 1;
}

/* ---- the battery clock (CMOS) ---- */

static u8 cmos(u8 r)
{
    outb(0x70, r);
    return inb(0x71);
}

static int bcd(u8 v) { return (v & 15) + (v >> 4) * 10; }

i64 rtc_seconds(void)
{
    for (int i = 0; i < 100000 && (cmos(0x0A) & 0x80); i++)     /* not while it ticks */
        ;
    u8 s = cmos(0), m = cmos(2), h = cmos(4), mode = cmos(0x0B);
    int pm = h & 0x80;
    h &= 0x7F;
    if (!(mode & 4)) {
        s = bcd(s);
        m = bcd(m);
        h = bcd(h);
    }
    if (!(mode & 2))                    /* a 12-hour clock */
        h = h % 12 + (pm ? 12 : 0);
    return (i64)h * 3600 + m * 60 + s;
}

/* ---- power ---- */

/* Turning the machine off is asked of ACPI: the firmware's tables say which
 * port to write to (in the FADT) and which value means "off" (the \_S5 package
 * in the DSDT, which is bytecode: we only look for that one name). */

static const u8 *rsdp_in(u64 from, u64 to)
{
    for (u64 a = from; a < to; a += 16) {
        const u8 *p = (const u8 *)a;
        u8 sum = 0;
        if (memcmp(p, "RSD PTR ", 8))
            continue;
        for (int i = 0; i < 20; i++)
            sum += p[i];
        if (!sum)
            return p;
    }
    return NULL;
}

static const u8 *acpi_table(const char *name)
{
    u64 ebda = (u64) * (const u16 *)0x40E << 4;
    const u8 *rsdp = ebda ? rsdp_in(ebda, ebda + 1024) : NULL;
    if (!rsdp)
        rsdp = rsdp_in(0xE0000, 0x100000);
    if (!rsdp)
        return NULL;

    const u8 *rsdt = (const u8 *)(u64) * (const u32 *)(rsdp + 16);
    if (!rsdt || memcmp(rsdt, "RSDT", 4))
        return NULL;
    u32 n = (*(const u32 *)(rsdt + 4) - 36) / 4;
    for (u32 i = 0; i < n; i++) {
        const u8 *t = (const u8 *)(u64) * (const u32 *)(rsdt + 36 + 4 * i);
        if (t && !memcmp(t, name, 4))
            return t;
    }
    return NULL;
}

/* An integer as the bytecode spells it. Returns its size, 0 if it is not one. */
static int aml_int(const u8 *p, u16 *v)
{
    if (*p == 0x00 || *p == 0x01) {     /* Zero, One */
        *v = *p;
        return 1;
    }
    if (*p == 0x0A) {                   /* a byte follows */
        *v = p[1];
        return 2;
    }
    return 0;
}

static int acpi_off(void)
{
    const u8 *fadt = acpi_table("FACP");
    if (!fadt)
        return 0;
    const u8 *dsdt = (const u8 *)(u64) * (const u32 *)(fadt + 40);
    u32 smi = *(const u32 *)(fadt + 48), pm1a = *(const u32 *)(fadt + 64), pm1b = *(const u32 *)(fadt + 68);
    if (!dsdt || memcmp(dsdt, "DSDT", 4) || !pm1a)
        return 0;

    u32 len = *(const u32 *)(dsdt + 4);
    for (u32 i = 36; i + 16 < len; i++) {
        const u8 *p = dsdt + i;
        u16 a = 0, b = 0;
        int k;
        if (memcmp(p, "_S5_", 4) || p[4] != 0x12)       /* a package */
            continue;
        if (p[-1] != 0x08 && !(p[-1] == '\\' && p[-2] == 0x08))
            continue;
        p += 5;
        p += (*p >> 6) + 1;                             /* its length */
        p++;                                            /* how many values */
        if (!(k = aml_int(p, &a)))
            continue;
        if (!aml_int(p + k, &b))
            b = a;

        if (!(inw(pm1a) & 1) && smi && fadt[52]) {      /* ACPI is not switched on yet */
            outb(smi, fadt[52]);
            for (u64 end = ticks + 3000; ticks < end && !(inw(pm1a) & 1);)
                halt();
        }
        kprintf("Power off: port 0x%x, type %d.\n", (u64)pm1a, (i64)a);
        outw(pm1a, a << 10 | 1 << 13);
        if (pm1b)
            outw(pm1b, b << 10 | 1 << 13);
        for (u64 end = ticks + 1000; ticks < end;)
            halt();
        return 1;
    }
    return 0;
}

void power_off(void)
{
    acpi_off();
    outw(0x604, 0x2000);                /* what emulators without those tables listen to */
    outw(0xB004, 0x2000);
    outw(0x4004, 0x3400);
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
    ksnprintf(fault_text, sizeof fault_text, "CPU exception %d (%s)", vec, name);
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
    if (++ticks % 10 == 0)
        attention = 1;                  /* time for the running task to give way */
    serial_poll();
    com2_poll();
    outb(0x20, 0x20);
}

__attribute__((interrupt)) static void irq_com2(struct iframe *f)
{
    (void)f;
    com2_poll();
    outb(0x20, 0x20);
}

__attribute__((interrupt)) static void irq_kbd(struct iframe *f)
{
    (void)f;
    scancode(inb(0x60));
    outb(0x20, 0x20);
}

__attribute__((interrupt)) static void irq_mouse(struct iframe *f)
{
    (void)f;
    mouse_byte(inb(0x60));
    outb(0xA0, 0x20);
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
    set_gate(0x23, irq_com2);
    set_gate(0x27, irq_spurious);
    set_gate(0x2C, irq_mouse);

    struct {
        u16 limit;
        u64 base;
    } __attribute__((packed)) idtr = {sizeof idt - 1, (u64)idt};
    __asm__ volatile("lidt %0" : : "m"(idtr));

    /* Remap the PICs to vectors 0x20-0x2F; enable the timer, the keyboard,
     * COM2 (IRQ 3) and the mouse (IRQ 12, behind the second PIC on IRQ 2). */
    outb(0x20, 0x11);
    outb(0xA0, 0x11);
    outb(0x21, 0x20);
    outb(0xA1, 0x28);
    outb(0x21, 0x04);
    outb(0xA1, 0x02);
    outb(0x21, 0x01);
    outb(0xA1, 0x01);
    outb(0x21, 0xF0);
    outb(0xA1, 0xEF);

    /* Timer at 1000 Hz. */
    u32 div = 1193182 / 1000;
    outb(0x43, 0x36);
    outb(0x40, div & 0xFF);
    outb(0x40, div >> 8);

    com2_init();
    mouse_init();
    while (inb(0x64) & 1)
        inb(0x60);

    __asm__ volatile("sti");
}
