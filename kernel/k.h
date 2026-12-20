#pragma once

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long u64;
typedef long i64;
typedef int i32;

#define NULL ((void *)0)

static inline void outb(u16 port, u8 v) { __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(port)); }
static inline u8 inb(u16 port) { u8 v; __asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"(port)); return v; }
static inline void outw(u16 port, u16 v) { __asm__ volatile("outw %0, %1" : : "a"(v), "Nd"(port)); }
static inline u16 inw(u16 port) { u16 v; __asm__ volatile("inw %1, %0" : "=a"(v) : "Nd"(port)); return v; }
static inline void halt(void) { __asm__ volatile("hlt"); }
static inline u64 rdtsc(void) { u32 lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi)); return (u64)hi << 32 | lo; }

/* lib.c */
void *memset(void *d, int c, u64 n);
void *memcpy(void *d, const void *s, u64 n);
void *memmove(void *d, const void *s, u64 n);
int memcmp(const void *a, const void *b, u64 n);
u64 strlen(const char *s);
int strcmp(const char *a, const char *b);
/* Every numeric argument is read as 64 bits: pass i64/u64, never int. */
void kprintf(const char *f, ...);
void ksnprintf(char *buf, u64 size, const char *f, ...);

/* fmt.c */
void fmt(void (*put)(char), const char *f, __builtin_va_list ap);

/* heap.c */
void heap_init(void);
void *kmalloc(u64 n);
void kfree(void *p);
u64 heap_free(void);
i64 heap_check(void);                /* number of blocks, or minus the first broken one */
u64 heap_total(void);

/* gfx.c: drawing into screen-sized buffers of one byte per pixel */
extern int screen_w, screen_h;      /* size of the frame; under VMware it follows the window */
extern int screen_s, screen_cap_h;  /* row length of every screen-sized buffer; rows in one */
#define CELL 8                      /* a character is 8x8 pixels */
#define CLEAR 255                   /* the colour that is not drawn */

/* Somewhere to draw: a buffer, an origin added to every coordinate, and a
 * clip rectangle (x0 <= x < x1, y0 <= y < y1) in buffer coordinates. */
typedef struct {
    u8 *buf;
    int ox, oy;
    int x0, y0, x1, y1;
    u8 *rows;                       /* if set, rows[y] = 1 for each row drawn on */
} DC;

extern DC screen;                   /* the frame being composed */

/* tex.c: a picture kept apart from the screen, to be stretched over a surface */
typedef struct {
    DC dc;
    int w, h;
} Tex;

void tex_init(void);
Tex *tex_new(i64 w, i64 h);
void tex_free(Tex *t);
void tex_shade(i64 level);          /* 0 to 3: how much darker the next ones are drawn */
void tex_strip(DC *dc, const Tex *t, i64 u, i64 x, i64 y, i64 height, i64 width);
void tex_floor(DC *dc, const Tex *t, const i64 *p, i64 horizon);

void gfx_init(void);
void gfx_present(void);             /* copy the frame to the display */
void gfx_refresh(void);             /* make the next gfx_present copy every row */
int gfx_resize(i64 w, i64 h);       /* ask for a display of w x h; 0 if it cannot change */
int gfx_apply(void);                /* between frames: do it; 1 if the frame changed size */

/* vmware.c */
int svga_init(void);
int svga_mode(int w, int h, u8 **fb, u64 *pitch);
void svga_update(int x, int y, int w, int h);
int vmware_poll(i64 *w, i64 *h);
void gfx_plot(DC *dc, i64 x, i64 y, i64 c);
void gfx_line(DC *dc, i64 x0, i64 y0, i64 x1, i64 y1, i64 c);
void gfx_rect(DC *dc, i64 x, i64 y, i64 w, i64 h, i64 c);
void gfx_circle(DC *dc, i64 x, i64 y, i64 r, i64 c);
void gfx_tri(DC *dc, i64 x0, i64 y0, i64 x1, i64 y1, i64 x2, i64 y2, i64 c);
void gfx_char(DC *dc, i64 x, i64 y, int ch, int fg, int bg);    /* bg < 0: none */
void gfx_text(DC *dc, i64 x, i64 y, const char *s, int fg);

