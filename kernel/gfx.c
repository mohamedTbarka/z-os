/* 640x480 in 16 colours on a linear framebuffer, and the text console on top. */

#include "k.h"

#define W 640
#define H 480
#define COLS 80
#define ROWS 60
#define FONT ((const u8 *)0x500)        /* 8x8 ROM font copied by stage 2 */
#define VBEINFO ((const u8 *)0x7400)

static u8 *lfb;
static u64 pitch;
static int cx, cy;
static u8 fg = 7, bg = 0;

static const u8 palette[16][3] = {
    {0x00, 0x00, 0x00}, {0x00, 0x00, 0xAA}, {0x00, 0xAA, 0x00}, {0x00, 0xAA, 0xAA},
    {0xAA, 0x00, 0x00}, {0xAA, 0x00, 0xAA}, {0xAA, 0x55, 0x00}, {0xAA, 0xAA, 0xAA},
    {0x55, 0x55, 0x55}, {0x55, 0x55, 0xFF}, {0x55, 0xFF, 0x55}, {0x55, 0xFF, 0xFF},
    {0xFF, 0x55, 0x55}, {0xFF, 0x55, 0xFF}, {0xFF, 0xFF, 0x55}, {0xFF, 0xFF, 0xFF},
};

void gfx_init(void)
{
    pitch = *(const u16 *)(VBEINFO + 0x10);
    lfb = (u8 *)(u64) * (const u32 *)(VBEINFO + 0x28);

    for (int i = 0; i < 16; i++) {
        outb(0x3C8, i);
        outb(0x3C9, palette[i][0] >> 2);
        outb(0x3C9, palette[i][1] >> 2);
        outb(0x3C9, palette[i][2] >> 2);
    }
    gfx_clear();
}

void gfx_clear(void)
{
    for (int y = 0; y < H; y++)
        memset(lfb + y * pitch, bg, W);
    cx = cy = 0;
}

void gfx_plot(i64 x, i64 y, i64 c)
{
    if ((u64)x < W && (u64)y < H)
        lfb[y * pitch + x] = c & 15;
}

void gfx_line(i64 x0, i64 y0, i64 x1, i64 y1, i64 c)
{
    i64 dx = x1 > x0 ? x1 - x0 : x0 - x1, sx = x0 < x1 ? 1 : -1;
    i64 dy = y1 > y0 ? y0 - y1 : y1 - y0, sy = y0 < y1 ? 1 : -1;
    i64 err = dx + dy;

    if (dx > 100000 || dy < -100000)
        return;
    for (;;) {
        gfx_plot(x0, y0, c);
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

void gfx_rect(i64 x, i64 y, i64 w, i64 h, i64 c)
{
    i64 x1 = x + w, y1 = y + h;
    if (x < 0)
        x = 0;
    if (y < 0)
        y = 0;
    if (x1 > W)
        x1 = W;
    if (y1 > H)
        y1 = H;
    for (; y < y1; y++)
        if (x < x1)
            memset(lfb + y * pitch + x, c & 15, x1 - x);
}

void gfx_circle(i64 x, i64 y, i64 r, i64 c)
{
    if (r < 0 || r > 1000)
        return;
    for (i64 dy = -r; dy <= r; dy++)
        for (i64 dx = -r; dx <= r; dx++)
            if (dx * dx + dy * dy <= r * r)
                gfx_plot(x + dx, y + dy, c);
}

static void draw_cell(int col, int row, u8 ch)
{
    const u8 *glyph = FONT + (ch & 127) * 8;
    u8 *p = lfb + row * 8 * pitch + col * 8;
    for (int y = 0; y < 8; y++, p += pitch)
        for (int x = 0; x < 8; x++)
            p[x] = glyph[y] & (0x80 >> x) ? fg : bg;
}

static void newline(void)
{
    cx = 0;
    if (++cy < ROWS)
        return;
    cy = ROWS - 1;
    memmove(lfb, lfb + 8 * pitch, (H - 8) * pitch);
    for (int y = H - 8; y < H; y++)
        memset(lfb + y * pitch, bg, W);
}

void con_putc(char c)
{
    switch (c) {
    case '\n':
        serial_putc('\r');
        serial_putc('\n');
        newline();
        return;
    case '\r':
        serial_putc('\r');
        cx = 0;
        return;
    case '\b':
        if (cx > 0) {
            cx--;
        } else if (cy > 0) {
            cy--;
            cx = COLS - 1;
        } else {
            return;
        }
        serial_putc('\b');
        serial_putc(' ');
        serial_putc('\b');
        draw_cell(cx, cy, ' ');
        return;
    case '\t':
        do
            con_putc(' ');
        while (cx & 3);
        return;
    }
    serial_putc(c);
    draw_cell(cx, cy, c);
    if (++cx >= COLS)
        newline();
}

void con_color(i64 f, i64 b)
{
    fg = f & 15;
    bg = b & 15;
}

void con_goto(i64 col, i64 row)
{
    if (col >= 0 && col < COLS && row >= 0 && row < ROWS) {
        cx = col;
        cy = row;
    }
}

void con_cursor(int on)
{
    for (int y = 6; y < 8; y++)
        memset(lfb + (cy * 8 + y) * pitch + cx * 8, on ? fg : bg, 8);
}
