/* Terminals: every line typed is handed to the compiler and run. Each
 * terminal is a task with a window; they all share what has been compiled. */

#include "k.h"
#include "zc.h"
#include "pdf.h"

#define ARENA (2 << 20)
#define HISTORY 16
#define LINE_MAX 256
#define SESSION 65536

extern const char boot_zc[];

typedef struct {
    const char *first;              /* what to run before the first prompt */
    int nhistory;
    char history[HISTORY][LINE_MAX];
    char input[32768];                /* one statement, however many lines */
    int nkept, kept_before, kept_full, kept_asked;  /* what was typed here and compiled: see Keep */
    char kept[SESSION];
} Term;

/* Give up on what is running. In a draw function, the window manager drops
 * it; in a terminal, back to its prompt. */
static char last_words[MAX_TASKS][64];     /* why each background task ended */

__attribute__((noreturn)) static void stop(const char *why)
{
    if (wm_drawing)
        wm_draw_abort(why);
    if (cur->daemon)
        ksnprintf(last_words[cur->slot], sizeof last_words[0], "%s", why);
    if (cur->gridded) {                 /* a full-screen program: do not leave it behind */
        wm_clear();
        cur->gridded = 0;
    }
    snd(0);
    key_flush();
    cur->brk = 0;
    cur->draw = NULL;
    con_cursor(0);
    con_color(12, 0);
    kprintf("\n%s\n", why);
    con_color(7, 0);
    if (!cur->has_jb)
        task_exit();
    __builtin_longjmp(cur->jb, 1);
}

static void on_overflow(void) { stop("Stack overflow."); }
static void on_fault(void) { stop(wm_drawing ? "The draw function failed: stopped." : cur->daemon ? fault_text : "Back to the prompt."); }

/* Compiled into every loop; runs when `attention` is set. */
static void on_attention(void)
{
    attention = 0;
    if (wm_drawing) {
        wm_draw_tick();
        return;
    }
    if (cur->brk)
        stop("Break.");
    task_yield();
}

/* ---- functions callable from ZC ---- */

static i64 b_putchar(i64 c) { con_putc(c); return c; }
static i64 b_cls(void) { wm_clear(); return 0; }
static i64 b_ticks(void) { return ticks; }
static i64 b_malloc(i64 n) { return (i64)kmalloc(n); }
static i64 b_free(void *p) { kfree(p); return 0; }
static i64 b_memfree(void) { return heap_free(); }
static i64 b_memtotal(void) { return heap_total(); }

/* What a task monitor needs. Times are in units of 1024 clock cycles. */
static i64 b_taskname(i64 slot) { Task *t = task_at(slot); return t ? (i64)t->title : 0; }
static i64 b_taskstate(i64 slot) { Task *t = task_at(slot); return t ? t->state : -1; }
static i64 b_tasktime(i64 slot) { Task *t = task_at(slot); return t ? task_time(t) >> 10 : 0; }
static i64 b_idletime(void) { return task_time(NULL) >> 10; }
static i64 b_taskself(void) { return cur->slot; }

static i64 b_kill(i64 slot)
{
    Task *t = task_at(slot);
    if (!t || !(t->cols || t->daemon) || t == cur || wm_drawing)   /* not the window manager, not itself */
        return 0;
    task_kill(t);
    return 1;
}

static i64 b_strlen(const char *s) { return strlen(s); }
static i64 b_strcmp(const char *a, const char *b) { return strcmp(a, b); }
static i64 b_inb(i64 port) { return inb(port); }
static i64 b_outb(i64 port, i64 v) { outb(port, v); return 0; }
static i64 b_kbdfr(void) { kbd_layout(1); return 0; }
static i64 b_kbdus(void) { kbd_layout(0); return 0; }

/* Drawing is relative to the window of the task, and clipped to it. Colours:
 * 0 to 15 are the usual ones, 32 to 247 the cube that RGB picks from, and
 * 255 erases: in a texture it leaves a hole to see through. */
static i64 ink(i64 c) { return (c >= 32 && c < 248) || c == CLEAR ? c : c & 15; }
static i64 b_rgb(i64 r, i64 g, i64 b)
{
    r = r < 0 ? 0 : r > 5 ? 5 : r;
    g = g < 0 ? 0 : g > 5 ? 5 : g;
    b = b < 0 ? 0 : b > 5 ? 5 : b;
    return 32 + r * 36 + g * 6 + b;
}
/* Where the drawing goes: the window, unless the task has chosen a texture. */
static DC *dc(void) { return !wm_drawing && cur->into ? cur->into : wm_dc(); }

