/* Tasks. One runs at a time, on its own stack, until it gives way: when it
 * waits for a key, sleeps, or reaches a loop after its 10 ms are up. A task
 * may own a window; the text it prints goes into that window's grid. */

#include "k.h"

#define STACK_SIZE (256UL << 10)
#define STACK_SPARE (16UL << 10)    /* what the kernel needs below a ZC program */

Task *cur;
u64 stack_limit;
int max_cols, max_rows;

static Task *tasks[MAX_TASKS];

/* Save the registers a C function must preserve, swap stacks, restore. */
void ctx_switch(u64 *save_rsp, u64 next_rsp);
__asm__(".text\n"
        "ctx_switch:\n"
        "    push %rbp\n    push %rbx\n    push %r12\n    push %r13\n    push %r14\n    push %r15\n"
        "    mov %rsp, (%rdi)\n"
        "    mov %rsi, %rsp\n"
        "    pop %r15\n    pop %r14\n    pop %r13\n    pop %r12\n    pop %rbx\n    pop %rbp\n"
        "    ret\n");

/* Who used the processor: the cycles since the last call go to the task that
 * was running, or to nobody when the machine was halted. */
static u64 since, idle;

static u64 lap(void)
{
    u64 now = rdtsc(), used = now - since;
    since = now;
    return used;
}

Task *task_at(int slot)
{
    Task *t = slot >= 0 && slot < MAX_TASKS ? tasks[slot] : NULL;
    return t && t->state != TASK_DEAD ? t : NULL;
}

u64 task_time(const Task *t)
{
    cur->cpu += lap();
    return t ? t->cpu : idle;
}

static int ready(const Task *t)
{
    switch (t->state) {
    case TASK_RUN:
        return 1;
    case TASK_SLEEP:
        return ticks >= t->wake || t->brk;
    case TASK_KEYS:
        return t->khead != t->ktail;
    }
    return 0;
}

void task_yield(void)
{
    cur->cpu += lap();
    for (;;) {
        for (int i = 1; i <= MAX_TASKS; i++) {
            Task *t = tasks[(cur->slot + i) % MAX_TASKS];
            if (!t || !ready(t))
                continue;
            if (t != cur) {
                Task *prev = cur;
                cur = t;
                stack_limit = t->stack_limit;
                ctx_switch(&prev->rsp, t->rsp);
            }
            return;
        }
        halt();                     /* nobody has anything to do */
        idle += lap();
    }
}

void task_sleep(u64 ms)
{
    cur->wake = ticks + ms;
    cur->state = TASK_SLEEP;
    task_yield();
    cur->state = TASK_RUN;
}

static void task_start(void)
{
    cur->entry(cur->arg);
    task_exit();
}

static Task *task_new(const char *title, int cols, int rows)
{
    int slot = 0;
    while (slot < MAX_TASKS && tasks[slot])
        slot++;
    if (slot == MAX_TASKS)
        return NULL;

    Task *t = kmalloc(sizeof *t);
    u16 *cells = cols ? kmalloc(max_rows * max_cols * sizeof *cells) : NULL;
    if (!t || (cols && !cells)) {
        kfree(t);
        kfree(cells);
        return NULL;
    }
    memset(t, 0, sizeof *t);
    t->cells = cells;
    t->slot = slot;
    t->cols = cols;
    t->rows = rows;
    t->fg = 7;
    for (int i = 0; title[i] && i < (int)sizeof t->title - 1; i++)
        t->title[i] = title[i] >= 32 && title[i] < 127 ? title[i] : ' ';
    con_clear(t);
    return t;
}

void task_init(void)
{
    /* The code that is running becomes the first task, on the boot stack. */
    since = rdtsc();
    max_cols = screen_s / CELL;
    max_rows = screen_cap_h / CELL;
    int cols = screen_w / CELL, rows = screen_h / CELL;
    cur = task_new("Terminal", cols - 8 < 100 ? cols - 8 : 100, rows - 14 < 50 ? rows - 14 : 50);
    cur->stack_limit = stack_limit = 0x100000 + STACK_SPARE;
    tasks[cur->slot] = cur;
}

Task *task_spawn(const char *title, void (*entry)(void *), void *arg, int cols, int rows)
{
    Task *t = task_new(title, cols, rows);
    if (!t)
        return NULL;
    t->stack = kmalloc(STACK_SIZE);
    if (!t->stack) {
        kfree(t->cells);
        kfree(t);
        return NULL;
    }
    t->stack_limit = (u64)t->stack + STACK_SPARE;
    t->entry = entry;
    t->arg = arg;

    /* What ctx_switch expects to find: six registers, then where to go. */
    u64 *sp = (u64 *)(t->stack + STACK_SIZE);
    *--sp = 0;
    *--sp = (u64)task_start;
    for (int i = 0; i < 6; i++)
        *--sp = 0;
    t->rsp = (u64)sp;

    tasks[t->slot] = t;
    if (cols)
        wm_add(t);
    return t;
}

void task_kill(Task *t)
{
    if (t->state == TASK_DEAD)
        return;
    if (t->cols)
        wm_remove(t);
    t->state = TASK_DEAD;
    if (t == cur)
        task_yield();               /* never comes back */
}

void task_exit(void)
{
    task_kill(cur);
    for (;;)
        halt();
}

