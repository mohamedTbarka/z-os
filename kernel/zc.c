/* ZC compiler: one pass, source text in, x86-64 machine code out.
 *
 * Code generation is a plain stack machine. An expression leaves its value in
 * rax; a binary operator pushes the left side, evaluates the right side, then
 * combines them through rcx. Every value is 64 bits wide except what a U8
 * pointer points at. Locals live below rbp.
 */

#include "zc.h"

typedef long i64;
typedef unsigned long u64;
typedef unsigned char u8;
typedef unsigned int u32;

#define NAME_MAX 32
#define STR_MAX 512
#define MAX_SYMS 2048
#define MAX_LOCALS 64
#define MAX_LOOPS 16
#define MAX_BREAKS 64

enum {
    T_EOF = 256, T_NUM, T_STR, T_ID,
    T_EQ, T_NE, T_LE, T_GE, T_SHL, T_SHR, T_ANDAND, T_OROR, T_INC, T_DEC,
    T_ADDA, T_SUBA, T_MULA, T_DIVA, T_MODA, T_ANDA, T_ORA, T_XORA, T_SHLA, T_SHRA,
    K_IF, K_ELSE, K_WHILE, K_FOR, K_RETURN, K_BREAK, K_CONTINUE, K_I64, K_U8, K_U0,
};

/* A type is a base plus TY_PTR per level of indirection. */
enum { TY_I64, TY_U8, TY_U0, TY_PTR = 4 };

enum { S_GLOBAL, S_LOCAL, S_FUNC };

typedef struct {
    char name[NAME_MAX];
    int kind, type, nargs, array;
    i64 addr;           /* absolute address, or offset from rbp for locals */
} Sym;

typedef struct {
    int type;
    int lv;             /* rax holds the address of the value, not the value */
} V;

static struct {
    u8 *cp, *code_end;
    u8 *dp, *data_end;

    const char *src;
    int line;
    int tok;
    i64 num;
    char str[STR_MAX];
    int slen;
    char id[NAME_MAX];

    Sym *syms;          /* MAX_SYMS of them, at the start of the data area */
    int nsyms;
    Sym locals[MAX_LOCALS];
    int nlocals;

    int frame;          /* bytes of locals in the current function */
    int depth;          /* values currently pushed, for stack alignment */
    int in_func, block;

    u8 *loop_cont[MAX_LOOPS];
    int loop_brk0[MAX_LOOPS];
    int nloops;
    u8 *brk[MAX_BREAKS];
    int nbrk;

    u8 *save_cp, *save_dp;
    int save_nsyms;

    volatile u8 *brk_flag;
    void (*on_break)(void);
    const u64 *stack_limit;
    void (*on_overflow)(void);

    void *jb[5];
    char err[160];
} Z;

/* ---- errors ---- */

static char *put_str(char *p, char *end, const char *s)
{
    while (*s && p < end)
        *p++ = *s++;
    return p;
}

__attribute__((noreturn)) static void fail(const char *msg, const char *arg)
{
    char *p = Z.err, *end = Z.err + sizeof Z.err - 1;
    char digits[12];
    int n = 0, line = Z.line;

    do
        digits[n++] = '0' + line % 10;
    while (line /= 10);
    p = put_str(p, end, "line ");
    while (n && p < end)
        *p++ = digits[--n];
    p = put_str(p, end, ": ");
    p = put_str(p, end, msg);
    if (arg) {
        p = put_str(p, end, " '");
        p = put_str(p, end, arg);
        p = put_str(p, end, "'");
    }
    *p = 0;
    __builtin_longjmp(Z.jb, 1);
}

