/* Whole-number mathematics for ZC programs, which have no fractions.
 * Angles are in hundredths of a degree; sines and cosines come back
 * multiplied by 65536. */

#include "k.h"

#define Q 30
static i32 quarter[901];            /* sin of 0.0, 0.1, ... 90.0 degrees, times 2^30 */

void math_init(void)
{
    /* Turn a unit vector by a tenth of a degree, 900 times. */
    const i64 sin_step = 1874032, cos_step = 1073740189;
    i64 s = 0, c = 1L << Q;

    for (int i = 0; i <= 900; i++) {
        quarter[i] = s;
        i64 s2 = (s * cos_step + c * sin_step + (1L << (Q - 1))) >> Q;
        c = (c * cos_step - s * sin_step + (1L << (Q - 1))) >> Q;
        s = s2;
    }
    quarter[900] = 1 << Q;
}

/* sin of a, 0 <= a <= 9000, times 2^30: the table, and a straight line between entries. */
static i64 first_quarter(i64 a)
{
    i64 i = a / 10, f = a % 10;
    return f ? quarter[i] + (quarter[i + 1] - quarter[i]) * f / 10 : quarter[i];
}

static i64 sin30(i64 a)
{
    a %= 36000;
    if (a < 0)
        a += 36000;
    if (a <= 9000)
        return first_quarter(a);
    if (a <= 18000)
        return first_quarter(18000 - a);
    if (a <= 27000)
        return -first_quarter(a - 18000);
    return -first_quarter(36000 - a);
}

i64 math_sin(i64 a)
{
    i64 v = sin30(a);
    return v >= 0 ? (v + (1 << 13)) >> 14 : -((-v + (1 << 13)) >> 14);
}

i64 math_cos(i64 a) { return math_sin(a % 36000 + 9000); }

i64 math_sqrt(i64 n)
{
    if (n <= 0)
        return 0;
    u64 r = 0, bit = 1UL << 62, v = n;
    while (bit > v)
        bit >>= 2;
    for (; bit; bit >>= 2) {
        if (v >= r + bit) {
            v -= r + bit;
            r = (r >> 1) + bit;
        } else {
            r >>= 1;
        }
    }
    return r;
}

/* The angle of the point (x, y), 0 to 35999: 0 along x, 9000 along y. */
i64 math_atan2(i64 y, i64 x)
{
    i64 ax = x < 0 ? -x : x, ay = y < 0 ? -y : y;
    if (!ax && !ay)
        return 0;
    while (ax > (1L << 30) || ay > (1L << 30)) {
        ax >>= 1;
        ay >>= 1;
    }

    /* The largest angle in the first quarter whose direction is not past the point. */
    i64 lo = 0, hi = 9000;
    while (lo < hi) {
        i64 mid = (lo + hi + 1) / 2;
        if (first_quarter(mid) * ax <= first_quarter(9000 - mid) * ay)
            lo = mid;
        else
            hi = mid - 1;
    }
    if (lo < 9000 && first_quarter(lo + 1) * ax - first_quarter(8999 - lo) * ay <
                         first_quarter(9000 - lo) * ay - first_quarter(lo) * ax)
        lo++;                       /* the next one is nearer */

    i64 a = x >= 0 ? (y >= 0 ? lo : 36000 - lo) : (y >= 0 ? 18000 - lo : 18000 + lo);
    return a % 36000;
}
