/* Runs the ZC compiler as a normal Linux program and checks what the
 * generated machine code prints. */

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

#include "../kernel/zc.h"

void fmt(void (*put)(char), const char *f, va_list ap);

static char out[4096];
static int outlen;

static void put(char c)
{
    if (outlen < (int)sizeof out - 1)
        out[outlen++] = c;
    out[outlen] = 0;
}

static long t_print(const char *f, ...)
{
    va_list ap;
    va_start(ap, f);
    fmt(put, f, ap);
    va_end(ap);
    return 0;
}

static long t_strlen(const char *s) { return strlen(s); }
static long t_sum6(long a, long b, long c, long d, long e, long f) { return a + 10 * b + 100 * c + 1000 * d + 10000 * e + 100000 * f; }

/* 1 when the caller kept the stack 16-byte aligned. */
__attribute__((noinline)) static long t_aligned(void)
{
    return (uintptr_t)__builtin_frame_address(0) % 16 == 0;
}

/* The loop hook: counts its calls, and returns into the loop. */
static volatile unsigned char flag = 1;
static long hooked;
static void t_hook(void) { hooked++; }
static long t_hooked(void) { return hooked; }

/* Compiles and runs more code from inside a running statement. */
static long t_nested(void)
{
    return zc_eval("I64 Twice(I64 n) { return 2 * n; } \"nested \";");
}

static const struct {
    const char *src;
    const char *want;       /* NULL: a compile error is expected */
    const char *error;      /* text the error must contain */
} cases[] = {
    {"\"%d\\n\", 6 * 7;", "42\n", 0},
    {"\"%d %d %d %d\\n\", 1 + 2 * 3, (1 + 2) * 3, 10 - 4 - 3, 100 / 5 / 2;", "7 9 3 10\n", 0},
    {"\"%d %d %d\\n\", -7 / 2, -7 % 2, -(3 + 4);", "-3 -1 -7\n", 0},
    {"\"%d %d %d %d\\n\", 0xFF, 'A', 1 << 10, -16 >> 2;", "255 65 1024 -4\n", 0},
    {"\"%d %d %d %d\\n\", 6 & 3, 6 | 3, 6 ^ 3, ~0;", "2 7 5 -1\n", 0},
    {"\"%d%d%d%d%d\\n\", 1 < 2, 2 < 1, 2 <= 2, 3 >= 4, 5 == 5;", "10101\n", 0},
    {"\"%d%d%d\\n\", 5 != 5, 4 > 3, 3 > 4;", "010\n", 0},
    {"\"%d %d %d\\n\", !0, !5, 1 + 2 == 3 && 4 > 3;", "1 0 1\n", 0},
    {"I64 x = 5; x += 3; x *= 2; x -= 1; x /= 3; x %= 4; x <<= 4; x |= 3; \"%d\\n\", x;", "19\n", 0},
    {"I64 a, b = 2, c; a = c = b + 1; \"%d %d %d\\n\", a, b, c;", "3 2 3\n", 0},
    {"I64 Fib(I64 n) { if (n < 2) return n; return Fib(n - 1) + Fib(n - 2); } \"%d\\n\", Fib(20);", "6765\n", 0},
    {"I64 i = 0, s = 0; while (1) { i++; if (i > 10) break; if (i % 2) continue; s += i; } \"%d\\n\", s;", "30\n", 0},
    {"I64 s = 0; for (I64 i = 0; i < 5; i++) for (I64 j = 0; j < 5; j++) { if (j > i) break; s += j; } \"%d\\n\", s;", "20\n", 0},
    {"I64 n = 0; for (;;) { if (++n == 7) break; } \"%d\\n\", n;", "7\n", 0},
    {"I64 a[4]; I64 *p = a; a[0] = 1; a[1] = 2; *(p + 2) = 3; p[3] = 4; \"%d %d\\n\", a[0] + a[1] + a[2] + a[3], &a[3] - p;", "10 3\n", 0},
    {"I64 a[3]; I64 *p = a; *p++ = 7; *p++ = 8; *p = 9; \"%d%d%d %d\\n\", a[0], a[1], a[2], p - a;", "789 2\n", 0},
    {"U8 *s = \"hello\"; \"%s %c %d %d\\n\", s, s[1], StrLen(s), *(s + 4);", "hello e 5 111\n", 0},
    {"U8 *s = \"\\x82t\\x8a \\x41\\x7\"; \"%d %d %d %d %d\\n\", s[0], s[1], s[2], s[4], StrLen(s);", "130 116 138 65 6\n", 0},
    {"U8 b[8]; b[0] = 'Z'; b[1] = 'C'; b[2] = 0; U8 *p = b; p++; \"%s %s %d\\n\", b, p, p - b;", "ZC C 1\n", 0},
    {"U8 b[4]; b[0] = 255; b[0]++; b[1] = 300; \"%d %d\\n\", b[0], b[1];", "0 44\n", 0},
    {"I64 n = 0; I64 T() { n++; return 1; } I64 F() { n += 10; return 0; }"
     "\"%d%d%d%d \", F && T, T && F, T || F, F || F; \"%d\\n\", n;", "0010 42\n", 0},
    {"U0 Hi() { \"hi\\n\"; } Hi; Hi();", "hi\nhi\n", 0},
    {"\"%d\\n\", Sum6(1, 2, 3, 4, 5, 6);", "654321\n", 0},
    {"I64 Id(I64 v) { return v; } \"%d\\n\", Id(1) + Id(2) * Id(3) - Sum6(Id(1), 0, 0, 0, 0, Id(0));", "6\n", 0},
    {"I64 F(I64 a) { return Aligned + a; } \"%d %d %d %d\\n\", Aligned, 1 + Aligned, 1 + (2 + Aligned), F(1) + (1 + F(2));", "1 2 4 6\n", 0},
    {"I64 x = 1, y; y = x++ + x++; \"%d %d \", x, y; y = ++x + --x; \"%d %d\\n\", x, y;", "3 3 3 7\n", 0},
    {"U0 Set(I64 *p, I64 v) { *p = v; } I64 g; U0 T() { I64 l; Set(&l, 5); Set(&g, l + 1); } T; \"%d\\n\", g;", "6\n", 0},
    {"I64 Sum(I64 n) { I64 a[10], i, s = 0; for (i = 0; i < n; i++) a[i] = i * i; for (i = 0; i < n; i++) s += a[i]; return s; }"
     "\"%d\\n\", Sum(10);", "285\n", 0},
    {"I64 Sgn(I64 v) { if (v < 0) return -1; else if (v == 0) return 0; else return 1; } \"%d %d %d\\n\", Sgn(-9), Sgn(0), Sgn(9);", "-1 0 1\n", 0},
    {"/* block */ I64 x = 3; // line\n I64 Sq(I64 n) { return n * n; } I64 Sq(I64 n) { return n * n + 1; } \"%d\\n\", Sq(x);", "10\n", 0},
    {"I64 **pp; I64 *p; I64 v = 4; p = &v; pp = &p; **pp = 9; \"%d %d\\n\", v, 0x7FFFFFFFFFFFFFFF;", "9 9223372036854775807\n", 0},
    {"{ I64 t = 2; \"%d\\n\", t * 21; }", "42\n", 0},
    {"\"%5d|%05d|%x|%X|%5s|%%\\n\", 42, -42, 255, 255, \"ab\";", "   42|-0042|ff|FF|   ab|%\n", 0},
    {"I64 Seven() { return 7; } I64 f = &Seven; \"%d %d\\n\", f != 0, f == &Seven;", "1 1\n", 0},
    {"I64 i; for (i = 0; i < 5; i++) { } \"%d %d\\n\", i, Hooked;", "5 6\n", 0},
    {"I64 x = 3; Nested; \"%d %d\\n\", x, Twice(x);", "nested 3 6\n", 0},
    {"\"a\\n\"; \"b\\n\"; Nope(1);", 0, "undefined name 'Nope'"},
    {"I64 x = ;", 0, "unexpected"},
    {"\n\nI64 F(I64 a) { return a }", 0, "line 3: expected ';'"},
    {"5 = 6;", 0, "cannot assign"},
    {"StrLen(1, 2);", 0, "wrong number of arguments"},
    {"break;", 0, "break outside a loop"},
    {"I64 Bad() { return Missing; }", 0, "undefined name 'Missing'"},
};

