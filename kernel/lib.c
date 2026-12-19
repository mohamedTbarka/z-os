#include "k.h"

/* Eight bytes at a time, then the rest: the screen is redrawn through these. */
void *memset(void *d, int c, u64 n)
{
    void *p = d;
    u64 words = n / 8, fill = (u8)c * 0x0101010101010101UL;
    __asm__ volatile("rep stosq" : "+D"(p), "+c"(words) : "a"(fill) : "memory");
    n &= 7;
    __asm__ volatile("rep stosb" : "+D"(p), "+c"(n) : "a"(fill) : "memory");
    return d;
}

void *memcpy(void *d, const void *s, u64 n)
{
    void *p = d;
    u64 words = n / 8;
    __asm__ volatile("rep movsq" : "+D"(p), "+S"(s), "+c"(words) : : "memory");
    n &= 7;
    __asm__ volatile("rep movsb" : "+D"(p), "+S"(s), "+c"(n) : : "memory");
    return d;
}

void *memmove(void *d, const void *s, u64 n)
{
    u8 *p = d;
    const u8 *q = s;
    if (p < q) {
        memcpy(d, s, n);
    } else {
        while (n--)
            p[n] = q[n];
    }
    return d;
}

int memcmp(const void *a, const void *b, u64 n)
{
    const u8 *p = a, *q = b;
    for (; n--; p++, q++)
        if (*p != *q)
            return *p - *q;
    return 0;
}

u64 strlen(const char *s)
{
    u64 n = 0;
    while (s[n])
        n++;
    return n;
}

int strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return (u8)*a - (u8)*b;
}

void kprintf(const char *f, ...)
{
    __builtin_va_list ap;
    __builtin_va_start(ap, f);
    fmt(con_putc, f, ap);
    __builtin_va_end(ap);
}

static char *out, *out_end;

static void out_putc(char c)
{
    if (out < out_end)
        *out++ = c;
}

void ksnprintf(char *buf, u64 size, const char *f, ...)
{
    __builtin_va_list ap;
    out = buf;
    out_end = buf + size - 1;
    __builtin_va_start(ap, f);
    fmt(out_putc, f, ap);
    __builtin_va_end(ap);
    *out = 0;
}