/* task.c: tasks take turns; each may own a window, which is a grid of text */
#define MAX_TASKS 32
extern int max_cols, max_rows;      /* the largest screen, in characters */

enum { TASK_RUN, TASK_SLEEP, TASK_KEYS, TASK_DEAD };

typedef struct Task {
    int slot, state;
    u64 rsp;                        /* saved stack pointer while not running */
    u8 *stack;
    u64 stack_limit;
    u64 wake;                       /* TASK_SLEEP: when to run again */
    u64 cpu;                        /* processor time used, in clock cycles */
    volatile u8 brk;                /* Ctrl+C was pressed in its window */
    void (*entry)(void *);
    void *arg;
    void *mem;                      /* freed with the task */
    void *jb[5];                    /* its prompt, if has_jb */
    int has_jb;

    char title[40];
    int x, y;                       /* top left pixel of the text area */
    int cols, rows;                 /* 0: no window */
    u16 *cells;                     /* max_rows x max_cols: character | fg << 8 | bg << 12 */
    u16 *hist;                      /* SCROLLBACK rows of max_cols that went off the top, or NULL */
    u32 nhist;                      /* how many rows ever went there; the last is at (nhist - 1) % SCROLLBACK */
    int back;                       /* how many rows up the window is scrolled: 0 at the bottom */
    int cx, cy;
    u8 fg, bg, cursor;
    u8 daemon, colour;              /* a background task, and its colour in the top bar */
    u8 gridded;                     /* its program wrote the text grid itself (Cell) */
    u64 spoke;                      /* when it last spoke in the top bar (Say) */
    u8 *layer;                      /* what it drew, or NULL: see win.c */
    void (*draw)(i64 w, i64 h);     /* called for every frame */
    const char *prog;               /* the program it is running, for F1 */
    DC *into;                       /* if set, its drawing goes to this texture */

    volatile u8 keys[1024];         /* typed ahead, or pasted */
    volatile u16 khead, ktail;
} Task;

#define CELLS(t, row) ((t)->cells + (row) * max_cols)
#define SCROLLBACK 1000
/* A program draws the window itself (Cell, DrawIt): the wheel and Shift+PgUp
 * go to it as keys, not to the scrollback. */
#define OWN_VIEW(t) ((t)->gridded || (t)->draw)

const u16 *con_row(Task *t, int row);   /* the row seen at `row`, scrolled back or not */
void con_keep(Task *t, int row);        /* a row goes off the top: into the scrollback */
void con_scroll(Task *t, int rows);     /* scroll back by rows (up), or forward if negative */
void key_post_to(Task *t, u8 c);

extern Task *cur;                   /* the task that is running */
extern u64 stack_limit;             /* lowest stack address it may use */

void task_init(void);
Task *task_spawn(const char *title, void (*entry)(void *), void *arg, int cols, int rows);
void task_yield(void);              /* let the others run */
void task_sleep(u64 ms);            /* returns early on Ctrl+C */
void task_kill(Task *t);
__attribute__((noreturn)) void task_exit(void);
void task_reap(void);
Task *task_at(int slot);            /* NULL when the slot is empty */
u64 task_time(const Task *t);       /* clock cycles it has run; NULL: cycles spent idle */

extern volatile u64 last_input;     /* when a key, the mouse or the serial port last moved */
extern volatile u64 jitter;         /* the clock cycle counter at each of those, stirred */
void input_mark(void);
void key_post(u8 c);                /* from interrupts: a key for the focused window */
void key_break(void);               /* from interrupts: Ctrl+C */
int key_poll(void);                 /* 0 when no key is waiting */
void key_wait(void);                /* sleep until one is, or Ctrl+C */
int getkey(void);
void key_flush(void);

