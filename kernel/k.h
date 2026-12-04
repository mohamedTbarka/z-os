#pragma once

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long u64;
typedef long i64;

#define NULL ((void *)0)

static inline void outb(u16 port, u8 v) { __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(port)); }
static inline u8 inb(u16 port) { u8 v; __asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"(port)); return v; }
static inline void halt(void) { __asm__ volatile("hlt"); }

/* lib.c */
void *memset(void *d, int c, u64 n);
void *memcpy(void *d, const void *s, u64 n);
void *memmove(void *d, const void *s, u64 n);
int memcmp(const void *a, const void *b, u64 n);
u64 strlen(const char *s);
int strcmp(const char *a, const char *b);
/* Every numeric argument is read as 64 bits: pass i64/u64, never int. */
void kprintf(const char *f, ...);

/* fmt.c */
void fmt(void (*put)(char), const char *f, __builtin_va_list ap);

/* heap.c */
void heap_init(void);
void *kmalloc(u64 n);
void kfree(void *p);
u64 heap_free(void);

/* gfx.c: 640x480, 16 colours, 80x60 text cells */
void gfx_init(void);
void gfx_clear(void);
void gfx_plot(i64 x, i64 y, i64 c);
void gfx_line(i64 x0, i64 y0, i64 x1, i64 y1, i64 c);
void gfx_rect(i64 x, i64 y, i64 w, i64 h, i64 c);
void gfx_circle(i64 x, i64 y, i64 r, i64 c);
void con_putc(char c);
void con_color(i64 fg, i64 bg);
void con_goto(i64 col, i64 row);
void con_cursor(int on);

/* hw.c */
#define KEY_UP 0x80
#define KEY_DOWN 0x81
#define KEY_LEFT 0x82
#define KEY_RIGHT 0x83

extern volatile u64 ticks;          /* milliseconds since boot */
extern volatile u8 break_flag;      /* set by Ctrl+C */
extern void (*fault_hook)(void);    /* where a CPU exception resumes */

void serial_init(void);
void serial_putc(char c);
void hw_init(void);
int key_poll(void);                 /* 0 when no key is waiting */
int getkey(void);
void key_flush(void);
void kbd_layout(int fr);
void snd(i64 hz);

/* shell.c */
void shell(void);
