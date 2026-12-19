/* PDF: what a document says, for Azima to recite.
 *
 * Not a renderer. It finds the objects of the file, decompresses the streams
 * (inflate, written here), follows the pages, and plays each page's content
 * stream just far enough to know where every letter falls: the text matrix,
 * the fonts and their widths, and the map from their codes to Unicode. The
 * letters are gathered into lines in the order the page draws them, and come
 * out in code page 437, the characters of Z's font, accents included.
 *
 * The objects are found by reading the whole file for "N G obj", not through
 * the cross-reference table: a file whose table is wrong still opens, and a
 * later version of an object replaces an earlier one. Objects inside object
 * streams are added afterwards.
 *
 * There is no floating point in the kernel: numbers are fixed point, 1.0 is
 * FX. The file is not trusted: every read is bounded by the buffer it is in. */

#include "pdf.h"

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef long i64;
typedef unsigned long u64;

/* In the kernel these come from lib.c and heap.c; tests/pdf_test.c brings its own. */
void *kmalloc(u64 n);
void kfree(void *p);
void *memcpy(void *d, const void *s, u64 n);
void *memset(void *d, int c, u64 n);
int memcmp(const void *a, const void *b, u64 n);

#define FX 65536L
#define INT64_MAX_ 0x7FFFFFFFFFFFFFFFL
#define MAX_OBJ (1L << 22)
#define MAX_OUT (256L << 20)            /* what one stream may inflate to */

static const char *err;

const char *pdf_error(void) { return err ? err : ""; }

static i64 slen(const char *s)
{
    i64 n = 0;
    while (s[n])
        n++;
    return n;
}

/* a * b in fixed point, on 128 bits, held within +-2^62: a hostile
 * file that multiplies matrices without end gets large numbers, not undefined
 * behaviour. */
static i64 fmul(i64 a, i64 b)
{
    __int128 r = (__int128)a * b >> 16;
    const i64 big = (i64)1 << 62;
    return r > big ? big : r < -big ? -big : (i64)r;
}
static i64 iabs(i64 a) { return a < 0 ? -a : a; }
static i64 clamp(i64 a, i64 m) { return a > m ? m : a < -m ? -m : a; }
/* a + b, held at the ends instead of wrapping round */
static i64 sadd(i64 a, i64 b)
{
    i64 r;
    return __builtin_add_overflow(a, b, &r) ? (b > 0 ? INT64_MAX_ : -INT64_MAX_) : r;
}

/* ---- buffers that grow ---- */

typedef struct {
    u8 *p;
    i64 n, cap;
} Buf;

static int room(Buf *b, i64 more)
{
    if (b->n + more <= b->cap)
        return 1;
    i64 cap = b->cap ? b->cap * 2 : 4096;
    while (cap < b->n + more)
        cap *= 2;
    u8 *q = kmalloc(cap);
    if (!q)
        return 0;
    if (b->p) {
        memcpy(q, b->p, b->n);
        kfree(b->p);
    }
    b->p = q;
    b->cap = cap;
    return 1;
}

static void add(Buf *b, const void *s, i64 n)
{
    if (n > 0 && room(b, n)) {
        memcpy(b->p + b->n, s, n);
        b->n += n;
    }
}

static void add1(Buf *b, int c)
{
    if (room(b, 1))
        b->p[b->n++] = c;
}

static void drop(Buf *b)
{
    if (b->p)
        kfree(b->p);
    b->p = 0;
    b->n = b->cap = 0;
}

/* ---- inflate (RFC 1950 and 1951) ---- */

typedef struct {
    u16 count[16], sym[288];
} Huff;

typedef struct {
    const u8 *s, *e;
    u32 bit, nbit;
    int bad;
    Buf *out;
} Inf;

static int bits(Inf *z, int n)
{
    while (z->nbit < (u32)n) {
        if (z->s >= z->e) {
            z->bad = 1;
            return 0;
        }
        z->bit |= (u32)*z->s++ << z->nbit;
        z->nbit += 8;
    }
    int v = z->bit & ((1u << n) - 1);
    z->bit >>= n;
    z->nbit -= n;
    return v;
}

static void huff(Huff *h, const u8 *len, int n)
{
    u16 offs[16];
    memset(h->count, 0, sizeof h->count);
    for (int i = 0; i < n; i++)
        h->count[len[i]]++;
    h->count[0] = 0;
    offs[1] = 0;
    for (int i = 1; i < 15; i++)
        offs[i + 1] = offs[i] + h->count[i];
    for (int i = 0; i < n; i++)
        if (len[i])
            h->sym[offs[len[i]]++] = i;
}