static int same(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

/* ---- lexer ---- */

static int escape(const char **ps)
{
    int c = *(*ps)++;
    switch (c) {
    case 'n': return '\n';
    case 't': return '\t';
    case 'r': return '\r';
    case 'b': return '\b';
    case 'e': return 27;
    case '0': return 0;
    case 'x': {                         /* "\x82": a byte, such as a letter of code page 437 */
        int v = 0;
        for (int i = 0; i < 2; i++) {
            int d = **ps;
            int h = d >= '0' && d <= '9' ? d - '0' : d >= 'a' && d <= 'f' ? d - 'a' + 10 :
                    d >= 'A' && d <= 'F' ? d - 'A' + 10 : -1;
            if (h < 0)
                break;
            v = v * 16 + h;
            (*ps)++;
        }
        return v;
    }
    }
    return c;
}

static int is_alpha(int c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static int is_digit(int c)
{
    return c >= '0' && c <= '9';
}

static void next(void)
{
    static const struct { const char *text; int tok; } ops[] = {
        {"<<=", T_SHLA}, {">>=", T_SHRA},
        {"==", T_EQ}, {"!=", T_NE}, {"<=", T_LE}, {">=", T_GE}, {"<<", T_SHL}, {">>", T_SHR},
        {"&&", T_ANDAND}, {"||", T_OROR}, {"++", T_INC}, {"--", T_DEC},
        {"+=", T_ADDA}, {"-=", T_SUBA}, {"*=", T_MULA}, {"/=", T_DIVA}, {"%=", T_MODA},
        {"&=", T_ANDA}, {"|=", T_ORA}, {"^=", T_XORA},
    };
    static const struct { const char *text; int tok; } words[] = {
        {"if", K_IF}, {"else", K_ELSE}, {"while", K_WHILE}, {"for", K_FOR},
        {"return", K_RETURN}, {"break", K_BREAK}, {"continue", K_CONTINUE},
        {"I64", K_I64}, {"U8", K_U8}, {"U0", K_U0},
    };
    const char *s = Z.src;

    for (;;) {
        while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') {
            if (*s == '\n')
                Z.line++;
            s++;
        }
        if (s[0] == '/' && s[1] == '/') {
            while (*s && *s != '\n')
                s++;
        } else if (s[0] == '/' && s[1] == '*') {
            s += 2;
            while (*s && !(s[0] == '*' && s[1] == '/')) {
                if (*s == '\n')
                    Z.line++;
                s++;
            }
            if (*s)
                s += 2;
        } else {
            break;
        }
    }

    if (!*s) {
        Z.tok = T_EOF;
        Z.src = s;
        return;
    }

    if (is_digit(*s)) {
        u64 v = 0;
        if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
            s += 2;
            for (;; s++) {
                int c = *s, d;
                if (is_digit(c))
                    d = c - '0';
                else if (c >= 'a' && c <= 'f')
                    d = c - 'a' + 10;
                else if (c >= 'A' && c <= 'F')
                    d = c - 'A' + 10;
                else
                    break;
                v = v * 16 + d;
            }
        } else {
            while (is_digit(*s))
                v = v * 10 + (*s++ - '0');
        }
        Z.num = (i64)v;
        Z.tok = T_NUM;
        Z.src = s;
        return;
    }

    if (is_alpha(*s)) {
        int n = 0;
        while (is_alpha(*s) || is_digit(*s)) {
            if (n >= NAME_MAX - 1)
                fail("name too long", 0);
            Z.id[n++] = *s++;
        }
        Z.id[n] = 0;
        Z.tok = T_ID;
        for (unsigned i = 0; i < sizeof words / sizeof *words; i++)
            if (same(Z.id, words[i].text))
                Z.tok = words[i].tok;
        Z.src = s;
        return;
    }

    if (*s == '\'') {
        s++;
        if (!*s || *s == '\n')
            fail("unfinished character", 0);
        if (*s == '\\') {
            s++;
            Z.num = escape(&s);
        } else {
            Z.num = (u8)*s++;
        }
        if (*s != '\'')
            fail("unfinished character", 0);
        Z.tok = T_NUM;
        Z.src = s + 1;
        return;
    }

    if (*s == '"') {
        int n = 0;
        s++;
        while (*s != '"') {
            int c;
            if (!*s || *s == '\n')
                fail("unfinished string", 0);
            if (*s == '\\') {
                s++;
                c = escape(&s);
            } else {
                c = *s++;
            }
            if (n >= STR_MAX - 1)
                fail("string too long", 0);
            Z.str[n++] = c;
        }
        Z.str[n] = 0;
        Z.slen = n;
        Z.tok = T_STR;
        Z.src = s + 1;
        return;
    }

    for (unsigned i = 0; i < sizeof ops / sizeof *ops; i++) {
        const char *t = ops[i].text;
        int n = 0;
        while (t[n] && s[n] == t[n])
            n++;
        if (!t[n]) {
            Z.tok = ops[i].tok;
            Z.src = s + n;
            return;
        }
    }
    Z.tok = (u8)*s;
    Z.src = s + 1;
}

static const char *tok_text(void)
{
    static char one[2];
    switch (Z.tok) {
    case T_EOF: return "end of input";
    case T_NUM: return "number";
    case T_STR: return "string";
    case T_ID: return Z.id;
    }
    if (Z.tok < 256) {
        one[0] = Z.tok;
        return one;
    }
    return Z.tok >= K_IF ? Z.id : "operator";
}

static void expect(int t)
{
    if (Z.tok != t) {
        char want[2] = {t, 0};
        fail("expected", want);
    }
    next();
}

/* ---- code emission ---- */

static void e1(int b)
{
    if (Z.cp >= Z.code_end)
        fail("out of code memory", 0);
    *Z.cp++ = b;
}

static void en(const u8 *b, int n)
{
    while (n--)
        e1(*b++);
}

#define E(...) \
    do { \
        const u8 b_[] = {__VA_ARGS__}; \
        en(b_, sizeof b_); \
    } while (0)

