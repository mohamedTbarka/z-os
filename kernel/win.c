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

static Task *grab;                  /* window being moved or resized */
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

/* A layer is as large as the screen, so that a window can be resized freely,
 * and is followed by one byte per row that tells whether the row is in use. */
static void layer_reset(Task *t)
{
    memset(t->layer, CLEAR, screen_w * screen_h);
    memset(t->layer + screen_w * screen_h, 0, screen_h);
}

DC *wm_dc(void)
{
    if (wm_drawing)
        return &draw_dc;

    Task *t = cur;
    if (!t->layer && t->cols) {
        t->layer = kmalloc(screen_w * screen_h + screen_h);
        if (t->layer)
            layer_reset(t);
    }
    layer_dc = (DC){t->layer, 0, 0, 0, 0, 0, 0, NULL};
    if (t->layer) {
        layer_dc.x1 = t->cols * CELL;
        layer_dc.y1 = t->rows * CELL;
        layer_dc.rows = t->layer + screen_w * screen_h;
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
    const u8 *rows = t->layer + screen_w * screen_h;
    int a = clampi(-t->x, 0, t->cols * CELL), b = clampi(screen_w - t->x, 0, t->cols * CELL);

    for (int y = 0; y < t->rows * CELL; y++) {
        int sy = t->y + y;
        if (!rows[y] || sy < 0 || sy >= screen_h)
            continue;
        const u8 *src = t->layer + y * screen_w;
        u8 *dst = screen.buf + sy * screen_w + t->x;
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

static void resize(Task *t, int cols, int rows)
{
    cols = clampi(cols, MIN_COLS, max_cols);
    rows = clampi(rows, MIN_ROWS, max_rows);
    if (cols == t->cols && rows == t->rows)
        return;

    /* Keep the line being typed in view. */
    if (t->cy >= rows) {
        int up = t->cy - rows + 1;
        memmove(t->cells, CELLS(t, up), (max_rows - up) * max_cols * sizeof *t->cells);
        t->cy -= up;
    }
    if (t->cx >= cols)
        t->cx = cols - 1;
    t->cols = cols;
    t->rows = rows;
    wm_dirty = 1;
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

    __asm__ volatile("cli");
    u8 pressed = mouse_pressed;
    mouse_pressed = 0;
    __asm__ volatile("sti");

    if (pressed & 1) {
        Task *t = window_at(x, y);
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
    for (int i = 0; t->title[i] && i < t->cols - 3; i++)
        gfx_char(&screen, t->x + 2 + i * CELL, t->y - TITLE + 2, t->title[i], ink, -1);
    gfx_char(&screen, t->x + w - CELL, t->y - TITLE + 2, 'x', ink, -1);

    for (int r = 0; r < t->rows; r++)
        for (int c = 0; c < t->cols; c++) {
            u16 v = CELLS(t, r)[c];
            gfx_char(&screen, t->x + c * CELL, t->y + r * CELL, v & 0xFF, v >> 8 & 15, v >> 12);
        }
    if (t->layer) {
        layer_show(t);
        for (int r = 0; r < t->rows; r++)           /* keep the text readable on top of it */
            for (int c = 0; c < t->cols; c++) {
                u16 v = CELLS(t, r)[c];
                if ((v & 0xFF) != ' ')
                    gfx_char(&screen, t->x + c * CELL, t->y + r * CELL, v & 0xFF, v >> 8 & 15, -1);
            }
    }
    if (t->cursor && on && ticks / 500 % 2 == 0)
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

static void bar(void)
{
    char text[32];

    gfx_rect(&screen, 0, 0, screen_w, BAR, C_BAR);
    gfx_text(&screen, 4, 1, "Z", 14);
    gfx_text(&screen, 28, 1, "F1 help   F2 new terminal   F3 next window   F4 close", C_DIM);
    ksnprintf(text, sizeof text, "%d MiB free", (i64)(heap_free() >> 20));
    gfx_text(&screen, screen_w - 4 - strlen(text) * CELL, 1, text, C_DIM);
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
    for (int i = 0; i < norder; i++)
        window(order[i]);

    bar();
    arrow(mouse_x, mouse_y);
    gfx_present();
}

static int animated(void)
{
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
