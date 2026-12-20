/* Drawing. Nothing here touches the display directly: everything is drawn
 * into a buffer through a DC, and gfx_present copies the finished frame.
 *
 * The boot loader picks the video mode. On a large one the frame is smaller
 * than the display by a whole factor, and each of its pixels is shown as a
 * square of that many display pixels, so that text stays readable.
 *
 * Under VMware the display can change size later, to fit the window it is
 * shown in: then every buffer is made for the largest frame, CAP_W x CAP_H,
 * and only screen_w and screen_h change. */

#include "k.h"

#define FONT ((const u8 *)0x500)        /* 8x8 ROM font, 256 glyphs, copied by stage 2 */
#define VBEINFO ((const u8 *)0x7400)

#define ONES 0x0101010101010101UL
#define CAP_W 1920                      /* the largest frame, when the display can change */
#define CAP_H 1080
#define DISPLAY_MAX 4096                /* the widest display taken */

static u8 *lfb;
static u64 pitch;
static int stale = 1;                   /* the display may not hold the last frame */
static int zoom, depth;                 /* display pixels per frame pixel; bytes per display pixel */
static int disp_w, disp_h;              /* the display, in its own pixels */
static int resizable;
static u8 *line;                        /* one row of the display, being built */
static u8 *shown;                       /* the frame that is on the display */
static u32 rgb[256];

int screen_w, screen_h;
int screen_s, screen_cap_h;             /* bytes from one row of a buffer to the next; rows in one */
static i64 want_w, want_h;              /* a display size asked for, done by the next frame */
static u64 row_mask[256];               /* a byte of 0xFF for each bit set, leftmost first */

DC screen;

/* 0-15 are the colours programs use, 16 and up belong to the window manager. */
static const u8 palette[][3] = {
    {0x14, 0x17, 0x1D}, {0x3B, 0x6F, 0xD4}, {0x3F, 0x9E, 0x5A}, {0x2F, 0x9A, 0xA8},
    {0xC4, 0x4B, 0x4B}, {0xA2, 0x5F, 0xC0}, {0xC0, 0x8A, 0x3E}, {0xC5, 0xCA, 0xD3},
    {0x5B, 0x63, 0x70}, {0x6E, 0xA3, 0xFF}, {0x7F, 0xD4, 0x8F}, {0x6F, 0xD3, 0xDF},
    {0xF0, 0x7A, 0x7A}, {0xD0, 0x8D, 0xF0}, {0xF0, 0xD0, 0x70}, {0xF4, 0xF6, 0xFA},
    {0x26, 0x2C, 0x38},                 /* 16 desktop */
    {0x2F, 0x4F, 0x8F},                 /* 17 frame of the focused window */
    {0x39, 0x41, 0x4F},                 /* 18 frame of the others */
    {0x9A, 0xA3, 0xB2},                 /* 19 dimmed text */
    {0x1B, 0x1F, 0x27},                 /* 20 top bar */
    {0x00, 0x00, 0x00},                 /* 21 outline of the pointer */
};

/* About 540 rows of frame, whatever the display: 1 display pixel per frame
 * pixel up to 839 lines, 2 up to 1379, ...; more if the frame would not fit
 * in the buffers. */
static int zoom_for(int w, int h)
{
    int z = (h + 240) / 540;
    if (z < 1)
        z = 1;
    while (w / z > CAP_W || h / z > CAP_H)
        z++;
    return z;
}

void gfx_init(void)
{
    int width = *(const u16 *)(VBEINFO + 0x12), height = *(const u16 *)(VBEINFO + 0x14);

    pitch = *(const u16 *)(VBEINFO + 0x10);
    lfb = (u8 *)(u64) * (const u32 *)(VBEINFO + 0x28);
    depth = VBEINFO[0x19] / 8;
    disp_w = width;
    disp_h = height;
    zoom = zoom_for(width, height);
    screen_w = width / zoom;
    screen_h = height / zoom;
    resizable = svga_init();
    screen_s = resizable ? CAP_W : screen_w;
    screen_cap_h = resizable ? CAP_H : screen_h;
    line = kmalloc((u64)(resizable && width < DISPLAY_MAX ? DISPLAY_MAX : width) * 4);
    shown = kmalloc(screen_s * screen_cap_h);
    memset(shown, CLEAR, screen_s * screen_cap_h);  /* no row matches: show them all */

    for (u64 i = 0; i < sizeof palette / sizeof *palette; i++) {
        outb(0x3C8, i);
        outb(0x3C9, palette[i][0] >> 2);
        outb(0x3C9, palette[i][1] >> 2);
        outb(0x3C9, palette[i][2] >> 2);
        rgb[i] = palette[i][0] << 16 | palette[i][1] << 8 | palette[i][2];
    }

    /* 32 to 247: six levels each of red, green and blue, for programs that
       want more than sixteen colours. */
    for (int i = 0; i < 216; i++) {
        int r = i / 36 * 51, g = i / 6 % 6 * 51, b = i % 6 * 51;
        outb(0x3C8, 32 + i);
        outb(0x3C9, r >> 2);
        outb(0x3C9, g >> 2);
        outb(0x3C9, b >> 2);
        rgb[32 + i] = r << 16 | g << 8 | b;
    }

    for (int v = 0; v < 256; v++)
        for (int b = 0; b < 8; b++)
            if (v & (0x80 >> b))
                row_mask[v] |= 0xFFUL << (8 * b);

    screen = (DC){kmalloc(screen_s * screen_cap_h), 0, 0, 0, 0, screen_w, screen_h, NULL};
    memset(screen.buf, 0, screen_s * screen_cap_h);
    gfx_present();
}