static int decode(Inf *z, const Huff *h)
{
    int code = 0, first = 0, index = 0;
    for (int len = 1; len < 16; len++) {
        code |= bits(z, 1);
        if (z->bad)
            return -1;
        int count = h->count[len];
        if (code - count < first)
            return h->sym[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    z->bad = 1;
    return -1;
}

static const u16 lbase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                              35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const u8 lext[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
                            3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const u16 dbase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385,
                              513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
static const u8 dext[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7,
                            8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

static int codes(Inf *z, const Huff *lit, const Huff *dist)
{
    for (;;) {
        int s = decode(z, lit);
        if (s < 0)
            return -1;
        if (s < 256) {
            add1(z->out, s);
            continue;
        }
        if (s == 256)
            return 0;
        s -= 257;
        if (s >= 29)
            return -1;
        int len = lbase[s] + bits(z, lext[s]);
        int d = decode(z, dist);
        if (d < 0 || d >= 30)
            return -1;
        i64 back = dbase[d] + bits(z, dext[d]);
        if (z->bad || back > z->out->n || z->out->n + len > MAX_OUT || !room(z->out, len))
            return -1;
        u8 *o = z->out->p;
        for (int i = 0; i < len; i++, z->out->n++)
            o[z->out->n] = o[z->out->n - back];
    }
}

/* Whatever came out before a cut or a fault is kept: half a page beats none. */
static void inflate(const u8 *s, i64 n, Buf *out)
{
    static const u8 order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    Inf z = {s, s + n, 0, 0, 0, out};
    Huff *h = kmalloc(sizeof(Huff) * 2);
    u8 *len = kmalloc(320);
    if (!h || !len)
        goto done;
    if (n >= 2 && (s[0] & 0x0F) == 8 && ((s[0] << 8) | s[1]) % 31 == 0)
        z.s += 2;                       /* the zlib header */
    for (int last = 0; !last && !z.bad;) {
        last = bits(&z, 1);
        int type = bits(&z, 2);
        if (z.bad)
            break;
        if (type == 0) {
            z.bit = z.nbit = 0;
            if (z.e - z.s < 4)
                break;
            u32 l = z.s[0] | z.s[1] << 8;
            z.s += 4;
            if (l > (u64)(z.e - z.s))
                l = z.e - z.s;
            add(out, z.s, l);
            z.s += l;
            continue;
        }
        if (type == 1) {
            int i = 0;
            for (; i < 144; i++) len[i] = 8;
            for (; i < 256; i++) len[i] = 9;
            for (; i < 280; i++) len[i] = 7;
            for (; i < 288; i++) len[i] = 8;
            huff(&h[0], len, 288);
            for (i = 0; i < 30; i++) len[i] = 5;
            huff(&h[1], len, 30);
        } else if (type == 2) {
            int nlen = bits(&z, 5) + 257, ndist = bits(&z, 5) + 1, ncode = bits(&z, 4) + 4;
            if (nlen > 286 || ndist > 30)
                break;
            memset(len, 0, 320);
            for (int i = 0; i < ncode; i++)
                len[order[i]] = bits(&z, 3);
            huff(&h[0], len, 19);
            for (int i = 0; i < nlen + ndist && !z.bad;) {
                int sym = decode(&z, &h[0]), rep, val = 0;
                if (sym < 0)
                    break;
                if (sym < 16) {
                    len[i++] = sym;
                    continue;
                }
                if (sym == 16) {
                    if (!i) { z.bad = 1; break; }
                    val = len[i - 1];
                    rep = 3 + bits(&z, 2);
                } else if (sym == 17) {
                    rep = 3 + bits(&z, 3);
                } else {
                    rep = 11 + bits(&z, 7);
                }
                if (i + rep > nlen + ndist) { z.bad = 1; break; }
                while (rep--)
                    len[i++] = val;
            }
            if (z.bad)
                break;
            huff(&h[0], len, nlen);
            huff(&h[1], len + nlen, ndist);
        } else {
            break;
        }
        if (codes(&z, &h[0], &h[1]))
            break;
    }
done:
    if (h)
        kfree(h);
    if (len)
        kfree(len);
}

/* PNG predictors, which cross-reference and object streams often use. */
static void unpredict(Buf *b, i64 colors, i64 bpc, i64 columns)
{
    i64 bpp = colors * bpc / 8, row = (columns * colors * bpc + 7) / 8;
    if (bpp < 1)
        bpp = 1;
    if (row < 1 || row > (1 << 20))
        return;
    i64 rows = b->n / (row + 1), o = 0;
    u8 *prev = kmalloc(row);
    if (!prev)
        return;
    memset(prev, 0, row);
    for (i64 r = 0; r < rows; r++) {
        u8 *in = b->p + r * (row + 1), f = in[0];
        u8 *cur = in + 1;
        for (i64 i = 0; i < row; i++) {
            int a = i >= bpp ? cur[i - bpp] : 0, up = prev[i], c = i >= bpp ? prev[i - bpp] : 0, v = cur[i];
            if (f == 1) v += a;
            else if (f == 2) v += up;
            else if (f == 3) v += (a + up) / 2;
            else if (f == 4) {
                int p = a + up - c, pa = p > a ? p - a : a - p, pb = p > up ? p - up : up - p, pc = p > c ? p - c : c - p;
                v += pa <= pb && pa <= pc ? a : pb <= pc ? up : c;
            }
            cur[i] = v;
        }
        memcpy(prev, cur, row);
        for (i64 i = 0; i < row; i++)
            b->p[o + i] = cur[i];
        o += row;
    }
    b->n = o;
    kfree(prev);
}

static int hexv(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void unhex(const u8 *s, i64 n, Buf *out)
{
    int hi = -1;
    for (i64 i = 0; i < n && s[i] != '>'; i++) {
        int v = hexv(s[i]);
        if (v < 0)
            continue;
        if (hi < 0)
            hi = v;
        else {
            add1(out, hi << 4 | v);
            hi = -1;
        }
    }
    if (hi >= 0)
        add1(out, hi << 4);
}

static void un85(const u8 *s, i64 n, Buf *out)
{
    u32 v = 0;
    int k = 0;
    for (i64 i = 0; i < n; i++) {
        int c = s[i];
        if (c == '~')
            break;
        if (c == 'z' && k == 0) {
            add(out, "\0\0\0\0", 4);
            continue;
        }
        if (c < '!' || c > 'u')
            continue;
        v = v * 85 + (c - '!');
        if (++k == 5) {
            u8 b[4] = {v >> 24, v >> 16, v >> 8, v};
            add(out, b, 4);
            v = 0;
            k = 0;
        }
    }
    if (k > 1) {
        for (int i = k; i < 5; i++)
            v = v * 85 + 84;
        u8 b[4] = {v >> 24, v >> 16, v >> 8, v};
        add(out, b, k - 1);
    }
}

/* ---- reading PDF values ---- */

enum { V_NONE, V_NUM, V_NAME, V_STR, V_HEX, V_ARR, V_DICT, V_REF, V_KW, V_BOOL, V_NULL };

/* A value read from a buffer. For a name, a string or a keyword, p and n are
 * its bytes (strings still escaped); for an array or a dictionary, its whole
 * text, brackets included. e is the end of the buffer it lies in, so that a
 * dictionary can be followed to its stream. */
typedef struct {
    int t, isint;
    i64 num, obj;
    const u8 *p, *e;
    i64 n;
} Val;

typedef struct {
    const u8 *s, *e;
} Lex;

static int is_ws(int c) { return c == 0 || c == 9 || c == 10 || c == 12 || c == 13 || c == 32; }

static int is_delim(int c)
{
    return c == '(' || c == ')' || c == '<' || c == '>' || c == '[' || c == ']' ||
           c == '{' || c == '}' || c == '/' || c == '%';
}

static void skip_ws(Lex *l)
{
    while (l->s < l->e) {
        if (is_ws(*l->s))
            l->s++;
        else if (*l->s == '%')
            while (l->s < l->e && *l->s != 10 && *l->s != 13)
                l->s++;
        else
            break;
    }
}

static int number(Lex *l, Val *v)
{
    const u8 *s = l->s;
    int neg = 0, dot = 0, any = 0;
    i64 ip = 0, fp = 0, fd = 1;
    if (s < l->e && (*s == '+' || *s == '-'))
        neg = *s++ == '-';
    while (s < l->e && ((*s >= '0' && *s <= '9') || (*s == '.' && !dot))) {
        if (*s == '.')
            dot = 1;
        else if (!dot) {
            if (ip < 100000000000L)
                ip = ip * 10 + *s - '0';
            any = 1;
        } else {
            if (fd < 1000000) {
                fp = fp * 10 + *s - '0';
                fd *= 10;
            }
            any = 1;
        }
        s++;
    }
    if (!any)
        return 0;
    i64 x = ip * FX + fp * FX / fd;
    v->t = V_NUM;
    v->num = neg ? -x : x;
    v->isint = !dot;
    v->p = l->s;
    v->n = s - l->s;
    l->s = s;
    return 1;
}

static int is_kw(const Val *v, const char *k)
{
    i64 n = slen(k);
    return v->t == V_KW && v->n == n && !memcmp(v->p, k, n);
}

static int is_name(const Val *v, const char *k)
{
    i64 n = slen(k);
    return v->t == V_NAME && v->n == n && !memcmp(v->p, k, n);
}

/* One value; 0 at the end, or at a closing bracket the caller must handle. */
static int value(Lex *l, Val *v, int depth)
{
    for (;;) {
        skip_ws(l);
        memset(v, 0, sizeof *v);
        v->e = l->e;
        if (l->s >= l->e || depth > 48)
            return 0;
        const u8 *start = l->s;
        int c = *l->s;
        if (c == '/') {
            l->s++;
            v->p = l->s;
            while (l->s < l->e && !is_ws(*l->s) && !is_delim(*l->s))
                l->s++;
            v->t = V_NAME;
            v->n = l->s - v->p;
            return 1;
        }
        if (c == '(') {
            int nest = 0;
            v->p = ++l->s;
            while (l->s < l->e) {
                if (*l->s == '\\') {
                    l->s += l->s + 1 < l->e ? 2 : 1;
                    continue;
                }
                if (*l->s == '(')
                    nest++;
                else if (*l->s == ')' && !nest--)
                    break;
                l->s++;
            }
            v->t = V_STR;
            v->n = l->s - v->p;
            if (l->s < l->e)
                l->s++;
            return 1;
        }
        if (c == '<' && l->s + 1 < l->e && l->s[1] == '<') {
            l->s += 2;
            for (;;) {
                skip_ws(l);
                if (l->s >= l->e)
                    break;
                if (l->s + 1 < l->e && l->s[0] == '>' && l->s[1] == '>') {
                    l->s += 2;
                    break;
                }
                Val x;
                if (!value(l, &x, depth + 1) && l->s < l->e)
                    l->s++;
            }
            v->t = V_DICT;
            v->p = start;
            v->n = l->s - start;
            v->e = l->e;
            return 1;
        }
        if (c == '<') {
            v->p = ++l->s;
            while (l->s < l->e && *l->s != '>')
                l->s++;
            v->t = V_HEX;
            v->n = l->s - v->p;
            if (l->s < l->e)
                l->s++;
            return 1;
        }
        if (c == '[') {
            l->s++;
            for (;;) {
                skip_ws(l);
                if (l->s >= l->e)
                    break;
                if (*l->s == ']') {
                    l->s++;
                    break;
                }
                Val x;
                if (!value(l, &x, depth + 1) && l->s < l->e)
                    l->s++;
            }
            v->t = V_ARR;
            v->p = start;
            v->n = l->s - start;
            v->e = l->e;
            return 1;
        }
        if (c == ']' || c == '>' || c == ')')
            return 0;
        if (c == '{' || c == '}') {
            l->s++;
            continue;
        }
        if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.') {
            if (!number(l, v)) {
                l->s++;
                continue;
            }
            if (v->isint && v->num >= 0) {     /* "12 0 R" is a reference */
                Lex k = *l;
                Val g;
                skip_ws(&k);
                if (number(&k, &g) && g.isint && g.num >= 0) {
                    skip_ws(&k);
                    if (k.s < k.e && *k.s == 'R' && (k.s + 1 >= k.e || is_ws(k.s[1]) || is_delim(k.s[1]))) {
                        v->t = V_REF;
                        v->obj = v->num / FX;
                        l->s = k.s + 1;
                    }
                }
            }
            return 1;
        }
        v->p = l->s;
        while (l->s < l->e && !is_ws(*l->s) && !is_delim(*l->s))
            l->s++;
        v->n = l->s - v->p;
        if (!v->n) {
            l->s++;
            continue;
        }
        v->t = V_KW;
        if (is_kw(v, "true") || is_kw(v, "false")) {
            v->num = is_kw(v, "true");
            v->t = V_BOOL;
        } else if (is_kw(v, "null")) {
            v->t = V_NULL;
        }
        return 1;
    }
}

/* The inside of an array, to walk with value(). */
static Lex inside(const Val *a)
{
    Lex l = {a->p + 1, a->p + a->n};
    if (l.e > l.s && l.e[-1] == ']')
        l.e--;
    return l;
}

/* out is V_NONE when the key is missing, never left as it was: callers test
 * it with is_name() whether or not it was found. */
static int dict_get(const Val *d, const char *key, Val *out)
{
    Val dict = *d;                      /* d may be out */
    d = &dict;
    *out = (Val){0};
    if (d->t != V_DICT)
        return 0;
    Lex l = {d->p + 2, d->p + d->n};
    i64 kn = slen(key);
    for (int guard = 0; guard < 4096; guard++) {
        Val k, v;
        skip_ws(&l);
        if (l.s + 1 >= l.e || (l.s[0] == '>' && l.s[1] == '>'))
            return 0;
        if (!value(&l, &k, 0)) {
            if (l.s >= l.e)
                return 0;
            l.s++;
            continue;
        }
        if (k.t != V_NAME)
            continue;
        if (!value(&l, &v, 0))
            continue;
        if (k.n == kn && !memcmp(k.p, key, kn)) {
            v.e = d->e;
            *out = v;
            return 1;
        }
    }
    return 0;
}

/* String bytes, escapes undone. */
static void unstr(const Val *v, Buf *out)
{
    if (v->t == V_HEX) {
        unhex(v->p, v->n, out);
        return;
    }
    if (v->t != V_STR)
        return;
    const u8 *s = v->p, *e = v->p + v->n;
    while (s < e) {
        int c = *s++;
        if (c != '\\') {
            add1(out, c);
            continue;
        }
        if (s >= e)
            break;
        c = *s++;
        if (c == 'n') add1(out, 10);
        else if (c == 'r') add1(out, 13);
        else if (c == 't') add1(out, 9);
        else if (c == 'b') add1(out, 8);
        else if (c == 'f') add1(out, 12);
        else if (c == 13) { if (s < e && *s == 10) s++; }
        else if (c == 10) { }
        else if (c >= '0' && c <= '7') {
            int o = c - '0';
            for (int k = 0; k < 2 && s < e && *s >= '0' && *s <= '7'; k++)
                o = o * 8 + *s++ - '0';
            add1(out, o);
        } else add1(out, c);
    }
}

/* ---- the document ---- */

typedef struct {
    const u8 *p, *e;
} Loc;

typedef struct {
    Val dict, res;
} Page;

struct Pdf {
    const u8 *data;
    i64 n;
    Loc *obj;
    i64 nobj;
    u8 **keep;                          /* decoded object streams, alive as long as the document */
    i64 nkeep, capkeep;
    Val root, info;
    Page *page;
    i64 npage, cappage;
    i64 walked;                         /* nodes of the page tree visited: a tree that loops stops */
};

static int set_obj(Pdf *p, i64 num, const u8 *s, const u8 *e, int replace)
{
    if (num < 0 || num >= MAX_OBJ)
        return 0;
    if (num >= p->nobj) {
        i64 n = p->nobj ? p->nobj : 256;
        while (n <= num)
            n *= 2;
        Loc *o = kmalloc(n * sizeof *o);
        if (!o)
            return 0;
        memset(o, 0, n * sizeof *o);
        if (p->obj) {
            memcpy(o, p->obj, p->nobj * sizeof *o);
            kfree(p->obj);
        }
        p->obj = o;
        p->nobj = n;
    }
    if (p->obj[num].p && !replace)
        return 1;
    p->obj[num].p = s;
    p->obj[num].e = e;
    return 1;
}

static int resolve(Pdf *p, Val *v)
{
    for (int k = 0; k < 32 && v->t == V_REF; k++) {
        if (v->obj < 0 || v->obj >= p->nobj || !p->obj[v->obj].p) {
            v->t = V_NULL;
            return 0;
        }
        Lex l = {p->obj[v->obj].p, p->obj[v->obj].e};
        if (!value(&l, v, 0)) {
            v->t = V_NULL;
            return 0;
        }
    }
    return v->t != V_NULL && v->t != V_REF;
}

static int get(Pdf *p, const Val *d, const char *key, Val *out)
{
    return dict_get(d, key, out) && resolve(p, out);
}

static i64 get_int(Pdf *p, const Val *d, const char *key, i64 def)
{
    Val v;
    return get(p, d, key, &v) && v.t == V_NUM ? v.num / FX : def;
}

static void filter(Pdf *p, const Val *name, const Val *parms, Buf *in, Buf *out)
{
    if (is_name(name, "FlateDecode") || is_name(name, "Fl")) {
        inflate(in->p, in->n, out);
        if (parms && parms->t == V_DICT && get_int(p, parms, "Predictor", 1) >= 10)
            unpredict(out, get_int(p, parms, "Colors", 1), get_int(p, parms, "BitsPerComponent", 8),
                      get_int(p, parms, "Columns", 1));
    } else if (is_name(name, "ASCIIHexDecode") || is_name(name, "AHx")) {
        unhex(in->p, in->n, out);
    } else if (is_name(name, "ASCII85Decode") || is_name(name, "A85")) {
        un85(in->p, in->n, out);
    }
    /* Anything else (images, mostly) gives nothing: there is no text in it. */
}

/* The stream after a dictionary, decoded. 0 if there is none. */
static int stream(Pdf *p, const Val *d, Buf *out)
{
    if (d->t != V_DICT)
        return 0;
    Lex l = {d->p + d->n, d->e};
    skip_ws(&l);
    if (l.e - l.s < 6 || memcmp(l.s, "stream", 6))
        return 0;
    l.s += 6;
    if (l.s < l.e && *l.s == 13)
        l.s++;
    if (l.s < l.e && *l.s == 10)
        l.s++;
    const u8 *s = l.s;
    i64 n = get_int(p, d, "Length", -1);
    if (n < 0 || n > l.e - s || l.e - (s + n) < 9) {
        n = -1;
    } else {
        Lex k = {s + n, l.e};
        skip_ws(&k);
        if (k.e - k.s < 9 || memcmp(k.s, "endstream", 9))
            n = -1;
    }
    if (n < 0) {                        /* a wrong /Length: look for the end */
        n = 0;
        while (s + n + 9 <= l.e && memcmp(s + n, "endstream", 9))
            n++;
        while (n > 0 && (s[n - 1] == 10 || s[n - 1] == 13))
            n--;
    }
    Buf cur = {0}, next = {0};
    add(&cur, s, n);
    Val f, parms;
    int has_parms = get(p, d, "DecodeParms", &parms);
    if (get(p, d, "Filter", &f)) {
        if (f.t == V_NAME) {
            filter(p, &f, has_parms ? &parms : 0, &cur, &next);
            drop(&cur);
            cur = next;
        } else if (f.t == V_ARR) {
            Lex a = inside(&f), pa = has_parms && parms.t == V_ARR ? inside(&parms) : (Lex){0, 0};
            Val one, pone;
            while (value(&a, &one, 0)) {
                int hp = pa.s && value(&pa, &pone, 0) && resolve(p, &pone) && pone.t == V_DICT;
                resolve(p, &one);
                memset(&next, 0, sizeof next);
                filter(p, &one, hp ? &pone : 0, &cur, &next);
                drop(&cur);
                cur = next;
            }
        }
    }
    *out = cur;
    return 1;
}

/* The buffer lives as long as the document; 0 when it could not be kept
 * (then it is already freed). */
static int keep(Pdf *p, u8 *b)
{
    if (p->nkeep == p->capkeep) {
        i64 n = p->capkeep ? p->capkeep * 2 : 16;
        u8 **k = kmalloc(n * sizeof *k);
        if (!k) {
            kfree(b);
            return 0;
        }
        if (p->keep) {
            memcpy(k, p->keep, p->nkeep * sizeof *k);
            kfree(p->keep);
        }
        p->keep = k;
        p->capkeep = n;
    }
    p->keep[p->nkeep++] = b;
    return 1;
}

/* Every "N G obj" in the file; a later one wins, as in an incremental update. */
static void find_objects(Pdf *p)
{
    const u8 *d = p->data;
    i64 n = p->n;
    for (i64 i = 1; i + 3 <= n; i++) {
        if (d[i] != 'o' || d[i + 1] != 'b' || d[i + 2] != 'j')
            continue;
        if (i + 3 < n && !is_ws(d[i + 3]) && !is_delim(d[i + 3]))
            continue;
        i64 j = i - 1;
        if (!is_ws(d[j]))
            continue;
        while (j >= 0 && is_ws(d[j]))
            j--;
        i64 end = j;
        while (j >= 0 && d[j] >= '0' && d[j] <= '9')
            j--;
        if (j == end || j < 0 || !is_ws(d[j]))
            continue;
        while (j >= 0 && is_ws(d[j]))
            j--;
        end = j;
        while (j >= 0 && d[j] >= '0' && d[j] <= '9')
            j--;
        if (j == end || end - j > 8 || (j >= 0 && !is_ws(d[j]) && !is_delim(d[j])))
            continue;
        i64 num = 0;
        for (i64 k = j + 1; k <= end; k++)
            num = num * 10 + d[k] - '0';
        set_obj(p, num, d + i + 3, d + n, 1);
        i += 2;
    }
}

/* Objects kept in object streams, where nothing else defines them. */
static void object_streams(Pdf *p)
{
    i64 n = p->nobj;
    for (i64 i = 0; i < n; i++) {
        if (!p->obj[i].p || p->obj[i].e != p->data + p->n)
            continue;
        Lex l = {p->obj[i].p, p->obj[i].e};
        Val d, t;
        if (!value(&l, &d, 0) || d.t != V_DICT || !dict_get(&d, "Type", &t) || !is_name(&t, "ObjStm"))
            continue;
        i64 count = get_int(p, &d, "N", 0), first = get_int(p, &d, "First", 0);
        Buf b = {0};
        if (!stream(p, &d, &b) || !b.p || first < 0 || first > b.n) {
            drop(&b);
            continue;
        }
        if (!keep(p, b.p))
            continue;
        Lex h = {b.p, b.p + first};
        for (i64 k = 0; k < count && k < 100000; k++) {
            Val on, off;
            if (!value(&h, &on, 0) || !value(&h, &off, 0) || on.t != V_NUM || off.t != V_NUM)
                break;
            i64 o = off.num / FX;
            if (o < 0 || first + o >= b.n)
                continue;
            set_obj(p, on.num / FX, b.p + first + o, b.p + b.n, 0);
        }
    }
}

static i64 find_last(Pdf *p, const char *what)
{
    i64 n = slen(what);
    for (i64 i = p->n - n; i >= 0; i--)
        if (p->data[i] == what[0] && !memcmp(p->data + i, what, n))
            return i;
    return -1;
}

static void add_page(Pdf *p, const Val *dict, const Val *res)
{
    if (p->npage == p->cappage) {
        i64 n = p->cappage ? p->cappage * 2 : 64;
        Page *q = kmalloc(n * sizeof *q);
        if (!q)
            return;
        if (p->page) {
            memcpy(q, p->page, p->npage * sizeof *q);
            kfree(p->page);
        }
        p->page = q;
        p->cappage = n;
    }
    p->page[p->npage].dict = *dict;
    p->page[p->npage].res = *res;
    p->npage++;
}

static void pages(Pdf *p, Val node, Val res, int depth)
{
    if (depth > 24 || p->npage >= 10000 || ++p->walked > 100000 || !resolve(p, &node) || node.t != V_DICT)
        return;
    Val r, kids;
    if (get(p, &node, "Resources", &r) && r.t == V_DICT)
        res = r;
    if (get(p, &node, "Kids", &kids) && kids.t == V_ARR) {
        Lex l = inside(&kids);
        Val kid;
        while (value(&l, &kid, 0))
            pages(p, kid, res, depth + 1);
    } else {
        add_page(p, &node, &res);
    }
}

void pdf_close(Pdf *p)
{
    if (!p)
        return;
    for (i64 i = 0; i < p->nkeep; i++)
        kfree(p->keep[i]);
    if (p->keep)
        kfree(p->keep);
    if (p->obj)
        kfree(p->obj);
    if (p->page)
        kfree(p->page);
    kfree(p);
}

Pdf *pdf_open(const unsigned char *data, long n)
{
    err = 0;
    if (n < 8 || memcmp(data, "%PDF-", 5)) {
        i64 i = 0;                      /* some files have a few bytes before the header */
        while (i < 1024 && i + 5 <= n && memcmp(data + i, "%PDF-", 5))
            i++;
        if (i + 5 > n || i >= 1024) {
            err = "this is not a PDF";
            return 0;
        }
    }
    Pdf *p = kmalloc(sizeof *p);
    if (!p) {
        err = "no memory";
        return 0;
    }
    memset(p, 0, sizeof *p);
    p->data = data;
    p->n = n;
    find_objects(p);
    if (!p->nobj) {
        err = "no objects in it: the file is cut or damaged";
        pdf_close(p);
        return 0;
    }
    object_streams(p);

    /* The root: from the last trailer, or the last cross-reference stream,
     * or any catalog at all. */
    Val enc = {0};
    i64 t = find_last(p, "trailer");
    if (t >= 0) {
        Lex l = {p->data + t + 7, p->data + p->n};
        Val d;
        if (value(&l, &d, 0) && d.t == V_DICT) {
            dict_get(&d, "Root", &p->root);
            dict_get(&d, "Info", &p->info);
            dict_get(&d, "Encrypt", &enc);
        }
    }
    for (i64 i = p->nobj - 1; i >= 0 && p->root.t == V_NONE; i--) {
        if (!p->obj[i].p)
            continue;
        Lex l = {p->obj[i].p, p->obj[i].e};
        Val d, ty;
        if (!value(&l, &d, 0) || d.t != V_DICT || !dict_get(&d, "Type", &ty))
            continue;
        if (is_name(&ty, "XRef")) {     /* what the trailer already said stays */
            Val v;
            dict_get(&d, "Root", &p->root);
            if (dict_get(&d, "Info", &v))
                p->info = v;
            if (dict_get(&d, "Encrypt", &v))
                enc = v;
        }
    }
    for (i64 i = 0; i < p->nobj && p->root.t == V_NONE; i++) {
        if (!p->obj[i].p)
            continue;
        Lex l = {p->obj[i].p, p->obj[i].e};
        Val d, ty;
        if (value(&l, &d, 0) && d.t == V_DICT && dict_get(&d, "Type", &ty) && is_name(&ty, "Catalog"))
            p->root = d;
    }
    if (enc.t != V_NONE && enc.t != V_NULL) {
        err = "it is sealed: the PDF is encrypted";
        pdf_close(p);
        return 0;
    }
    Val root = p->root, top;
    if (!resolve(p, &root) || !get(p, &root, "Pages", &top)) {
        err = "no pages found in it";
        pdf_close(p);
        return 0;
    }
    pages(p, top, (Val){0}, 0);
    if (!p->npage) {
        err = "no pages found in it";
        pdf_close(p);
        return 0;
    }
    return p;
}

long pdf_pages(Pdf *p) { return p ? p->npage : 0; }

/* ---- from Unicode to the characters of Z ---- */

/* Code page 437, from 128 to 255. */
static const u16 cp437[128] = {
    0xC7, 0xFC, 0xE9, 0xE2, 0xE4, 0xE0, 0xE5, 0xE7, 0xEA, 0xEB, 0xE8, 0xEF, 0xEE, 0xEC, 0xC4, 0xC5,
    0xC9, 0xE6, 0xC6, 0xF4, 0xF6, 0xF2, 0xFB, 0xF9, 0xFF, 0xD6, 0xDC, 0xA2, 0xA3, 0xA5, 0x20A7, 0x192,
    0xE1, 0xED, 0xF3, 0xFA, 0xF1, 0xD1, 0xAA, 0xBA, 0xBF, 0x2310, 0xAC, 0xBD, 0xBC, 0xA1, 0xAB, 0xBB,
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556, 0x2555, 0x2563, 0x2551, 0x2557, 0x255D, 0x255C, 0x255B, 0x2510,
    0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F, 0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567,
    0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256B, 0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580,
    0x3B1, 0xDF, 0x393, 0x3C0, 0x3A3, 0x3C3, 0xB5, 0x3C4, 0x3A6, 0x398, 0x3A9, 0x3B4, 0x221E, 0x3C6, 0x3B5, 0x2229,
    0x2261, 0xB1, 0x2265, 0x2264, 0x2320, 0x2321, 0xF7, 0x2248, 0xB0, 0x2219, 0xB7, 0x221A, 0x207F, 0xB2, 0x25A0, 0xA0,
};

/* What has no glyph of its own: the nearest letters. */
static const struct {
    u16 u;
    const char *s;
} near[] = {
    {0xC0, "A"}, {0xC1, "A"}, {0xC2, "A"}, {0xC3, "A"}, {0xC8, "E"}, {0xCA, "E"}, {0xCB, "E"},
    {0xCC, "I"}, {0xCD, "I"}, {0xCE, "I"}, {0xCF, "I"}, {0xD2, "O"}, {0xD3, "O"}, {0xD4, "O"},
    {0xD5, "O"}, {0xD8, "O"}, {0xD9, "U"}, {0xDA, "U"}, {0xDB, "U"}, {0xDD, "Y"}, {0xE3, "a"},
    {0xF5, "o"}, {0xF8, "o"}, {0xFD, "y"}, {0x152, "OE"}, {0x153, "oe"}, {0x178, "Y"},
    {0x2018, "'"}, {0x2019, "'"}, {0x201A, ","}, {0x201B, "'"}, {0x201C, "\""}, {0x201D, "\""},
    {0x201E, "\""}, {0x2032, "'"}, {0x2033, "\""}, {0x2010, "-"}, {0x2011, "-"}, {0x2012, "-"},
    {0x2013, "-"}, {0x2014, "--"}, {0x2015, "--"}, {0x2212, "-"}, {0x2026, "..."}, {0x2022, "\xF9"},
    {0x25CF, "\xF9"}, {0x25E6, "\xF8"}, {0x25AA, "\xFE"}, {0x2023, ">"}, {0x2043, "-"}, {0x2192, "->"},
    {0x2190, "<-"}, {0x21D2, "=>"}, {0x2713, "v"}, {0x2714, "v"}, {0x2717, "x"}, {0xD7, "x"},
    {0x20AC, "EUR"}, {0xA9, "(c)"}, {0xAE, "(R)"}, {0x2122, "TM"}, {0xFB00, "ff"}, {0xFB01, "fi"},
    {0xFB02, "fl"}, {0xFB03, "ffi"}, {0xFB04, "ffl"}, {0x2009, " "}, {0x200A, " "}, {0x202F, " "},
    {0x2002, " "}, {0x2003, " "}, {0x2007, " "}, {0x2008, " "}, {0x3000, " "}, {0x2039, "<"},
    {0x203A, ">"}, {0xA6, "|"}, {0xA7, "S"}, {0xB4, "'"}, {0xA8, "\""}, {0xB8, ","}, {0x2C6, "^"},
    {0x2DC, "~"}, {0xB9, "1"}, {0xB3, "3"}, {0xBE, "3/4"}, {0x2030, "o/oo"}, {0x2260, "/="},
    {0x2264, "\xF3"}, {0x2265, "\xF2"}, {0x2248, "\xF7"},
};

/* The bytes for one Unicode character, or nothing. */
static void put437(Buf *b, u32 u)
{
    if (u == 10) {
        add1(b, 10);
        return;
    }
    if (u == 9 || u == 0xA0) {
        add1(b, ' ');
        return;
    }
    if (u < 32 || u == 0x7F || (u >= 0x80 && u < 0xA0) || u == 0xFEFF || u == 0x200B || u == 0xAD)
        return;
    if (u < 128) {
        add1(b, u);
        return;
    }
    for (int i = 0; i < 128; i++)
        if (cp437[i] == u) {
            add1(b, 128 + i);
            return;
        }
    for (u64 i = 0; i < sizeof near / sizeof *near; i++)
        if (near[i].u == u) {
            add(b, near[i].s, slen(near[i].s));
            return;
        }
    if (u >= 0x100 && u < 0x180) {      /* Latin Extended-A: the letter without its mark (Kitar\u014d) */
        static const char base[] = "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiIiJjKkkLlLlLlL"
                                   "lLlNnNnNnnNnOoOoOoOoRrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs";
        add1(b, base[u - 0x100]);
        return;
    }
    if (u >= 0xE000 && u < 0xF900)      /* private use: a symbol font's bullet, most often */
        return;
    add1(b, '?');
}

/* ---- fonts ---- */

/* WinAnsiEncoding from 128 to 159; above, it is Latin-1. */
static const u16 winansi[32] = {
    0x20AC, 0, 0x201A, 0x192, 0x201E, 0x2026, 0x2020, 0x2021, 0x2C6, 0x2030, 0x160, 0x2039, 0x152, 0, 0x17D, 0,
    0, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x2DC, 0x2122, 0x161, 0x203A, 0x153, 0, 0x17E, 0x178,
};

/* MacRomanEncoding from 128 to 255. */
static const u16 macroman[128] = {
    0xC4, 0xC5, 0xC7, 0xC9, 0xD1, 0xD6, 0xDC, 0xE1, 0xE0, 0xE2, 0xE4, 0xE3, 0xE5, 0xE7, 0xE9, 0xE8,
    0xEA, 0xEB, 0xED, 0xEC, 0xEE, 0xEF, 0xF1, 0xF3, 0xF2, 0xF4, 0xF6, 0xF5, 0xFA, 0xF9, 0xFB, 0xFC,
    0x2020, 0xB0, 0xA2, 0xA3, 0xA7, 0x2022, 0xB6, 0xDF, 0xAE, 0xA9, 0x2122, 0xB4, 0xA8, 0x2260, 0xC6, 0xD8,
    0x221E, 0xB1, 0x2264, 0x2265, 0xA5, 0xB5, 0x2202, 0x2211, 0x220F, 0x3C0, 0x222B, 0xAA, 0xBA, 0x3A9, 0xE6, 0xF8,
    0xBF, 0xA1, 0xAC, 0x221A, 0x192, 0x2248, 0x2206, 0xAB, 0xBB, 0x2026, 0xA0, 0xC0, 0xC3, 0xD5, 0x152, 0x153,
    0x2013, 0x2014, 0x201C, 0x201D, 0x2018, 0x2019, 0xF7, 0x25CA, 0xFF, 0x178, 0x2044, 0x20AC, 0x2039, 0x203A, 0xFB01, 0xFB02,
    0x2021, 0xB7, 0x201A, 0x201E, 0x2030, 0xC2, 0xCA, 0xC1, 0xCB, 0xC8, 0xCD, 0xCE, 0xCF, 0xCC, 0xD3, 0xD4,
    0xF8FF, 0xD2, 0xDA, 0xDB, 0xD9, 0x131, 0x2C6, 0x2DC, 0xAF, 0x2D8, 0x2D9, 0x2DA, 0xB8, 0x2DD, 0x2DB, 0x2C7,
};

/* StandardEncoding, where it differs from ASCII and leaves nothing empty. */
static const struct {
    u8 code;
    u16 u;
} standard[] = {
    {0x27, 0x2019}, {0x60, 0x2018}, {0xA1, 0xA1}, {0xA2, 0xA2}, {0xA3, 0xA3}, {0xA4, 0x2044},
    {0xA5, 0xA5}, {0xA6, 0x192}, {0xA7, 0xA7}, {0xA8, 0xA4}, {0xA9, 0x27}, {0xAA, 0x201C},
    {0xAB, 0xAB}, {0xAC, 0x2039}, {0xAD, 0x203A}, {0xAE, 0xFB01}, {0xAF, 0xFB02}, {0xB1, 0x2013},
    {0xB2, 0x2020}, {0xB3, 0x2021}, {0xB4, 0xB7}, {0xB6, 0xB6}, {0xB7, 0x2022}, {0xB8, 0x201A},
    {0xB9, 0x201E}, {0xBA, 0x201D}, {0xBB, 0xBB}, {0xBC, 0x2026}, {0xBD, 0x2030}, {0xBF, 0xBF},
    {0xC1, 0x60}, {0xC2, 0xB4}, {0xC3, 0x2C6}, {0xC4, 0x2DC}, {0xC5, 0xAF}, {0xC6, 0x2D8},
    {0xC7, 0x2D9}, {0xC8, 0xA8}, {0xCA, 0x2DA}, {0xCB, 0xB8}, {0xCD, 0x2DD}, {0xCE, 0x2DB},
    {0xCF, 0x2C7}, {0xD0, 0x2014}, {0xE1, 0xC6}, {0xE3, 0xAA}, {0xE8, 0x141}, {0xE9, 0xD8},
    {0xEA, 0x152}, {0xEB, 0xBA}, {0xF1, 0xE6}, {0xF5, 0x131}, {0xF8, 0x142}, {0xF9, 0xF8},
    {0xFA, 0x153}, {0xFB, 0xDF},
};

static void base_encoding(u32 *enc, const Val *name)
{
    if (is_name(name, "MacRomanEncoding")) {
        for (int i = 0; i < 128; i++)
            enc[128 + i] = macroman[i];
    } else if (is_name(name, "StandardEncoding")) {
        for (int i = 128; i < 256; i++)
            enc[i] = 0;
        for (u64 i = 0; i < sizeof standard / sizeof *standard; i++)
            enc[standard[i].code] = standard[i].u;
    }
    /* WinAnsiEncoding, and anything unknown, is what enc already holds. */
}

/* Glyph names that /Differences uses, with their characters. */
static const struct {
    const char *name;
    u16 u;
} glyphs[] = {
    {"space", 32}, {"exclam", 33}, {"quotedbl", 34}, {"numbersign", 35}, {"dollar", 36}, {"percent", 37},
    {"ampersand", 38}, {"quotesingle", 39}, {"quoteright", 0x2019}, {"parenleft", 40}, {"parenright", 41},
    {"asterisk", 42}, {"plus", 43}, {"comma", 44}, {"hyphen", 45}, {"period", 46}, {"slash", 47},
    {"zero", 48}, {"one", 49}, {"two", 50}, {"three", 51}, {"four", 52}, {"five", 53}, {"six", 54},
    {"seven", 55}, {"eight", 56}, {"nine", 57}, {"colon", 58}, {"semicolon", 59}, {"less", 60},
    {"equal", 61}, {"greater", 62}, {"question", 63}, {"at", 64}, {"bracketleft", 91}, {"backslash", 92},
    {"bracketright", 93}, {"asciicircum", 94}, {"underscore", 95}, {"grave", 96}, {"quoteleft", 0x2018},
    {"braceleft", 123}, {"bar", 124}, {"braceright", 125}, {"asciitilde", 126}, {"bullet", 0x2022},
    {"endash", 0x2013}, {"emdash", 0x2014}, {"ellipsis", 0x2026}, {"quotedblleft", 0x201C},
    {"quotedblright", 0x201D}, {"quotesinglbase", 0x201A}, {"quotedblbase", 0x201E},
    {"guillemotleft", 0xAB}, {"guillemotright", 0xBB}, {"guilsinglleft", 0x2039}, {"guilsinglright", 0x203A},
    {"fi", 0xFB01}, {"fl", 0xFB02}, {"ff", 0xFB00}, {"ffi", 0xFB03}, {"ffl", 0xFB04}, {"dotlessi", 0x131},
    {"OE", 0x152}, {"oe", 0x153}, {"AE", 0xC6}, {"ae", 0xE6}, {"germandbls", 0xDF}, {"Euro", 0x20AC},
    {"degree", 0xB0}, {"minus", 0x2212}, {"periodcentered", 0xB7}, {"section", 0xA7}, {"paragraph", 0xB6},
    {"copyright", 0xA9}, {"registered", 0xAE}, {"trademark", 0x2122}, {"dagger", 0x2020},
    {"daggerdbl", 0x2021}, {"nbspace", 0xA0}, {"multiply", 0xD7}, {"divide", 0xF7}, {"plusminus", 0xB1},
    {"mu", 0xB5}, {"cent", 0xA2}, {"sterling", 0xA3}, {"yen", 0xA5}, {"exclamdown", 0xA1},
    {"questiondown", 0xBF}, {"ordfeminine", 0xAA}, {"ordmasculine", 0xBA}, {"onehalf", 0xBD},
    {"onequarter", 0xBC}, {"threequarters", 0xBE}, {"twosuperior", 0xB2}, {"threesuperior", 0xB3},
    {"onesuperior", 0xB9}, {"Agrave", 0xC0}, {"Aacute", 0xC1}, {"Acircumflex", 0xC2}, {"Atilde", 0xC3},
    {"Adieresis", 0xC4}, {"Aring", 0xC5}, {"Ccedilla", 0xC7}, {"Egrave", 0xC8}, {"Eacute", 0xC9},
    {"Ecircumflex", 0xCA}, {"Edieresis", 0xCB}, {"Igrave", 0xCC}, {"Iacute", 0xCD}, {"Icircumflex", 0xCE},
    {"Idieresis", 0xCF}, {"Ntilde", 0xD1}, {"Ograve", 0xD2}, {"Oacute", 0xD3}, {"Ocircumflex", 0xD4},
    {"Otilde", 0xD5}, {"Odieresis", 0xD6}, {"Oslash", 0xD8}, {"Ugrave", 0xD9}, {"Uacute", 0xDA},
    {"Ucircumflex", 0xDB}, {"Udieresis", 0xDC}, {"Yacute", 0xDD}, {"agrave", 0xE0}, {"aacute", 0xE1},
    {"acircumflex", 0xE2}, {"atilde", 0xE3}, {"adieresis", 0xE4}, {"aring", 0xE5}, {"ccedilla", 0xE7},
    {"egrave", 0xE8}, {"eacute", 0xE9}, {"ecircumflex", 0xEA}, {"edieresis", 0xEB}, {"igrave", 0xEC},
    {"iacute", 0xED}, {"icircumflex", 0xEE}, {"idieresis", 0xEF}, {"ntilde", 0xF1}, {"ograve", 0xF2},
    {"oacute", 0xF3}, {"ocircumflex", 0xF4}, {"otilde", 0xF5}, {"odieresis", 0xF6}, {"oslash", 0xF8},
    {"ugrave", 0xF9}, {"uacute", 0xFA}, {"ucircumflex", 0xFB}, {"udieresis", 0xFC}, {"yacute", 0xFD},
    {"ydieresis", 0xFF}, {"Ydieresis", 0x178},
};

static u32 glyph_unicode(const u8 *s, i64 n)
{
    if (n == 1 && ((*s >= 'A' && *s <= 'Z') || (*s >= 'a' && *s <= 'z')))
        return *s;
    if ((n == 7 && !memcmp(s, "uni", 3)) || (n >= 5 && n <= 7 && s[0] == 'u' && s[1] != 'n')) {
        u32 u = 0;
        for (i64 i = s[0] == 'u' && s[1] == 'n' ? 3 : 1; i < n; i++) {
            int h = hexv(s[i]);
            if (h < 0)
                return 0;
            u = u << 4 | h;
        }
        return u;
    }
    for (u64 i = 0; i < sizeof glyphs / sizeof *glyphs; i++)
        if (slen(glyphs[i].name) == n && !memcmp(glyphs[i].name, s, n))
            return glyphs[i].u;
    i64 dot = 0;                        /* "eacute.sc" is still an e acute */
    while (dot < n && s[dot] != '.' && s[dot] != '_')
        dot++;
    return dot && dot < n ? glyph_unicode(s, dot) : 0;
}

typedef struct {
    u32 lo, hi;
    u16 u[4];
    u8 n, step;
} Range;

typedef struct {
    u32 lo, hi;
    i64 w;
} Width;

typedef struct {
    char key[64];                       /* its resource name, copied: the content may be freed */
    i64 keyn;
    const u8 *res;                      /* the resources it was found in */
    int two;                            /* two bytes to a code */
    u32 enc[256];
    i64 w[256], first, last, missing;
    Range *map;
    i64 nmap;
    Width *cw;
    i64 ncw, dw;
} Font;

static u32 code_of(const Val *hex, int *nbytes)
{
    Buf b = {0};
    unstr(hex, &b);
    u32 c = 0;
    for (i64 i = 0; i < b.n && i < 4; i++)
        c = c << 8 | b.p[i];
    *nbytes = b.n;
    drop(&b);
    return c;
}

static int units(const Val *hex, u16 *u)
{
    Buf b = {0};
    unstr(hex, &b);
    int n = 0;
    for (i64 i = 0; i + 1 < b.n && n < 4; i += 2)
        u[n++] = b.p[i] << 8 | b.p[i + 1];
    drop(&b);
    return n;
}

static void map_add(Font *f, i64 *cap, u32 lo, u32 hi, const u16 *u, int n, int step)
{
    if (!n || hi < lo)
        return;
    if (f->nmap == *cap) {
        i64 c = *cap ? *cap * 2 : 64;
        Range *m = kmalloc(c * sizeof *m);
        if (!m)
            return;
        if (f->map) {
            memcpy(m, f->map, f->nmap * sizeof *m);
            kfree(f->map);
        }
        f->map = m;
        *cap = c;
    }
    Range *r = &f->map[f->nmap++];
    r->lo = lo;
    r->hi = hi;
    r->n = n;
    r->step = step;
    memcpy(r->u, u, n * sizeof *u);
}

/* A ToUnicode CMap: bfchar and bfrange. */
static void cmap(Pdf *p, Font *f, const Val *ref)
{
    Val d = *ref;
    Buf b = {0};
    if (!resolve(p, &d) || !stream(p, &d, &b) || !b.p)
        return;
    Lex l = {b.p, b.p + b.n};
    Val v, a, c, x;
    i64 cap = 0;
    int mode = 0;                       /* 1 in bfchar, 2 in bfrange */
    while (value(&l, &v, 0)) {
        if (v.t == V_KW) {
            mode = is_kw(&v, "beginbfchar") ? 1 : is_kw(&v, "beginbfrange") ? 2 : 0;
            continue;
        }
        if (v.t != V_HEX || !mode)
            continue;
        u16 u[4];
        int nb, n;
        if (mode == 1) {
            if (!value(&l, &a, 0) || a.t != V_HEX)
                continue;
            u32 code = code_of(&v, &nb);
            if (nb == 2)
                f->two = 1;
            n = units(&a, u);
            map_add(f, &cap, code, code, u, n, 0);
            continue;
        }
        if (!value(&l, &a, 0) || a.t != V_HEX || !value(&l, &c, 0))
            continue;
        u32 lo = code_of(&v, &nb), hi = code_of(&a, &nb);
        if (nb == 2)
            f->two = 1;
        if (c.t == V_HEX) {
            n = units(&c, u);
            map_add(f, &cap, lo, hi, u, n, 1);
        } else if (c.t == V_ARR) {
            Lex k = inside(&c);
            for (u32 code = lo; code <= hi && value(&k, &x, 0); code++) {
                n = units(&x, u);
                map_add(f, &cap, code, code, u, n, 0);
            }
        }
    }
    drop(&b);
    /* Sorted by their first code, for the search. */
    for (i64 i = 1; i < f->nmap; i++) {
        Range r = f->map[i];
        i64 j = i - 1;
        while (j >= 0 && f->map[j].lo > r.lo) {
            f->map[j + 1] = f->map[j];
            j--;
        }
        f->map[j + 1] = r;
    }
}

static const Range *map_find(const Font *f, u32 code)
{
    i64 lo = 0, hi = f->nmap - 1, at = -1;
    while (lo <= hi) {
        i64 m = (lo + hi) / 2;
        if (f->map[m].lo <= code) {
            at = m;
            lo = m + 1;
        } else {
            hi = m - 1;
        }
    }
    for (i64 i = at; i >= 0 && i > at - 8; i--)    /* ranges may nest: look back a little */
        if (f->map[i].lo <= code && code <= f->map[i].hi)
            return &f->map[i];
    return 0;
}

static void load_font(Pdf *p, const Val *dref, Font *f)
{
    Val d = *dref, sub, v;
    f->dw = 1000;
    f->missing = -1;
    f->first = 0;
    f->last = -1;
    for (int i = 0; i < 256; i++)
        f->enc[i] = i < 128 ? (i >= 32 ? i : 0) : i < 160 ? winansi[i - 128] : i;
    if (!resolve(p, &d) || d.t != V_DICT)
        return;
    get(p, &d, "Subtype", &sub);
    if (is_name(&sub, "Type0")) {
        f->two = 1;
        Val df, w;
        if (get(p, &d, "DescendantFonts", &df) && df.t == V_ARR) {
            Lex l = inside(&df);
            Val one;
            if (value(&l, &one, 0) && resolve(p, &one) && one.t == V_DICT) {
                f->dw = get_int(p, &one, "DW", 1000);
                if (get(p, &one, "W", &w) && w.t == V_ARR) {
                    Lex k = inside(&w);
                    Val a, b, c;
                    i64 cap = 0;
                    while (value(&k, &a, 0) && a.t == V_NUM && value(&k, &b, 0)) {
                        resolve(p, &b);
                        if (b.t == V_ARR) {
                            Lex m = inside(&b);
                            u32 code = a.num / FX;
                            while (value(&m, &c, 0)) {
                                if (c.t != V_NUM)
                                    continue;
                                if (f->ncw == cap) {
                                    i64 n = cap ? cap * 2 : 64;
                                    Width *q = kmalloc(n * sizeof *q);
                                    if (!q)
                                        break;
                                    if (f->cw) {
                                        memcpy(q, f->cw, f->ncw * sizeof *q);
                                        kfree(f->cw);
                                    }
                                    f->cw = q;
                                    cap = n;
                                }
                                f->cw[f->ncw++] = (Width){code, code, c.num / FX};
                                code++;
                            }
                        } else if (b.t == V_NUM && value(&k, &c, 0) && c.t == V_NUM) {
                            if (f->ncw == cap) {
                                i64 n = cap ? cap * 2 : 64;
                                Width *q = kmalloc(n * sizeof *q);
                                if (!q)
                                    break;
                                if (f->cw) {
                                    memcpy(q, f->cw, f->ncw * sizeof *q);
                                    kfree(f->cw);
                                }
                                f->cw = q;
                                cap = n;
                            }
                            f->cw[f->ncw++] = (Width){a.num / FX, b.num / FX, c.num / FX};
                        }
                    }
                }
            }
        }
    } else {
        Val enc, diff, w, fd;
        if (get(p, &d, "Encoding", &enc)) {
            Val base;
            if (enc.t == V_NAME)
                base_encoding(f->enc, &enc);
            else if (enc.t == V_DICT && get(p, &enc, "BaseEncoding", &base))
                base_encoding(f->enc, &base);
            if (enc.t == V_DICT && get(p, &enc, "Differences", &diff) && diff.t == V_ARR) {
                Lex l = inside(&diff);
                Val x;
                i64 code = 0;
                while (value(&l, &x, 0)) {
                    if (x.t == V_NUM)
                        code = x.num / FX;
                    else if (x.t == V_NAME && code >= 0 && code < 256) {
                        u32 u = glyph_unicode(x.p, x.n);
                        if (u)
                            f->enc[code] = u;
                        code++;
                    }
                }
            }
        }
        f->first = get_int(p, &d, "FirstChar", 0);
        if (get(p, &d, "Widths", &w) && w.t == V_ARR) {
            Lex l = inside(&w);
            Val x;
            i64 i = 0;
            while (value(&l, &x, 0) && i < 256) {
                resolve(p, &x);
                f->w[i++] = x.t == V_NUM ? x.num / FX : 0;
            }
            f->last = f->first + i - 1;
        }
        if (get(p, &d, "FontDescriptor", &fd) && fd.t == V_DICT)
            f->missing = get_int(p, &fd, "MissingWidth", -1);
        if (f->last < f->first) {       /* one of the fourteen standard fonts */
            Val bf;
            f->missing = get(p, &d, "BaseFont", &bf) && bf.n >= 7 && !memcmp(bf.p, "Courier", 7) ? 600 : 500;
        }
    }
    if (dict_get(&d, "ToUnicode", &v))
        cmap(p, f, &v);
}

static i64 width(const Font *f, u32 code)
{
    if (f->two) {
        for (i64 i = 0; i < f->ncw; i++)
            if (f->cw[i].lo <= code && code <= f->cw[i].hi)
                return f->cw[i].w;
        return f->dw;
    }
    if ((i64)code >= f->first && (i64)code <= f->last && f->w[code - f->first])
        return f->w[code - f->first];
    return f->missing >= 0 ? f->missing : 500;
}

static void free_font(Font *f)
{
    if (f->map)
        kfree(f->map);
    if (f->cw)
        kfree(f->cw);
}

/* ---- a page, played ---- */

typedef struct {
    i64 a, b, c, d, e, f;
} M;

static M mmul(M x, M y)
{
    return (M){sadd(fmul(x.a, y.a), fmul(x.b, y.c)), sadd(fmul(x.a, y.b), fmul(x.b, y.d)),
               sadd(fmul(x.c, y.a), fmul(x.d, y.c)), sadd(fmul(x.c, y.b), fmul(x.d, y.d)),
               sadd(sadd(fmul(x.e, y.a), fmul(x.f, y.c)), y.e), sadd(sadd(fmul(x.e, y.b), fmul(x.f, y.d)), y.f)};
}

static const M ID = {FX, 0, 0, FX, 0, 0};

#define FONTS 48
#define LINES_MAX 20000

typedef struct {
    Pdf *pdf;
    Font *font;                         /* FONTS of them, by resource name */
    int nfont;
    Buf text;
    /* lines: where each starts in text, and its largest letters */
    i64 *start, *size, nline, capline;
    i64 sizes[160];                     /* letters by size, in half points */
    int have;
    i64 lx, ly, lsize, ex, cur;
    i64 forms;                          /* forms played: one drawn again and again stops */
} Page_;

static void line_end(Page_ *g)
{
    while (g->text.n && g->text.p[g->text.n - 1] == ' ')
        g->text.n--;
    add1(&g->text, 10);
}

static void line_new(Page_ *g, int image)
{
    if (g->nline == g->capline) {
        i64 n = g->capline ? g->capline * 2 : 256;
        if (n > LINES_MAX)
            return;
        i64 *s = kmalloc(n * sizeof *s), *z = kmalloc(n * sizeof *z);
        if (!s || !z) {
            if (s) kfree(s);
            if (z) kfree(z);
            return;
        }
        if (g->start) {
            memcpy(s, g->start, g->nline * sizeof *s);
            memcpy(z, g->size, g->nline * sizeof *z);
            kfree(g->start);
            kfree(g->size);
        }
        g->start = s;
        g->size = z;
        g->capline = n;
    }
    g->start[g->nline] = g->text.n;
    g->size[g->nline] = image ? -1 : 0;
    g->nline++;
}

/* One character at (x, y) of the page, its letters size high, ending at ex.
 * Spaces come from where the letters stand, not from the space characters:
 * some files draw a space and then step back over it. */
static void glyph(Page_ *g, const u16 *u, int n, i64 x, i64 y, i64 size, i64 ex)
{
    if (!n || (n == 1 && (u[0] == 0 || u[0] == 32 || u[0] == 0xA0 || u[0] == 9)))
        return;
    /* within bounds, so that the differences and products below cannot
     * overflow, whatever the file says */
    x = clamp(x, (i64)1 << 60);
    y = clamp(y, (i64)1 << 60);
    ex = clamp(ex, (i64)1 << 60);
    size = clamp(size, (i64)1 << 40);
    if (!g->have) {
        line_new(g, 0);
        g->have = 1;
    } else {
        i64 ref = size > g->lsize ? size : g->lsize, dy = g->ly - y;
        if (ref < FX)
            ref = FX;
        if (dy > ref * 45 / 100 || dy < -ref * 45 / 100) {
            line_end(g);
            if (dy > ref * 19 / 10 && dy < ref * 12)
                add1(&g->text, 10);     /* a gap between paragraphs */
            line_new(g, 0);
        } else {
            i64 gap = x - g->ex;
            if (gap < -ref * 3) {
                line_end(g);
                line_new(g, 0);
            } else if (gap > ref * 12 / 100) {     /* French puts a thin space before ? ; ! */
                add1(&g->text, ' ');
            }
        }
    }
    for (int i = 0; i < n; i++)
        put437(&g->text, u[i]);
    if (g->nline && size > g->size[g->nline - 1])
        g->size[g->nline - 1] = size;
    i64 half = size * 2 / FX;
    if (half >= 0 && half < 160)
        g->sizes[half] += n;
    g->lx = x;
    g->ly = y;
    g->lsize = size;
    g->ex = ex;
}

static void image(Page_ *g, i64 w, i64 h)
{
    if (w < 24 || h < 24)
        return;                         /* a bullet or a rule, not a picture */
    if (g->have)
        line_end(g);
    line_new(g, 1);
    char s[48];
    int n = 0;
    s[n++] = 1;
    const char *word = "image ";
    while (*word)
        s[n++] = *word++;
    for (int k = 0; k < 2; k++) {
        i64 v = k ? h : w, d = 1;
        while (d * 10 <= v)
            d *= 10;
        for (; d; d /= 10)
            s[n++] = '0' + v / d % 10;
        if (!k)
            s[n++] = 'x';
    }
    s[n++] = 10;
    add(&g->text, s, n);
    g->have = 0;
}

static Font *font_for(Page_ *g, const Val *res, const Val *name)
{
    i64 n = name->n < 63 ? name->n : 63;
    for (int i = 0; i < g->nfont; i++)
        if (g->font[i].keyn == n && g->font[i].res == res->p && !memcmp(g->font[i].key, name->p, n))
            return &g->font[i];
    if (g->nfont == FONTS)
        return &g->font[0];
    Font *f = &g->font[g->nfont++];
    memset(f, 0, sizeof *f);
    memcpy(f->key, name->p, n);
    f->key[n] = 0;
    f->keyn = n;
    f->res = res->p;
    Val fonts, one;
    const char *key = f->key;
    if (get(g->pdf, res, "Font", &fonts) && dict_get(&fonts, key, &one))
        load_font(g->pdf, &one, f);
    else
        load_font(g->pdf, &(Val){0}, f);
    return f;
}

typedef struct {
    M ctm;
} Gs;

typedef struct {
    M tm, tlm;
    i64 tc, tw, th, tl, tfs, rise;
    Font *font;
} Ts;

static void show(Page_ *g, Ts *t, const Gs *gs, const Val *s)
{
    Buf b = {0};
    unstr(s, &b);
    if (!t->font) {
        drop(&b);
        return;
    }
    Font *f = t->font;
    for (i64 i = 0; i < b.n;) {
        u32 code = b.p[i++];
        if (f->two && i < b.n)
            code = code << 8 | b.p[i++];
        u16 u[4];
        int n = 0;
        const Range *r = f->nmap ? map_find(f, code) : 0;
        if (r) {
            n = r->n;
            memcpy(u, r->u, n * sizeof *u);
            if (r->step)
                u[n - 1] += code - r->lo;
        } else if (!f->two) {
            u[0] = f->enc[code & 255];
            n = 1;
        } else {
            u[0] = '?';
            n = 1;
        }
        M trm = mmul(t->tm, gs->ctm);
        i64 x = trm.e + fmul(t->rise, trm.c), y = trm.f + fmul(t->rise, trm.d);
        i64 scale = iabs(trm.d) > iabs(trm.b) ? iabs(trm.d) : iabs(trm.b);
        i64 size = fmul(t->tfs, scale);
        /* sizes and spacings from a hostile file can be anything: kept
         * within bounds, so that the sums below cannot overflow */
        i64 tx = clamp(width(f, code), 1000000) * clamp(t->tfs, (i64)1 << 40) / 1000 +
                 clamp(t->tc, (i64)1 << 60);
        if (!f->two && code == 32)
            tx += clamp(t->tw, (i64)1 << 60);
        tx = fmul(tx, t->th);
        t->tm.e = sadd(t->tm.e, fmul(tx, t->tm.a));
        t->tm.f = sadd(t->tm.f, fmul(tx, t->tm.b));
        M after = mmul(t->tm, gs->ctm);
        glyph(g, u, n, x, y, size, after.e);
    }
    drop(&b);
}

static void play(Page_ *g, const u8 *s, i64 n, Val res, M ctm, int depth);

static void xobject(Page_ *g, const Val *res, const Val *name, M ctm, int depth)
{
    Val all, x, sub;
    char key[64];
    i64 n = name->n < 63 ? name->n : 63;
    memcpy(key, name->p, n);
    key[n] = 0;
    if (!get(g->pdf, res, "XObject", &all) || !get(g->pdf, &all, key, &x) || x.t != V_DICT)
        return;
    get(g->pdf, &x, "Subtype", &sub);
    if (is_name(&sub, "Image")) {
        image(g, get_int(g->pdf, &x, "Width", 0), get_int(g->pdf, &x, "Height", 0));
        return;
    }
    if (!is_name(&sub, "Form") || depth > 6 || ++g->forms > 500)
        return;
    Buf b = {0};
    if (!stream(g->pdf, &x, &b))
        return;
    Val r, m;
    if (!get(g->pdf, &x, "Resources", &r) || r.t != V_DICT)
        r = *res;
    if (get(g->pdf, &x, "Matrix", &m) && m.t == V_ARR) {
        Lex l = inside(&m);
        i64 k[6];
        Val v;
        int i = 0;
        while (i < 6 && value(&l, &v, 0))
            k[i++] = v.t == V_NUM ? v.num : 0;
        if (i == 6)
            ctm = mmul((M){k[0], k[1], k[2], k[3], k[4], k[5]}, ctm);
    }
    play(g, b.p, b.n, r, ctm, depth + 1);
    drop(&b);
}

#define OPS 64

static void play(Page_ *g, const u8 *s, i64 n, Val res, M ctm, int depth)
{
    Gs *stack = kmalloc(32 * sizeof *stack);
    Val *op = kmalloc(OPS * sizeof *op);
    if (!stack || !op) {
        if (stack) kfree(stack);
        if (op) kfree(op);
        return;
    }
    int sp = 0, nop = 0;
    Gs gs = {ctm};
    Ts t = {ID, ID, 0, 0, FX, 0, 0, 0, 0};
    Lex l = {s, s + n};
    Val v;
    for (;;) {
        if (!value(&l, &v, 0)) {
            if (l.s >= l.e)
                break;
            l.s++;
            continue;
        }
        if (v.t != V_KW) {
            if (nop < OPS)
                op[nop++] = v;
            continue;
        }
        const u8 *k = v.p;
        i64 kn = v.n;
#define OP(name) (kn == (i64)sizeof(name) - 1 && !memcmp(k, name, kn))
#define NUM(i) (nop > (i) && op[i].t == V_NUM ? op[i].num : 0)
        if (OP("q")) {
            if (sp < 32)
                stack[sp++] = gs;
        } else if (OP("Q")) {
            if (sp)
                gs = stack[--sp];
        } else if (OP("cm") && nop >= 6) {
            gs.ctm = mmul((M){NUM(0), NUM(1), NUM(2), NUM(3), NUM(4), NUM(5)}, gs.ctm);
        } else if (OP("BT")) {
            t.tm = t.tlm = ID;
        } else if (OP("Tf") && nop >= 2) {
            if (op[0].t == V_NAME)
                t.font = font_for(g, &res, &op[0]);
            t.tfs = NUM(1);
        } else if (OP("Td") && nop >= 2) {
            t.tlm = mmul((M){FX, 0, 0, FX, NUM(0), NUM(1)}, t.tlm);
            t.tm = t.tlm;
        } else if (OP("TD") && nop >= 2) {
            t.tl = -NUM(1);
            t.tlm = mmul((M){FX, 0, 0, FX, NUM(0), NUM(1)}, t.tlm);
            t.tm = t.tlm;
        } else if (OP("Tm") && nop >= 6) {
            t.tm = t.tlm = (M){NUM(0), NUM(1), NUM(2), NUM(3), NUM(4), NUM(5)};
        } else if (OP("T*")) {
            t.tlm = mmul((M){FX, 0, 0, FX, 0, -t.tl}, t.tlm);
            t.tm = t.tlm;
        } else if (OP("Tc") && nop >= 1) {
            t.tc = NUM(0);
        } else if (OP("Tw") && nop >= 1) {
            t.tw = NUM(0);
        } else if (OP("Tz") && nop >= 1) {
            t.th = NUM(0) / 100;
        } else if (OP("TL") && nop >= 1) {
            t.tl = NUM(0);
        } else if (OP("Ts") && nop >= 1) {
            t.rise = NUM(0);
        } else if (OP("Tj") && nop >= 1) {
            show(g, &t, &gs, &op[nop - 1]);
        } else if ((OP("'") || OP("\"")) && nop >= 1) {
            if (OP("\"") && nop >= 3) {
                t.tw = NUM(0);
                t.tc = NUM(1);
            }
            t.tlm = mmul((M){FX, 0, 0, FX, 0, -t.tl}, t.tlm);
            t.tm = t.tlm;
            show(g, &t, &gs, &op[nop - 1]);
        } else if (OP("TJ") && nop >= 1 && op[nop - 1].t == V_ARR) {
            Lex a = inside(&op[nop - 1]);
            Val x;
            while (value(&a, &x, 0)) {
                if (x.t == V_STR || x.t == V_HEX) {
                    show(g, &t, &gs, &x);
                } else if (x.t == V_NUM) {
                    i64 tx = fmul(fmul(-x.num / 1000, t.tfs), t.th);
                    t.tm.e = sadd(t.tm.e, fmul(tx, t.tm.a));
                    t.tm.f = sadd(t.tm.f, fmul(tx, t.tm.b));
                }
            }
        } else if (OP("Do") && nop >= 1 && op[0].t == V_NAME) {
            xobject(g, &res, &op[0], gs.ctm, depth);
        } else if (OP("BI")) {
            /* An inline image: its dictionary, ID, the data, EI. */
            i64 w = 0, h = 0;
            Val key, val;
            while (value(&l, &key, 0) && !is_kw(&key, "ID")) {
                if (key.t == V_NAME && value(&l, &val, 0) && val.t == V_NUM) {
                    if (is_name(&key, "W") || is_name(&key, "Width")) w = val.num / FX;
                    if (is_name(&key, "H") || is_name(&key, "Height")) h = val.num / FX;
                }
            }
            if (l.s < l.e)
                l.s++;
            while (l.s + 2 <= l.e && !(l.s[0] == 'E' && l.s[1] == 'I' && is_ws(l.s[-1]) &&
                                       (l.s + 2 == l.e || is_ws(l.s[2]))))
                l.s++;
            l.s += l.s + 2 <= l.e ? 2 : 0;
            image(g, w, h);
        }
        nop = 0;
    }
    kfree(stack);
    kfree(op);
}

/* A paragraph comes out as the lines of the page, each as wide as the page.
 * A reader with a narrower window would cut every one of them and leave a
 * word alone on the next line, so a line that reaches the right of the page
 * goes on into the next one: the reader wraps the paragraph again to its own
 * width. Headings, pictures, list items, lines of a table of contents and
 * short lines (verse, addresses) keep their ends. */
static int item(const u8 *l)
{
    if (*l == 0xF9 || *l == 0xFA || *l == 0xFE || *l == '-' || *l == '*')
        return 1;                           /* a bullet */
    int k = 0;
    while (l[k] >= '0' && l[k] <= '9')
        k++;
    return k && k < 4 && (l[k] == '.' || l[k] == ')') && l[k + 1] == ' ';   /* 1. or 2) */
}

static long reflow(u8 *t, long n)
{
    long longest = 0;
    for (long i = 0, s = 0; i <= n; i++)
        if (i == n || t[i] == 10) {
            if (t[s] != 2 && t[s] != 1 && i - s > longest)
                longest = i - s;
            s = i + 1;
        }
    if (longest < 50)
        return n;
    long w = 0, s = 0;                      /* where the line being copied starts, in t */
    for (long i = 0; i < n; i++) {
        u8 c = t[i];
        if (c != 10) {
            t[w++] = c;
            continue;
        }
        long len = i - s;
        const u8 *next = t + i + 1;
        int toc = len > 6 && t[i - 1] >= '0' && t[i - 1] <= '9';
        for (long k = s; toc && k + 3 < i; k++)
            if (t[k] == '.' && t[k + 1] == '.' && t[k + 2] == '.' && t[k + 3] == '.')
                toc = 2;
        int join = len >= longest * 7 / 10 && t[s] != 2 && t[s] != 1 && toc != 2 &&
                   i + 1 < n && *next != 10 && *next != 2 && *next != 1 && *next != ' ' && !item(next);
        if (!join) {
            t[w++] = 10;
        } else if (t[i - 1] == '-' && i - 2 >= s && t[i - 2] != ' ') {
            /* peut-|on: the hyphen stays, without a space */
        } else {
            t[w++] = ' ';
        }
        s = i + 1;
    }
    t[w] = 0;
    return w;
}

long pdf_text(Pdf *p, long page, unsigned char *out, long max)
{
    if (!p || page < 0 || page >= p->npage || max < 1)
        return 0;
    Page_ *g = kmalloc(sizeof *g);
    if (!g)
        return 0;
    memset(g, 0, sizeof *g);
    g->pdf = p;
    g->font = kmalloc(FONTS * sizeof *g->font);
    if (!g->font) {
        kfree(g);
        return 0;
    }
    Val d = p->page[page].dict, c;
    Buf all = {0};
    if (get(p, &d, "Contents", &c)) {
        if (c.t == V_DICT) {
            stream(p, &c, &all);
        } else if (c.t == V_ARR) {
            Lex l = inside(&c);
            Val one;
            while (value(&l, &one, 0)) {
                Buf b = {0};
                if (resolve(p, &one) && stream(p, &one, &b)) {
                    add(&all, b.p, b.n);
                    add1(&all, 10);
                }
                drop(&b);
            }
        }
    }
    if (all.p)
        play(g, all.p, all.n, p->page[page].res, ID, 0);
    if (g->have)
        line_end(g);
    drop(&all);

    /* The size of the body text: what most letters are. Lines in larger
     * letters are headings. */
    i64 body = 0, most = 0;
    for (int i = 0; i < 160; i++)
        if (g->sizes[i] > most) {
            most = g->sizes[i];
            body = i * FX / 2;
        }
    long n = 0;
    for (i64 i = 0; i < g->nline; i++) {
        i64 s = g->start[i], e = i + 1 < g->nline ? g->start[i + 1] : g->text.n;
        if (g->size[i] > 0 && body && g->size[i] >= body * 5 / 4 && n < max - 1)
            out[n++] = 2;
        for (i64 k = s; k < e && n < max - 1; k++) {
            /* The dots that lead a table of contents to its page numbers,
             * ". . . . . . 12": four of them are enough on a narrow screen. */
            i64 j = k, dots = 0;
            while (j < e && g->text.p[j] == '.') {
                dots++;
                j++;
                while (j < e && g->text.p[j] == ' ')
                    j++;
            }
            if (dots >= 6) {
                while (n > 0 && out[n - 1] == ' ')
                    n--;
                for (const char *d = " .... "; *d && n < max - 1; d++)
                    out[n++] = *d;
                k = j - 1;
                continue;
            }
            out[n++] = g->text.p[k];
        }
    }
    while (n > 0 && out[n - 1] == 10)
        n--;
    out[n] = 0;
    n = reflow(out, n);
    for (int i = 0; i < g->nfont; i++)
        free_font(&g->font[i]);
    kfree(g->font);
    drop(&g->text);
    if (g->start) {
        kfree(g->start);
        kfree(g->size);
    }
    kfree(g);
    return n;
}

long pdf_info(Pdf *p, const char *key, unsigned char *out, long max)
{
    Val info, v;
    if (!p || max < 1)
        return 0;
    out[0] = 0;
    info = p->info;
    if (!resolve(p, &info) || info.t != V_DICT || !get(p, &info, key, &v))
        return 0;
    Buf b = {0}, t = {0};
    unstr(&v, &b);
    if (b.n >= 2 && b.p[0] == 0xFE && b.p[1] == 0xFF) {
        for (i64 i = 2; i + 1 < b.n; i += 2)
            put437(&t, b.p[i] << 8 | b.p[i + 1]);
    } else {
        for (i64 i = 0; i < b.n; i++)
            put437(&t, b.p[i] >= 128 && b.p[i] < 160 ? winansi[b.p[i] - 128] : b.p[i]);
    }
    long n = t.n < max - 1 ? t.n : max - 1;
    if (n > 0)
        memcpy(out, t.p, n);
    out[n] = 0;
    drop(&b);
    drop(&t);
    return n;
}

/* A text from elsewhere, in UTF-8 (or Windows-1252 where it is not valid
 * UTF-8), into code page 437, carriage returns left out. */
long pdf_utf8(const unsigned char *in, long n, unsigned char *out, long max)
{
    Buf b = {0};
    for (long i = 0; i < n;) {
        u32 c = in[i], u = c;
        int k = c >= 0xF0 && c < 0xF8 ? 3 : c >= 0xE0 ? 2 : c >= 0xC2 && c < 0xE0 ? 1 : 0;
        if (c >= 0x80 && k && i + k < n) {
            u = c & (0x3F >> k);
            int j = 1;
            for (; j <= k && i + j < n && (in[i + j] & 0xC0) == 0x80; j++)
                u = u << 6 | (in[i + j] & 0x3F);
            if (j == k + 1) {
                i += j;
                if (u != 13)
                    put437(&b, u == 10 ? 10 : u);
                continue;
            }
        }
        i++;
        if (c == 13)
            continue;
        if (c == 10 || c == 9) {
            add1(&b, c);
            continue;
        }
        put437(&b, c >= 0x80 && c < 0xA0 ? winansi[c - 0x80] : c);
    }
    long m = b.n < max - 1 ? b.n : max - 1;
    if (m > 0)
        memcpy(out, b.p, m);
    if (max > 0)
        out[m < 0 ? 0 : m] = 0;
    drop(&b);
    return m;
}
