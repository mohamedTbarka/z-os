/* The window manager: a task that redraws the whole screen 30 times a second.
 *
 * Each frame starts from an empty desktop. Every window is drawn again, back
 * to front, in three steps: its grid of characters; then its layer, which
 * holds what its task drew and stays until erased; then the task's draw
 * function, if it has one, draws straight into the frame. */

#include "k.h"

#define FRAME_MS 33
#define DRAW_MS 100                 /* longest a draw function may take */
#define BAR 10                      /* height of the top bar */
#define TITLE 12                    /* height of a title bar */
#define EDGE 2
#define MIN_COLS 16
#define MIN_ROWS 3

enum { C_DESK = 16, C_FRAME, C_FRAME_OFF, C_DIM, C_BAR, C_OUTLINE };

Task *volatile focus;
Task *wm_drawing;
volatile u8 wm_dirty;

static Task *order[MAX_TASKS];      /* windows, back to front */
static int norder, nplaced;

static DC layer_dc, draw_dc;

static void *draw_jb[5];
static u64 draw_deadline;

/* Two layers that background tasks may draw: the desktop, under the windows,
 * and a veil over everything, top bar included. */
volatile u8 wm_veiled;
static struct {
    void (*fn)(i64 w, i64 h);
    Task *owner;
    int slot;
} layers[2];

/* What the background tasks said: the latest in the top bar for a while,
 * and the last DIWAN of them kept, with the time of the battery clock. */
#define DIWAN 64
#define VOICE_MS 6000
static struct {
    char text[96];
    u8 colour;
} diwan[DIWAN];
static int ndiwan;
static char voice[80];
static int voice_colour;
static u64 voice_until;

static Task *grab;                  /* window being moved or resized */
static volatile i64 desk_click = -1; /* a click on the desktop, for whoever keeps it */
static int resizing, grab_x, grab_y;

