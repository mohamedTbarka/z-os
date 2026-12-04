BUILD := build
IMG := $(BUILD)/z.img

STAGE2_SECTORS := 4
KERNEL_SECTORS := 1024

CC := gcc
CFLAGS := -std=gnu11 -O2 -Wall -Wextra -ffreestanding -fno-stack-protector \
          -fno-pic -fno-pie -mno-red-zone -mgeneral-regs-only -fcf-protection=none \
          -fno-asynchronous-unwind-tables -fno-strict-aliasing \
          -fno-tree-loop-distribute-patterns --param=min-pagesize=0
ASDEFS := -DSTAGE2_SECTORS=$(STAGE2_SECTORS) -DKERNEL_SECTORS=$(KERNEL_SECTORS)

OBJS := $(addprefix $(BUILD)/,entry.o main.o lib.o fmt.o heap.o gfx.o hw.o zc.o shell.o)
QEMU := qemu-system-x86_64 -drive format=raw,file=$(IMG)

.PHONY: all run test boot-test clean

all: $(IMG)

$(BUILD):
	mkdir -p $@

$(BUILD)/boot.bin: boot/boot.asm | $(BUILD)
	nasm -f bin $(ASDEFS) -o $@ $<

$(BUILD)/stage2.bin: boot/stage2.asm | $(BUILD)
	nasm -f bin $(ASDEFS) -o $@ $<

$(BUILD)/entry.o: kernel/entry.asm sys/boot.zc | $(BUILD)
	nasm -f elf64 -o $@ $<

$(BUILD)/%.o: kernel/%.c kernel/k.h kernel/zc.h | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/kernel.elf: $(OBJS) kernel/linker.ld
	ld -nostdlib -static --no-warn-rwx-segments -T kernel/linker.ld -o $@ $(OBJS)

$(BUILD)/kernel.bin: $(BUILD)/kernel.elf
	objcopy -O binary $< $@

$(IMG): $(BUILD)/boot.bin $(BUILD)/stage2.bin $(BUILD)/kernel.bin
	cat $^ > $@
	truncate -s 1M $@

# Boot it in a window. The serial port (this terminal) mirrors the console.
run: $(IMG)
	$(QEMU) -serial stdio

# The compiler on its own, as an ordinary Linux program.
test: | $(BUILD)
	$(CC) -std=gnu11 -O1 -Wall -Wextra -fno-omit-frame-pointer -o $(BUILD)/zc_test \
	    tests/zc_test.c kernel/zc.c kernel/fmt.c
	$(BUILD)/zc_test

# Boot headless and talk to the prompt over the serial port.
boot-test: $(IMG)
	sh tests/boot_test.sh $(IMG)

clean:
	rm -rf $(BUILD)