/* Ask for the display to be w x h of its own pixels; done by gfx_apply.
 * Returns 0 if the display cannot change size. */
int gfx_resize(i64 w, i64 h)
{
    if (!resizable)
        return 0;
    /* A width of whole groups of 8 pixels: some adapters show other rows askew. */
    want_w = (w < 640 ? 640 : w > DISPLAY_MAX ? DISPLAY_MAX : w) & ~7L;
    want_h = h < 480 ? 480 : h > DISPLAY_MAX ? DISPLAY_MAX : h;
    return 1;
}

/* Called between two frames. Returns 1 if the frame changed size. */
int gfx_apply(void)
{
    i64 w = want_w, h = want_h;
    want_w = want_h = 0;
    if (!w || (w == disp_w && h == disp_h))
        return 0;
    u8 *fb;
    u64 p;
    if (!svga_mode(w, h, &fb, &p))
        return 0;
    lfb = fb;
    pitch = p;
    depth = 4;
    disp_w = w;
    disp_h = h;
    zoom = zoom_for(w, h);
    screen_w = w / zoom;
    screen_h = h / zoom;
    screen.x1 = screen_w;
    screen.y1 = screen_h;
    for (int y = 0; y < h; y++)         /* the edges a whole number of zoom leaves out */
        memset(lfb + (u64)y * pitch, 0, (u64)w * 4);
    svga_update(0, 0, w, h);
    gfx_refresh();
    return 1;
}

static int same(const u8 *a, const u8 *b, int n)
{
    int i = 0;
    for (; i + 8 <= n; i += 8)
        if (*(const u64 *)(a + i) != *(const u64 *)(b + i))
            return 0;
    for (; i < n; i++)
        if (a[i] != b[i])
            return 0;
    return 1;
}

/* Forget what the display holds: the next gfx_present copies every row. */
void gfx_refresh(void)
{
    memset(shown, CLEAR, screen_s * screen_cap_h);
    stale = 1;
}

void gfx_present(void)
{
    u64 bytes = (u64)screen_w * zoom * depth;
    int all = stale, first = -1, last = -1;

    stale = 0;

    for (int y = 0; y < screen_h; y++) {
        const u8 *src = screen.buf + y * screen_s;
        const u8 *row = src;

        /* Most rows are the same from one frame to the next: leave them. */
        if (!all && same(src, shown + y * screen_s, screen_w))
            continue;
        memcpy(shown + y * screen_s, src, screen_w);
        if (first < 0)
            first = y;
        last = y;

        if (depth == 4) {
            u32 *p = (u32 *)line;
            for (int x = 0; x < screen_w; x++)
                for (int i = 0; i < zoom; i++)
                    *p++ = rgb[src[x]];
            row = line;
        } else if (zoom > 1) {
            u8 *p = line;
            for (int x = 0; x < screen_w; x++)
                for (int i = 0; i < zoom; i++)
                    *p++ = src[x];
            row = line;
        }
        for (int i = 0; i < zoom; i++)
            memcpy(lfb + (u64)(y * zoom + i) * pitch, row, bytes);
    }
    if (first >= 0)
        svga_update(0, first * zoom, screen_w * zoom, (last - first + 1) * zoom);
}

void gfx_plot(DC *dc, i64 x, i64 y, i64 c)
{
    x += dc->ox;
    y += dc->oy;
    if (x < dc->x0 || x >= dc->x1 || y < dc->y0 || y >= dc->y1)
        return;
    dc->buf[y * screen_s + x] = c;
    if (dc->rows)
        dc->rows[y] = 1;
}

