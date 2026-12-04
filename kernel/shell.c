/* The shell: every line typed is handed to the compiler and run. */

#include "k.h"
#include "zc.h"

#define ARENA (1 << 20)
#define STACK_LIMIT ((void *)0x110000)  /* the stack runs from 0x200000 down */
#define HISTORY 16
#define LINE_MAX 256

extern const char boot_zc[];

static void *prompt_jb[5];
static char input[4096];
static char history[HISTORY][LINE_MAX];
static int nhistory;

__attribute__((noreturn)) static void back_to_prompt(const char *why)
{
    snd(0);
    key_flush();
    con_cursor(0);
    con_color(12, 0);
    kprintf("\n%s\n", why);
    con_color(7, 0);
    __builtin_longjmp(prompt_jb, 1);
}

static void on_break(void) { back_to_prompt("Break."); }
static void on_overflow(void) { back_to_prompt("Stack overflow."); }
static void on_fault(void) { back_to_prompt("Back to the prompt."); }

/* ---- functions callable from ZC ---- */

static i64 b_putchar(i64 c) { con_putc(c); return c; }
static i64 b_cls(void) { gfx_clear(); return 0; }
static i64 b_ticks(void) { return ticks; }
static i64 b_malloc(i64 n) { return (i64)kmalloc(n); }
static i64 b_free(void *p) { kfree(p); return 0; }
static i64 b_memfree(void) { return heap_free(); }
static i64 b_strlen(const char *s) { return strlen(s); }
static i64 b_strcmp(const char *a, const char *b) { return strcmp(a, b); }
static i64 b_inb(i64 port) { return inb(port); }
static i64 b_outb(i64 port, i64 v) { outb(port, v); return 0; }
static i64 b_kbdfr(void) { kbd_layout(1); return 0; }
static i64 b_kbdus(void) { kbd_layout(0); return 0; }

static i64 b_getchar(void)
{
    for (;;) {
        if (break_flag)
            on_break();
        int c = key_poll();
        if (c)
            return c;
        halt();
    }
}

static i64 b_keyhit(void)
{
    if (break_flag)
        on_break();
    return key_poll();
}

static i64 b_sleep(i64 ms)
{
    u64 end = ticks + (ms > 0 ? ms : 0);
    while (ticks < end) {
        if (break_flag)
            on_break();
        halt();
    }
    return 0;
}

static u64 seed = 0x9E3779B97F4A7C15UL;

static i64 b_rand(void)
{
    seed ^= seed << 13;
    seed ^= seed >> 7;
    seed ^= seed << 17;
    return seed >> 1;
}

static i64 b_seed(i64 s)
{
    seed = s ? s : 1;
    return 0;
}

static i64 b_reboot(void)
{
    outb(0x64, 0xFE);
    for (;;)
        halt();
    return 0;
}

static i64 b_help(void)
{
    kprintf("Everything you type is compiled to machine code and run.\n\n"
            "  \"Hello %%d\\n\", 6 * 7;                 print (a string statement calls Print)\n"
            "  I64 x = 5;  U8 *s = \"hi\";  I64 a[10];  variables: I64, U8, pointers, arrays\n"
            "  I64 Sq(I64 n) { return n * n; }        define a function\n"
            "  Mandel;                                call one (no arguments: no parentheses)\n"
            "  if else while for break continue return, and the usual C operators\n"
            "  Up/Down recall lines. Ctrl+C stops a running program.\n\n"
            "Functions:\n");
    const char *name;
    for (int i = 0; (name = zc_function(i)); i++) {
        kprintf("  %s", name);
        for (u64 n = strlen(name); n < 14; n++)
            con_putc(' ');
        if (i % 5 == 4)
            con_putc('\n');
    }
    con_putc('\n');
    return 0;
}

static const struct {
    const char *name;
    void *fn;
    int nargs;
} builtins[] = {
    {"Print", kprintf, -1},     {"PutChar", b_putchar, 1},  {"GetChar", b_getchar, 0},
    {"KeyHit", b_keyhit, 0},    {"Cls", b_cls, 0},          {"Color", con_color, 2},
    {"GotoXY", con_goto, 2},    {"Plot", gfx_plot, 3},      {"Line", gfx_line, 5},
    {"Rect", gfx_rect, 5},      {"Circle", gfx_circle, 4},  {"Sleep", b_sleep, 1},
    {"Ticks", b_ticks, 0},      {"Rand", b_rand, 0},        {"Seed", b_seed, 1},
    {"MAlloc", b_malloc, 1},    {"Free", b_free, 1},        {"MemFree", b_memfree, 0},
    {"StrLen", b_strlen, 1},    {"StrCmp", b_strcmp, 2},    {"MemSet", memset, 3},
    {"MemCpy", memcpy, 3},      {"InB", b_inb, 1},          {"OutB", b_outb, 2},
    {"Snd", snd, 1},            {"KbdFr", b_kbdfr, 0},      {"KbdUs", b_kbdus, 0},
    {"Help", b_help, 0},        {"Reboot", b_reboot, 0},
};