static i64 b_plot(i64 x, i64 y, i64 c) { gfx_plot(dc(), x, y, ink(c)); return 0; }
static i64 b_line(i64 x0, i64 y0, i64 x1, i64 y1, i64 c) { gfx_line(dc(), x0, y0, x1, y1, ink(c)); return 0; }
static i64 b_rect(i64 x, i64 y, i64 w, i64 h, i64 c) { gfx_rect(dc(), x, y, w, h, ink(c)); return 0; }
static i64 b_circle(i64 x, i64 y, i64 r, i64 c) { gfx_circle(dc(), x, y, r, ink(c)); return 0; }
static i64 b_text(i64 x, i64 y, const char *s, i64 c) { gfx_text(dc(), x, y, s, ink(c)); return 0; }

/* A call takes six arguments at most, so the colour of a triangle is set apart. */
static i64 pen = 15;
static i64 b_pen(i64 c) { pen = ink(c); return 0; }
static i64 b_tri(i64 x0, i64 y0, i64 x1, i64 y1, i64 x2, i64 y2) { gfx_tri(dc(), x0, y0, x1, y1, x2, y2, pen); return 0; }

/* Textures. TexInto(t) sends the drawing of this task to t, TexInto(0) back to its window. */
static i64 b_texnew(i64 w, i64 h) { return (i64)tex_new(w, h); }
static i64 b_texfree(Tex *t) { if (cur->into == &t->dc) cur->into = NULL; tex_free(t); return 0; }
static i64 b_texinto(Tex *t) { cur->into = t ? &t->dc : NULL; return 0; }
static i64 b_shade(i64 level) { tex_shade(level); return 0; }
static i64 b_strip(Tex *t, i64 u, i64 x, i64 y, i64 height, i64 width) { tex_strip(wm_dc(), t, u, x, y, height, width); return 0; }
static i64 b_floor(Tex *t, i64 *p, i64 horizon) { tex_floor(wm_dc(), t, p, horizon); return 0; }

/* Is the key with this scan code held down, in the window that has the keyboard? */
static i64 b_key(i64 sc) { return wm_target() == focus && sc >= 0 && sc < 128 ? key_down[sc] : 0; }
static i64 b_winw(void) { return wm_target()->cols * CELL; }
static i64 b_winh(void) { return wm_target()->rows * CELL; }
static i64 b_msx(void) { return mouse_x - wm_target()->x; }
static i64 b_msy(void) { return mouse_y - wm_target()->y; }
static i64 b_msb(void) { return wm_target() == focus ? mouse_buttons : 0; }

static i64 b_drawit(void *fn)
{
    if (!wm_drawing)
        cur->draw = fn;
    return 0;
}

static i64 b_spawn(const char *src) { shell_open(src); return 0; }
static i64 b_program(const char *name) { cur->prog = name; return 0; }

/* The text grid of the window, written directly: nothing goes to the serial
 * port, so a whole screen can be redrawn at every key. attr is fg | bg << 4. */
static i64 b_cell(i64 col, i64 row, i64 ch, i64 attr)
{
    Task *t = wm_target();
    if (!t->cols || col < 0 || row < 0 || col >= t->cols || row >= t->rows)
        return 0;
    CELLS(t, row)[col] = (u8)ch | (attr & 15) << 8 | (attr >> 4 & 15) << 12;
    t->gridded = 1;
    wm_dirty = 1;
    return 0;
}
static i64 b_cols(void) { return wm_target()->cols; }
static i64 b_rows(void) { return wm_target()->rows; }
static i64 b_cursor(i64 col, i64 row)
{
    if (col < 0) {
        con_cursor(0);
    } else {
        con_goto(col, row);
        con_cursor(1);
    }
    return 0;
}

/* Compile and run a text from a program: 0, or -1 and ErrMsg says why. */
static i64 b_eval(const char *src) { return zc_eval(src); }
static i64 b_errmsg(void) { return (i64)zc_error(); }
static i64 b_source(void) { return (i64)boot_zc; }

/* ---- background tasks ---- */

/* A ZC function of no arguments, run by a task without a window. When it
 * fails, or returns, the task ends, and Why(slot) says what happened. */