static void put32(u8 *at, u32 v)
{
    at[0] = v;
    at[1] = v >> 8;
    at[2] = v >> 16;
    at[3] = v >> 24;
}

static void e4(u32 v)
{
    for (int i = 0; i < 4; i++)
        e1(v >> (8 * i));
}

static void e8(u64 v)
{
    for (int i = 0; i < 8; i++)
        e1(v >> (8 * i));
}

/* Make the rel32 jump operand at `at` land on `target`. */
static void patch(u8 *at, u8 *target)
{
    put32(at, (u32)(target - (at + 4)));
}

static void jmp_to(u8 *target)
{
    e1(0xE9);
    e4((u32)(target - (Z.cp + 4)));
}

static void imm(i64 v)
{
    if (v >= 0 && v <= 0x7FFFFFFF) {
        e1(0xB8);                       /* mov eax, imm32 */
        e4(v);
    } else {
        E(0x48, 0xB8);                  /* mov rax, imm64 */
        e8(v);
    }
}

static void push(void)
{
    e1(0x50);                           /* push rax */
    Z.depth++;
}

static void pop_rax(void)
{
    e1(0x58);
    Z.depth--;
}

static void pop_rcx(void)
{
    e1(0x59);
    Z.depth--;
}

static int is_ptr(int t)
{
    return t >= TY_PTR;
}

static int size_of(int t)
{
    return t == TY_U8 ? 1 : 8;
}

/* Does stepping a pointer of type t move by 8 bytes? */
static int wide_ptr(int t)
{
    return is_ptr(t) && size_of(t - TY_PTR) == 8;
}

static void load(int t)
{
    if (t == TY_U8)
        E(0x0F, 0xB6, 0x00);            /* movzx eax, byte [rax] */
    else
        E(0x48, 0x8B, 0x00);            /* mov rax, [rax] */
}

static void store(int t)
{
    if (t == TY_U8)
        E(0x88, 0x01);                  /* mov [rcx], al */
    else
        E(0x48, 0x89, 0x01);            /* mov [rcx], rax */
}

static V rv(V v)
{
    if (v.lv) {
        load(v.type);
        v.lv = 0;
    }
    return v;
}

static void call_hook(void (*hook)(void))
{
    E(0x49, 0xBB);                      /* mov r11, hook */
    e8((u64)hook);
    E(0x41, 0xFF, 0xD3);                /* call r11 */
}

static void check_break(void)
{
    if (!Z.brk_flag)
        return;
    E(0x49, 0xBB);                      /* mov r11, &flag */
    e8((u64)Z.brk_flag);
    E(0x41, 0x80, 0x3B, 0x00);          /* cmp byte [r11], 0 */
    E(0x74, 0x0D);                      /* je over the call */
    call_hook(Z.on_break);
}

static void check_stack(void)
{
    if (!Z.stack_limit)
        return;
    E(0x49, 0xBB);                      /* mov r11, &limit */
    e8((u64)Z.stack_limit);
    E(0x49, 0x3B, 0x23);                /* cmp rsp, [r11] */
    E(0x77, 0x0D);                      /* ja over the call */
    call_hook(Z.on_overflow);
}

/* ---- symbols and data ---- */

static void *dalloc(i64 n)
{
    n = (n + 7) & ~7L;
    if (n < 0 || n > Z.data_end - Z.dp)
        fail("out of data memory", 0);
    u8 *p = Z.dp;
    Z.dp += n;
    for (i64 i = 0; i < n; i++)
        p[i] = 0;
    return p;
}

static void set_name(Sym *s, const char *name)
{
    int i = 0;
    for (; name[i] && i < NAME_MAX - 1; i++)
        s->name[i] = name[i];
    s->name[i] = 0;
}

static Sym *find(const char *name)
{
    for (int i = Z.nlocals - 1; i >= 0; i--)
        if (same(Z.locals[i].name, name))
            return &Z.locals[i];
    for (int i = Z.nsyms - 1; i >= 0; i--)
        if (same(Z.syms[i].name, name))
            return &Z.syms[i];
    return 0;
}

static Sym *add_sym(const char *name, int kind, int type)
{
    if (Z.nsyms >= MAX_SYMS)
        fail("too many names", 0);
    Sym *s = &Z.syms[Z.nsyms++];
    set_name(s, name);
    s->kind = kind;
    s->type = type;
    s->nargs = 0;
    s->array = 0;
    s->addr = 0;
    return s;
}

static Sym *add_local(const char *name, int type, int size)
{
    if (Z.nlocals >= MAX_LOCALS)
        fail("too many local variables", 0);
    Sym *s = &Z.locals[Z.nlocals++];
    set_name(s, name);
    s->kind = S_LOCAL;
    s->type = type;
    s->nargs = 0;
    s->array = 0;
    Z.frame += size;
    s->addr = -Z.frame;
    return s;
}

