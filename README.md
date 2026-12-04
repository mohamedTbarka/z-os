# Z

A small operating system written from scratch for x86-64 PCs. It boots from
its own boot sector into 64-bit mode, runs everything in ring 0 in a single
address space, and its prompt is a compiler: each line you type is turned
into machine code and executed.

## Build and run

Needs `gcc`, `nasm`, `ld`, `make` and `qemu-system-x86_64`.

    make run         # boot in a QEMU window
    make test        # compiler tests, run as a normal Linux program
    make boot-test   # boot without a display and drive the prompt over serial

At the prompt:

    Help;
    Mandel;
    "%d\n", Fib(20);
    I64 Sq(I64 n) { return n * n; }
    "%d\n", Sq(12);

`KbdFr;` switches the keyboard to AZERTY, `KbdUs;` back to QWERTY.
Ctrl+C stops a running program.

## Layout

| Path | What it is |
|---|---|
| `boot/boot.asm` | Boot sector: loads stage 2 and the kernel from disk |
| `boot/stage2.asm` | Memory map, font, 640x480 video mode, page tables, switch to long mode |
| `kernel/entry.asm` | Kernel entry; embeds `sys/boot.zc` |
| `kernel/hw.c` | Interrupts, timer, keyboard, serial port, PC speaker |
| `kernel/gfx.c` | Framebuffer drawing and the 80x60 text console |
| `kernel/heap.c` | Memory allocator |
| `kernel/zc.c` | The ZC compiler (source text to x86-64 machine code, one pass) |
| `kernel/shell.c` | The prompt, and the functions ZC code can call |
| `sys/boot.zc` | Startup script, written in ZC and compiled at boot |

## Memory map

| Address | Contents |
|---|---|
| `0x0500` | 8x8 font copied from the video ROM |
| `0x1000`-`0x6FFF` | Page tables: first 4 GiB mapped one-to-one |
| `0x7000` | BIOS memory map |
| `0x7400` | Video mode information |
| `0x7C00`, `0x7E00` | Boot sector, stage 2 |
| `0x10000` | Kernel (up to 512 KiB) |
| up to `0x200000` | Stack, growing down |
| `0x200000` and up | Heap |

## The ZC language

A C-like language in the spirit of HolyC.

- Types: `I64`, `U8`, `U0`, pointers to them, and one-dimensional arrays.
- Statements outside a function run immediately; variables declared there are global.
- A statement that starts with a string is a call to `Print`: `"x=%d\n", x;`
- A function that takes no arguments can be called without parentheses: `Cls;`
- `if` `else` `while` `for` `break` `continue` `return`, and the C operators
  except `?:`, the comma operator, casts and `sizeof`.
- At most 6 arguments per call. A function must be defined before it is used.
- No structs, no floating point, no preprocessor.