static void daemon_main(void *fn)
{
    cur->has_jb = 1;
    if (!__builtin_setjmp(cur->jb)) {
        ((void (*)(void))fn)();
        ksnprintf(last_words[cur->slot], sizeof last_words[0], "it returned");
    }
    task_exit();
}

static i64 b_daemon(const char *name, void *fn, i64 colour)
{
    if (wm_drawing || !fn)
        return -1;
    Task *t = task_spawn(name, daemon_main, fn, 0, 0);
    if (!t)
        return -1;
    t->daemon = 1;
    t->colour = colour < 0 ? 255 : colour & 255;
    last_words[t->slot][0] = 0;
    return t->slot;
}

static i64 b_why(i64 slot)
{
    if (slot < 0 || slot >= MAX_TASKS || !last_words[slot][0])
        return 0;
    return (i64)last_words[slot];
}

static i64 b_say(const char *text)
{
    Task *t = wm_target();
    int colour = t->daemon ? (t->colour == 255 ? 6 : t->colour) : 7;
    wm_say(t->title, colour, text);
    t->spoke = ticks;
    return 0;
}

static i64 b_diwan(i64 i) { int c; return (i64)wm_diwan(i, &c); }
static i64 b_diwanc(i64 i) { int c = 7; return wm_diwan(i, &c) ? c : -1; }
static i64 b_layer(i64 where, void *fn) { if (!wm_drawing) wm_layer(where, fn); return 0; }
static i64 b_idle(void) { return ticks - last_input; }
static i64 b_jitter(void) { return jitter >> 1; }
static i64 b_heapcheck(void) { return heap_check(); }
static i64 b_clock(void) { return rtc_seconds(); }
static i64 b_taskwin(i64 slot) { Task *t = task_at(slot); return t ? t->cols > 0 : 0; }
static i64 b_taskdaemon(i64 slot) { Task *t = task_at(slot); return t ? t->daemon : 0; }
/* PDF documents (kernel/pdf.c): PdfOpen(data, n) gives a handle or 0, and
 * then PdfErr() says why; PdfText(h, page, buf, max) writes a page's text. */
static i64 b_pdfopen(const u8 *d, i64 n) { return d && n > 0 ? (i64)pdf_open(d, n) : 0; }
static i64 b_pdferr(void) { return (i64)pdf_error(); }
static i64 b_pdfpages(Pdf *p) { return pdf_pages(p); }
static i64 b_pdftext(Pdf *p, i64 page, u8 *buf, i64 max) { return buf ? pdf_text(p, page, buf, max) : 0; }
static i64 b_pdfinfo(Pdf *p, const char *k, u8 *buf, i64 max) { return k && buf ? pdf_info(p, k, buf, max) : 0; }
static i64 b_pdfclose(Pdf *p) { pdf_close(p); return 0; }
static i64 b_to437(const u8 *in, i64 n, u8 *out, i64 max) { return in && out && n >= 0 ? pdf_utf8(in, n, out, max) : 0; }
/* The second serial port, where files arrive from another machine. */
static i64 b_com2in(void) { return com2_get(); }
static i64 b_com2out(const u8 *p, i64 n) { return p && n > 0 ? com2_put(p, n) : 0; }
static i64 b_com2ok(void) { return com2_ok(); }
static i64 b_com2read(u8 *p, i64 max) { return p && max > 0 ? com2_read(p, max) : 0; }
static i64 b_deskclick(void) { return wm_desk_click(); }
static i64 b_place(i64 x, i64 y, i64 cols, i64 rows) { if (!wm_drawing) wm_place(cur, x, y, cols, rows); return 0; }
static i64 b_screen(i64 which) { return which ? screen_h : screen_w; }
/* Under VMware, the display can take another size: w x h of its own pixels. */
static i64 b_resolution(i64 w, i64 h) { return gfx_resize(w, h); }
/* A window names itself; a daemon keeps the name it is known by. */
static i64 b_title(const char *s)
{
    if (!s || wm_drawing || cur->daemon || cur->cols <= 0)
        return 0;
    int i = 0;
    for (; s[i] && i < (int)sizeof cur->title - 1; i++)
        cur->title[i] = s[i] >= 32 && s[i] < 127 ? s[i] : ' ';
    cur->title[i] = 0;
    wm_dirty = 1;
    return 0;
}
/* Hard disks: DiskCount, DiskSize(d) in sectors, DiskModel(d), DiskPlace(d), and
 * DiskRead/DiskWrite(d, lba, buf, n) of n sectors of 512 bytes: 0 or -1. */