static void addr_of(Sym *s)
{
    if (s->kind == S_LOCAL) {
        E(0x48, 0x8D, 0x85);            /* lea rax, [rbp + offset] */
        e4((u32)s->addr);
    } else {
        E(0x48, 0xB8);                  /* mov rax, address */
        e8((u64)s->addr);
    }
}

/* ---- expressions ---- */

static V assign(void);

static void expr(void)
{
    rv(assign());
}

/* n arguments are on the stack: move them to registers and call f. */
static V call_with(Sym *f, int n)
{
    static const u8 pops[6][2] = {
        {0x5F, 0}, {0x5E, 0}, {0x5A, 0}, {0x59, 0}, {0x41, 0x58}, {0x41, 0x59},
    };

    if (f->nargs >= 0 && n != f->nargs)
        fail("wrong number of arguments for", f->name);
    for (int i = n - 1; i >= 0; i--) {
        e1(pops[i][0]);                 /* pop rdi, rsi, rdx, rcx, r8, r9 */
        if (pops[i][1])
            e1(pops[i][1]);
        Z.depth--;
    }

    int odd = Z.depth & 1;              /* keep rsp 16-byte aligned at the call */
    if (odd)
        E(0x48, 0x83, 0xEC, 0x08);      /* sub rsp, 8 */
    E(0x49, 0xBB);                      /* mov r11, f */
    e8((u64)f->addr);
    E(0x31, 0xC0);                      /* xor eax, eax */
    E(0x41, 0xFF, 0xD3);                /* call r11 */
    if (odd)
        E(0x48, 0x83, 0xC4, 0x08);      /* add rsp, 8 */
    return (V){f->type, 0};
}

static int arguments(int n)
{
    for (;;) {
        expr();
        push();
        if (++n > 6)
            fail("more than 6 arguments", 0);
        if (Z.tok != ',')
            return n;
        next();
    }
}

/* A function name is a call, with or without an argument list. */
static V call(Sym *f)
{
    int n = 0;
    if (Z.tok == '(') {
        next();
        if (Z.tok != ')')
            n = arguments(0);
        expect(')');
    }
    return call_with(f, n);
}

static V string_literal(void)
{
    u8 *p = dalloc(Z.slen + 1);
    for (int i = 0; i < Z.slen; i++)
        p[i] = Z.str[i];
    E(0x48, 0xB8);                      /* mov rax, address */
    e8((u64)p);
    next();
    return (V){TY_U8 + TY_PTR, 0};
}

static V primary(void)
{
    if (Z.tok == T_NUM) {
        imm(Z.num);
        next();
        return (V){TY_I64, 0};
    }
    if (Z.tok == T_STR)
        return string_literal();
    if (Z.tok == '(') {
        next();
        V v = assign();
        expect(')');
        return v;
    }
    if (Z.tok == T_ID) {
        Sym *s = find(Z.id);
        if (!s)
            fail("undefined name", Z.id);
        next();
        if (s->kind == S_FUNC)
            return call(s);
        addr_of(s);
        if (s->array)
            return (V){s->type + TY_PTR, 0};
        return (V){s->type, 1};
    }
    fail("unexpected", tok_text());
}

/* rax = address of a variable: add d to it in place. */
static void incdec(int t, int d, int post)
{
    if (wide_ptr(t))
        d *= 8;
    E(0x48, 0x89, 0xC1);                /* mov rcx, rax */
    if (t == TY_U8)
        E(0x0F, 0xB6, 0x01);            /* movzx eax, byte [rcx] */
    else
        E(0x48, 0x8B, 0x01);            /* mov rax, [rcx] */
    E(0x48, 0x05);                      /* add rax, d */
    e4((u32)d);
    store(t);
    if (post) {
        E(0x48, 0x2D);                  /* sub rax, d */
        e4((u32)d);
    }
}

static V postfix(void)
{
    V v = primary();
    for (;;) {
        if (Z.tok == '[') {
            next();
            v = rv(v);
            if (!is_ptr(v.type))
                fail("not a pointer or an array", 0);
            push();
            expr();
            expect(']');
            if (wide_ptr(v.type))
                E(0x48, 0xC1, 0xE0, 0x03);  /* shl rax, 3 */
            pop_rcx();
            E(0x48, 0x01, 0xC8);        /* add rax, rcx */
            v = (V){v.type - TY_PTR, 1};
        } else if (Z.tok == T_INC || Z.tok == T_DEC) {
            if (!v.lv)
                fail("not a variable", 0);
            incdec(v.type, Z.tok == T_INC ? 1 : -1, 1);
            next();
            v.lv = 0;
        } else {
            return v;
        }
    }
}