static int clampi(i64 v, int lo, int hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

/* ---- where programs draw ---- */

Task *wm_target(void)
{
    return wm_drawing ? wm_drawing : cur;
}

/* A layer is as large as the largest screen, so that a window can be resized
 * freely, and is followed by one byte per row that tells whether the row is
 * in use. */
#define LAYER (screen_s * screen_cap_h)

static void layer_reset(Task *t)
{
    memset(t->layer, CLEAR, LAYER);
    memset(t->layer + LAYER, 0, screen_cap_h);
}

DC *wm_dc(void)
{
    if (wm_drawing)
        return &draw_dc;

    Task *t = cur;
    if (!t->layer && t->cols) {
        t->layer = kmalloc(LAYER + screen_cap_h);
        if (t->layer)
            layer_reset(t);
    }
    layer_dc = (DC){t->layer, 0, 0, 0, 0, 0, 0, NULL};
    if (t->layer) {
        layer_dc.x1 = t->cols * CELL;
        layer_dc.y1 = t->rows * CELL;
        layer_dc.rows = t->layer + LAYER;
    }
    wm_dirty = 1;
    return &layer_dc;
}

void wm_clear(void)
{
    Task *t = wm_target();
    con_clear(t);
    if (!wm_drawing && t->layer)
        layer_reset(t);
    wm_dirty = 1;
}

/* Copy the pixels of a layer that are not CLEAR into the frame. */
static void layer_show(Task *t)
{
    const u8 *rows = t->layer + LAYER;
    int a = clampi(-t->x, 0, t->cols * CELL), b = clampi(screen_w - t->x, 0, t->cols * CELL);

    for (int y = 0; y < t->rows * CELL; y++) {
        int sy = t->y + y;
        if (!rows[y] || sy < 0 || sy >= screen_h)
            continue;
        const u8 *src = t->layer + y * screen_s;
        u8 *dst = screen.buf + sy * screen_s + t->x;
        int x = a;

        /* Eight pixels at a time: `drawn` gets 0xFF in each byte that is not CLEAR. */
        for (; x + 8 <= b; x += 8) {
            u64 v = *(const u64 *)(src + x);
            if (v == ~0UL)
                continue;
            u64 t7 = ~v, low7 = 0x7F7F7F7F7F7F7F7FUL;
            u64 drawn = ((((t7 & low7) + low7) | t7) >> 7 & 0x0101010101010101UL) * 0xFF;
            u64 *d = (u64 *)(dst + x);
            *d = (*d & ~drawn) | (v & drawn);
        }
        for (; x < b; x++)
            if (src[x] != CLEAR)
                dst[x] = src[x];
    }
}

/* ---- windows ---- */

static void raise(Task *t)
{
    int i = 0;
    while (i < norder && order[i] != t)
        i++;
    if (i == norder)
        return;
    for (; i < norder - 1; i++)
        order[i] = order[i + 1];
    order[norder - 1] = t;
    focus = t;
    wm_dirty = 1;
}

void wm_add(Task *t)
{
    int step = nplaced++ % 6;
    t->x = clampi(16 + step * 28, EDGE, screen_w - t->cols * CELL - EDGE);
    t->y = clampi(32 + step * 22, BAR + TITLE, screen_h - t->rows * CELL - EDGE);
    order[norder++] = t;
    focus = t;
    wm_dirty = 1;
}

void wm_remove(Task *t)
{
    int i = 0;
    while (i < norder && order[i] != t)
        i++;
    if (i == norder)
        return;
    for (; i < norder - 1; i++)
        order[i] = order[i + 1];
    norder--;
    if (focus == t)
        focus = norder ? order[norder - 1] : NULL;
    if (grab == t)
        grab = NULL;
    wm_dirty = 1;
}

static void move(Task *t, int x, int y)
{
    x = clampi(x, 24 - t->cols * CELL, screen_w - 24);           /* keep some of the title bar in reach */
    y = clampi(y, BAR + TITLE, screen_h - 4);
    if (x == t->x && y == t->y)
        return;
    t->x = x;
    t->y = y;
    wm_dirty = 1;
}

/* The most a window may have and still be seen whole. */
static int fit_cols(void) { return clampi((screen_w - 2 * EDGE) / CELL, MIN_COLS, max_cols); }
static int fit_rows(void) { return clampi((screen_h - BAR - TITLE - EDGE) / CELL, MIN_ROWS, max_rows); }

static void resize(Task *t, int cols, int rows)
{
    cols = clampi(cols, MIN_COLS, fit_cols());
    rows = clampi(rows, MIN_ROWS, fit_rows());
    if (cols == t->cols && rows == t->rows)
        return;

    /* Keep the line being typed in view. */
    if (t->cy >= rows) {
        int up = t->cy - rows + 1;
        for (int r = 0; r < up; r++)
            con_keep(t, r);
        memmove(t->cells, CELLS(t, up), (max_rows - up) * max_cols * sizeof *t->cells);
        t->cy -= up;
    }
    if (t->cx >= cols)
        t->cx = cols - 1;
    t->cols = cols;
    t->rows = rows;
    wm_dirty = 1;
}

/* The screen changed size: every window shrinks to fit in it if it must, and
 * comes back into view if it is out. */
static void fit(void)
{
    for (int i = 0; i < norder; i++) {
        Task *t = order[i];
        if (t->cols > fit_cols() || t->rows > fit_rows())
            resize(t, t->cols, t->rows);
        int w = t->cols * CELL, h = t->rows * CELL;
        t->x = clampi(t->x, EDGE, screen_w - w - EDGE);
        t->y = clampi(t->y, BAR + TITLE, screen_h - h - EDGE);
    }
    mouse_x = clampi(mouse_x, 0, screen_w - 1);
    mouse_y = clampi(mouse_y, 0, screen_h - 1);
    wm_dirty = 1;
}

/* A program places its own window: x, y of its top left corner, in pixels. */
void wm_place(Task *t, i64 x, i64 y, i64 cols, i64 rows)
{
    if (!t || t->cols <= 0)
        return;
    __asm__ volatile("cli");
    resize(t, cols, rows);
    move(t, x, y);
    __asm__ volatile("sti");
}

/* The front-most window under a point, frame included. */
static Task *window_at(int x, int y)
{
    for (int i = norder - 1; i >= 0; i--) {
        Task *t = order[i];
        if (x >= t->x - EDGE && x < t->x + t->cols * CELL + EDGE &&
            y >= t->y - TITLE && y < t->y + t->rows * CELL + EDGE)
            return t;
    }
    return NULL;
}

static void pointer(void)
{
    int x = mouse_x, y = mouse_y;

    if (wm_veiled) {
        mouse_pressed = 0;
        mouse_double = 0;
        return;
    }

    __asm__ volatile("cli");
    u8 pressed = mouse_pressed, twice = mouse_double;
    int wheel = mouse_wheel;
    mouse_pressed = 0;
    mouse_double = 0;
    mouse_wheel = 0;
    __asm__ volatile("sti");

    /* The wheel scrolls the window under the pointer, three rows a notch. A
     * program that draws its own window (Azima, Edit) gets Up and Down. */
    Task *under = wheel ? window_at(x, y) : NULL;
    if (under && OWN_VIEW(under))
        for (int i = 0; i < 3 * (wheel < 0 ? -wheel : wheel) && i < 30; i++)
            key_post_to(under, wheel < 0 ? KEY_UP : KEY_DOWN);
    else if (under)
        con_scroll(under, -3 * wheel);

    if (pressed & 1) {
        Task *t = window_at(x, y);
        if (!t && y >= BAR)
            desk_click = (i64)(twice != 0) << 32 | (i64)x << 16 | y;
        if (t) {
            int right = t->x + t->cols * CELL, bottom = t->y + t->rows * CELL;
            raise(t);
            if (y < t->y && x >= right - 10) {
                task_kill(t);
            } else if (y < t->y) {
                grab = t;
                resizing = 0;
                grab_x = x - t->x;
                grab_y = y - t->y;
            } else if (x >= right - CELL && y >= bottom - CELL) {
                grab = t;
                resizing = 1;
            }
        }
    }
    if (!(mouse_buttons & 1))
        grab = NULL;
    if (grab && resizing)
        resize(grab, (x - grab->x + CELL / 2) / CELL, (y - grab->y + CELL / 2) / CELL);
    else if (grab)
        move(grab, x - grab_x, y - grab_y);
}

static void keys(void)
{
    u8 k = hotkey;
    hotkey = 0;

    if (k == 0x3B) {                                /* F1: help on what the window runs */
        char src[64] = "Programs;";
        if (focus && focus->prog && strlen(focus->prog) < 40) {
            memcpy(src, "About(\"", 7);
            memcpy(src + 7, focus->prog, strlen(focus->prog));
            memcpy(src + 7 + strlen(focus->prog), "\");", 4);
        }
        shell_open(src);
    } else if (k == 0x3C) {                         /* F2 */
        shell_open("");
    } else if (k == 0x3D && norder > 1) {           /* F3 */
        raise(order[0]);
    } else if (k == 0x3E && focus) {                /* F4 */
        task_kill(focus);
    }
}

/* ---- drawing a frame ---- */

void wm_draw_tick(void)
{
    if (ticks > draw_deadline)
        wm_draw_abort("The draw function took too long: stopped.");
}

void wm_draw_abort(const char *why)
{
    kprintf("\n%s\n", why);
    __builtin_longjmp(draw_jb, 1);
}

static void window(Task *t)
{
    int on = t == focus;
    int w = t->cols * CELL, h = t->rows * CELL;
    int ink = on ? 15 : C_DIM;

    gfx_rect(&screen, t->x - EDGE, t->y - TITLE, w + 2 * EDGE, h + TITLE + EDGE, on ? C_FRAME : C_FRAME_OFF);

    /* Scrolled back: how far, on the right of the title. */
    char up[24] = "";
    if (t->back)
        ksnprintf(up, sizeof up, "%d up", (i64)t->back);
    int room = t->cols - 3 - (t->back ? (int)strlen(up) + 1 : 0);
    for (int i = 0; t->title[i] && i < room; i++)
        gfx_char(&screen, t->x + 2 + i * CELL, t->y - TITLE + 2, t->title[i], ink, -1);
    if (t->back && room > 0)
        gfx_text(&screen, t->x + w - (2 + strlen(up)) * CELL, t->y - TITLE + 2, up, 14);
    gfx_char(&screen, t->x + w - CELL, t->y - TITLE + 2, 'x', ink, -1);

    for (int r = 0; r < t->rows; r++)
        for (int c = 0; c < t->cols; c++) {
            u16 v = con_row(t, r)[c];
            gfx_char(&screen, t->x + c * CELL, t->y + r * CELL, v & 0xFF, v >> 8 & 15, v >> 12);
        }
    if (t->layer) {
        layer_show(t);
        for (int r = 0; r < t->rows; r++)           /* keep the text readable on top of it */
            for (int c = 0; c < t->cols; c++) {
                u16 v = con_row(t, r)[c];
                if ((v & 0xFF) != ' ')
                    gfx_char(&screen, t->x + c * CELL, t->y + r * CELL, v & 0xFF, v >> 8 & 15, -1);
            }
    }
    if (t->cursor && on && !t->back && ticks / 500 % 2 == 0)
        gfx_rect(&screen, t->x + t->cx * CELL, t->y + t->cy * CELL + 6, CELL, 2, t->fg);

    /* The corner to pull on to resize. */
    for (int i = 0; i < 6; i++)
        gfx_rect(&screen, t->x + w - 1 - i, t->y + h - 6 + i, i + 1, 1, on ? C_FRAME : C_FRAME_OFF);

    if (!t->draw)
        return;
    draw_dc = (DC){screen.buf, t->x, t->y,
                   clampi(t->x, 0, screen_w), clampi(t->y, 0, screen_h),
                   clampi(t->x + w, 0, screen_w), clampi(t->y + h, 0, screen_h), NULL};
    draw_deadline = ticks + DRAW_MS;
    wm_drawing = t;
    if (__builtin_setjmp(draw_jb))
        wm_drawing->draw = NULL;                    /* it failed: do not call it again */
    else
        t->draw(w, h);
    wm_drawing = NULL;
}

i64 wm_desk_click(void)
{
    __asm__ volatile("cli");
    i64 c = desk_click;
    desk_click = -1;
    __asm__ volatile("sti");
    return c;
}

/* ---- layers, and what background tasks say ---- */

void wm_layer(int where, void (*fn)(i64 w, i64 h))
{
    if (where < 0 || where > 1)
        return;
    layers[where].fn = fn;
    layers[where].owner = cur;
    layers[where].slot = cur->slot;
    if (where == 1)
        wm_veiled = fn != NULL;
    wm_dirty = 1;
}

static void layer(int where)
{
    Task *t = layers[where].owner;
    if (!layers[where].fn)
        return;
    if (task_at(layers[where].slot) != t || t->state == TASK_DEAD) {
        layers[where].fn = NULL;            /* its task has ended */
        if (where == 1)
            wm_veiled = 0;
        return;
    }
    draw_dc = (DC){screen.buf, 0, 0, 0, 0, screen_w, screen_h, NULL};
    draw_deadline = ticks + DRAW_MS;
    wm_drawing = t;
    if (__builtin_setjmp(draw_jb)) {
        layers[where].fn = NULL;
        if (where == 1)
            wm_veiled = 0;
    } else {
        layers[where].fn(screen_w, screen_h);
    }
    wm_drawing = NULL;
}

void wm_say(const char *who, int colour, const char *text)
{
    i64 s = rtc_seconds();
    int k = ndiwan % DIWAN;
    ksnprintf(diwan[k].text, sizeof diwan[k].text, "%02d:%02d:%02d %s: %s",
              s / 3600, s / 60 % 60, s % 60, who, text);
    diwan[k].colour = colour;
    ndiwan++;
    ksnprintf(voice, sizeof voice, "%s: %s", who, text);
    voice_colour = colour;
    voice_until = ticks + VOICE_MS;
    wm_dirty = 1;
}

const char *wm_diwan(int i, int *colour)
{
    if (i < 0 || i >= ndiwan || i >= DIWAN)
        return NULL;
    int k = (ndiwan - 1 - i) % DIWAN;
    *colour = diwan[k].colour;
    return diwan[k].text;
}

/* A background task in the top bar: a lozenge of its colour, of every colour
 * for the patched cloak (255), underlined while what it said is shown. */
static void lozenge(int x, Task *t)
{
    for (int i = 0; i < 4; i++) {
        int c = t->colour, d = t->colour;
        if (c == 255) {
            c = 1 + (ticks / 300 + x / 9) % 14;
            d = 1 + (ticks / 300 + x / 9 + 5) % 14;
        }
        gfx_rect(&screen, x + 3 - i, 1 + i, 1 + 2 * i, 1, c);
        gfx_rect(&screen, x + 3 - i, 7 - i, 1 + 2 * i, 1, d);
    }
    if (t->spoke && ticks - t->spoke < VOICE_MS)
        gfx_rect(&screen, x, 9, 7, 1, t->colour == 255 ? 14 : t->colour);
}

static void bar(void)
{
    char text[32], said[80];

    gfx_rect(&screen, 0, 0, screen_w, BAR, C_BAR);
    gfx_text(&screen, 4, 1, "Z", 14);
    gfx_text(&screen, 28, 1, "F1 help   F2 new terminal   F3 next window   F4 close", C_DIM);
    ksnprintf(text, sizeof text, "%d MiB free", (i64)(heap_free() >> 20));
    int x = screen_w - 4 - strlen(text) * CELL;
    gfx_text(&screen, x, 1, text, C_DIM);

    x -= 8;
    for (int i = MAX_TASKS - 1; i >= 0; i--) {
        Task *t = task_at(i);
        if (t && t->daemon && t->state != TASK_DEAD) {
            x -= 9;
            lozenge(x, t);
        }
    }
    if (ticks < voice_until) {
        int left = 28 + 56 * CELL, room = (x - 8 - left) / CELL;
        int n = strlen(voice);
        if (room > (int)sizeof said - 1)
            room = sizeof said - 1;
        if (room > 3) {
            if (n > room) {
                memcpy(said, voice, room - 2);
                said[room - 2] = '.';
                said[room - 1] = '.';
                said[room] = 0;
                n = room;
            } else {
                memcpy(said, voice, n + 1);
            }
            gfx_text(&screen, x - 8 - n * CELL, 1, said, voice_colour);
        }
    }
}

static void arrow(int x, int y)
{
    static const char *const shape[] = {
        "#", "##", "#.#", "#..#", "#...#", "#....#", "#.....#", "#......#",
        "#.......#", "#....####", "#..#..#", "#.# #..#", "##  #..#", "#    #..#", "     ###",
    };
    for (u64 r = 0; r < sizeof shape / sizeof *shape; r++)
        for (int c = 0; shape[r][c]; c++)
            if (shape[r][c] != ' ')
                gfx_plot(&screen, x + c, y + r, shape[r][c] == '#' ? C_OUTLINE : 15);
}

static void compose(void)
{
    gfx_rect(&screen, 0, 0, screen_w, screen_h, C_DESK);
    layer(0);
    for (int i = 0; i < norder; i++)
        window(order[i]);

    bar();
    layer(1);
    if (!wm_veiled)
        arrow(mouse_x, mouse_y);
    gfx_present();
}

static int animated(void)
{
    if (layers[0].fn || layers[1].fn || ticks < voice_until + 100)
        return 1;
    for (int i = 0; i < norder; i++)
        if (order[i]->draw)
            return 1;
    return 0;
}

static void manager(void *arg)
{
    u64 blink = 0;
    (void)arg;

    for (;;) {
        u64 start = ticks;
        i64 w, h;
        if (vmware_poll(&w, &h))            /* the host's window changed size */
            gfx_resize(w, h);
        __asm__ volatile("cli");
        int changed = gfx_apply();
        if (changed)
            fit();
        __asm__ volatile("sti");
        pointer();
        keys();
        task_reap();
        if (!norder)
            shell_open("");

        /* Rows that never change are otherwise sent to the display once, and
           some machines lose what was drawn right after the mode switch. */
        if (ticks / 1000 != blink / 2)
            gfx_refresh();
        if (wm_dirty || animated() || ticks / 500 != blink) {
            wm_dirty = 0;
            blink = ticks / 500;
            compose();
        }
        u64 took = ticks - start;
        task_sleep(took < FRAME_MS ? FRAME_MS - took : 1);
    }
}

void wm_init(void)
{
    mouse_x = screen_w / 2;
    mouse_y = screen_h / 2;
    wm_add(cur);
    task_spawn("Window manager", manager, NULL, 0, 0);
}