static i64 b_disks(void) { return ata_count(); }
static i64 b_disksize(i64 d) { return ata_sectors(d); }
static i64 b_diskmodel(i64 d) { return (i64)ata_model(d); }
static i64 b_diskplace(i64 d) { return (i64)ata_place(d); }
static i64 b_diskread(i64 d, i64 lba, u8 *buf, i64 n) { return n < 0 || !buf ? -1 : ata_rw(d, lba, n, buf, 0); }
static i64 b_session(void);
static i64 b_sessionfull(void);
static i64 b_diskwrite(i64 d, i64 lba, u8 *buf, i64 n) { return n < 0 || !buf ? -1 : ata_rw(d, lba, n, buf, 1); }
static i64 b_taskprog(i64 slot) { Task *t = task_at(slot); return t ? (i64)(t->prog ? t->prog : t->title) : 0; }

/* FNV-1a over n bytes from p, as a positive number. */
static i64 b_hash(const u8 *p, i64 n)
{
    u64 h = 0xCBF29CE484222325UL;
    for (i64 i = 0; i < n; i++)
        h = (h ^ p[i]) * 0x100000001B3UL;
    return h >> 1;
}

/* The kernel's code and constant data: 0 where they begin, 1 where they end. */
extern const char _start[], __rodata_end[];
static i64 b_ktext(i64 which) { return which ? (i64)__rodata_end : (i64)_start; }
static i64 b_term(void) { shell_open(""); return 0; }
static i64 b_exit(void) { if (!wm_drawing) task_exit(); return 0; }

static i64 b_getchar(void)
{
    if (wm_drawing)
        stop("A draw function cannot wait for a key: stopped.");
    for (;;) {
        int c = key_poll();
        if (cur->brk)
            stop("Break.");
        if (c)
            return c;
        key_wait();
    }
}

static i64 b_keyhit(void)
{
    if (cur->brk && !wm_drawing)
        stop("Break.");
    return wm_drawing ? 0 : key_poll();
}