static V unary(void)
{
    int op = Z.tok;
    V v;

    switch (op) {
    case '-':
        next();
        rv(unary());
        E(0x48, 0xF7, 0xD8);            /* neg rax */
        return (V){TY_I64, 0};
    case '!':
        next();
        rv(unary());
        E(0x48, 0x85, 0xC0);            /* test rax, rax */
        E(0x0F, 0x94, 0xC0);            /* sete al */
        E(0x0F, 0xB6, 0xC0);            /* movzx eax, al */
        return (V){TY_I64, 0};
    case '~':
        next();
        rv(unary());
        E(0x48, 0xF7, 0xD0);            /* not rax */
        return (V){TY_I64, 0};
    case '*':
        next();
        v = rv(unary());
        if (!is_ptr(v.type))
            fail("not a pointer", 0);
        return (V){v.type - TY_PTR, 1};
    case '&':
        next();
        if (Z.tok == T_ID) {            /* &Function is its address, as a number */
            Sym *f = find(Z.id);
            if (f && f->kind == S_FUNC) {
                imm(f->addr);
                next();
                return (V){TY_I64, 0};
            }
        }
        v = unary();
        if (!v.lv)
            fail("cannot take the address of that", 0);
        return (V){v.type + TY_PTR, 0};
    case T_INC:
    case T_DEC:
        next();
        v = unary();
        if (!v.lv)
            fail("not a variable", 0);
        incdec(v.type, op == T_INC ? 1 : -1, 0);
        v.lv = 0;
        return v;
    }
    return postfix();
}

/* rax = left, rcx = right. Returns the type of the result. */
static int binop(int op, int lt, int rt)
{
    int cc = 0;

    switch (op) {
    case '+':
        if (wide_ptr(lt) && !is_ptr(rt))
            E(0x48, 0xC1, 0xE1, 0x03);  /* shl rcx, 3 */
        else if (wide_ptr(rt) && !is_ptr(lt))
            E(0x48, 0xC1, 0xE0, 0x03);  /* shl rax, 3 */
        E(0x48, 0x01, 0xC8);            /* add rax, rcx */
        return is_ptr(lt) ? lt : is_ptr(rt) ? rt : TY_I64;
    case '-':
        if (wide_ptr(lt) && !is_ptr(rt))
            E(0x48, 0xC1, 0xE1, 0x03);  /* shl rcx, 3 */
        E(0x48, 0x29, 0xC8);            /* sub rax, rcx */
        if (is_ptr(lt) && is_ptr(rt)) {
            if (wide_ptr(lt))
                E(0x48, 0xC1, 0xF8, 0x03);  /* sar rax, 3 */
            return TY_I64;
        }
        return is_ptr(lt) ? lt : TY_I64;
    case '*':
        E(0x48, 0x0F, 0xAF, 0xC1);      /* imul rax, rcx */
        return TY_I64;
    case '/':
        E(0x48, 0x99, 0x48, 0xF7, 0xF9);    /* cqo; idiv rcx */
        return TY_I64;
    case '%':
        E(0x48, 0x99, 0x48, 0xF7, 0xF9);    /* cqo; idiv rcx */
        E(0x48, 0x89, 0xD0);            /* mov rax, rdx */
        return TY_I64;
    case '&':
        E(0x48, 0x21, 0xC8);
        return TY_I64;
    case '|':
        E(0x48, 0x09, 0xC8);
        return TY_I64;
    case '^':
        E(0x48, 0x31, 0xC8);
        return TY_I64;
    case T_SHL:
        E(0x48, 0xD3, 0xE0);            /* shl rax, cl */
        return TY_I64;
    case T_SHR:
        E(0x48, 0xD3, 0xF8);            /* sar rax, cl */
        return TY_I64;
    case T_EQ: cc = 0x94; break;
    case T_NE: cc = 0x95; break;
    case '<': cc = 0x9C; break;
    case T_GE: cc = 0x9D; break;
    case T_LE: cc = 0x9E; break;
    case '>': cc = 0x9F; break;
    }
    E(0x48, 0x39, 0xC8);                /* cmp rax, rcx */
    E(0x0F, cc, 0xC0);                  /* setcc al */
    E(0x0F, 0xB6, 0xC0);                /* movzx eax, al */
    return TY_I64;
}

static int precedence(int t)
{
    switch (t) {
    case T_OROR: return 1;
    case T_ANDAND: return 2;
    case '|': return 3;
    case '^': return 4;
    case '&': return 5;
    case T_EQ: case T_NE: return 6;
    case '<': case '>': case T_LE: case T_GE: return 7;
    case T_SHL: case T_SHR: return 8;
    case '+': case '-': return 9;
    case '*': case '/': case '%': return 10;
    }
    return 0;
}