int main(void)
{
    int failed = 0;
    size_t size = 1 << 20;
    void *code = mmap(0, size, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    void *data = mmap(0, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (code == MAP_FAILED || data == MAP_FAILED) {
        perror("mmap");
        return 2;
    }

    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
        zc_init(code, size, data, size);
        zc_def("Print", t_print, -1);
        zc_def("StrLen", t_strlen, 1);
        zc_def("Sum6", t_sum6, 6);
        zc_def("Aligned", t_aligned, 0);
        zc_def("Hooked", t_hooked, 0);
        zc_def("Nested", t_nested, 0);
        zc_guard(&flag, t_hook, 0, 0);
        hooked = 0;
        outlen = 0;
        out[0] = 0;

        int r = zc_eval(cases[i].src);
        int ok;
        if (cases[i].want)
            ok = r == 0 && !strcmp(out, cases[i].want);
        else
            ok = r == -1 && strstr(zc_error(), cases[i].error);

        /* After an error the compiler must still work. */
        if (ok && r == -1) {
            outlen = 0;
            ok = zc_eval("\"%d\\n\", 1 + 1;") == 0 && !strcmp(out, "2\n");
        }
        if (!ok) {
            failed++;
            printf("FAIL %zu: %s\n  result %d, output \"%s\", error \"%s\"\n", i, cases[i].src, r, out, zc_error());
        }
    }

    printf("%zu cases, %d failed\n", sizeof cases / sizeof *cases, failed);
    return failed != 0;
}
