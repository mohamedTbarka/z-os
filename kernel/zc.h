#pragma once

/* ZC: a small C-like language compiled straight to x86-64 machine code.
 * Function definitions are kept; any other top-level statement is compiled,
 * run at once and thrown away. Self-contained: no libc, no kernel needed. */

/* Give the compiler its two memory areas: executable code, and data. */
void zc_init(void *code, long code_size, void *data, long data_size);

/* Expose a native function (System V calling convention, up to 6 integer
 * arguments). nargs < 0 means "any number of arguments". */
void zc_def(const char *name, void *fn, int nargs);

/* Optional hooks compiled into the generated code. Loops call on_break once
 * *break_flag is non-zero; it may return, and the loop then carries on.
 * Functions call on_overflow, which may not return, when the stack pointer
 * falls below *stack_limit. Both are read each time, so they can change. */
void zc_guard(volatile unsigned char *break_flag, void (*on_break)(void),
              const unsigned long *stack_limit, void (*on_overflow)(void));

/* Compile and run. Returns 0, or -1 on a compile error (see zc_error);
 * everything before the failing top-level statement stays in effect.
 * A top-level statement may itself call zc_eval, or switch to another stack
 * that does, as long as no two compilations overlap. */
int zc_eval(const char *src);
const char *zc_error(void);

/* Walk the function table, for listings. Returns NULL past the end. */
const char *zc_function(int index);