static V binary(int min)
{
    V l = unary();
    for (;;) {
        int op = Z.tok, p = precedence(op);
        if (!p || p < min)
            return l;
        next();
        l = rv(l);

        if (op == T_ANDAND || op == T_OROR) {
            int jcc = op == T_ANDAND ? 0x84 : 0x85;     /* je / jne */
            E(0x48, 0x85, 0xC0, 0x0F, jcc);
            u8 *j1 = Z.cp;
            e4(0);
            rv(binary(p + 1));
            E(0x48, 0x85, 0xC0, 0x0F, jcc);
            u8 *j2 = Z.cp;
            e4(0);
            if (op == T_ANDAND) {
                E(0xB8, 1, 0, 0, 0);    /* mov eax, 1 */
                E(0xEB, 0x02);          /* jmp over */
                patch(j1, Z.cp);
                patch(j2, Z.cp);
                E(0x31, 0xC0);          /* xor eax, eax */
            } else {
                E(0x31, 0xC0);
                E(0xEB, 0x05);
                patch(j1, Z.cp);
                patch(j2, Z.cp);
                E(0xB8, 1, 0, 0, 0);
            }
            l = (V){TY_I64, 0};
            continue;
        }

        push();
        V r = rv(binary(p + 1));
        E(0x48, 0x89, 0xC1);            /* mov rcx, rax */
        pop_rax();
        l = (V){binop(op, l.type, r.type), 0};
    }
}

static int compound(int t)
{
    switch (t) {
    case T_ADDA: return '+';
    case T_SUBA: return '-';
    case T_MULA: return '*';
    case T_DIVA: return '/';
    case T_MODA: return '%';
    case T_ANDA: return '&';
    case T_ORA: return '|';
    case T_XORA: return '^';
    case T_SHLA: return T_SHL;
    case T_SHRA: return T_SHR;
    }
    return 0;
}

static V assign(void)
{
    V l = binary(1);
    int op = compound(Z.tok);

    if (Z.tok != '=' && !op)
        return l;
    if (!l.lv)
        fail("cannot assign to that", 0);
    next();
    push();                             /* the address */
    if (op) {
        load(l.type);
        push();                         /* the current value */
        V r = rv(assign());
        E(0x48, 0x89, 0xC1);            /* mov rcx, rax */
        pop_rax();
        binop(op, l.type, r.type);
    } else {
        rv(assign());
    }
    pop_rcx();
    store(l.type);
    return (V){l.type, 0};
}

/* ---- statements ---- */

static void stmt(void);

static int is_type(int t)
{
    return t == K_I64 || t == K_U8 || t == K_U0;
}

static int base_type(void)
{
    int t = Z.tok == K_I64 ? TY_I64 : Z.tok == K_U8 ? TY_U8 : TY_U0;
    next();
    return t;
}

static int stars(int t)
{
    while (Z.tok == '*') {
        t += TY_PTR;
        next();
    }
    return t;
}

static void take_name(char *name)
{
    if (Z.tok != T_ID)
        fail("expected a name, found", tok_text());
    for (int i = 0; i < NAME_MAX; i++)
        name[i] = Z.id[i];
    next();
}

/* I64 a, *p = &a, table[16];  Outside any function or block: a global. */
static void declare(void)
{
    int base = base_type();

    for (;;) {
        char name[NAME_MAX];
        int t = stars(base), array = 0;
        i64 size = 8;

        take_name(name);
        if (t == TY_U0)
            fail("a variable cannot be U0:", name);
        if (Z.tok == '[') {
            next();
            if (Z.tok != T_NUM || Z.num <= 0 || Z.num > 0x1000000)
                fail("bad array size for", name);
            size = (Z.num * size_of(t) + 7) & ~7L;
            array = 1;
            next();
            expect(']');
        }

        Sym *s;
        if (!Z.in_func && !Z.block) {
            s = add_sym(name, S_GLOBAL, t);
            s->addr = (i64)dalloc(size);
        } else {
            s = add_local(name, t, size);
        }
        s->array = array;

        if (Z.tok == '=') {
            if (array)
                fail("cannot initialise an array:", name);
            next();
            addr_of(s);
            push();
            expr();
            pop_rcx();
            store(t);
        }
        if (Z.tok != ',')
            break;
        next();
    }
    expect(';');
}

static void loop_begin(u8 *cont)
{
    if (Z.nloops >= MAX_LOOPS)
        fail("loops nested too deeply", 0);
    Z.loop_cont[Z.nloops] = cont;
    Z.loop_brk0[Z.nloops] = Z.nbrk;
    Z.nloops++;
}

/* The code that follows the loop starts here. */
static void loop_end(void)
{
    Z.nloops--;
    while (Z.nbrk > Z.loop_brk0[Z.nloops])
        patch(Z.brk[--Z.nbrk], Z.cp);
}

/* test rax, rax; je <unknown>. Returns the operand to patch. */
static u8 *jump_if_zero(void)
{
    E(0x48, 0x85, 0xC0, 0x0F, 0x84);
    u8 *at = Z.cp;
    e4(0);
    return at;
}

