/* ATA hard disks, read and written in PIO mode: the four legacy places, two
 * channels with a master and a slave each, as QEMU and VMware's IDE give
 * them. CD drives (ATAPI) and SATA disks answer IDENTIFY differently and are
 * left alone. Sectors are 512 bytes, addressed with 28 bits (128 GiB). */

#include "k.h"

#define MAX_DISKS 4
#define TRIES 200000

typedef struct {
    u16 io, ctl;
    u8 slave;
    u64 sectors;
    char model[41];
    const char *place;
} Disk;

static Disk disks[MAX_DISKS];
static int ndisks;

static void pause400(u16 ctl)           /* reading the status four times waits 400 ns */
{
    for (int i = 0; i < 4; i++)
        inb(ctl);
}

static int not_busy(u16 io)
{
    for (int i = 0; i < TRIES; i++) {
        u8 s = inb(io + 7);
        if (!(s & 0x80))
            return s;
    }
    return -1;
}

/* Wait until the disk has data for us, or wants ours. */
static int ready(u16 io)
{
    for (int i = 0; i < TRIES; i++) {
        u8 s = inb(io + 7);
        if (s & 0x80)
            continue;
        if (s & 0x21)                   /* error, or drive fault */
            return -1;
        if (s & 0x08)
            return 0;
    }
    return -1;
}

static void probe(u16 io, u16 ctl, u8 slave, const char *place)
{
    u16 id[256];

    if (inb(io + 7) == 0xFF)            /* nothing on this channel */
        return;
    outb(ctl, 0x02);                    /* no interrupts: we poll */
    outb(io + 6, 0xA0 | slave << 4);
    pause400(ctl);
    outb(io + 2, 0);
    outb(io + 3, 0);
    outb(io + 4, 0);
    outb(io + 5, 0);
    outb(io + 7, 0xEC);                 /* IDENTIFY */
    pause400(ctl);
    if (inb(io + 7) == 0 || not_busy(io) < 0)
        return;
    if (inb(io + 4) || inb(io + 5))     /* ATAPI or SATA: not ours */
        return;
    if (ready(io))
        return;
    for (int i = 0; i < 256; i++)
        id[i] = inw(io);

    Disk *d = &disks[ndisks];
    d->sectors = id[60] | (u64)id[61] << 16;
    if (!d->sectors)
        return;
    d->io = io;
    d->ctl = ctl;
    d->slave = slave;
    d->place = place;
    for (int i = 0; i < 20; i++) {      /* the model name, two bytes swapped per word */
        d->model[2 * i] = id[27 + i] >> 8;
        d->model[2 * i + 1] = id[27 + i] & 0xFF;
    }
    int n = 40;
    while (n > 0 && (d->model[n - 1] == ' ' || !d->model[n - 1]))
        n--;
    d->model[n] = 0;
    ndisks++;
}

void ata_init(void)
{
    probe(0x1F0, 0x3F6, 0, "primary master");
    probe(0x1F0, 0x3F6, 1, "primary slave");
    probe(0x170, 0x376, 0, "secondary master");
    probe(0x170, 0x376, 1, "secondary slave");
}

int ata_count(void) { return ndisks; }
u64 ata_sectors(int d) { return d >= 0 && d < ndisks ? disks[d].sectors : 0; }
const char *ata_model(int d) { return d >= 0 && d < ndisks ? disks[d].model : NULL; }
const char *ata_place(int d) { return d >= 0 && d < ndisks ? disks[d].place : NULL; }

/* n sectors from lba, into or out of buf. 0, or -1 if the disk refused. */
int ata_rw(int dn, u64 lba, u64 n, u8 *buf, int write)
{
    if (dn < 0 || dn >= ndisks || lba + n > disks[dn].sectors || lba + n > 0x0FFFFFFF)
        return -1;
    Disk *d = &disks[dn];
    u16 io = d->io;

    while (n) {
        u64 c = n > 255 ? 255 : n;
        if (not_busy(io) < 0)
            return -1;
        outb(io + 6, 0xE0 | d->slave << 4 | (lba >> 24 & 0x0F));
        pause400(d->ctl);
        outb(io + 2, c);
        outb(io + 3, lba);
        outb(io + 4, lba >> 8);
        outb(io + 5, lba >> 16);
        outb(io + 7, write ? 0x30 : 0x20);
        for (u64 s = 0; s < c; s++) {
            if (ready(io))
                return -1;
            u16 *w = (u16 *)buf;
            for (int i = 0; i < 256; i++) {
                if (write)
                    outw(io, w[i]);
                else
                    w[i] = inw(io);
            }
            buf += 512;
            pause400(d->ctl);
        }
        if (write) {
            if (not_busy(io) < 0)
                return -1;
            outb(io + 7, 0xE7);         /* FLUSH CACHE: on the platter before we go on */
            if (not_busy(io) < 0 || (inb(io + 7) & 0x21))
                return -1;
        }
        lba += c;
        n -= c;
    }
    return 0;
}