/* ---- line input ---- */

static void remember(const char *line)
{
    if (!*line || strlen(line) >= LINE_MAX)
        return;
    if (nhistory && !strcmp(history[(nhistory - 1) % HISTORY], line))
        return;
    memcpy(history[nhistory++ % HISTORY], line, strlen(line) + 1);
}

/* Reads one line into dst. Returns its length, or -1 on Ctrl+C. */
static int readline(char *dst, int max)
{
    int n = 0, at = nhistory;

    for (;;) {
        con_cursor(1);
        int c = getkey();
        con_cursor(0);

        if (c == '\n') {
            con_putc('\n');
            dst[n] = 0;
            remember(dst);
            return n;
        }
        if (c == 3) {
            kprintf("^C\n");
            return -1;
        }
        if (c == '\b') {
            if (n) {
                n--;
                con_putc('\b');
            }
        } else if (c == KEY_UP || c == KEY_DOWN) {
            int to = at + (c == KEY_UP ? -1 : 1);
            if (to < 0 || to < nhistory - HISTORY || to > nhistory)
                continue;
            at = to;
            while (n) {
                n--;
                con_putc('\b');
            }
            if (at < nhistory) {
                const char *h = history[at % HISTORY];
                for (; h[n] && n < max - 1; n++) {
                    dst[n] = h[n];
                    con_putc(h[n]);
                }
            }
        } else if (c >= 32 && c < 127 && n < max - 1) {
            dst[n++] = c;
            con_putc(c);
        }
    }
}

/* Is the text a whole number of statements? Brackets must be closed and the
 * last thing written must be ';' or '}'. */
static int complete(const char *s)
{
    int depth = 0;
    char last = ';';

    while (*s) {
        if (s[0] == '/' && s[1] == '/') {
            while (*s && *s != '\n')
                s++;
        } else if (s[0] == '/' && s[1] == '*') {
            s += 2;
            while (*s && !(s[0] == '*' && s[1] == '/'))
                s++;
            if (*s)
                s += 2;
        } else if (*s == '"' || *s == '\'') {
            char q = *s++;
            while (*s && *s != q && *s != '\n') {
                if (*s == '\\' && s[1])
                    s++;
                s++;
            }
            if (*s)
                s++;
            last = q;
        } else {
            if (*s == '{' || *s == '(' || *s == '[')
                depth++;
            if (*s == '}' || *s == ')' || *s == ']')
                depth--;
            if (*s != ' ' && *s != '\t' && *s != '\n')
                last = *s;
            s++;
        }
    }
    return depth <= 0 && (last == ';' || last == '}');
}

static void run(const char *src)
{
    if (zc_eval(src)) {
        con_color(12, 0);
        kprintf("%s\n", zc_error());
        con_color(7, 0);
    }
}

void shell(void)
{
    static int booted;

    zc_init(kmalloc(ARENA), ARENA, kmalloc(ARENA), ARENA);
    for (u64 i = 0; i < sizeof builtins / sizeof *builtins; i++)
        zc_def(builtins[i].name, builtins[i].fn, builtins[i].nargs);
    zc_guard(&break_flag, on_break, STACK_LIMIT, on_overflow);
    fault_hook = on_fault;

    /* Interrupted programs and CPU exceptions come back here. */
    if (__builtin_setjmp(prompt_jb))
        booted = 1;

    if (!booted) {
        booted = 1;
        run(boot_zc);
    }

    for (;;) {
        int len = 0;

        break_flag = 0;
        for (;;) {
            con_color(10, 0);
            kprintf(len ? "..> " : "Z> ");
            con_color(7, 0);

            int room = (int)sizeof input - len - 2;
            int n = room > 1 ? readline(input + len, room > LINE_MAX ? LINE_MAX : room) : -1;
            if (n < 0) {
                len = 0;
                break;
            }
            len += n;
            input[len++] = '\n';
            input[len] = 0;
            if (complete(input))
                break;
        }
        if (len)
            run(input);
    }
}