static u8 *jump(void)
{
    e1(0xE9);
    u8 *at = Z.cp;
    e4(0);
    return at;
}

static void stmt(void)
{
    switch (Z.tok) {
    case '{': {
        int saved = Z.nlocals;
        next();
        Z.block++;
        while (Z.tok != '}') {
            if (Z.tok == T_EOF)
                fail("missing", "}");
            stmt();
        }
        next();
        Z.block--;
        Z.nlocals = saved;
        return;
    }
    case ';':
        next();
        return;
    case K_IF: {
        next();
        expect('(');
        expr();
        expect(')');
        u8 *to_else = jump_if_zero();
        stmt();
        if (Z.tok == K_ELSE) {
            next();
            u8 *to_end = jump();
            patch(to_else, Z.cp);
            stmt();
            patch(to_end, Z.cp);
        } else {
            patch(to_else, Z.cp);
        }
        return;
    }
    case K_WHILE: {
        next();
        u8 *top = Z.cp;
        check_break();
        expect('(');
        expr();
        expect(')');
        u8 *to_end = jump_if_zero();
        loop_begin(top);
        stmt();
        jmp_to(top);
        patch(to_end, Z.cp);
        loop_end();
        return;
    }
    case K_FOR: {
        int saved = Z.nlocals;
        u8 *to_end = 0;
        next();
        expect('(');
        Z.block++;
        if (is_type(Z.tok)) {
            declare();
        } else {
            if (Z.tok != ';')
                expr();
            expect(';');
        }
        u8 *top = Z.cp;
        check_break();
        if (Z.tok != ';') {
            expr();
            to_end = jump_if_zero();
        }
        expect(';');
        u8 *to_body = jump();
        u8 *step = Z.cp;
        if (Z.tok != ')')
            expr();
        expect(')');
        jmp_to(top);
        patch(to_body, Z.cp);
        loop_begin(step);
        stmt();
        jmp_to(step);
        if (to_end)
            patch(to_end, Z.cp);
        loop_end();
        Z.block--;
        Z.nlocals = saved;
        return;
    }
    case K_RETURN:
        next();
        if (Z.tok != ';')
            expr();
        else
            E(0x31, 0xC0);              /* xor eax, eax */
        expect(';');
        E(0xC9, 0xC3);                  /* leave; ret */
        return;
    case K_BREAK:
        next();
        if (!Z.nloops)
            fail("break outside a loop", 0);
        if (Z.nbrk >= MAX_BREAKS)
            fail("too many breaks", 0);
        Z.brk[Z.nbrk++] = jump();
        expect(';');
        return;
    case K_CONTINUE:
        next();
        if (!Z.nloops)
            fail("continue outside a loop", 0);
        jmp_to(Z.loop_cont[Z.nloops - 1]);
        expect(';');
        return;
    case T_STR: {
        /* "format", args;  is a call to Print. */
        Sym *print = find("Print");
        int n = 1;
        if (!print || print->kind != S_FUNC)
            fail("no Print function", 0);
        string_literal();
        push();
        if (Z.tok == ',') {
            next();
            n = arguments(1);
        }
        call_with(print, n);
        expect(';');
        return;
    }
    }

    if (is_type(Z.tok)) {
        declare();
        return;
    }
    expr();
    expect(';');
}

/* ---- functions and the top level ---- */

static void begin_code(void)
{
    Z.nlocals = 0;
    Z.frame = 0;
    Z.depth = 0;
    Z.nloops = 0;
    Z.nbrk = 0;
    Z.block = 0;
}

/* push rbp; mov rbp, rsp; sub rsp, <frame size, filled in by finish> */
static u8 *prologue(void)
{
    E(0x55, 0x48, 0x89, 0xE5, 0x48, 0x81, 0xEC);
    u8 *at = Z.cp;
    e4(0);
    return at;
}

static void finish(u8 *frame_at)
{
    E(0x31, 0xC0, 0xC9, 0xC3);          /* xor eax, eax; leave; ret */
    put32(frame_at, (Z.frame + 15) & ~15);
}

static void function(void)
{
    static const u8 spill[6][3] = {     /* mov [rbp + offset], rdi/rsi/rdx/rcx/r8/r9 */
        {0x48, 0x89, 0xBD}, {0x48, 0x89, 0xB5}, {0x48, 0x89, 0x95},
        {0x48, 0x89, 0x8D}, {0x4C, 0x89, 0x85}, {0x4C, 0x89, 0x8D},
    };
    char name[NAME_MAX];
    int type = stars(base_type());
    int n = 0;

    take_name(name);
    expect('(');
    begin_code();
    Z.in_func = 1;

    Sym *f = add_sym(name, S_FUNC, type);
    f->addr = (i64)Z.cp;

    while (Z.tok != ')') {
        char param[NAME_MAX];
        if (!is_type(Z.tok))
            fail("expected a parameter type, found", tok_text());
        int t = stars(base_type());
        take_name(param);
        if (++n > 6)
            fail("more than 6 parameters in", name);
        add_local(param, t, 8);
        if (Z.tok != ',')
            break;
        next();
    }
    expect(')');
    f->nargs = n;
    if (Z.tok != '{')
        fail("expected the body of", name);

    u8 *frame_at = prologue();
    check_stack();
    for (int i = 0; i < n; i++) {
        en(spill[i], 3);
        e4((u32)Z.locals[i].addr);
    }
    stmt();
    finish(frame_at);
    Z.in_func = 0;
}

