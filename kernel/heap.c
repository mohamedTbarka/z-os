/* First-fit heap over the RAM above 2 MiB. */

#include "k.h"

#define HEAP_START 0x200000UL
#define HEAP_LIMIT 0xC0000000UL

typedef struct Blk {
    u64 size;           /* payload bytes */
    struct Blk *next;
    u64 free;
    u64 pad;
} Blk;

struct e820 {
    u64 base, len;
    u32 type, acpi;
};

static Blk *head;
static u8 *heap_end;

void heap_init(void)
{
    u32 count = *(const u32 *)0x7000;
    const struct e820 *e = (const struct e820 *)0x7008;
    u64 end = HEAP_START + 0x600000;    /* fallback: assume 8 MiB of RAM */

    for (u32 i = 0; i < count; i++)
        if (e[i].type == 1 && e[i].base <= HEAP_START && e[i].base + e[i].len > HEAP_START)
            end = e[i].base + e[i].len;
    if (end > HEAP_LIMIT)
        end = HEAP_LIMIT;

    heap_end = (u8 *)end;
    head = (Blk *)HEAP_START;
    head->size = end - HEAP_START - sizeof(Blk);
    head->next = NULL;
    head->free = 1;
}

void *kmalloc(u64 n)
{
    n = (n + 15) & ~15UL;
    if (!n)
        n = 16;
    for (Blk *b = head; b; b = b->next) {
        if (!b->free || b->size < n)
            continue;
        if (b->size >= n + sizeof(Blk) + 64) {
            Blk *rest = (Blk *)((u8 *)(b + 1) + n);
            rest->size = b->size - n - sizeof(Blk);
            rest->next = b->next;
            rest->free = 1;
            b->size = n;
            b->next = rest;
        }
        b->free = 0;
        return b + 1;
    }
    return NULL;
}

void kfree(void *p)
{
    if (!p)
        return;
    ((Blk *)p - 1)->free = 1;
    for (Blk *b = head; b; b = b->next)
        while (b->free && b->next && b->next->free) {
            b->size += sizeof(Blk) + b->next->size;
            b->next = b->next->next;
        }
}

u64 heap_total(void)
{
    u64 n = 0;
    for (Blk *b = head; b; b = b->next)
        n += b->size;
    return n;
}

/* Every block must end where the next begins, and the last at the end of
 * RAM: a program that writes past what it was given breaks the header that
 * follows. Nothing is followed before it is known to be inside the heap. */
i64 heap_check(void)
{
    i64 n = 0;
    for (Blk *b = head; b; b = b->next) {
        u8 *end = (u8 *)(b + 1) + b->size;
        if (b->free > 1 || b->size > (u64)(heap_end - (u8 *)(b + 1)) ||
            (b->next ? (u8 *)b->next != end : end != heap_end))
            return -(i64)(u64)b;
        n++;
    }
    return n;
}

u64 heap_free(void)
{
    u64 n = 0;
    for (Blk *b = head; b; b = b->next)
        if (b->free)
            n += b->size;
    return n;
}