static i64 b_sleep(i64 ms)
{
    if (wm_drawing)
        stop("A draw function cannot sleep: stopped.");
    u64 end = ticks + (ms > 0 ? ms : 0);
    do {
        task_sleep(end > ticks ? end - ticks : 0);
        if (cur->brk)
            stop("Break.");
    } while (ticks < end);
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

static i64 b_shutdown(void)
{
    power_off();
    stop("The machine did not turn off: switch it off by hand.");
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
            "  \"Hello %%d\\n\", 6 * 7;       a string statement prints\n"
            "  I64 x = 5;  U8 *s = \"hi\";   variables: I64, U8, pointers\n"
            "  I64 a[10];                  and arrays\n"
            "  I64 Sq(I64 n) { return n * n; }\n"
            "  Mandel;                     no arguments: no parentheses\n"
            "  if else while for break continue return, C operators\n\n"
            "  Spawn(\"Bounce;\");           run it in a new window\n"
            "  DrawIt(&F);                 call U0 F(I64 w, I64 h) for\n"
            "                              every frame; DrawIt(0); stops\n\n"
            "Up/Down recall lines. Ctrl+C stops a running program.\n"
            "Shutdown; turns the machine off, Reboot; restarts it.\n"
            "F1 help on the program in front, F2 new terminal, F3 next\n"
            "window, F4 close window. Programs; lists what there is.\n"
            "Drag a title bar to move a window, its bottom right corner\n"
            "to resize it.\n\n"
            "Functions:\n");
    const char *name;
    int i;
    for (i = 0; (name = zc_function(i)); i++) {
        kprintf("  %s", name);
        for (u64 n = strlen(name); n < 12; n++)
            con_putc(' ');
        if (i % 4 == 3)
            con_putc('\n');
    }
    if (i % 4)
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
    {"GotoXY", con_goto, 2},    {"Plot", b_plot, 3},        {"Line", b_line, 5},
    {"Rect", b_rect, 5},        {"Circle", b_circle, 4},    {"Sleep", b_sleep, 1},
    {"Ticks", b_ticks, 0},      {"Rand", b_rand, 0},        {"Seed", b_seed, 1},
    {"MAlloc", b_malloc, 1},    {"Free", b_free, 1},        {"MemFree", b_memfree, 0},
    {"StrLen", b_strlen, 1},    {"StrCmp", b_strcmp, 2},    {"MemSet", memset, 3},
    {"MemCpy", memcpy, 3},      {"InB", b_inb, 1},          {"OutB", b_outb, 2},
    {"Snd", snd, 1},            {"KbdFr", b_kbdfr, 0},      {"KbdUs", b_kbdus, 0},
    {"Help", b_help, 0},        {"Reboot", b_reboot, 0},    {"Text", b_text, 4},
    {"WinW", b_winw, 0},        {"WinH", b_winh, 0},        {"MsX", b_msx, 0},
    {"MsY", b_msy, 0},          {"MsB", b_msb, 0},          {"DrawIt", b_drawit, 1},
    {"Spawn", b_spawn, 1},      {"Term", b_term, 0},        {"Exit", b_exit, 0},
    {"MemTotal", b_memtotal, 0},  {"TaskName", b_taskname, 1},  {"TaskState", b_taskstate, 1},
    {"TaskTime", b_tasktime, 1},  {"IdleTime", b_idletime, 0},  {"TaskSelf", b_taskself, 0},
    {"Kill", b_kill, 1},          {"Shutdown", b_shutdown, 0},  {"Sin", math_sin, 1},
    {"Cos", math_cos, 1},         {"ATan2", math_atan2, 2},     {"Sqrt", math_sqrt, 1},
    {"RGB", b_rgb, 3},            {"Pen", b_pen, 1},            {"Tri", b_tri, 6},
    {"Key", b_key, 1},            {"TexNew", b_texnew, 2},      {"TexFree", b_texfree, 1},
    {"TexInto", b_texinto, 1},    {"Shade", b_shade, 1},        {"Strip", b_strip, 6},
    {"Floor", b_floor, 3},        {"Program", b_program, 1},
    {"Cell", b_cell, 4},          {"Cols", b_cols, 0},          {"Rows", b_rows, 0},
    {"Cursor", b_cursor, 2},      {"Eval", b_eval, 1},          {"ErrMsg", b_errmsg, 0},
    {"Source", b_source, 0},
    {"Daemon", b_daemon, 3},      {"Why", b_why, 1},            {"Say", b_say, 1},
    {"Said", b_diwan, 1},         {"SaidColour", b_diwanc, 1}, {"Layer", b_layer, 2},
    {"Idle", b_idle, 0},          {"Jitter", b_jitter, 0},      {"HeapCheck", b_heapcheck, 0},
    {"Clock", b_clock, 0},        {"Hash", b_hash, 2},          {"KText", b_ktext, 1},
    {"PdfOpen", b_pdfopen, 2},    {"PdfErr", b_pdferr, 0},      {"PdfPages", b_pdfpages, 1},
    {"PdfText", b_pdftext, 4},    {"PdfInfo", b_pdfinfo, 4},    {"PdfClose", b_pdfclose, 1},
    {"Com2In", b_com2in, 0},      {"Com2Out", b_com2out, 2},    {"Com2Ok", b_com2ok, 0},
    {"To437", b_to437, 4},        {"Com2Read", b_com2read, 2},  {"DeskClick", b_deskclick, 0},
    {"Place", b_place, 4},        {"Screen", b_screen, 1},      {"Title", b_title, 1},
    {"Resolution", b_resolution, 2},
    {"TaskWin", b_taskwin, 1},    {"TaskDaemon", b_taskdaemon, 1},  {"TaskProg", b_taskprog, 1},
    {"StrPrint", ksnprintf, -1},
    {"DiskCount", b_disks, 0},    {"DiskSize", b_disksize, 1},  {"DiskModel", b_diskmodel, 1},
    {"DiskPlace", b_diskplace, 1}, {"DiskRead", b_diskread, 4}, {"DiskWrite", b_diskwrite, 4},
    {"Session", b_session, 0},    {"SessionFull", b_sessionfull, 0},
};

/* ---- line input ---- */

static void remember(Term *tm, const char *line)
{
    if (!*line || strlen(line) >= LINE_MAX)
        return;
    if (tm->nhistory && !strcmp(tm->history[(tm->nhistory - 1) % HISTORY], line))
        return;
    memcpy(tm->history[tm->nhistory++ % HISTORY], line, strlen(line) + 1);
}

