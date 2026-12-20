/* Textures: pictures a program draws once, away from the screen, then has
 * stretched over walls and floors. A pixel left CLEAR lets what is behind
 * show through. */

#include "k.h"

static u8 dim[4][256];              /* a colour, darkened one to three steps */
static int level;

void tex_init(void)
{
    for (int l = 0; l < 4; l++)
        for (int c = 0; c < 256; c++) {
            int v = c - 32;
            dim[l][c] = c;
            if (v >= 0 && v < 216) {
                int r = v / 36 - l, g = v / 6 % 6 - l, b = v % 6 - l;
                dim[l][c] = 32 + (r < 0 ? 0 : r) * 36 + (g < 0 ? 0 : g) * 6 + (b < 0 ? 0 : b);
            }
        }
}

Tex *tex_new(i64 w, i64 h)
{
    if (w < 1 || h < 1 || w > screen_s || w > 512 || h > 512)
        return NULL;
    Tex *t = kmalloc(sizeof *t);
    u8 *buf = kmalloc((u64)screen_s * h);
    if (!t || !buf) {
        kfree(t);
        kfree(buf);
        return NULL;
    }
    memset(buf, CLEAR, (u64)screen_s * h);
    *t = (Tex){{buf, 0, 0, 0, 0, w, h, NULL}, w, h};
    return t;
}

void tex_free(Tex *t)
{
    if (t) {
        kfree(t->dc.buf);
        kfree(t);
    }
}

void tex_shade(i64 l) { level = l < 0 ? 0 : l > 3 ? 3 : l; }

/* Column u of the texture, stretched from row y over `height` rows, `width` pixels wide. */
void tex_strip(DC *dc, const Tex *t, i64 u, i64 x, i64 y, i64 height, i64 width)
{
    if (!t || height <= 0 || height > 1000000 || width <= 0)
        return;
    i64 x0 = x + dc->ox, x1 = x0 + width, top = y + dc->oy, y0 = top, y1 = top + height;
    if (x0 < dc->x0)
        x0 = dc->x0;
    if (x1 > dc->x1)
        x1 = dc->x1;
    if (y0 < dc->y0)
        y0 = dc->y0;
    if (y1 > dc->y1)
        y1 = dc->y1;
    if (x0 >= x1 || y0 >= y1)
        return;

    u = ((u % t->w) + t->w) % t->w;
    const u8 *src = t->dc.buf + u, *shade = dim[level];
    u64 step = ((u64)t->h << 32) / height, v = (u64)(y0 - top) * step;
    for (i64 py = y0; py < y1; py++, v += step) {
        u8 c = src[(v >> 32) * screen_s];
        if (c == CLEAR)
            continue;
        c = shade[c];
        u8 *p = dc->buf + py * screen_s + x0;
        for (i64 i = x0; i < x1; i++)
            *p++ = c;
        if (dc->rows)
            dc->rows[py] = 1;
    }
}

/* A floor seen in perspective, from row `horizon` down to the bottom of the
 * drawing area. p: where the eye is (x, y), where it looks (x, y), the half
 * width of its view (x, y), all in 1/65536 of a floor square; then the height
 * in pixels of a wall one unit away, and how many times the texture repeats
 * in a square. */
void tex_floor(DC *dc, const Tex *t, const i64 *p, i64 horizon)
{
    if (!t || !p)
        return;
    i64 px = p[0], py = p[1], dx = p[2], dy = p[3], plx = p[4], ply = p[5], scale = p[6], rep = p[7];
    i64 w = dc->x1 - dc->x0;
    if (w <= 0 || scale <= 0 || rep <= 0)
        return;

    for (i64 y = horizon + 1 + dc->oy; y < dc->y1; y++) {
        if (y < dc->y0)
            continue;
        i64 down = y - dc->oy - horizon;
        i64 dist = scale * 32768 / down;                /* how far that row of floor is */
        i64 fx = px + ((dx - plx) * dist >> 16), fy = py + ((dy - ply) * dist >> 16);
        i64 sx = (2 * plx * dist >> 16) / w, sy = (2 * ply * dist >> 16) / w;
        const u8 *shade = dim[dist > 9 * 65536 ? 3 : dist > 6 * 65536 ? 2 : dist > 3 * 65536 ? 1 : 0];
        u8 *out = dc->buf + y * screen_s + dc->x0;
        for (i64 i = 0; i < w; i++, fx += sx, fy += sy) {
            u64 tu = ((u64)(fx * rep) & 0xFFFF) * t->w >> 16, tv = ((u64)(fy * rep) & 0xFFFF) * t->h >> 16;
            u8 c = t->dc.buf[tv * screen_s + tu];
            if (c != CLEAR)
                out[i] = shade[c];
        }
        if (dc->rows)
            dc->rows[y] = 1;
    }
}