void gfx_line(DC *dc, i64 x0, i64 y0, i64 x1, i64 y1, i64 c)
{
    i64 dx = x1 > x0 ? x1 - x0 : x0 - x1, sx = x0 < x1 ? 1 : -1;
    i64 dy = y1 > y0 ? y0 - y1 : y1 - y0, sy = y0 < y1 ? 1 : -1;
    i64 err = dx + dy;

    if (dx > 100000 || dy < -100000)
        return;
    for (;;) {
        gfx_plot(dc, x0, y0, c);
        if (x0 == x1 && y0 == y1)
            break;
        i64 e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

void gfx_rect(DC *dc, i64 x, i64 y, i64 w, i64 h, i64 c)
{
    if (w <= 0 || h <= 0 || w > 100000 || h > 100000)
        return;
    i64 x1 = x + dc->ox + w, y1 = y + dc->oy + h;
    x += dc->ox;
    y += dc->oy;
    if (x < dc->x0)
        x = dc->x0;
    if (y < dc->y0)
        y = dc->y0;
    if (x1 > dc->x1)
        x1 = dc->x1;
    if (y1 > dc->y1)
        y1 = dc->y1;
    if (x >= x1)
        return;
    for (; y < y1; y++) {
        memset(dc->buf + y * screen_s + x, c, x1 - x);
        if (dc->rows)
            dc->rows[y] = 1;
    }
}

/* A filled triangle: for every row, from its leftmost edge to its rightmost. */
void gfx_tri(DC *dc, i64 x0, i64 y0, i64 x1, i64 y1, i64 x2, i64 y2, i64 c)
{
    i64 t;
    if (y1 < y0) { t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t; }
    if (y2 < y0) { t = x0; x0 = x2; x2 = t; t = y0; y0 = y2; y2 = t; }
    if (y2 < y1) { t = x1; x1 = x2; x2 = t; t = y1; y1 = y2; y2 = t; }
    if (y2 - y0 > 100000 || x0 < -100000 || x0 > 100000 || x1 < -100000 || x1 > 100000 || x2 < -100000 || x2 > 100000)
        return;
    if (y0 == y2) {
        i64 lo = x0 < x1 ? (x0 < x2 ? x0 : x2) : (x1 < x2 ? x1 : x2);
        i64 hi = x0 > x1 ? (x0 > x2 ? x0 : x2) : (x1 > x2 ? x1 : x2);
        gfx_rect(dc, lo, y0, hi - lo + 1, 1, c);
        return;
    }
    i64 top = y0 + dc->oy < dc->y0 ? dc->y0 - dc->oy : y0;
    i64 bottom = y2 + dc->oy >= dc->y1 ? dc->y1 - dc->oy - 1 : y2;
    for (i64 y = top; y <= bottom; y++) {
        /* Rounded to the nearest pixel, so neighbours that share an edge meet. */
        i64 a = x0 + ((x2 - x0) * (y - y0) * 2 + (y2 - y0)) / (2 * (y2 - y0)), b;
        if (y < y1 || y1 == y2)
            b = y1 == y0 ? x1 : x0 + ((x1 - x0) * (y - y0) * 2 + (y1 - y0)) / (2 * (y1 - y0));
        else
            b = x1 + ((x2 - x1) * (y - y1) * 2 + (y2 - y1)) / (2 * (y2 - y1));
        if (a > b) { t = a; a = b; b = t; }
        gfx_rect(dc, a, y, b - a + 1, 1, c);
    }
}

void gfx_circle(DC *dc, i64 x, i64 y, i64 r, i64 c)
{
    if (r < 0 || r > 1000)
        return;
    for (i64 dy = -r; dy <= r; dy++) {
        i64 dx = 0;
        while ((dx + 1) * (dx + 1) + dy * dy <= r * r)
            dx++;
        gfx_rect(dc, x - dx, y + dy, 2 * dx + 1, 1, c);
    }
}

void gfx_char(DC *dc, i64 x, i64 y, int ch, int fg, int bg)
{
    const u8 *glyph = FONT + (ch & 255) * 8;
    i64 px = x + dc->ox, py = y + dc->oy;

    if (px >= dc->x0 && px + CELL <= dc->x1 && py >= dc->y0 && py + CELL <= dc->y1 && bg >= 0) {
        /* Fully visible: a row of the glyph is eight pixels, written at once. */
        u8 *p = dc->buf + py * screen_s + px;
        u64 ink = (u8)fg * ONES, paper = (u8)bg * ONES;
        for (int r = 0; r < 8; r++, p += screen_s)
            *(u64 *)p = (ink & row_mask[glyph[r]]) | (paper & ~row_mask[glyph[r]]);
        return;
    }
    for (int r = 0; r < 8; r++)
        for (int b = 0; b < 8; b++) {
            if (glyph[r] & (0x80 >> b))
                gfx_plot(dc, x + b, y + r, fg);
            else if (bg >= 0)
                gfx_plot(dc, x + b, y + r, bg);
        }
}

void gfx_text(DC *dc, i64 x, i64 y, const char *s, int fg)
{
    for (; *s; s++, x += CELL)
        gfx_char(dc, x, y, *s, fg, -1);
}