/* Free the tasks that have ended. A task cannot free its own stack. */
void task_reap(void)
{
    for (int i = 0; i < MAX_TASKS; i++) {
        Task *t = tasks[i];
        if (!t || t->state != TASK_DEAD || t == cur)
            continue;
        tasks[i] = NULL;
        kfree(t->stack);
        kfree(t->mem);
        kfree(t->layer);
        kfree(t->cells);
        kfree(t->hist);
        kfree(t);
    }
}

/* ---- keys ---- */

volatile u64 last_input, jitter;

void input_mark(void)
{
    last_input = ticks;
    jitter = (jitter << 7 | jitter >> 57) ^ rdtsc();
}

void key_post_to(Task *t, u8 c)
{
    if (t && (t->khead + 1) % sizeof t->keys != t->ktail) {
        t->keys[t->khead] = c;
        t->khead = (t->khead + 1) % sizeof t->keys;
    }
}

void key_post(u8 c)
{
    Task *t = focus;
    input_mark();
    if (wm_veiled)                      /* the key only lifts the veil */
        return;
    if (t && t->back) {                 /* typing brings the window back to the bottom */
        t->back = 0;
        wm_dirty = 1;
    }
    key_post_to(t, c);
}

void key_break(void)
{
    Task *t = focus;
    if (wm_veiled)
        return;
    if (t)
        t->brk = 1;
    attention = 1;
}

int key_poll(void)
{
    if (cur->khead == cur->ktail)
        return 0;
    int c = cur->keys[cur->ktail];
    cur->ktail = (cur->ktail + 1) % sizeof cur->keys;
    return c;
}

void key_wait(void)
{
    cur->state = TASK_KEYS;
    task_yield();
    cur->state = TASK_RUN;
}

int getkey(void)
{
    for (;;) {
        int c = key_poll();
        if (c)
            return c;
        key_wait();
    }
}

void key_flush(void)
{
    cur->ktail = cur->khead;
}

/* ---- text: written to the serial port and to the window's grid ---- */

static void put_cell(Task *t, char c)
{
    CELLS(t, t->cy)[t->cx] = (u8)c | t->fg << 8 | t->bg << 12;
}

void con_clear(Task *t)
{
    for (int i = 0; t->cells && i < max_rows * max_cols; i++)
        t->cells[i] = ' ' | t->fg << 8 | t->bg << 12;
    t->cx = t->cy = 0;
    t->back = 0;
}

/* ---- the scrollback: rows that went off the top, to scroll back to ---- */

static int kept(Task *t) { return t->nhist < SCROLLBACK ? (int)t->nhist : SCROLLBACK; }

void con_keep(Task *t, int row)
{
    if (!t->hist && !(t->hist = kmalloc((u64)SCROLLBACK * max_cols * sizeof *t->hist)))
        return;
    memcpy(t->hist + t->nhist % SCROLLBACK * max_cols, CELLS(t, row), max_cols * sizeof *t->hist);
    t->nhist++;
    if (t->back && t->back < kept(t))   /* what is being read stays in place */
        t->back++;
}

const u16 *con_row(Task *t, int row)
{
    int i = row - t->back;
    if (i >= 0 || !t->hist)
        return CELLS(t, i < 0 ? 0 : i);
    return t->hist + (t->nhist + i) % SCROLLBACK * max_cols;
}

void con_scroll(Task *t, int rows)
{
    int b = t->back + rows;
    t->back = b < 0 ? 0 : b > kept(t) ? kept(t) : b;
    wm_dirty = 1;
}

static void newline(Task *t)
{
    t->cx = 0;
    if (++t->cy < t->rows)
        return;
    t->cy = t->rows - 1;
    con_keep(t, 0);
    memmove(t->cells, CELLS(t, 1), (t->rows - 1) * max_cols * sizeof *t->cells);
    for (int c = 0; c < max_cols; c++)
        CELLS(t, t->cy)[c] = ' ' | t->fg << 8 | t->bg << 12;
}

void con_putc(char c)
{
    Task *t = wm_target();
    int win = t->cols > 0;

    wm_dirty = 1;
    switch (c) {
    case '\n':
        serial_putc('\r');
        serial_putc('\n');
        if (win)
            newline(t);
        return;
    case '\r':
        serial_putc('\r');
        t->cx = 0;
        return;
    case '\b':
        if (!win)
            return;
        if (t->cx > 0) {
            t->cx--;
        } else if (t->cy > 0) {
            t->cy--;
            t->cx = t->cols - 1;
        } else {
            return;
        }
        serial_putc('\b');
        serial_putc(' ');
        serial_putc('\b');
        put_cell(t, ' ');
        return;
    case '\t':
        do
            con_putc(' ');
        while (win && (t->cx & 3));
        return;
    }
    serial_putc(c);
    if (!win)
        return;
    put_cell(t, c);
    if (++t->cx >= t->cols)
        newline(t);
}

void con_color(i64 fg, i64 bg)
{
    Task *t = wm_target();
    t->fg = fg & 15;
    t->bg = bg & 15;
}

void con_goto(i64 col, i64 row)
{
    Task *t = wm_target();
    if (!t->cols)
        return;
    t->cx = col < 0 ? 0 : col >= t->cols ? t->cols - 1 : col;
    t->cy = row < 0 ? 0 : row >= t->rows ? t->rows - 1 : row;
}

void con_cursor(int on)
{
    wm_target()->cursor = on;
    wm_dirty = 1;
}
