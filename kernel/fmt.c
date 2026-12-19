/* printf-style formatting. Every numeric argument is 64 bits wide.
 * Supports %d %i %u %x %X %p %c %s %%, with an optional width and 0 padding. */

typedef unsigned long u64;
typedef long i64;

static void number(void (*put)(char), u64 v, unsigned base, int neg, int width, char pad, int upper)
{
    char t[24];
    int n = 0;
    do {
        unsigned d = v % base;
        t[n++] = d < 10 ? '0' + d : (upper ? 'A' : 'a') + d - 10;
        v /= base;
    } while (v);

    int len = n + neg;
    if (neg && pad == '0')
        put('-');
    while (len++ < width)
        put(pad);
    if (neg && pad != '0')
        put('-');
    while (n)
        put(t[--n]);
}

void fmt(void (*put)(char), const char *f, __builtin_va_list ap)
{
    for (; *f; f++) {
        if (*f != '%') {
            put(*f);
            continue;
        }
        f++;
        char pad = ' ';
        int width = 0, left = 0;
        if (*f == '-') {                /* %-12s: on the left, padded after */
            left = 1;
            f++;
        }
        if (*f == '0') {
            pad = '0';
            f++;
        }
        while (*f >= '0' && *f <= '9')
            width = width * 10 + (*f++ - '0');
        while (*f == 'l')
            f++;

        switch (*f) {
        case 'd':
        case 'i': {
            i64 v = __builtin_va_arg(ap, i64);
            number(put, v < 0 ? -(u64)v : (u64)v, 10, v < 0, width, pad, 0);
            break;
        }
        case 'u':
            number(put, __builtin_va_arg(ap, u64), 10, 0, width, pad, 0);
            break;
        case 'x':
            number(put, __builtin_va_arg(ap, u64), 16, 0, width, pad, 0);
            break;
        case 'X':
            number(put, __builtin_va_arg(ap, u64), 16, 0, width, pad, 1);
            break;
        case 'p':
            put('0');
            put('x');
            number(put, __builtin_va_arg(ap, u64), 16, 0, 0, ' ', 0);
            break;
        case 'c':
            put((char)__builtin_va_arg(ap, i64));
            break;
        case 's': {
            const char *s = __builtin_va_arg(ap, const char *);
            if (!s)
                s = "(null)";
            int len = 0;
            while (s[len])
                len++;
            while (!left && len++ < width)
                put(' ');
            while (*s)
                put(*s++);
            while (left && len++ < width)
                put(' ');
            break;
        }
        case '%':
            put('%');
            break;
        case 0:
            return;
        default:
            put('%');
            put(*f);
        }
    }
}