void con_putc(char c);
void con_color(i64 fg, i64 bg);
void con_goto(i64 col, i64 row);
void con_cursor(int on);
void con_clear(Task *t);

/* win.c: the window manager */
extern Task *volatile focus;        /* the window that gets the keyboard */
extern Task *wm_drawing;            /* the task whose draw function is running */
extern volatile u8 wm_dirty;        /* something on screen changed */

void wm_init(void);
void wm_add(Task *t);
void wm_remove(Task *t);
DC *wm_dc(void);                    /* where the running code draws */
Task *wm_target(void);              /* whose window that is */
void wm_clear(void);
void wm_place(Task *t, i64 x, i64 y, i64 cols, i64 rows);
extern volatile u8 wm_veiled;       /* a veil covers the screen: input only lifts it */
void wm_layer(int where, void (*fn)(i64 w, i64 h));    /* 0 under the windows, 1 over all */
void wm_say(const char *who, int colour, const char *text);
const char *wm_diwan(int i, int *colour);              /* i-th latest thing said, or NULL */                /* erase a window's text and drawing */
void wm_draw_tick(void);            /* stops a draw function that takes too long */
__attribute__((noreturn)) void wm_draw_abort(const char *why);

/* hw.c */
#define KEY_UP 0x80
#define KEY_DOWN 0x81
#define KEY_LEFT 0x82
#define KEY_RIGHT 0x83
#define KEY_HOME 0x84
#define KEY_END 0x85
#define KEY_PGUP 0x86
#define KEY_PGDN 0x87
#define KEY_DEL 0x88
#define KEY_F5 0x8A                     /* F5 to F10: 0x8A to 0x8F */

extern volatile u64 ticks;          /* milliseconds since boot */
extern volatile u8 attention;       /* set every 10 ms and on Ctrl+C */
extern volatile u8 hotkey;          /* scancode of the last F2-F4 pressed */
extern volatile i64 mouse_x, mouse_y;
extern volatile u8 mouse_buttons;   /* 1 left, 2 right, 4 middle */
extern volatile u8 mouse_pressed;   /* buttons pressed since last cleared */
extern volatile int mouse_wheel;    /* notches turned since last cleared: below 0 away from you */
extern volatile u8 mouse_double;    /* the left button pressed twice, quickly, since last cleared */
extern void (*fault_hook)(void);    /* where a CPU exception resumes */
extern char fault_text[64];         /* what the last one was */
i64 rtc_seconds(void);              /* the battery clock: seconds since midnight */

void serial_init(void);
void serial_putc(char c);
i64 com2_get(void);                  /* a byte from COM2, or -1 */
i64 com2_put(const u8 *p, i64 n);
i64 com2_read(u8 *p, i64 max);      /* what has arrived, max bytes at most */
i64 com2_ok(void);
i64 wm_desk_click(void);             /* last click on the desktop: 1 << 32 if double, | x << 16 | y; or -1 */
void hw_init(void);

/* ata.c: hard disks, 512-byte sectors */
void ata_init(void);
int ata_count(void);
u64 ata_sectors(int d);
const char *ata_model(int d);
const char *ata_place(int d);
int ata_rw(int d, u64 lba, u64 n, u8 *buf, int write);
extern volatile u8 key_down[128];   /* by scan code: is the key held? */

/* math.c: angles in hundredths of a degree, sines times 65536 */
void math_init(void);
i64 math_sin(i64 a);
i64 math_cos(i64 a);
i64 math_sqrt(i64 n);
i64 math_atan2(i64 y, i64 x);
void kbd_layout(int fr);
void snd(i64 hz);
void power_off(void);               /* returns only if the machine would not turn off */

/* shell.c */
void shell_init(void);
void shell_open(const char *src);   /* a new terminal that first runs src */
__attribute__((noreturn)) void shell_main(void);