/* Reads one line into dst. Returns its length, or -1 on Ctrl+C. */
static int readline(Term *tm, char *dst, int max)
{
    int n = 0, at = tm->nhistory;

    for (;;) {
        con_cursor(1);
        int c = getkey();
        con_cursor(0);

        if (c == '\n') {
            con_putc('\n');
            dst[n] = 0;
            remember(tm, dst);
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
            if (to < 0 || to < tm->nhistory - HISTORY || to > tm->nhistory)
                continue;
            at = to;
            while (n) {
                n--;
                con_putc('\b');
            }
            if (at < tm->nhistory) {
                const char *h = tm->history[at % HISTORY];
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

/* A statement typed at the prompt. It joins the session before it runs, so
 * that a program left with Ctrl+C stays in it, and leaves it again if it did
 * not compile. */
static void run_typed(Term *tm, const char *src)
{
    int n = (int)strlen(src);

    tm->kept_before = tm->nkept;
    if (tm->nkept + n < SESSION) {
        memcpy(tm->kept + tm->nkept, src, n);
        tm->nkept += n;
    } else
        tm->kept_full = 1;
    tm->kept_asked = 0;
    if (zc_eval(src)) {
        tm->nkept = tm->kept_before;
        con_color(12, 0);
        kprintf("%s\n", zc_error());
        con_color(7, 0);
    }
    if (tm->kept_asked)                 /* the statement that asked for the session is not part of it */
        tm->nkept = tm->kept_before;
}

/* Session: a copy of what this terminal was told before the statement that
 * is running, for the caller to keep or Free. 0 outside a terminal. */
static i64 b_session(void)
{
    Term *tm = cur->mem;
    char *p = tm ? kmalloc(tm->kept_before + 1) : NULL;

    if (!p)
        return 0;
    tm->kept_asked = 1;
    memcpy(p, tm->kept, tm->kept_before);
    p[tm->kept_before] = 0;
    return (i64)p;
}
static i64 b_sessionfull(void) { Term *tm = cur->mem; return tm ? tm->kept_full : 0; }

static void terminal(void *arg)
{
    Term *first = arg;

    cur->has_jb = 1;
    /* Interrupted programs and CPU exceptions come back here. */
    if (!__builtin_setjmp(cur->jb) && first->first) {
        const char *src = first->first;
        first->first = NULL;
        run(src);
    }

    for (;;) {
        Term *tm = cur->mem;
        int len = 0;

        cur->brk = 0;
        for (;;) {
            con_color(10, 0);
            kprintf(len ? "..> " : "Z> ");
            con_color(7, 0);

            int room = (int)sizeof tm->input - len - 2;
            int n = room > 1 ? readline(tm, tm->input + len, room > LINE_MAX ? LINE_MAX : room) : -1;
            if (room <= 1)
                kprintf("Too long: the statement was dropped.\n");
            if (n < 0) {
                len = 0;
                break;
            }
            len += n;
            tm->input[len++] = '\n';
            tm->input[len] = 0;
            if (complete(tm->input))
                break;
        }
        if (len) {
            cur->prog = NULL;
            run_typed(tm, tm->input);
            cur->prog = NULL;
            cur->gridded = 0;
        }
    }
}

/* A terminal's memory: its state, followed by a copy of what it runs first. */
static Term *term_new(const char *src)
{
    u64 n = strlen(src) + 1;
    Term *tm = kmalloc(sizeof *tm + n);
    if (!tm)
        return NULL;
    tm->nhistory = 0;
    tm->nkept = tm->kept_before = tm->kept_full = tm->kept_asked = 0;
    tm->first = memcpy(tm + 1, src, n);
    return tm;
}

void shell_open(const char *src)
{
    Term *tm = term_new(src);
    Task *t = tm ? task_spawn(*src ? src : "Terminal", terminal, tm, 60, 30) : NULL;   /* fits any screen */
    if (t)
        t->mem = tm;
    else
        kfree(tm);
}

void shell_init(void)
{
    zc_init(kmalloc(ARENA), ARENA, kmalloc(ARENA), ARENA);
    for (u64 i = 0; i < sizeof builtins / sizeof *builtins; i++)
        zc_def(builtins[i].name, builtins[i].fn, builtins[i].nargs);
    zc_guard(&attention, on_attention, &stack_limit, on_overflow);
    fault_hook = on_fault;
}

/* The first terminal: the task that booted, running the startup script. */
void shell_main(void)
{
    cur->mem = term_new(boot_zc);
    terminal(cur->mem);
    for (;;)
        halt();
}
