#include "k.h"

void kmain(void)
{
    serial_init();
    heap_init();
    gfx_init();
    hw_init();

    con_color(14, 0);
    kprintf("Z");
    con_color(7, 0);
    kprintf("  64-bit, ring 0, one address space. %d MiB free.\n", (i64)(heap_free() >> 20));

    shell();
}
