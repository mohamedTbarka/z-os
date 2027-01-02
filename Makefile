BUILD := build
IMG := $(BUILD)/z.img

STAGE2_SECTORS := 4
KERNEL_SECTORS := 1024

CC := gcc
CFLAGS := -std=gnu11 -O2 -Wall -Wextra -ffreestanding -fno-stack-protector \
          -fno-pic -fno-pie -mno-red-zone -mgeneral-regs-only -fcf-protection=none \
          -fno-asynchronous-unwind-tables -fno-strict-aliasing \
          -fno-tree-loop-distribute-patterns --param=min-pagesize=0
LD := ld
LDFLAGS := -nostdlib -static --no-warn-rwx-segments -T kernel/linker.ld 
OBJCOPY := objcopy

# The display to fill: the largest video mode that fits in it is used.
RES := 1920x1080
RES_W := $(firstword $(subst x, ,$(RES)))
RES_H := $(lastword $(subst x, ,$(RES)))

ASDEFS := -DSTAGE2_SECTORS=$(STAGE2_SECTORS) -DKERNEL_SECTORS=$(KERNEL_SECTORS) \
          -DRES_W=$(RES_W) -DRES_H=$(RES_H)

OBJS := $(addprefix $(BUILD)/,entry.o main.o lib.o fmt.o heap.o gfx.o math.o tex.o vmware.o hw.o ata.o task.o win.o zc.o shell.o pdf.o)
QEMU := qemu-system-x86_64 -drive format=raw,file=$(IMG)

ISO := $(BUILD)/z.iso
CD_LBA := 24                # where tools/mkiso.py puts the boot image

.PHONY: all iso run live send put test boot-test iso-test clean

all: $(IMG)

$(BUILD):
	mkdir -p $@

$(BUILD)/boot.bin: boot/boot.asm | $(BUILD)
	nasm -f bin $(ASDEFS) -o $@ $<

$(BUILD)/stage2.bin: boot/stage2.asm | $(BUILD)
	nasm -f bin $(ASDEFS) -o $@ $<

# What Z compiles when it starts: the programs, then boot.zc and its banner.
SYS := sys/zellige.zc sys/sky.zc sys/mosque.zc sys/riad.zc sys/talisman.zc sys/lila.zc sys/knots.zc sys/salt.zc sys/jadwal.zc sys/hjab.zc sys/ldoun.zc sys/jelbana.zc sys/shams.zc sys/jnoun.zc sys/bab.zc sys/chfa.zc sys/edit.zc sys/khzana.zc sys/desk.zc sys/mlouk.zc sys/azima.zc sys/help.zc sys/boot.zc

$(BUILD)/sys.zc: $(SYS) | $(BUILD)
	for f in $(SYS); do echo "//: $$(basename $$f)"; cat $$f; done > $@

$(BUILD)/entry.o: kernel/entry.asm $(BUILD)/sys.zc | $(BUILD)
	nasm -f elf64 -o $@ $<

$(BUILD)/%.o: kernel/%.c kernel/k.h kernel/zc.h kernel/pdf.h | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/kernel.elf: $(OBJS) kernel/linker.ld
	$(LD) $(LDFLAGS) -o $@ $(OBJS)

$(BUILD)/kernel.bin: $(BUILD)/kernel.elf
	$(OBJCOPY) -O binary $< $@

$(IMG): $(BUILD)/boot.bin $(BUILD)/stage2.bin $(BUILD)/kernel.bin
	cat $^ > $@
	truncate -s 1M $@

# A CD image, for virtual machines that boot from one (needs python3).
iso: $(ISO)

$(BUILD)/cdboot.bin: boot/boot.asm | $(BUILD)
	nasm -f bin $(ASDEFS) -DCD_LBA=$(CD_LBA) -o $@ $<

$(ISO): $(BUILD)/cdboot.bin $(BUILD)/stage2.bin $(BUILD)/kernel.bin tools/mkiso.py
	cat $(BUILD)/cdboot.bin $(BUILD)/stage2.bin $(BUILD)/kernel.bin > $(BUILD)/cd.img
	truncate -s 1M $(BUILD)/cd.img
	python3 tools/mkiso.py $(BUILD)/cd.img $@

# Boot it full screen, stretched to fit: Ctrl+Alt+F leaves full screen,
# Ctrl+Alt+G gives the mouse back, Ctrl+Alt+Q quits. `make run VIEW=` keeps
# it in a small window. The serial port (this terminal) mirrors the console.
VIEW := -display gtk,zoom-to-fit=on -full-screen

# A second disk for the khzana, where Z keeps files (Format(1); once in Z).
# Outside build/, so that make clean does not lose them.
KZ := khzana.img
DISK := -drive format=raw,file=$(KZ),index=1,media=disk

$(KZ):
	truncate -s 64M $@

run: $(IMG) | $(KZ)
	$(QEMU) $(DISK) $(VIEW) -serial stdio

# Z with its serial ports on sockets: tools/zsend.py sends programs to it
# while it runs (make send F=sys/lila.zc), no rebuilding, and tools/zput.py
# puts files on its desktop (make put F=doc.pdf).
live: $(IMG) | $(KZ)
	$(QEMU) $(DISK) $(VIEW) -serial unix:$(BUILD)/serial.sock,server=on,wait=off \
	    -serial unix:$(BUILD)/serial2.sock,server=on,wait=off

send:
	tools/zsend.py $(BUILD)/serial.sock $(F)

put:
	tools/zput.py $(BUILD)/serial2.sock $(F)

# The compiler on its own, as an ordinary Linux program.
test: | $(BUILD)
	$(CC) -std=gnu11 -O1 -Wall -Wextra -fno-omit-frame-pointer -o $(BUILD)/zc_test \
	    tests/zc_test.c kernel/zc.c kernel/fmt.c
	$(BUILD)/zc_test
	$(CC) -std=gnu11 -O1 -Wall -Wextra -o $(BUILD)/pdf_test tests/pdf_test.c kernel/pdf.c
	$(BUILD)/pdf_test

# Boot headless and talk to the prompt over the serial port.
boot-test: $(IMG)
	sh tests/boot_test.sh $(IMG)

iso-test: $(ISO)
	sh tests/boot_test.sh $(ISO) cdrom

clean:
	rm -rf $(BUILD)