static void copy(void *d, const void *s, int n)
{
    for (int i = 0; i < n; i++)
        ((char *)d)[i] = ((const char *)s)[i];
}

static void toplevel(void)
{
    if (is_type(Z.tok)) {
        /* "type name (" starts a function; anything else is a declaration. */
        const char *src = Z.src;
        int line = Z.line, tok = Z.tok, is_function = 0;

        next();
        while (Z.tok == '*')
            next();
        if (Z.tok == T_ID) {
            next();
            is_function = Z.tok == '(';
        }
        Z.src = src;
        Z.line = line;
        Z.tok = tok;
        if (is_function) {
            function();
            return;
        }
    }

    /* Wrap the statement in a throwaway function and run it now. */
    u8 *start = Z.cp;
    begin_code();
    u8 *frame_at = prologue();
    stmt();
    finish(frame_at);
    u8 *end = Z.cp;

    /* While it runs, another task may compile: keep our place in the source. */
    struct {
        const char *src;
        int line, tok, slen;
        i64 num;
        char str[STR_MAX], id[NAME_MAX];
        void *jb[5];
    } keep;
    keep.src = Z.src;
    keep.line = Z.line;
    keep.tok = Z.tok;
    keep.slen = Z.slen;
    keep.num = Z.num;
    copy(keep.str, Z.str, sizeof keep.str);
    copy(keep.id, Z.id, sizeof keep.id);
    copy(keep.jb, Z.jb, sizeof keep.jb);

    ((void (*)(void))start)();

    Z.src = keep.src;
    Z.line = keep.line;
    Z.tok = keep.tok;
    Z.slen = keep.slen;
    Z.num = keep.num;
    copy(Z.str, keep.str, sizeof keep.str);
    copy(Z.id, keep.id, sizeof keep.id);
    copy(Z.jb, keep.jb, sizeof keep.jb);
    Z.in_func = 0;

    /* Throw the statement away, unless something was compiled after it. */
    if (Z.cp == end)
        Z.cp = start;
}

/* ---- public interface ---- */

void zc_init(void *code, long code_size, void *data, long data_size)
{
    Z.cp = code;
    Z.code_end = Z.cp + code_size;
    Z.syms = data;
    Z.dp = (u8 *)data + MAX_SYMS * sizeof(Sym);
    Z.data_end = (u8 *)data + data_size;
    Z.nsyms = 0;
    Z.brk_flag = 0;
    Z.stack_limit = 0;
    Z.err[0] = 0;
}

void zc_def(const char *name, void *fn, int nargs)
{
    if (Z.nsyms >= MAX_SYMS)
        return;
    Sym *s = &Z.syms[Z.nsyms++];
    set_name(s, name);
    s->kind = S_FUNC;
    s->type = TY_I64;
    s->nargs = nargs;
    s->array = 0;
    s->addr = (i64)fn;
}

void zc_guard(volatile unsigned char *break_flag, void (*on_break)(void),
              const unsigned long *stack_limit, void (*on_overflow)(void))
{
    Z.brk_flag = break_flag;
    Z.on_break = on_break;
    Z.stack_limit = stack_limit;
    Z.on_overflow = on_overflow;
}

int zc_eval(const char *src)
{
    Z.save_cp = Z.cp;
    Z.save_dp = Z.dp;
    Z.save_nsyms = Z.nsyms;
    Z.src = src;
    Z.line = 1;
    Z.in_func = 0;
    Z.err[0] = 0;

    if (__builtin_setjmp(Z.jb)) {
        Z.cp = Z.save_cp;
        Z.dp = Z.save_dp;
        Z.nsyms = Z.save_nsyms;
        Z.in_func = 0;
        return -1;
    }

    next();
    while (Z.tok != T_EOF) {
        toplevel();
        Z.save_cp = Z.cp;
        Z.save_dp = Z.dp;
        Z.save_nsyms = Z.nsyms;
    }
    return 0;
}

const char *zc_error(void)
{
    return Z.err;
}

const char *zc_function(int index)
{
    for (int i = 0; i < Z.nsyms; i++)
        if (Z.syms[i].kind == S_FUNC && index-- == 0)
            return Z.syms[i].name;
    return 0;
}
