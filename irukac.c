/* irukac - compiler for the Iruka toy language, targeting AArch64 macOS.
 *
 * Pipeline: lex -> parse (recursive descent) -> sema (scopes, types,
 * overload mangling, frame offsets) -> codegen (AArch64 asm to stdout).
 *
 * Build: cc -Wall -Wextra -std=c11 -O2 irukac.c -o irukac
 */
#include <ctype.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* arena: AST nodes and symbols are never freed, so bump-allocate them */
/* ------------------------------------------------------------------ */
static char *arena_ptr, *arena_end;

static void *xalloc(size_t n) {
    n = (n + 15) & ~(size_t)15;
    if (!arena_ptr || n > (size_t)(arena_end - arena_ptr)) {
        size_t chunk = 1 << 20;
        if (n > chunk) chunk = n;
        char *base = malloc(chunk);
        if (!base) { fprintf(stderr, "irukac: out of memory\n"); exit(1); }
        arena_ptr = base;
        arena_end = base + chunk;
    }
    void *p = arena_ptr;
    arena_ptr += n;
    memset(p, 0, n);
    return p;
}

static char *xstrdup(const char *s) {
    size_t n = strlen(s) + 1;
    char *p = xalloc(n);
    memcpy(p, s, n);
    return p;
}

static _Noreturn void error(int line, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "irukac: line %d: ", line);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
    exit(1);
}

/* ------------------------------------------------------------------ */
/* lexer                                                               */
/* ------------------------------------------------------------------ */
typedef enum {
    T_EOF, T_INTLIT, T_IDENT, T_STRLIT,
    T_VAR, T_FUN, T_IF, T_ELSE, T_WHILE, T_RETURN, T_PRINTLN, T_PRINT,
    T_TRUE, T_FALSE, T_AND, T_OR, T_NOT, T_INT, T_BOOL, T_VOID,
    T_LPAREN, T_RPAREN, T_LBRACE, T_RBRACE, T_LBRACKET, T_RBRACKET,
    T_COMMA, T_SEMI, T_COLON, T_ASSIGN,
    T_EQ, T_NE, T_LT, T_GT, T_LE, T_GE,
    T_PLUS, T_MINUS, T_STAR, T_SLASH, T_PERCENT
} TokKind;

typedef struct {
    TokKind kind;
    long ival;      /* T_INTLIT */
    char *sval;     /* T_IDENT, T_STRLIT */
    int line;
} Token;

static const char *src;     /* whole source buffer */
static size_t pos;          /* cursor into src */
static int cur_line = 1;
static Token tok;           /* current token */

static const struct { const char *kw; TokKind k; } keywords[] = {
    {"var", T_VAR}, {"fun", T_FUN}, {"if", T_IF}, {"else", T_ELSE},
    {"while", T_WHILE}, {"return", T_RETURN}, {"println", T_PRINTLN},
    {"print", T_PRINT},
    {"true", T_TRUE}, {"false", T_FALSE}, {"and", T_AND}, {"or", T_OR},
    {"not", T_NOT}, {"int", T_INT}, {"bool", T_BOOL}, {"void", T_VOID},
};

static void next_token(void) {
    /* skip whitespace and // comments */
    for (;;) {
        char c = src[pos];
        if (c == '\n') { cur_line++; pos++; }
        else if (c == ' ' || c == '\t' || c == '\r') pos++;
        else if (c == '/' && src[pos + 1] == '/') {
            while (src[pos] && src[pos] != '\n') pos++;
        } else break;
    }

    tok.line = cur_line;
    tok.sval = NULL;
    tok.ival = 0;
    char c = src[pos];
    if (!c) { tok.kind = T_EOF; return; }

    if (isalpha((unsigned char)c) || c == '_') {
        size_t start = pos;
        while (isalnum((unsigned char)src[pos]) || src[pos] == '_') pos++;
        size_t len = pos - start;
        char *word = xalloc(len + 1);
        memcpy(word, src + start, len);
        for (size_t i = 0; i < sizeof(keywords) / sizeof(keywords[0]); i++) {
            if (strcmp(word, keywords[i].kw) == 0) {
                tok.kind = keywords[i].k;
                return;
            }
        }
        tok.kind = T_IDENT;
        tok.sval = word;
        return;
    }

    if (isdigit((unsigned char)c)) {
        long v = 0;
        while (isdigit((unsigned char)src[pos])) {
            v = v * 10 + (src[pos] - '0');
            if (v > 2147483647L) error(cur_line, "integer literal too large");
            pos++;
        }
        tok.kind = T_INTLIT;
        tok.ival = v;
        return;
    }

    if (c == '"') {
        pos++;
        size_t cap = 32, len = 0;
        char *buf = xalloc(cap);
        while (src[pos] && src[pos] != '"') {
            if (src[pos] == '\n') error(cur_line, "newline in string literal");
            char ch = src[pos++];
            if (ch == '\\') {
                char esc = src[pos++];
                if (esc == 'n') ch = '\n';
                else if (esc == 't') ch = '\t';
                else if (esc == '\\') ch = '\\';
                else if (esc == '"') ch = '"';
                else error(cur_line, "unknown escape '\\%c'", esc);
            }
            if (len + 1 >= cap) {
                char *nb = xalloc(cap *= 2);
                memcpy(nb, buf, len);
                buf = nb;
            }
            buf[len++] = ch;
        }
        if (src[pos] != '"') error(cur_line, "unterminated string literal");
        pos++;
        buf[len] = 0;
        tok.kind = T_STRLIT;
        tok.sval = buf;
        return;
    }

    pos++;
    switch (c) {
    case '(': tok.kind = T_LPAREN; return;
    case ')': tok.kind = T_RPAREN; return;
    case '{': tok.kind = T_LBRACE; return;
    case '}': tok.kind = T_RBRACE; return;
    case '[': tok.kind = T_LBRACKET; return;
    case ']': tok.kind = T_RBRACKET; return;
    case ',': tok.kind = T_COMMA; return;
    case ';': tok.kind = T_SEMI; return;
    case ':': tok.kind = T_COLON; return;
    case '+': tok.kind = T_PLUS; return;
    case '-': tok.kind = T_MINUS; return;
    case '*': tok.kind = T_STAR; return;
    case '/': tok.kind = T_SLASH; return;
    case '%': tok.kind = T_PERCENT; return;
    case '=':
        if (src[pos] == '=') { pos++; tok.kind = T_EQ; }
        else tok.kind = T_ASSIGN;
        return;
    case '!':
        if (src[pos] == '=') { pos++; tok.kind = T_NE; return; }
        error(cur_line, "'!' is not a token; use 'not'");
    case '<':
        if (src[pos] == '=') { pos++; tok.kind = T_LE; }
        else tok.kind = T_LT;
        return;
    case '>':
        if (src[pos] == '=') { pos++; tok.kind = T_GE; }
        else tok.kind = T_GT;
        return;
    }
    error(cur_line, "unexpected character '%c'", c);
}

/* ------------------------------------------------------------------ */
/* types                                                               */
/* ------------------------------------------------------------------ */
typedef enum { TY_INT, TY_BOOL, TY_VOID, TY_ARRAY, TY_STR } TypeKind;

typedef struct {
    TypeKind kind;
    int len;    /* element count for TY_ARRAY, else 0 */
} Type;

static Type ty_int  = { TY_INT, 0 };
static Type ty_bool = { TY_BOOL, 0 };
static Type ty_void = { TY_VOID, 0 };
static Type ty_str  = { TY_STR, 0 };

static int type_eq(Type a, Type b) {
    return a.kind == b.kind && a.len == b.len;
}

static const char *type_name(Type t) {
    switch (t.kind) {
    case TY_INT: return "int";
    case TY_BOOL: return "bool";
    case TY_VOID: return "void";
    case TY_ARRAY: return "int[]";
    case TY_STR: return "string";
    }
    return "?";
}

/* ------------------------------------------------------------------ */
/* AST                                                                 */
/* ------------------------------------------------------------------ */
typedef enum {
    N_FUNC, N_PARAM, N_BLOCK, N_VARDECL, N_ASSIGN, N_IF, N_WHILE,
    N_RETURN, N_PRINT, N_INTLIT, N_BOOLLIT, N_STRLIT, N_VAR, N_INDEX,
    N_CALL, N_BINOP, N_UNOP
} NodeKind;

typedef struct Node Node;
typedef struct Symbol Symbol;

struct Node {
    NodeKind kind;
    int line;
    Type type;          /* expression type, filled in by sema */
    Node *a, *b, *c;    /* kind-specific children */
    Node *emit_next;    /* independent queue link for hoisted functions */
    Node *next;         /* sibling link for statement/arg lists */
    long ival;          /* N_INTLIT / N_BOOLLIT value */
    char *sval;         /* name or string text */
    char *mangled;      /* N_CALL: resolved target */
    Symbol *sym;        /* N_VAR / N_FUNC: resolved symbol */
    int calls;          /* subtree may invoke a function */
    int op;             /* N_BINOP / N_UNOP operator (TokKind) */
};

static Node *node(NodeKind k, int line) {
    Node *n = xalloc(sizeof(Node));
    n->kind = k;
    n->line = line;
    return n;
}

/* ------------------------------------------------------------------ */
/* parser: recursive descent                                           */
/* ------------------------------------------------------------------ */
static void expect(TokKind k, const char *what) {
    if (tok.kind != k) error(tok.line, "expected %s", what);
    next_token();
}

static int accept(TokKind k) {
    if (tok.kind == k) { next_token(); return 1; }
    return 0;
}

static char *expect_ident(void) {
    if (tok.kind != T_IDENT) error(tok.line, "expected identifier");
    char *s = tok.sval;
    next_token();
    return s;
}

static Node *parse_expr(void);
static Node *parse_block(void);
static Node *parse_funcdef(void);

static Type parse_type(int allow_void) {
    Type t;
    if (accept(T_INT)) {
        t = ty_int;
        if (accept(T_LBRACKET)) {
            if (tok.kind != T_INTLIT) error(tok.line, "array size must be an integer literal");
            t.kind = TY_ARRAY;
            t.len = (int)tok.ival;
            if (t.len <= 0) error(tok.line, "array size must be positive");
            next_token();
            expect(T_RBRACKET, "']'");
        }
    } else if (accept(T_BOOL)) {
        t = ty_bool;
    } else if (allow_void && accept(T_VOID)) {
        t = ty_void;
    } else {
        error(tok.line, "expected type (int, bool%s)", allow_void ? ", void" : "");
    }
    return t;
}

static Node *parse_primary(void) {
    int line = tok.line;
    if (tok.kind == T_INTLIT) {
        Node *n = node(N_INTLIT, line);
        n->ival = tok.ival;
        next_token();
        return n;
    }
    if (accept(T_TRUE))  { Node *n = node(N_BOOLLIT, line); n->ival = 1; return n; }
    if (accept(T_FALSE)) { Node *n = node(N_BOOLLIT, line); n->ival = 0; return n; }
    if (accept(T_LPAREN)) {
        Node *e = parse_expr();
        expect(T_RPAREN, "')'");
        return e;
    }
    if (tok.kind == T_IDENT) {
        char *name = tok.sval;
        next_token();
        if (accept(T_LPAREN)) {
            Node *call = node(N_CALL, line);
            call->sval = name;
            Node **tail = &call->a;
            if (tok.kind != T_RPAREN) {
                for (;;) {
                    Node *arg = parse_expr();
                    *tail = arg;
                    tail = &arg->next;
                    if (!accept(T_COMMA)) break;
                }
            }
            expect(T_RPAREN, "')'");
            return call;
        }
        Node *n = node(N_VAR, line);
        n->sval = name;
        return n;
    }
    error(line, "expected expression");
    return NULL;
}

static Node *parse_postfix(void) {
    Node *e = parse_primary();
    while (accept(T_LBRACKET)) {
        Node *idx = node(N_INDEX, e->line);
        idx->a = e;
        idx->b = parse_expr();
        expect(T_RBRACKET, "']'");
        e = idx;
    }
    return e;
}

static Node *parse_unary(void) {
    int line = tok.line;
    if (accept(T_NOT)) {
        Node *n = node(N_UNOP, line);
        n->op = T_NOT;
        n->a = parse_unary();
        return n;
    }
    if (accept(T_MINUS)) {
        /* fold negative literals so codegen only sees one negative-int path */
        if (tok.kind == T_INTLIT) {
            Node *n = node(N_INTLIT, line);
            n->ival = -tok.ival;
            next_token();
            return n;
        }
        Node *n = node(N_UNOP, line);
        n->op = T_MINUS;
        n->a = parse_unary();
        return n;
    }
    return parse_postfix();
}

static Node *binop(int op, Node *l, Node *r) {
    Node *n = node(N_BINOP, l->line);
    n->op = op;
    n->a = l;
    n->b = r;
    return n;
}

static Node *parse_mul(void) {
    Node *e = parse_unary();
    for (;;) {
        if (accept(T_STAR))         e = binop(T_STAR, e, parse_unary());
        else if (accept(T_SLASH))   e = binop(T_SLASH, e, parse_unary());
        else if (accept(T_PERCENT)) e = binop(T_PERCENT, e, parse_unary());
        else return e;
    }
}

static Node *parse_add(void) {
    Node *e = parse_mul();
    for (;;) {
        if (accept(T_PLUS))       e = binop(T_PLUS, e, parse_mul());
        else if (accept(T_MINUS)) e = binop(T_MINUS, e, parse_mul());
        else return e;
    }
}

static Node *parse_cmp(void) {
    Node *e = parse_add();
    TokKind op = tok.kind;
    if (op == T_EQ || op == T_NE || op == T_LT || op == T_GT ||
        op == T_LE || op == T_GE) {
        next_token();
        e = binop(op, e, parse_add());
    }
    return e;
}

static Node *parse_and(void) {
    Node *e = parse_cmp();
    while (accept(T_AND)) e = binop(T_AND, e, parse_cmp());
    return e;
}

static Node *parse_expr(void) {
    Node *e = parse_and();
    while (accept(T_OR)) e = binop(T_OR, e, parse_and());
    return e;
}

/* statement forms:
 *   var name:type (= expr)? ;
 *   lvalue = expr ;            (lvalue: name or name[expr])
 *   call(...);
 *   if expr block (else block)?
 *   while expr block
 *   return expr? ;
 *   println (string | expr) ;
 *   fun ...                    (nested definition)
 */
static Node *parse_stmt(void) {
    int line = tok.line;

    if (tok.kind == T_FUN) return parse_funcdef();

    if (accept(T_VAR)) {
        Node *n = node(N_VARDECL, line);
        n->sval = expect_ident();
        expect(T_COLON, "':'");
        n->type = parse_type(0);
        if (accept(T_ASSIGN)) n->a = parse_expr();
        expect(T_SEMI, "';'");
        return n;
    }
    if (accept(T_IF)) {
        Node *n = node(N_IF, line);
        n->a = parse_expr();
        n->b = parse_block();
        if (accept(T_ELSE)) n->c = parse_block();
        return n;
    }
    if (accept(T_WHILE)) {
        Node *n = node(N_WHILE, line);
        n->a = parse_expr();
        n->b = parse_block();
        return n;
    }
    if (accept(T_RETURN)) {
        Node *n = node(N_RETURN, line);
        if (tok.kind != T_SEMI) n->a = parse_expr();
        expect(T_SEMI, "';'");
        return n;
    }
    if (tok.kind == T_PRINTLN || tok.kind == T_PRINT) {
        Node *n = node(N_PRINT, line);
        if (tok.kind == T_PRINT) n->op = T_PRINT;   /* no trailing newline */
        next_token();
        if (tok.kind == T_STRLIT) {
            Node *s = node(N_STRLIT, tok.line);
            s->sval = tok.sval;
            next_token();
            n->a = s;
        } else {
            n->a = parse_expr();
        }
        expect(T_SEMI, "';'");
        return n;
    }

    /* assignment or call statement */
    Node *e = parse_expr();
    if (accept(T_ASSIGN)) {
        if (e->kind != N_VAR && e->kind != N_INDEX)
            error(line, "invalid assignment target");
        Node *n = node(N_ASSIGN, line);
        n->a = e;
        n->b = parse_expr();
        expect(T_SEMI, "';'");
        return n;
    }
    if (e->kind != N_CALL) error(line, "expected statement");
    expect(T_SEMI, "';'");
    return e;
}

static Node *parse_block(void) {
    int line = tok.line;
    expect(T_LBRACE, "'{'");
    Node *blk = node(N_BLOCK, line);
    Node **tail = &blk->a;
    while (tok.kind != T_RBRACE) {
        if (tok.kind == T_EOF) error(tok.line, "unexpected end of file, expected '}'");
        Node *s = parse_stmt();
        *tail = s;
        tail = &s->next;
    }
    expect(T_RBRACE, "'}'");
    return blk;
}

static Node *parse_funcdef(void) {
    int line = tok.line;
    expect(T_FUN, "'fun'");
    Node *f = node(N_FUNC, line);
    f->sval = expect_ident();
    expect(T_LPAREN, "'('");
    Node **tail = &f->a;
    if (tok.kind != T_RPAREN) {
        for (;;) {
            Node *p = node(N_PARAM, tok.line);
            p->sval = expect_ident();
            expect(T_COLON, "':'");
            p->type = parse_type(0);
            *tail = p;
            tail = &p->next;
            if (!accept(T_COMMA)) break;
        }
    }
    expect(T_RPAREN, "')'");
    f->type = ty_void;
    if (accept(T_COLON)) f->type = parse_type(1);
    f->b = parse_block();
    return f;
}

static Node *parse_program(void) {
    Node *prog = node(N_BLOCK, 1);
    Node **tail = &prog->a;
    while (tok.kind != T_EOF) {
        if (tok.kind != T_FUN)
            error(tok.line, "expected function definition at top level");
        Node *f = parse_funcdef();
        *tail = f;
        tail = &f->next;
    }
    return prog;
}

/* ------------------------------------------------------------------ */
/* sema: scopes, name resolution, overloads, types, frame offsets      */
/*                                                                     */
/* Every function owns one flat scope (no block scoping; redeclaring   */
/* a name anywhere in the same function is an error). Vars get a byte  */
/* offset relative to the owning frame pointer; nested functions find  */
/* outer frames through the global display array.                      */
/* ------------------------------------------------------------------ */
struct Symbol {
    char *name;
    char *mangled;      /* functions only */
    int is_func;
    Type type;          /* var type; function return type */
    Type *params;       /* function param types */
    int nparams;
    int depth;          /* static nesting depth of owning function */
    int offset;         /* vars: byte offset from owning fp (negative) */
    int frame_size;     /* functions: total frame bytes (16-aligned) */
    int captured;       /* vars: read or written by a nested function */
    int vreg;           /* vars: assigned vreg + 1 in the IR backend */
    Node *funcdef;
    Symbol *next;
};

typedef struct Scope {
    Symbol *syms;
    struct Scope *parent;
    int func_depth;     /* static depth of the function owning this scope */
} Scope;

typedef struct FuncCtx {
    Symbol *sym;
    int depth;
    int frame_used;     /* bytes claimed so far (starts at 8: saved display) */
    int saw_return;
    struct FuncCtx *parent;
} FuncCtx;

static Scope *cur_scope;
static FuncCtx *cur_func;

static void push_scope(void) {
    Scope *s = xalloc(sizeof(Scope));
    s->parent = cur_scope;
    s->func_depth = cur_func ? cur_func->depth : 0;
    cur_scope = s;
}

static void pop_scope(void) { cur_scope = cur_scope->parent; }

static Symbol *add_symbol(const char *name, int line) {
    Symbol *s = xalloc(sizeof(Symbol));
    s->name = xstrdup(name);
    s->next = cur_scope->syms;
    cur_scope->syms = s;
    (void)line;
    return s;
}

/* look up a variable (innermost scope wins); a hit from a nested
 * function marks the symbol captured, pinning it to the frame */
static Symbol *lookup_var(const char *name) {
    for (Scope *sc = cur_scope; sc; sc = sc->parent)
        for (Symbol *s = sc->syms; s; s = s->next)
            if (!s->is_func && strcmp(s->name, name) == 0) {
                if (cur_func && s->depth < cur_func->depth) s->captured = 1;
                return s;
            }
    return NULL;
}

/* Resolve an overloaded call. The innermost scope that declares ANY
 * function with this name decides; within it we match by arity + types. */
static Symbol *lookup_func(const char *name, Type *args, int nargs, int line) {
    for (Scope *sc = cur_scope; sc; sc = sc->parent) {
        int name_seen = 0;
        for (Symbol *s = sc->syms; s; s = s->next) {
            if (!s->is_func || strcmp(s->name, name) != 0) continue;
            name_seen = 1;
            if (s->nparams != nargs) continue;
            int ok = 1;
            for (int i = 0; i < nargs; i++)
                if (!type_eq(s->params[i], args[i])) { ok = 0; break; }
            if (ok) return s;
        }
        if (name_seen)
            error(line, "no overload of '%s' matches the argument types", name);
    }
    error(line, "undefined function '%s'", name);
    return NULL;
}

/* Mangle as name__arity_<argchars>__<retchar>; main keeps the C entry name. */
static char type_char(Type t) {
    switch (t.kind) {
    case TY_INT: return 'i';
    case TY_BOOL: return 'b';
    case TY_ARRAY: return 'a';
    case TY_VOID: return 'v';
    default: return '?';
    }
}

static char *mangle(const char *name, Type *params, int nargs, Type ret, int depth) {
    if (depth == 0 && strcmp(name, "main") == 0 && nargs == 0)
        return xstrdup("main");
    size_t n = strlen(name) + 16 + (size_t)nargs;
    char *buf = xalloc(n);
    char *p = buf;
    p += sprintf(p, "%s__%d_", name, nargs);
    for (int i = 0; i < nargs; i++) *p++ = type_char(params[i]);
    p += sprintf(p, "__%c", type_char(ret));
    return buf;
}

/* claim `size` bytes in the current frame, return fp-relative offset */
static int alloc_slot(int size) {
    size = (size + 7) & ~7;
    cur_func->frame_used += size;
    return -cur_func->frame_used;
}

static Type sema_expr(Node *e);
static void sema_func(Node *f, int depth);

/* Register a function symbol in the current scope, filling in param types
 * and the mangled name up front so bodies may reference it immediately. */
static Symbol *preregister_func(Node *f, int depth) {
    Symbol *fs = add_symbol(f->sval, f->line);
    fs->is_func = 1;
    fs->type = f->type;
    fs->depth = depth;
    fs->funcdef = f;
    int np = 0;
    for (Node *p = f->a; p; p = p->next) np++;
    if (np > 8) error(f->line, "too many parameters (max 8)");
    if (depth >= 32) error(f->line, "function nesting exceeds display capacity");
    if (f->type.kind == TY_ARRAY) error(f->line, "array returns are unsupported");
    fs->params = xalloc(sizeof(Type) * (np ? np : 1));
    fs->nparams = np;
    int i = 0;
    for (Node *p = f->a; p; p = p->next, i++) fs->params[i] = p->type;
    fs->mangled = mangle(f->sval, fs->params, np, f->type, depth);
    for (Symbol *it = fs->next; it; it = it->next) {
        if (!it->is_func || strcmp(it->name, fs->name) || it->nparams != np) continue;
        int j = 0;
        while (j < np && type_eq(it->params[j], fs->params[j])) j++;
        if (j == np) error(f->line, "duplicate function '%s'", fs->name);
    }
    if (depth) {
        static unsigned nested_id;
        char *name = xalloc(strlen(fs->mangled) + 24);
        sprintf(name, "nested.%u.%s", nested_id++, fs->mangled);
        fs->mangled = name;
    }
    f->sym = fs;
    return fs;
}

static void sema_block(Node *blk) {
    for (Node *s = blk->a; s; s = s->next)
        if (s->kind == N_FUNC) preregister_func(s, cur_func->depth + 1);
    for (Node *s = blk->a; s; s = s->next) {
        if (s->kind == N_FUNC) { sema_func(s, cur_func->depth + 1); continue; }
        switch (s->kind) {
        case N_VARDECL: {
            for (Symbol *it = cur_scope->syms; it; it = it->next)
                if (!it->is_func && strcmp(it->name, s->sval) == 0)
                    error(s->line, "redeclaration of '%s'", s->sval);
            if (s->a) {
                Type t = sema_expr(s->a);
                if (t.kind == TY_ARRAY || !type_eq(t, s->type))
                    error(s->line, "initializer type %s does not match declared %s",
                          type_name(t), type_name(s->type));
            }
            Symbol *sym = add_symbol(s->sval, s->line);
            sym->type = s->type;
            sym->depth = cur_func->depth;
            if ((long)s->type.len * 4 + cur_func->frame_used + 32 > 2147483647L)
                error(s->line, "stack frame too large");
            int size = s->type.kind == TY_ARRAY ? s->type.len * 4 : 8;
            sym->offset = alloc_slot(size);
            s->sym = sym;
            break;
        }
        case N_ASSIGN: {
            Type lt = sema_expr(s->a);
            Type rt = sema_expr(s->b);
            if (lt.kind == TY_ARRAY || !type_eq(lt, rt))
                error(s->line, "cannot assign %s to %s", type_name(rt), type_name(lt));
            break;
        }
        case N_IF:
            if (sema_expr(s->a).kind != TY_BOOL)
                error(s->line, "if condition must be bool");
            sema_block(s->b);
            if (s->c) sema_block(s->c);
            break;
        case N_WHILE:
            if (sema_expr(s->a).kind != TY_BOOL)
                error(s->line, "while condition must be bool");
            sema_block(s->b);
            break;
        case N_RETURN:
            if (!s->a) {
                if (cur_func->sym->type.kind != TY_VOID)
                    error(s->line, "non-void function must return a value");
            } else {
                Type t = sema_expr(s->a);
                if (!type_eq(t, cur_func->sym->type))
                    error(s->line, "return type %s does not match function type %s",
                          type_name(t), type_name(cur_func->sym->type));
            }
            cur_func->saw_return = 1;
            break;
        case N_PRINT: {
            Type t = sema_expr(s->a);
            if (t.kind != TY_INT && t.kind != TY_BOOL && t.kind != TY_STR)
                error(s->line, "cannot println a %s", type_name(t));
            break;
        }
        case N_CALL: {
            Type t = sema_expr(s);
            (void)t;
            break;
        }
        default:
            error(s->line, "internal error: bad statement kind %d", s->kind);
        }
    }
}

static Type check_expr(Node *e) {
    switch (e->kind) {
    case N_INTLIT: e->type = ty_int; return e->type;
    case N_BOOLLIT: e->type = ty_bool; return e->type;
    case N_STRLIT: e->type = ty_str; return e->type;
    case N_VAR: {
        Symbol *s = lookup_var(e->sval);
        if (!s) error(e->line, "undefined variable '%s'", e->sval);
        e->sym = s;
        e->type = s->type;
        return e->type;
    }
    case N_INDEX: {
        Type at = sema_expr(e->a);
        if (at.kind != TY_ARRAY)
            error(e->line, "'%s' is not an array", e->a->sval ? e->a->sval : "?");
        if (sema_expr(e->b).kind != TY_INT)
            error(e->line, "array index must be int");
        e->type = ty_int;
        return e->type;
    }
    case N_CALL: {
        Type args[8];
        int nargs = 0;
        for (Node *a = e->a; a; a = a->next) {
            if (nargs >= 8) error(e->line, "too many arguments (max 8)");
            args[nargs++] = sema_expr(a);
        }
        Symbol *f = lookup_func(e->sval, args, nargs, e->line);
        e->sym = f;
        e->mangled = f->mangled;
        e->type = f->type;
        return e->type;
    }
    case N_BINOP: {
        Type l = sema_expr(e->a);
        Type r = sema_expr(e->b);
        switch (e->op) {
        case T_PLUS: case T_MINUS: case T_STAR: case T_SLASH: case T_PERCENT:
            if (l.kind != TY_INT || r.kind != TY_INT)
                error(e->line, "arithmetic requires int operands");
            e->type = ty_int;
            break;
        case T_LT: case T_GT: case T_LE: case T_GE:
            if (l.kind != TY_INT || r.kind != TY_INT)
                error(e->line, "comparison requires int operands");
            e->type = ty_bool;
            break;
        case T_EQ: case T_NE:
            if (!type_eq(l, r) || l.kind == TY_ARRAY || l.kind == TY_STR)
                error(e->line, "== / != need two operands of the same simple type");
            e->type = ty_bool;
            break;
        case T_AND: case T_OR:
            if (l.kind != TY_BOOL || r.kind != TY_BOOL)
                error(e->line, "and/or requires bool operands");
            e->type = ty_bool;
            break;
        default:
            error(e->line, "internal error: bad binop");
        }
        return e->type;
    }
    case N_UNOP:
        if (e->op == T_NOT) {
            if (sema_expr(e->a).kind != TY_BOOL)
                error(e->line, "'not' requires a bool operand");
            e->type = ty_bool;
        } else {
            if (sema_expr(e->a).kind != TY_INT)
                error(e->line, "unary '-' requires an int operand");
            e->type = ty_int;
        }
        return e->type;
    default:
        error(e->line, "internal error: bad expression kind %d", e->kind);
    }
    return ty_int;
}

static Type sema_expr(Node *e) {
    Type t = check_expr(e);
    e->calls = e->kind == N_CALL || (e->a && e->a->calls) || (e->b && e->b->calls);
    return t;
}

static void sema_func(Node *f, int depth) {
    FuncCtx ctx;
    ctx.sym = f->sym;
    ctx.depth = depth;
    ctx.frame_used = 8;     /* slot at [fp-8] saves the old display entry */
    ctx.saw_return = 0;
    ctx.parent = cur_func;
    cur_func = &ctx;

    push_scope();

    /* params: offsets only (types/mangling done in preregister_func) */
    int i = 0;
    for (Node *p = f->a; p; p = p->next, i++) {
        if (p->type.kind == TY_ARRAY)
            error(p->line, "array parameters are not supported");
        Symbol *ps = add_symbol(p->sval, p->line);
        ps->type = p->type;
        ps->depth = depth;
        ps->offset = alloc_slot(8);
        p->sym = ps;
    }

    sema_block(f->b);

    if (ctx.sym->type.kind != TY_VOID && !ctx.saw_return)
        error(f->line, "function '%s' may end without returning a value", f->sval);

    ctx.sym->frame_size = (ctx.frame_used + 15) & ~15;
    pop_scope();
    cur_func = ctx.parent;
}

static Symbol *sema_program(Node *prog) {
    cur_scope = NULL;
    cur_func = NULL;
    push_scope();

    Symbol *main_sym = NULL;
    /* pre-register all top-level functions */
    for (Node *f = prog->a; f; f = f->next) {
        Symbol *fs = preregister_func(f, 0);
        if (strcmp(fs->mangled, "main") == 0) main_sym = fs;
    }
    /* duplicate top-level signatures are an error */
    for (Symbol *a = cur_scope->syms; a; a = a->next)
        for (Symbol *b = a->next; b; b = b->next)
            if (strcmp(a->mangled, b->mangled) == 0)
                error(a->funcdef->line, "duplicate function '%s'", a->name);

    for (Node *f = prog->a; f; f = f->next) sema_func(f, 0);

    if (!main_sym) error(1, "program needs a top-level 'fun main()'");
    return main_sym;
}

/* ------------------------------------------------------------------ */
/* codegen: AArch64 (Apple ABI)                                        */
/*                                                                     */
/* Expression results live in w0. Binary ops push the left operand in  */
/* a 16-byte stack slot so sp stays 16-aligned everywhere. Locals sit  */
/* at negative offsets from x29; slot [x29,#-8] holds the display      */
/* entry the function overwrites on entry (restored on exit).          */
/* ------------------------------------------------------------------ */
#define MAX_DEPTH 32

static FILE *out;
static int label_ctr;
static int cur_depth;
static int temp_count;
static int opt_level = 6;
static int instrument_print;
static int static_link_reg;

static const char *print_suffix(Type type) {
    return instrument_print && type.kind == TY_INT ? "int_profiled" : type_name(type);
}

typedef struct StrLit {
    char *label;
    char *text;
    struct StrLit *next;
} StrLit;
static StrLit *strlits, **strlits_tail = &strlits;

/* work queue of function bodies still to emit (nested defs appended) */
static Node *emit_queue, **emit_tail = &emit_queue;

/* Hold one candidate instruction until its successor is known. */
static char pending[64];

static void flush_pending(void) {
    if (*pending) {
        fprintf(out, "%s\n", pending);
        pending[0] = 0;
    }
}

static void emit(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char small[256];
    va_list copy;
    va_copy(copy, ap);
    int len = vsnprintf(small, sizeof small, fmt, copy);
    va_end(copy);
    if (len < 0) error(0, "cannot format assembly");
    char *line = small;
    if ((size_t)len >= sizeof small) {
        line = xalloc((size_t)len + 1);
        vsnprintf(line, (size_t)len + 1, fmt, ap);
    }
    va_end(ap);
    if (opt_level >= 2) {
        if (!strncmp(pending, "\tb ", 3) && strlen(line) == strlen(pending+3)+1 &&
            line[len-1] == ':' && !strncmp(line, pending+3, len-1)) pending[0] = 0;
        if (!strcmp(pending, "\tmov x9, x29") &&
            (!strncmp(line, "\tldr ", 5) || !strncmp(line, "\tstr ", 5))) {
            char *addr = strstr(line, "[x9,");
            if (addr) {
                *addr = 0;
                fprintf(out, "%s[x29,%s\n", line, addr+4);
                pending[0] = 0;
                return;
            }
        }
        if (!strcmp(pending, "\tmov w0, #0") && !strncmp(line, "\tstr w0,", 8)) {
            /* w0 can be live after a spill, so retain its defining move. */
            flush_pending();
            fprintf(out, "\tstr wzr,%s\n", line+8);
            return;
        }
        flush_pending();
        if ((size_t)len < sizeof pending && (!strncmp(line, "\tb ", 3) ||
            !strcmp(line, "\tmov x9, x29") || !strcmp(line, "\tmov w0, #0"))) {
            strcpy(pending, line);
            return;
        }
    }
    fprintf(out, "%s\n", line);
}

static void emit_imm(const char *reg, long val) {
    if (val >= -65536 && val <= 65535) {
        emit("\tmov %s, #%ld", reg, val);
        return;
    }
    unsigned long u = (unsigned long)val & 0xFFFFFFFFUL;
    emit("\tmovz %s, #%lu", reg, u & 0xFFFF);
    if ((u >> 16) & 0xFFFF)
        emit("\tmovk %s, #%lu, lsl #16", reg, (u >> 16) & 0xFFFF);
}

/* dst = base + off (off may be negative), clobbering x10 if needed */
static void gen_addr(const char *dst, const char *base, int off) {
    if (off >= 0 && off <= 4095) {
        emit("\tadd %s, %s, #%d", dst, base, off);
    } else if (off < 0 && off >= -4095) {
        emit("\tsub %s, %s, #%d", dst, base, -off);
    } else {
        const char *tmp = (dst[1] == '9') ? "x10" : dst; /* dst==x9: keep base */
        emit_imm(tmp, labs(off));
        emit("\t%s %s, %s, %s", off < 0 ? "sub" : "add", dst, base, tmp);
    }
}

/* load/store a word at [base + off]; big offsets go through x10 */
static void gen_loadw(const char *reg, const char *base, int off) {
    if (off >= -256 && off <= 255) emit("\tldr %s, [%s, #%d]", reg, base, off);
    else { gen_addr("x10", base, off); emit("\tldr %s, [x10]", reg); }
}

static void gen_storew(const char *reg, const char *base, int off) {
    if (off >= -256 && off <= 255) emit("\tstr %s, [%s, #%d]", reg, base, off);
    else { gen_addr("x10", base, off); emit("\tstr %s, [x10]", reg); }
}

static void gen_display_addr(void) {
    emit("\tadrp x9, _iruka_display@PAGE");
    emit("\tadd x9, x9, _iruka_display@PAGEOFF");
}

/* x9 := address of the frame that owns symbol s */
static void gen_frame_base(Symbol *s) {
    if (s->depth == cur_depth) {
        emit("\tmov x9, x29");
    } else if (static_link_reg) {
        /* walk the static chain: x19 holds our own frame, and every
         * frame saves its encloser's fp at [fp-8] */
        emit("\tmov x9, x19");
        for (int d = cur_depth - s->depth; d > 0; d--)
            emit("\tldr x9, [x9, #-8]");
    } else {
        gen_display_addr();
        emit("\tldr x9, [x9, #%d]", s->depth * 8);
    }
}

/* -fstatic-link-reg: a nested callee expects x19 to name its enclosing
 * frame on entry. x19 only ever holds our own frame, so rebuild the link
 * at every call site; ours is restored from x29 once the call returns.
 * Walking our own chain is sufficient because the callee's parent is
 * always a lexical ancestor of ours (Iruka has no sibling calls). */
static void gen_static_link_arg(int callee_depth) {
    if (!static_link_reg || callee_depth == 0) return;
    emit("\tmov x9, x19");
    for (int d = cur_depth - (callee_depth - 1); d > 0; d--)
        emit("\tldr x9, [x9, #-8]");
    emit("\tmov x19, x9");
}

static void gen_static_link_back(int callee_depth) {
    if (!static_link_reg || callee_depth == 0) return;
    emit("\tmov x19, x29");
}

static void gen_expr(Node *e);
static void gen_stmt(Node *s, const char *ret_label);

static int reduce_power_of_two(Node *e) {
    if (e->b->kind != N_INTLIT) return 0;
    if (e->op != T_STAR && e->op != T_SLASH && e->op != T_PERCENT) return 0;
    long divisor = e->b->ival;
    if (divisor <= 0 || (divisor & (divisor-1))) return 0;
    int shift = 0;
    while ((1L << shift) != divisor) shift++;
    gen_expr(e->a);
    if (!shift) {
        if (e->op == T_PERCENT) emit("\tmov w0, #0");
    } else if (e->op == T_STAR) {
        emit("\tlsl w0, w0, #%d", shift);
    } else {
        /* Bias negative operands for truncation toward zero. */
        emit("\tasr w8, w0, #31");
        emit("\tadd w8, w0, w8, lsr #%d", 32-shift);
        emit("\tasr w8, w8, #%d", shift);
        if (e->op == T_PERCENT) emit("\tsub w0, w0, w8, lsl #%d", shift);
        else emit("\tmov w0, w8");
    }
    return 1;
}

static void gen_expr(Node *e) {
    switch (e->kind) {
    case N_INTLIT:
        emit_imm("w0", e->ival);
        break;
    case N_BOOLLIT:
        emit("\tmov w0, #%ld", e->ival);
        break;
    case N_VAR:
        gen_frame_base(e->sym);
        gen_loadw("w0", "x9", e->sym->offset);
        break;
    case N_INDEX:
        gen_expr(e->b);                 /* index -> w0 */
        gen_frame_base(e->a->sym);      /* x9 := owning frame (w0 safe) */
        gen_addr("x9", "x9", e->a->sym->offset);
        emit("\tldr w0, [x9, w0, uxtw #2]");
        break;
    case N_CALL: {
        int nargs = 0;
        for (Node *a = e->a; a; a = a->next) {
            gen_expr(a);
            emit("\tstr w0, [sp, #-16]!");
            nargs++;
        }
        for (int i = nargs - 1; i >= 0; i--)
            emit("\tldr w%d, [sp], #16", i);
        gen_static_link_arg(e->sym->depth);
        emit("\tbl _%s", e->mangled);
        gen_static_link_back(e->sym->depth);
        break;
    }
    case N_BINOP:
        if (opt_level >= 4 && reduce_power_of_two(e)) break;
        if (e->op == T_AND || e->op == T_OR) {
            int n = label_ctr++;
            gen_expr(e->a);
            emit("\t%s w0, Lend%d", e->op == T_AND ? "cbz" : "cbnz", n);
            gen_expr(e->b);
            emit("Lend%d:", n);
            break;
        }
        gen_expr(e->a);
        if (opt_level >= 1 && temp_count < 7 && !e->b->calls) {
            int reg = 11 + temp_count++;
            emit("\tmov w%d, w0", reg);
            gen_expr(e->b);
            emit("\tmov w1, w%d", reg);
            temp_count--;
        } else {
            emit("\tstr w0, [sp, #-16]!");
            gen_expr(e->b);
            emit("\tldr w1, [sp], #16");
        }
        switch (e->op) {
        case T_PLUS:    emit("\tadd w0, w1, w0"); break;
        case T_MINUS:   emit("\tsub w0, w1, w0"); break;
        case T_STAR:    emit("\tmul w0, w1, w0"); break;
        case T_SLASH:   emit("\tsdiv w0, w1, w0"); break;
        case T_PERCENT:
            emit("\tsdiv w8, w1, w0");
            emit("\tmsub w0, w8, w0, w1");
            break;
        case T_EQ: case T_NE: case T_LT: case T_GT: case T_LE: case T_GE: {
            const char *cc =
                e->op == T_EQ ? "eq" : e->op == T_NE ? "ne" :
                e->op == T_LT ? "lt" : e->op == T_GT ? "gt" :
                e->op == T_LE ? "le" : "ge";
            emit("\tcmp w1, w0");
            emit("\tcset w0, %s", cc);
            break;
        }
        default:
            error(e->line, "internal error: bad binop in codegen");
        }
        break;
    case N_UNOP:
        gen_expr(e->a);
        if (e->op == T_NOT) {
            emit("\tcmp w0, #0");
            emit("\tcset w0, eq");
        } else {
            emit("\tneg w0, w0");
        }
        break;
    default:
        error(e->line, "internal error: bad expression kind in codegen");
    }
}

static void gen_assign_target(Node *target) {
    /* value already in w0 */
    if (target->kind == N_VAR) {
        gen_frame_base(target->sym);
        gen_storew("w0", "x9", target->sym->offset);
    } else {                            /* N_INDEX */
        emit("\tstr w0, [sp, #-16]!");  /* save value */
        gen_expr(target->b);            /* index -> w0 */
        emit("\tldr w1, [sp], #16");    /* value -> x1... careful */
        /* stack: we pushed value, evaluated index, popped value.
         * index is in w0, value in x1; store needs index in the register
         * operand, so swap: */
        emit("\tmov w8, w0");
        emit("\tmov w0, w1");
        gen_frame_base(target->a->sym);
        gen_addr("x9", "x9", target->a->sym->offset);
        emit("\tstr w0, [x9, w8, uxtw #2]");
    }
}

static void gen_stmt(Node *s, const char *ret_label) {
    switch (s->kind) {
    case N_FUNC:
        *emit_tail = s;                 /* emit after the current function */
        emit_tail = &s->emit_next;
        break;
    case N_VARDECL:
        if (s->a) {
            gen_expr(s->a);
            gen_frame_base(s->sym);
            gen_storew("w0", "x9", s->sym->offset);
        }
        break;
    case N_ASSIGN:
        gen_expr(s->b);
        gen_assign_target(s->a);
        break;
    case N_IF: {
        int n = label_ctr++;
        gen_expr(s->a);
        emit("\tcbz w0, L%s%d", s->c ? "else" : "endif", n);
        gen_stmt(s->b, ret_label);
        if (s->c) {
            emit("\tb Lendif%d", n);
            emit("Lelse%d:", n);
            gen_stmt(s->c, ret_label);
        }
        emit("Lendif%d:", n);
        break;
    }
    case N_WHILE: {
        int n = label_ctr++;
        emit("\tb Lcond%d", n);
        emit("Lbody%d:", n);
        gen_stmt(s->b, ret_label);
        emit("Lcond%d:", n);
        gen_expr(s->a);
        emit("\tcbnz w0, Lbody%d", n);
        break;
    }
    case N_RETURN:
        if (s->a) gen_expr(s->a);
        else emit("\tmov w0, #0");
        emit("\tb %s", ret_label);
        break;
    case N_PRINT:
        if (s->a->kind == N_STRLIT) {
            StrLit *lit = xalloc(sizeof *lit);
            lit->label = xalloc(32);
            sprintf(lit->label, "Lstr%d", label_ctr++);
            lit->text = s->a->sval;
            *strlits_tail = lit;
            strlits_tail = &lit->next;
            emit("\tadrp x0, %s@PAGE", lit->label);
            emit("\tadd x0, x0, %s@PAGEOFF", lit->label);
            emit("\tbl _iruka_print%s_str", s->op ? "" : "ln");
        } else {
            gen_expr(s->a);
            emit("\tbl _iruka_print%s_%s", s->op ? "" : "ln", print_suffix(s->a->type));
        }
        break;
    case N_CALL: gen_expr(s); break;
    case N_BLOCK:
        for (Node *child = s->a; child; child = child->next)
            gen_stmt(child, ret_label);
        break;
    default: error(s->line, "internal error: bad statement in codegen");
    }
}

static void gen_func(Node *f) {
    char ret[32];
    snprintf(ret, sizeof ret, "Lret%d", label_ctr++);
    cur_depth = f->sym->depth;
    emit("\t.p2align 2");
    emit("_%s:", f->sym->mangled);
    emit("\tstp x29, x30, [sp, #-16]!");
    emit("\tmov x29, sp");
    int size = f->sym->frame_size;
    if (size <= 4095) emit("\tsub sp, sp, #%d", size);
    else {
        emit_imm("x10", size);
        emit("\tsub sp, sp, x10");
    }
    if (static_link_reg) {
        emit("\tstr x19, [x29, #-8]");
        emit("\tmov x19, x29");
    } else {
        gen_display_addr();
        emit("\tldr x11, [x9, #%d]", cur_depth * 8);
        emit("\tstr x11, [x29, #-8]");
        emit("\tstr x29, [x9, #%d]", cur_depth * 8);
    }
    int i = 0;
    for (Node *p = f->a; p; p = p->next)
        emit("\tstr w%d, [x29, #%d]", i++, p->sym->offset);
    gen_stmt(f->b, ret);
    emit("\tmov w0, #0");
    emit("%s:", ret);
    if (static_link_reg) emit("\tldr x19, [x29, #-8]");
    else {
        gen_display_addr();
        emit("\tldr x11, [x29, #-8]");
        emit("\tstr x11, [x9, #%d]", cur_depth * 8);
    }
    emit("\tmov sp, x29");
    emit("\tldp x29, x30, [sp], #16");
    emit("\tret");
}

static void gen_program(Node *prog) {
    emit("\t.section __TEXT,__text,regular,pure_instructions");
    emit("\t.globl _main");
    for (Node *f = prog->a; f; f = f->next) gen_func(f);
    for (Node *f = emit_queue; f; f = f->emit_next) gen_func(f);
    if (strlits) emit("\t.section __TEXT,__cstring,cstring_literals");
    for (StrLit *s = strlits; s; s = s->next) {
        emit("%s:", s->label);
        for (const unsigned char *p = (unsigned char *)s->text; *p; p++)
            emit("\t.byte %u", *p);
        emit("\t.byte 0");
    }
    emit("\t.zerofill __DATA,__bss,_iruka_display,%d,3", MAX_DEPTH * 8);
}

static int literal(Node *n) {
    return n->kind == N_INTLIT || n->kind == N_BOOLLIT;
}

/* Evaluate using widened arithmetic, then truncate to a Iruka word.
 * AArch64 sdiv returns zero on division by zero, including at runtime. */
static void fold_constants(Node *n) {
    for (; n; n = n->next) {
        fold_constants(n->a);
        fold_constants(n->b);
        fold_constants(n->c);
        if (n->kind != N_BINOP && n->kind != N_UNOP) continue;
        if (!literal(n->a) || (n->b && !literal(n->b))) continue;
        int64_t l = n->a->ival, r = n->b ? n->b->ival : 0;
        int64_t result;
        switch (n->op) {
        case T_PLUS: result = l+r; break;
        case T_MINUS: result = n->b ? l-r : -l; break;
        case T_STAR: result = l*r; break;
        case T_SLASH: result = r ? l/r : 0; break;
        case T_PERCENT: result = r ? l%r : l; break;
        case T_AND: result = l && r; break;
        case T_OR: result = l || r; break;
        case T_NOT: result = !l; break;
        case T_EQ: result = l==r; break;
        case T_NE: result = l!=r; break;
        case T_LT: result = l<r; break;
        case T_LE: result = l<=r; break;
        case T_GT: result = l>r; break;
        case T_GE: result = l>=r; break;
        default: continue;
        }
        n->ival = (int32_t)(uint32_t)result;
        n->kind = n->type.kind == TY_BOOL ? N_BOOLLIT : N_INTLIT;
        n->a = n->b = NULL;
        n->op = 0;
    }
}

/* ------------------------------------------------------------------ */
/* dead-store elimination: per-basic-block backward sweep. A store to  */
/* a local scalar is dropped when it is overwritten before any read.   */
/* Calls and control-flow edges are barriers: a nested function can    */
/* read this frame's locals through the display, so nothing before a   */
/* barrier is assumed dead. At return and at fall-through the locals   */
/* are dead, which seeds the sweep.                                    */
/* ------------------------------------------------------------------ */

typedef struct {
    Symbol **set;           /* live symbols, or killed ones when all=1 */
    int n, cap;
    int all;                /* 1: everything live except the set */
    int depth;              /* static depth of the function scanned */
} DseState;

static DseState dse;

static DseState dse_push(int all, int depth) {
    DseState saved = dse;
    dse.set = NULL;
    dse.n = dse.cap = 0;
    dse.all = all;
    if (depth >= 0) dse.depth = depth;
    return saved;
}

static void dse_pop(DseState saved) {
    free(dse.set);
    dse = saved;
}

static int dse_trackable(Symbol *s) {
    return s && !s->is_func && s->type.kind != TY_ARRAY && s->depth == dse.depth;
}

static int dse_find(Symbol *s) {
    for (int i = 0; i < dse.n; i++) if (dse.set[i] == s) return 1;
    return 0;
}

static void dse_add(Symbol *s) {
    if (dse_find(s)) return;
    if (dse.n == dse.cap) {
        dse.cap = dse.cap ? dse.cap * 2 : 16;
        dse.set = realloc(dse.set, (size_t)dse.cap * sizeof *dse.set);
        if (!dse.set) { fprintf(stderr, "irukac: out of memory\n"); exit(1); }
    }
    dse.set[dse.n++] = s;
}

static void dse_remove(Symbol *s) {
    for (int i = 0; i < dse.n; i++)
        if (dse.set[i] == s) { dse.set[i] = dse.set[--dse.n]; return; }
}

static int dse_live(Symbol *s) { return dse.all ? !dse_find(s) : dse_find(s); }
static void dse_def(Symbol *s) { if (dse.all) dse_add(s); else dse_remove(s); }
static void dse_read(Symbol *s) { if (dse.all) dse_remove(s); else dse_add(s); }

static void dse_barrier(void) { dse.all = 1; dse.n = 0; }

static void dse_reads(Node *n) {
    if (!n) return;
    if (n->kind == N_VAR && dse_trackable(n->sym)) dse_read(n->sym);
    for (Node *c = n->a; c; c = c->next) dse_reads(c);
    dse_reads(n->b);
    dse_reads(n->c);
}

/* Handle a scalar store. Returns 1 if the statement carrying it is dead. */
static int dse_store(Symbol *s, int rhs_calls) {
    if (!dse_trackable(s)) return 0;
    if (!dse_live(s) && !rhs_calls) return 1;
    dse_def(s);
    return 0;
}

static Node *dse_scan(Node *);

/* Scan one function body or nested statement with fresh state, then
 * restore the enclosing sweep. A body emptied by elimination becomes
 * an empty block so codegen still has a node to visit. */
static Node *dse_run(Node *s, int all, int depth) {
    DseState saved = dse_push(all, depth);
    Node *r;
    if (s->kind == N_BLOCK) {
        s->a = dse_scan(s->a);
        r = s;
    } else {
        Node *next = s->next;
        s->next = NULL;
        r = dse_scan(s);
        if (r) r->next = next;
    }
    if (!r) r = node(N_BLOCK, s->line);
    dse_pop(saved);
    return r;
}

static Node *dse_scan(Node *list) {
    if (!list) return NULL;
    list->next = dse_scan(list->next);      /* sweep backward */
    switch (list->kind) {
    case N_FUNC:
        list->b = dse_run(list->b, 0, list->sym->depth);
        break;
    case N_VARDECL:
        if (list->a) {
            if (dse_store(list->sym, list->a->calls)) return list->next;
            dse_reads(list->a);
            if (list->a->calls) dse_barrier();
        } else if (dse_trackable(list->sym)) {
            dse_def(list->sym);
        }
        break;
    case N_ASSIGN:
        if (list->a->kind == N_VAR) {
            if (dse_store(list->a->sym, list->b->calls)) return list->next;
        } else {                            /* index target: kept, but its
                                             * index expression may call */
            dse_reads(list->a->b);
            if (list->a->b->calls) dse_barrier();
        }
        dse_reads(list->b);
        if (list->b->calls) dse_barrier();
        break;
    case N_PRINT:
        dse_reads(list->a);
        if (list->a->calls) dse_barrier();
        break;
    case N_CALL:
        dse_reads(list);
        dse_barrier();
        break;
    case N_RETURN:
        dse.all = 0;                        /* locals die at return */
        dse.n = 0;
        dse_reads(list->a);
        if (list->a && list->a->calls) dse_barrier();
        break;
    case N_IF:
        list->b = dse_run(list->b, 1, -1);
        if (list->c) list->c = dse_run(list->c, 1, -1);
        dse_reads(list->a);
        dse_barrier();
        break;
    case N_WHILE:
        list->b = dse_run(list->b, 1, -1);
        dse_reads(list->a);
        dse_barrier();
        break;
    case N_BLOCK:
        return dse_run(list, 1, -1);
    default:
        break;
    }
    return list;
}

static void dse_program(Node *prog) {
    for (Node *f = prog->a; f; f = f->next)
        if (f->kind == N_FUNC) f->b = dse_run(f->b, 0, f->sym->depth);
}

/* ------------------------------------------------------------------ */
/* IR backend with linear-scan register allocation (opt >= 6)          */
/*                                                                     */
/* Statements lower to 3-address IR over virtual registers. Locals no  */
/* nested function captures are promoted to vregs alongside expression */
/* temporaries; arrays and captured vars stay in the frame. Each vreg  */
/* gets one [first touch, last touch] interval (non-SSA, so loops are  */
/* covered conservatively). Values crossing a call allocate from       */
/* callee-saved w19-w22, the rest from w11-w15; overflow spills to     */
/* frame slots. x8-x10 and w16-w17 stay reserved for address and       */
/* spill scratch, matching the naive backend's conventions.            */
/* ------------------------------------------------------------------ */

typedef struct {
    int imm;            /* 1: immediate operand, 0: vreg */
    long val;
    int v;              /* vreg id, 1..nvreg */
} Opr;

static Opr ov(int v) { Opr o; o.imm = 0; o.val = 0; o.v = v; return o; }
static Opr oi(long val) { Opr o; o.imm = 1; o.val = val; o.v = 0; return o; }

enum { A_LSL = 1000, A_LSR, A_ASR, A_NEG, A_NOT };

typedef enum {
    IR_LDI, IR_MOV, IR_ARG, IR_ALU, IR_CMP, IR_LOAD, IR_STORE,
    IR_LDX, IR_STX, IR_CALL, IR_PSTR, IR_LABEL, IR_B, IR_CBZ, IR_CBNZ,
    IR_RET
} IRKind;

typedef struct IR {
    IRKind kind;
    int op;             /* T_PLUS.. / A_* / T_PRINT flag */
    Opr d, a, b;
    Symbol *sym;        /* IR_LOAD/STORE/LDX/STX owner */
    const char *name;   /* IR_CALL target / IR_PSTR literal label */
    int callee_depth;   /* IR_CALL: lexical depth of the iruka callee */
    int label;
    int nargs;
    Opr args[8];
    struct IR *next;
} IR;

static IR *ir_head, **ir_tail;
static int ir_pos;
static int nvreg, iv_cap;
static int *iv_start, *iv_end;
static char *iv_isvar;
static int *call_pos, ncall, ccap;
static int *loop_lo, *loop_hi, nloops, lcap;
static int ir_depth;
static char ir_ret[32];

static int new_vreg(void) {
    nvreg++;
    if (nvreg >= iv_cap) {
        iv_cap = iv_cap ? iv_cap * 2 : 64;
        iv_start = realloc(iv_start, (size_t)iv_cap * sizeof *iv_start);
        iv_end = realloc(iv_end, (size_t)iv_cap * sizeof *iv_end);
        iv_isvar = realloc(iv_isvar, (size_t)iv_cap);
        if (!iv_start || !iv_end || !iv_isvar) { fprintf(stderr, "irukac: out of memory\n"); exit(1); }
    }
    iv_start[nvreg] = 1 << 30;
    iv_end[nvreg] = -1;
    iv_isvar[nvreg] = 0;
    return nvreg;
}

static void touch(Opr o) {
    if (o.imm || !o.v) return;
    if (ir_pos < iv_start[o.v]) iv_start[o.v] = ir_pos;
    if (ir_pos > iv_end[o.v]) iv_end[o.v] = ir_pos;
}

static IR *ir_seal(IR *i) {
    touch(i->d); touch(i->a); touch(i->b);
    for (int k = 0; k < i->nargs; k++) touch(i->args[k]);
    if (i->kind == IR_CALL || i->kind == IR_PSTR) {
        if (ncall == ccap) {
            ccap = ccap ? ccap * 2 : 32;
            call_pos = realloc(call_pos, (size_t)ccap * sizeof *call_pos);
            if (!call_pos) { fprintf(stderr, "irukac: out of memory\n"); exit(1); }
        }
        call_pos[ncall++] = ir_pos;
    }
    return i;
}

static IR *ir_emit(IRKind k) {
    IR *i = xalloc(sizeof *i);
    i->kind = k;
    *ir_tail = i;
    ir_tail = &i->next;
    ir_pos++;
    return i;
}

static int promoted(Symbol *s) {
    return s && !s->is_func && s->type.kind != TY_ARRAY &&
           !s->captured && s->depth == ir_depth;
}

static int sym_vreg(Symbol *s) {
    if (!s->vreg) {
        s->vreg = new_vreg();
        iv_isvar[s->vreg] = 1;
    }
    return s->vreg;
}

static int cmp_op(int op) {
    return op == T_EQ || op == T_NE || op == T_LT ||
           op == T_GT || op == T_LE || op == T_GE;
}

static Opr lower_expr(Node *e);

static void lower_store(Symbol *sym, Node *rhs) {
    Opr v = lower_expr(rhs);
    IR *i;
    if (promoted(sym)) {
        i = ir_emit(v.imm ? IR_LDI : IR_MOV);
        i->d = ov(sym_vreg(sym));
        i->a = v;
    } else {
        i = ir_emit(IR_STORE);
        i->sym = sym;
        i->a = v;
    }
    ir_seal(i);
}

/* x / 2^sh with C truncation semantics, as IR */
static Opr lower_shift_div(Opr a, int sh, int is_mod) {
    IR *i;
    int t = new_vreg();
    i = ir_emit(IR_ALU); i->op = A_ASR; i->d = ov(t); i->a = a; i->b = oi(31); ir_seal(i);
    int t2 = new_vreg();
    i = ir_emit(IR_ALU); i->op = A_LSR; i->d = ov(t2); i->a = ov(t); i->b = oi(32 - sh); ir_seal(i);
    int t3 = new_vreg();
    i = ir_emit(IR_ALU); i->op = T_PLUS; i->d = ov(t3); i->a = a; i->b = ov(t2); ir_seal(i);
    int q = new_vreg();
    i = ir_emit(IR_ALU); i->op = A_ASR; i->d = ov(q); i->a = ov(t3); i->b = oi(sh); ir_seal(i);
    if (!is_mod) return ov(q);
    int m = new_vreg();
    i = ir_emit(IR_ALU); i->op = A_LSL; i->d = ov(m); i->a = ov(q); i->b = oi(sh); ir_seal(i);
    int r = new_vreg();
    i = ir_emit(IR_ALU); i->op = T_MINUS; i->d = ov(r); i->a = a; i->b = ov(m); ir_seal(i);
    return ov(r);
}

static Opr lower_expr(Node *e) {
    IR *i;
    switch (e->kind) {
    case N_INTLIT: case N_BOOLLIT:
        return oi(e->ival);
    case N_VAR:
        if (promoted(e->sym)) return ov(sym_vreg(e->sym));
        i = ir_emit(IR_LOAD);
        i->sym = e->sym;
        i->d = ov(new_vreg());
        return ir_seal(i)->d;
    case N_INDEX: {
        Opr idx = lower_expr(e->b);
        i = ir_emit(IR_LDX);
        i->sym = e->a->sym;
        i->a = idx;
        i->d = ov(new_vreg());
        return ir_seal(i)->d;
    }
    case N_CALL: {
        Opr args[8];
        int n = 0;
        for (Node *a = e->a; a; a = a->next) {
            if (n == 8) error(e->line, "more than 8 call arguments");
            args[n++] = lower_expr(a);
        }
        i = ir_emit(IR_CALL);
        i->name = e->mangled;
        i->callee_depth = e->sym->depth;
        for (int k = 0; k < n; k++) i->args[k] = args[k];
        i->nargs = n;
        if (e->type.kind != TY_VOID) i->d = ov(new_vreg());
        return ir_seal(i)->d;
    }
    case N_BINOP: {
        if (e->op == T_AND || e->op == T_OR) {
            int d = new_vreg();
            int n = label_ctr++;
            i = ir_emit(IR_LDI); i->d = ov(d); i->a = oi(e->op == T_AND ? 0 : 1); ir_seal(i);
            Opr a = lower_expr(e->a);
            i = ir_emit(e->op == T_AND ? IR_CBZ : IR_CBNZ); i->a = a; i->label = n; ir_seal(i);
            Opr b = lower_expr(e->b);
            i = ir_emit(IR_MOV); i->d = ov(d); i->a = b; ir_seal(i);
            i = ir_emit(IR_LABEL); i->label = n; ir_seal(i);
            return ov(d);
        }
        if (opt_level >= 4 && e->b->kind == N_INTLIT &&
            (e->op == T_STAR || e->op == T_SLASH || e->op == T_PERCENT)) {
            long dv = e->b->ival;
            if (dv > 0 && !(dv & (dv - 1))) {
                int sh = 0;
                while ((1L << sh) != dv) sh++;
                Opr a = lower_expr(e->a);
                if (!sh) {
                    if (e->op != T_PERCENT) return a;
                    i = ir_emit(IR_LDI); i->d = ov(new_vreg()); i->a = oi(0);
                    return ir_seal(i)->d;
                }
                if (e->op == T_STAR) {
                    i = ir_emit(IR_ALU); i->op = A_LSL; i->d = ov(new_vreg());
                    i->a = a; i->b = oi(sh);
                    return ir_seal(i)->d;
                }
                return lower_shift_div(a, sh, e->op == T_PERCENT);
            }
        }
        Opr a = lower_expr(e->a);
        Opr b = lower_expr(e->b);
        if (e->op == T_PERCENT) {       /* a - (a / b) * b */
            int q = new_vreg();
            i = ir_emit(IR_ALU); i->op = T_SLASH; i->d = ov(q); i->a = a; i->b = b; ir_seal(i);
            int m = new_vreg();
            i = ir_emit(IR_ALU); i->op = T_STAR; i->d = ov(m); i->a = ov(q); i->b = b; ir_seal(i);
            i = ir_emit(IR_ALU); i->op = T_MINUS; i->d = ov(new_vreg()); i->a = a; i->b = ov(m);
            return ir_seal(i)->d;
        }
        i = ir_emit(cmp_op(e->op) ? IR_CMP : IR_ALU);
        i->op = e->op;
        i->d = ov(new_vreg());
        i->a = a;
        i->b = b;
        return ir_seal(i)->d;
    }
    case N_UNOP: {
        Opr a = lower_expr(e->a);
        i = ir_emit(IR_ALU);
        i->op = e->op == T_NOT ? A_NOT : A_NEG;
        i->d = ov(new_vreg());
        i->a = a;
        return ir_seal(i)->d;
    }
    default:
        error(e->line, "internal error: bad expression kind in IR lowering");
    }
    return oi(0);
}

static void lower_stmt(Node *s) {
    IR *i;
    switch (s->kind) {
    case N_FUNC:
        *emit_tail = s;                 /* emit after the current function */
        emit_tail = &s->emit_next;
        break;
    case N_VARDECL:
        if (s->a) lower_store(s->sym, s->a);
        break;
    case N_ASSIGN:
        if (s->a->kind == N_VAR) {
            lower_store(s->a->sym, s->b);
        } else {
            Opr val = lower_expr(s->b);
            Opr idx = lower_expr(s->a->b);
            i = ir_emit(IR_STX);
            i->sym = s->a->a->sym;
            i->a = idx;
            i->b = val;
            ir_seal(i);
        }
        break;
    case N_IF: {
        int n = label_ctr++;
        int done = label_ctr++;
        Opr c = lower_expr(s->a);
        i = ir_emit(IR_CBZ); i->a = c; i->label = n; ir_seal(i);
        lower_stmt(s->b);
        if (s->c) {
            i = ir_emit(IR_B); i->label = done; ir_seal(i);
            i = ir_emit(IR_LABEL); i->label = n; ir_seal(i);
            lower_stmt(s->c);
            i = ir_emit(IR_LABEL); i->label = done; ir_seal(i);
        } else {
            i = ir_emit(IR_LABEL); i->label = n; ir_seal(i);
        }
        break;
    }
    case N_WHILE: {
        int body = label_ctr++;
        int cond = label_ctr++;
        i = ir_emit(IR_B); i->label = cond; ir_seal(i);
        i = ir_emit(IR_LABEL); i->label = body; ir_seal(i);
        int lo = ir_pos;
        lower_stmt(s->b);
        i = ir_emit(IR_LABEL); i->label = cond; ir_seal(i);
        Opr c = lower_expr(s->a);
        i = ir_emit(IR_CBNZ); i->a = c; i->label = body; ir_seal(i);
        if (nloops == lcap) {
            lcap = lcap ? lcap * 2 : 16;
            loop_lo = realloc(loop_lo, (size_t)lcap * sizeof *loop_lo);
            loop_hi = realloc(loop_hi, (size_t)lcap * sizeof *loop_hi);
            if (!loop_lo || !loop_hi) { fprintf(stderr, "irukac: out of memory\n"); exit(1); }
        }
        loop_lo[nloops] = lo;
        loop_hi[nloops] = ir_pos;
        nloops++;
        break;
    }
    case N_RETURN: {
        Opr v = oi(0);
        int has = s->a != NULL;
        if (has) v = lower_expr(s->a);
        i = ir_emit(IR_RET);
        if (has) i->a = v;
        ir_seal(i);
        break;
    }
    case N_PRINT:
        if (s->a->kind == N_STRLIT) {
            StrLit *lit = xalloc(sizeof *lit);
            lit->label = xalloc(32);
            sprintf(lit->label, "Lstr%d", label_ctr++);
            lit->text = s->a->sval;
            *strlits_tail = lit;
            strlits_tail = &lit->next;
            i = ir_emit(IR_PSTR);
            i->name = lit->label;
            i->op = s->op;
            ir_seal(i);
        } else {
            Opr v = lower_expr(s->a);
            i = ir_emit(IR_CALL);
            static char rt[32];
            snprintf(rt, sizeof rt, s->op ? "iruka_print_%s" : "iruka_println_%s",
                     print_suffix(s->a->type));
            i->name = xstrdup(rt);
            i->args[0] = v;
            i->nargs = 1;
            ir_seal(i);
        }
        break;
    case N_CALL: lower_expr(s); break;
    case N_BLOCK:
        for (Node *child = s->a; child; child = child->next)
            lower_stmt(child);
        break;
    default: error(s->line, "internal error: bad statement in IR lowering");
    }
}

/* ---- linear scan ---- */

static int *vphys;      /* per vreg: physical reg number, or -1 spilled */
static int *vslot;      /* per vreg: spill slot index */
static int nspill, nsaved;
static int saved_regs[4];

static const int pool_scratch[] = { 11, 12, 13, 14, 15 };
static const int pool_saved[] = { 19, 20, 21, 22 };
#define NSCRATCH 5
#define NSAVED 4

static int crosses_call(int v) {
    for (int k = 0; k < ncall; k++)
        if (call_pos[k] > iv_start[v] && call_pos[k] < iv_end[v]) return 1;
    return 0;
}

static int by_start(const void *pa, const void *pb) {
    int a = *(const int *)pa, b = *(const int *)pb;
    return iv_start[a] - iv_start[b];
}

static void regalloc(void) {
    vphys = realloc(vphys, (size_t)(nvreg + 1) * sizeof *vphys);
    vslot = realloc(vslot, (size_t)(nvreg + 1) * sizeof *vslot);
    if (!vphys || !vslot) { fprintf(stderr, "irukac: out of memory\n"); exit(1); }
    /* A variable vreg touched anywhere inside a loop is live around
     * the back edge (the next iteration re-reads it), so it holds its
     * register for the whole loop span. Expression temporaries are
     * defined and consumed within one statement and never carried, so
     * they keep their short intervals. Iterate to a fixpoint so loop
     * nesting needs no ordering. */
    for (int changed = 1; changed;) {
        changed = 0;
        for (int v = 1; v <= nvreg; v++) {
            if (iv_end[v] < 0 || !iv_isvar[v]) continue;
            for (int l = 0; l < nloops; l++) {
                if (iv_start[v] > loop_hi[l] || iv_end[v] < loop_lo[l]) continue;
                if (iv_start[v] > loop_lo[l]) { iv_start[v] = loop_lo[l]; changed = 1; }
                if (iv_end[v] < loop_hi[l]) { iv_end[v] = loop_hi[l]; changed = 1; }
            }
        }
    }
    nspill = nsaved = 0;
    int *order = xalloc((size_t)(nvreg + 1) * sizeof *order);
    int n = 0;
    for (int v = 1; v <= nvreg; v++) {
        vphys[v] = -1;
        vslot[v] = -1;
        if (iv_end[v] >= 0) order[n++] = v;
    }
    qsort(order, (size_t)n, sizeof *order, by_start);
    int free_scratch = (1 << NSCRATCH) - 1;
    /* x19 carries the static chain when -fstatic-link-reg is on */
    int free_saved = static_link_reg ? ((1 << NSAVED) - 1) & ~1
                                     : (1 << NSAVED) - 1;
    int active[64];     /* vregs currently holding a register */
    int nactive = 0;
    for (int k = 0; k < n; k++) {
        int v = order[k];
        /* expire intervals that ended before this one starts */
        for (int j = 0; j < nactive; j++) {
            int u = active[j];
            if (iv_end[u] >= iv_start[v]) continue;
            int p = vphys[u];
            for (int r = 0; r < NSCRATCH; r++)
                if (pool_scratch[r] == p) free_scratch |= 1 << r;
            for (int r = 0; r < NSAVED; r++)
                if (pool_saved[r] == p) free_saved |= 1 << r;
            active[j] = active[--nactive];
            j--;
        }
        /* Call-crossing values must live in callee-saved registers or
         * spill. Other variables prefer callee-saved too, keeping the
         * small scratch pool free for the short expression temporaries
         * that dominate loop bodies. */
        int crossing = crosses_call(v);
        int got = -1;
        const int *pools[2];
        int sizes[2];
        int *masks[2];
        int np = 0;
        if (crossing) {
            pools[np] = pool_saved; sizes[np] = NSAVED; masks[np++] = &free_saved;
        } else if (iv_isvar[v]) {
            pools[np] = pool_saved; sizes[np] = NSAVED; masks[np++] = &free_saved;
            pools[np] = pool_scratch; sizes[np] = NSCRATCH; masks[np++] = &free_scratch;
        } else {
            pools[np] = pool_scratch; sizes[np] = NSCRATCH; masks[np++] = &free_scratch;
            pools[np] = pool_saved; sizes[np] = NSAVED; masks[np++] = &free_saved;
        }
        for (int p = 0; p < np && got < 0; p++)
            for (int r = 0; r < sizes[p]; r++)
                if (*masks[p] & (1 << r)) {
                    got = pools[p][r];
                    *masks[p] &= ~(1 << r);
                    break;
                }
        if (got < 0) {
            vslot[v] = nspill++;
            continue;
        }
        vphys[v] = got;
        int is_saved = 0;
        for (int r = 0; r < NSAVED; r++) if (pool_saved[r] == got) is_saved = 1;
        if (is_saved) {
            int seen = 0;
            for (int r = 0; r < nsaved; r++) if (saved_regs[r] == got) seen = 1;
            if (!seen) saved_regs[nsaved++] = got;
        }
        if (nactive < 64) active[nactive++] = v;
        /* beyond 64 concurrent intervals, expiring stops: safe but
         * conservative — everything later spills */
    }
}

/* ---- emission ---- */

static char *rn(int reg) {
    static char bufs[8][8];
    static int bi;
    char *b = bufs[bi++ & 7];
    sprintf(b, "w%d", reg);
    return b;
}

static int frame_base_size;     /* sema frame bytes, set per function */

static int slot_off(int v) {
    return frame_base_size + 8 * nsaved + 4 * (vslot[v] + 1);
}

/* materialize an operand; tmp (16 or 17) is clobbered when a load or
 * immediate synthesis is needed */
static const char *opr(Opr o, int tmp) {
    if (o.imm) { emit_imm(rn(tmp), o.val); return rn(tmp); }
    if (vphys[o.v] >= 0) return rn(vphys[o.v]);
    gen_loadw(rn(tmp), "x29", -slot_off(o.v));
    return rn(tmp);
}

static void emit_store_dst(IR *i, const char *val) {
    if (vphys[i->d.v] < 0) gen_storew(val, "x29", -slot_off(i->d.v));
}

static const char *cond_code(int op) {
    switch (op) {
    case T_EQ: return "eq";
    case T_NE: return "ne";
    case T_LT: return "lt";
    case T_GT: return "gt";
    case T_LE: return "le";
    default:   return "ge";
    }
}

static void emit_ir(IR *i) {
    switch (i->kind) {
    case IR_LDI: case IR_MOV:
        if (i->a.imm) {
            if (vphys[i->d.v] >= 0) emit_imm(rn(vphys[i->d.v]), i->a.val);
            else { emit_imm("w16", i->a.val); emit_store_dst(i, "w16"); }
        } else if (vphys[i->d.v] >= 0) {
            if (vphys[i->a.v] >= 0) emit("\tmov %s, %s", rn(vphys[i->d.v]), rn(vphys[i->a.v]));
            else gen_loadw(rn(vphys[i->d.v]), "x29", -slot_off(i->a.v));
        } else {
            if (vphys[i->a.v] >= 0) emit_store_dst(i, rn(vphys[i->a.v]));
            else { gen_loadw("w16", "x29", -slot_off(i->a.v)); emit_store_dst(i, "w16"); }
        }
        break;
    case IR_ARG:
        if (vphys[i->d.v] >= 0) emit("\tmov %s, w%d", rn(vphys[i->d.v]), i->op);
        else emit_store_dst(i, rn(i->op));
        break;
    case IR_ALU: {
        const char *A = opr(i->a, 16);
        const char *D = vphys[i->d.v] >= 0 ? rn(vphys[i->d.v]) : "w16";
        if (i->op == A_NEG) {
            emit("\tneg %s, %s", D, A);
        } else if (i->op == A_NOT) {
            emit("\tcmp %s, #0", A);
            emit("\tcset %s, eq", D);
        } else {
            long bv = i->b.val;
            int imm_ok = i->b.imm &&
                (i->op == T_PLUS || i->op == T_MINUS ? bv >= 0 && bv <= 4095 :
                 i->op == A_LSL || i->op == A_LSR || i->op == A_ASR ? bv >= 0 && bv <= 31 : 0);
            if (imm_ok) {
                const char *opc =
                    i->op == A_LSL ? "lsl" : i->op == A_LSR ? "lsr" :
                    i->op == A_ASR ? "asr" : i->op == T_PLUS ? "add" : "sub";
                emit("\t%s %s, %s, #%ld", opc, D, A, bv);
            } else {
                const char *B = opr(i->b, 17);
                const char *opc =
                    i->op == T_PLUS ? "add" : i->op == T_MINUS ? "sub" :
                    i->op == T_STAR ? "mul" : i->op == T_SLASH ? "sdiv" :
                    i->op == A_LSL ? "lsl" : i->op == A_LSR ? "lsr" : "asr";
                emit("\t%s %s, %s, %s", opc, D, A, B);
            }
        }
        emit_store_dst(i, D);
        break;
    }
    case IR_CMP: {
        const char *A = opr(i->a, 16);
        if (i->b.imm && i->b.val >= 0 && i->b.val <= 4095) {
            emit("\tcmp %s, #%ld", A, i->b.val);
        } else {
            const char *B = opr(i->b, 17);
            emit("\tcmp %s, %s", A, B);
        }
        const char *D = vphys[i->d.v] >= 0 ? rn(vphys[i->d.v]) : "w16";
        emit("\tcset %s, %s", D, cond_code(i->op));
        emit_store_dst(i, D);
        break;
    }
    case IR_LOAD: {
        gen_frame_base(i->sym);
        const char *D = vphys[i->d.v] >= 0 ? rn(vphys[i->d.v]) : "w16";
        gen_loadw(D, "x9", i->sym->offset);
        emit_store_dst(i, D);
        break;
    }
    case IR_STORE: {
        const char *S = opr(i->a, 16);
        gen_frame_base(i->sym);
        gen_storew(S, "x9", i->sym->offset);
        break;
    }
    case IR_LDX: {
        const char *I = opr(i->a, 17);
        gen_frame_base(i->sym);
        gen_addr("x9", "x9", i->sym->offset);
        const char *D = vphys[i->d.v] >= 0 ? rn(vphys[i->d.v]) : "w16";
        emit("\tldr %s, [x9, %s, uxtw #2]", D, I);
        emit_store_dst(i, D);
        break;
    }
    case IR_STX: {
        const char *V = opr(i->b, 16);
        const char *I = opr(i->a, 17);
        gen_frame_base(i->sym);
        gen_addr("x9", "x9", i->sym->offset);
        emit("\tstr %s, [x9, %s, uxtw #2]", V, I);
        break;
    }
    case IR_CALL: {
        for (int k = 0; k < i->nargs; k++) {
            Opr a = i->args[k];
            if (a.imm) emit_imm(rn(k), a.val);
            else if (vphys[a.v] >= 0) emit("\tmov w%d, %s", k, rn(vphys[a.v]));
            else gen_loadw(rn(k), "x29", -slot_off(a.v));
        }
        gen_static_link_arg(i->callee_depth);
        emit("\tbl _%s", i->name);
        gen_static_link_back(i->callee_depth);
        if (i->d.v) {
            if (vphys[i->d.v] >= 0) emit("\tmov %s, w0", rn(vphys[i->d.v]));
            else emit_store_dst(i, "w0");
        }
        break;
    }
    case IR_PSTR:
        emit("\tadrp x0, %s@PAGE", i->name);
        emit("\tadd x0, x0, %s@PAGEOFF", i->name);
        emit("\tbl _iruka_print%s_str", i->op ? "" : "ln");
        break;
    case IR_LABEL: emit("Li%d:", i->label); break;
    case IR_B: emit("\tb Li%d", i->label); break;
    case IR_CBZ: emit("\tcbz %s, Li%d", opr(i->a, 16), i->label); break;
    case IR_CBNZ: emit("\tcbnz %s, Li%d", opr(i->a, 16), i->label); break;
    case IR_RET:
        if (i->a.imm) emit_imm("w0", i->a.val);
        else if (i->a.v) {
            if (vphys[i->a.v] >= 0) emit("\tmov w0, %s", rn(vphys[i->a.v]));
            else gen_loadw("w0", "x29", -slot_off(i->a.v));
        } else emit("\tmov w0, #0");
        emit("\tb %s", ir_ret);
        break;
    }
}

static void gen_ir_func(Node *f) {
    ir_head = NULL;
    ir_tail = &ir_head;
    ir_pos = 0;
    nvreg = 0;
    ncall = 0;
    nloops = 0;
    ir_depth = f->sym->depth;
    cur_depth = f->sym->depth;
    snprintf(ir_ret, sizeof ir_ret, "Lret%d", label_ctr++);
    int pi = 0;
    for (Node *p = f->a; p; p = p->next, pi++) {
        if (promoted(p->sym)) {
            IR *i = ir_emit(IR_ARG);
            i->d = ov(sym_vreg(p->sym));
            i->op = pi;
            ir_seal(i);
        }
    }
    lower_stmt(f->b);
    regalloc();
    frame_base_size = f->sym->frame_size;
    int total = (frame_base_size + 8 * nsaved + 4 * nspill + 15) & ~15;
    emit("\t.p2align 2");
    emit("_%s:", f->sym->mangled);
    emit("\tstp x29, x30, [sp, #-16]!");
    emit("\tmov x29, sp");
    if (total <= 4095) emit("\tsub sp, sp, #%d", total);
    else {
        emit_imm("x10", total);
        emit("\tsub sp, sp, x10");
    }
    if (static_link_reg) {
        emit("\tstr x19, [x29, #-8]");
        emit("\tmov x19, x29");
    } else {
        gen_display_addr();
        emit("\tldr x11, [x9, #%d]", cur_depth * 8);
        emit("\tstr x11, [x29, #-8]");
        emit("\tstr x29, [x9, #%d]", cur_depth * 8);
    }
    for (int k = 0; k < nsaved; k++) {
        char xr[8];
        sprintf(xr, "x%d", saved_regs[k]);
        gen_storew(xr, "x29", -(frame_base_size + 8 * (k + 1)));
    }
    pi = 0;
    for (Node *p = f->a; p; p = p->next, pi++)
        if (!promoted(p->sym))
            gen_storew(rn(pi), "x29", p->sym->offset);
    for (IR *i = ir_head; i; i = i->next) emit_ir(i);
    emit("\tmov w0, #0");
    emit("%s:", ir_ret);
    for (int k = 0; k < nsaved; k++) {
        char xr[8];
        sprintf(xr, "x%d", saved_regs[k]);
        gen_loadw(xr, "x29", -(frame_base_size + 8 * (k + 1)));
    }
    if (static_link_reg) emit("\tldr x19, [x29, #-8]");
    else {
        gen_display_addr();
        emit("\tldr x11, [x29, #-8]");
        emit("\tstr x11, [x9, #%d]", cur_depth * 8);
    }
    emit("\tmov sp, x29");
    emit("\tldp x29, x30, [sp], #16");
    emit("\tret");
}

static void gen_ir_program(Node *prog) {
    emit("\t.section __TEXT,__text,regular,pure_instructions");
    emit("\t.globl _main");
    for (Node *f = prog->a; f; f = f->next) gen_ir_func(f);
    for (Node *f = emit_queue; f; f = f->emit_next) gen_ir_func(f);
    if (strlits) emit("\t.section __TEXT,__cstring,cstring_literals");
    for (StrLit *s = strlits; s; s = s->next) {
        emit("%s:", s->label);
        for (const unsigned char *p = (unsigned char *)s->text; *p; p++)
            emit("\t.byte %u", *p);
        emit("\t.byte 0");
    }
    emit("\t.zerofill __DATA,__bss,_iruka_display,%d,3", MAX_DEPTH * 8);
}

/* ------------------------------------------------------------------ */
/* WASM binary backend (--wasm)                                        */
/*                                                                     */
/* Emits a .wasm module directly (no WABT needed). Scalars that no     */
/* nested function captures become wasm locals; arrays and captured    */
/* vars live in a linear-memory frame addressed through the same       */
/* display scheme as the native backend (display at mem[0..128),       */
/* frames grow up from the $sp global). Output goes through the host:  */
/* println/print import six functions from the "iruka" module. Iruka     */
/* ints are i32; division and remainder are guarded because wasm traps */
/* on x/0 where AArch64 sdiv returns 0.                                */
/* ------------------------------------------------------------------ */

typedef struct { unsigned char *p; size_t n, cap; } Buf;

static void bput(Buf *b, int byte) {
    if (b->n == b->cap) {
        b->cap = b->cap ? b->cap * 2 : 256;
        b->p = realloc(b->p, b->cap);
        if (!b->p) { fprintf(stderr, "irukac: out of memory\n"); exit(1); }
    }
    b->p[b->n++] = (unsigned char)byte;
}

static void bbytes(Buf *b, const void *p, size_t n) {
    for (size_t i = 0; i < n; i++) bput(b, ((const unsigned char *)p)[i]);
}

static void buleb(Buf *b, unsigned long v) {
    do {
        int byte = v & 0x7F;
        v >>= 7;
        if (v) byte |= 0x80;
        bput(b, byte);
    } while (v);
}

static void bsleb(Buf *b, long v) {
    int more = 1;
    while (more) {
        int byte = v & 0x7F;
        v >>= 7;
        if ((v == 0 && !(byte & 0x40)) || (v == -1 && (byte & 0x40))) more = 0;
        else byte |= 0x80;
        bput(b, byte);
    }
}

static void bname(Buf *b, const char *s) {
    buleb(b, strlen(s));
    bbytes(b, s, strlen(s));
}

enum {
    W_UNREACHABLE = 0x00, W_BLOCK = 0x02, W_LOOP = 0x03, W_IF = 0x04,
    W_ELSE = 0x05, W_END = 0x0B, W_BR = 0x0C, W_BR_IF = 0x0D,
    W_RETURN = 0x0F, W_CALL = 0x10, W_DROP = 0x1A,
    W_LGET = 0x20, W_LSET = 0x21, W_GGET = 0x23, W_GSET = 0x24,
    W_LOAD = 0x28, W_STORE = 0x36,
    W_EQZ = 0x45, W_EQ = 0x46, W_NE = 0x47, W_LT = 0x48, W_GT = 0x4A,
    W_LE = 0x4C, W_GE = 0x4E,
    W_ADD = 0x6A, W_SUB = 0x6B, W_MUL = 0x6C, W_DIV = 0x6D, W_REM = 0x6F,
    W_I32 = 0x7F, W_VOID = 0x40
};

#define W_NIMPORT 6
static const struct { const char *name; int nparams; } wimports[W_NIMPORT] = {
    { "println_int", 1 }, { "print_int", 1 },
    { "println_bool", 1 }, { "print_bool", 1 },
    { "println_str", 2 }, { "print_str", 2 },
};

/* type table: (nparams, has_result) pairs */
static int wtypes[32][2];
static int nwtypes;

static int wtype_find(int nparams, int result, const Node *params) {
    for (int t = 0; t < nwtypes; t++) {
        if (wtypes[t][0] != nparams || wtypes[t][1] != result) continue;
        (void)params;
        return t;
    }
    int t = nwtypes++;
    wtypes[t][0] = nparams;
    wtypes[t][1] = result;
    return t;
}

static Buf wcode;               /* body of the function being emitted */
static int w_fp, w_saved, w_scr; /* local indices */
static int w_nlocal;            /* next free local index */
static int w_sdepth;            /* scratch pair depth for div/mod/index */
static int w_cur_depth;         /* static depth of current function */

typedef struct WStr {
    int addr;
    const char *text;
    struct WStr *next;
} WStr;
static WStr *wstrs, **wstrs_tail = &wstrs;
static int w_next_addr = 1024;  /* strings live above the display area */

static Node *wfuncs[256];
static int nwfuncs;

static void wcollect(Node *n) {
    for (; n; n = n->next) {
        if (n->kind == N_FUNC) {
            if (nwfuncs == 256) error(n->line, "too many functions for wasm backend");
            n->sym->vreg = nwfuncs + 1;     /* position in wfuncs + 1 */
            wfuncs[nwfuncs++] = n;
            wcollect(n->b);
        } else {
            wcollect(n->a);
            wcollect(n->b);
            wcollect(n->c);
        }
    }
}

static void wlget(int i) { bput(&wcode, W_LGET); buleb(&wcode, i); }
static void wlset(int i) { bput(&wcode, W_LSET); buleb(&wcode, i); }
static void wconst(long v) { bput(&wcode, 0x41); bsleb(&wcode, (int32_t)v); }
static void wload(void) { bput(&wcode, W_LOAD); buleb(&wcode, 2); buleb(&wcode, 0); }
static void wstore(void) { bput(&wcode, W_STORE); buleb(&wcode, 2); buleb(&wcode, 0); }

/* local slot for a scalar var, assigned lazily; vreg = index + 1 */
static int wvar_local(Symbol *s) {
    if (!s->vreg) s->vreg = w_nlocal++ + 1;
    return s->vreg - 1;
}

static int wmem_var(Symbol *s) {
    return s->type.kind == TY_ARRAY || s->captured;
}

/* push the linear-memory address of a non-local (frame) variable */
static void waddr(Symbol *s) {
    if (s->depth == w_cur_depth) {
        wlget(w_fp);
    } else {
        wconst(s->depth * 4);
        wload();                /* display[depth] */
    }
    wconst(-s->offset);
    bput(&wcode, W_ADD);
}

static void wgen_expr(Node *e);
static void wgen_epilogue(void);

static void wgen_value_store(Symbol *s, Node *rhs) {
    if (!wmem_var(s)) {
        wgen_expr(rhs);
        wlset(wvar_local(s));
    } else {
        waddr(s);
        wgen_expr(rhs);
        wstore();
    }
}

static void wgen_expr(Node *e) {
    switch (e->kind) {
    case N_INTLIT: case N_BOOLLIT:
        wconst(e->ival);
        break;
    case N_VAR:
        if (!wmem_var(e->sym)) wlget(wvar_local(e->sym));
        else { waddr(e->sym); wload(); }
        break;
    case N_INDEX:
        waddr(e->a->sym);
        wgen_expr(e->b);
        wconst(4);
        bput(&wcode, W_MUL);
        bput(&wcode, W_ADD);
        wload();
        break;
    case N_CALL: {
        for (Node *a = e->a; a; a = a->next) wgen_expr(a);
        bput(&wcode, W_CALL);
        buleb(&wcode, W_NIMPORT + e->sym->vreg - 1);
        break;
    }
    case N_BINOP:
        if (e->op == T_AND) {
            wgen_expr(e->a);
            bput(&wcode, W_IF); bput(&wcode, W_I32);
            wgen_expr(e->b);
            bput(&wcode, W_ELSE);
            wconst(0);
            bput(&wcode, W_END);
        } else if (e->op == T_OR) {
            wgen_expr(e->a);
            bput(&wcode, W_IF); bput(&wcode, W_I32);
            wconst(1);
            bput(&wcode, W_ELSE);
            wgen_expr(e->b);
            bput(&wcode, W_END);
        } else if (e->op == T_SLASH || e->op == T_PERCENT) {
            /* wasm traps on x/0; Iruka (like AArch64) yields 0 and a */
            int d = w_sdepth++;
            if (d >= 8) error(e->line, "division nesting too deep for wasm backend");
            wgen_expr(e->a);
            wlset(w_scr + 2 * d);
            wgen_expr(e->b);
            wlset(w_scr + 2 * d + 1);
            wlget(w_scr + 2 * d + 1);
            bput(&wcode, W_EQZ);
            bput(&wcode, W_IF); bput(&wcode, W_I32);
            if (e->op == T_SLASH) wconst(0);
            else wlget(w_scr + 2 * d);
            bput(&wcode, W_ELSE);
            wlget(w_scr + 2 * d);
            wlget(w_scr + 2 * d + 1);
            bput(&wcode, e->op == T_SLASH ? W_DIV : W_REM);
            bput(&wcode, W_END);
            w_sdepth--;
        } else {
            wgen_expr(e->a);
            wgen_expr(e->b);
            int op;
            switch (e->op) {
            case T_PLUS: op = W_ADD; break;
            case T_MINUS: op = W_SUB; break;
            case T_STAR: op = W_MUL; break;
            case T_EQ: op = W_EQ; break;
            case T_NE: op = W_NE; break;
            case T_LT: op = W_LT; break;
            case T_GT: op = W_GT; break;
            case T_LE: op = W_LE; break;
            default: op = W_GE; break;
            }
            bput(&wcode, op);
        }
        break;
    case N_UNOP:
        if (e->op == T_NOT) {
            wgen_expr(e->a);
            bput(&wcode, W_EQZ);
        } else {
            wconst(0);
            wgen_expr(e->a);
            bput(&wcode, W_SUB);
        }
        break;
    default:
        error(e->line, "internal error: bad expression kind in wasm backend");
    }
}

static void wgen_stmt(Node *s, int ret_i32) {
    switch (s->kind) {
    case N_FUNC:
        break;                          /* collected and emitted separately */
    case N_VARDECL:
        if (s->a) wgen_value_store(s->sym, s->a);
        break;
    case N_ASSIGN:
        if (s->a->kind == N_VAR) {
            wgen_value_store(s->a->sym, s->b);
        } else {
            int d = w_sdepth++;
            if (d >= 8) error(s->line, "expression nesting too deep for wasm backend");
            wgen_expr(s->b);
            wlset(w_scr + 2 * d);
            waddr(s->a->a->sym);
            wgen_expr(s->a->b);
            wconst(4);
            bput(&wcode, W_MUL);
            bput(&wcode, W_ADD);
            wlget(w_scr + 2 * d);
            wstore();
            w_sdepth--;
        }
        break;
    case N_IF:
        wgen_expr(s->a);
        bput(&wcode, W_IF); bput(&wcode, W_VOID);
        wgen_stmt(s->b, ret_i32);
        if (s->c) {
            bput(&wcode, W_ELSE);
            wgen_stmt(s->c, ret_i32);
        }
        bput(&wcode, W_END);
        break;
    case N_WHILE:
        bput(&wcode, W_BLOCK); bput(&wcode, W_VOID);
        bput(&wcode, W_LOOP); bput(&wcode, W_VOID);
        wgen_expr(s->a);
        bput(&wcode, W_EQZ);
        bput(&wcode, W_BR_IF); buleb(&wcode, 1);
        wgen_stmt(s->b, ret_i32);
        bput(&wcode, W_BR); buleb(&wcode, 0);
        bput(&wcode, W_END);
        bput(&wcode, W_END);
        break;
    case N_RETURN:
        if (s->a) wgen_expr(s->a);
        else if (ret_i32) wconst(0);
        wgen_epilogue();
        bput(&wcode, W_RETURN);
        break;
    case N_PRINT:
        if (s->a->kind == N_STRLIT) {
            WStr *lit = xalloc(sizeof *lit);
            lit->addr = w_next_addr;
            lit->text = s->a->sval;
            w_next_addr += (int)strlen(s->a->sval) + 1;
            *wstrs_tail = lit;
            wstrs_tail = &lit->next;
            wconst(lit->addr);
            wconst((long)strlen(s->a->sval));
            bput(&wcode, W_CALL);
            buleb(&wcode, s->op ? 5 : 4);
        } else {
            wgen_expr(s->a);
            bput(&wcode, W_CALL);
            int imp = s->a->type.kind == TY_BOOL ? 2 : 0;
            buleb(&wcode, imp + (s->op ? 1 : 0));
        }
        break;
    case N_CALL:
        wgen_expr(s);
        if (s->type.kind != TY_VOID) bput(&wcode, W_DROP);
        break;
    case N_BLOCK:
        for (Node *child = s->a; child; child = child->next)
            wgen_stmt(child, ret_i32);
        break;
    default: error(s->line, "internal error: bad statement in wasm backend");
    }
}

static int w_frame_size;        /* current function's frame bytes */

static void wgen_epilogue(void) {
    wconst(w_cur_depth * 4);
    wlget(w_saved);
    wstore();                   /* display[depth] = saved */
    wlget(w_fp);
    bput(&wcode, W_GSET); buleb(&wcode, 0);     /* sp = fp */
}

static void wgen_func_body(Node *f, Buf *outbuf) {
    wcode.n = 0;
    w_cur_depth = f->sym->depth;
    w_frame_size = f->sym->frame_size;
    int nparams = 0;
    for (Node *p = f->a; p; p = p->next) {
        p->sym->vreg = nparams + 1;     /* param i lives in local i */
        nparams++;
    }
    w_fp = nparams;
    w_saved = nparams + 1;
    w_scr = nparams + 2;
    w_nlocal = nparams + 18;    /* fp, saved, 8 scratch pairs */
    w_sdepth = 0;
    int ret_i32 = f->sym->type.kind != TY_VOID;
    /* prologue: claim frame, link display */
    bput(&wcode, W_GGET); buleb(&wcode, 0);
    wlset(w_fp);
    bput(&wcode, W_GGET); buleb(&wcode, 0);
    wconst(w_frame_size);
    bput(&wcode, W_ADD);
    bput(&wcode, W_GSET); buleb(&wcode, 0);
    wconst(w_cur_depth * 4);
    wload();
    wlset(w_saved);
    wconst(w_cur_depth * 4);
    wlget(w_fp);
    wstore();
    /* land captured params in the frame */
    int pi = 0;
    for (Node *p = f->a; p; p = p->next, pi++) {
        if (p->sym->captured) {
            waddr(p->sym);
            wlget(pi);
            wstore();
        }
    }
    wgen_stmt(f->b, ret_i32);
    wgen_epilogue();
    if (ret_i32) wconst(0);
    bput(&wcode, W_END);
    /* locals decl: one group of i32 covering everything past the params */
    if (w_nlocal > nparams) {
        buleb(outbuf, 1);
        buleb(outbuf, w_nlocal - nparams);
        bput(outbuf, W_I32);
    } else {
        buleb(outbuf, 0);
    }
    bbytes(outbuf, wcode.p, wcode.n);
}

static void wsection(Buf *mod, int id, Buf *payload) {
    bput(mod, id);
    buleb(mod, payload->n);
    bbytes(mod, payload->p, payload->n);
}

static void gen_wasm_program(Node *prog) {
    nwfuncs = 0;
    wcollect(prog->a);
    /* type table: imports first, then one entry per user function */
    nwtypes = 0;
    int imp_type[W_NIMPORT];
    for (int i = 0; i < W_NIMPORT; i++)
        imp_type[i] = wtype_find(wimports[i].nparams, 0, NULL);
    int *func_type = xalloc((size_t)(nwfuncs ? nwfuncs : 1) * sizeof *func_type);
    for (int i = 0; i < nwfuncs; i++) {
        Node *f = wfuncs[i];
        int nparams = 0;
        for (Node *p = f->a; p; p = p->next) nparams++;
        func_type[i] = wtype_find(nparams, f->sym->type.kind != TY_VOID, NULL);
    }
    Buf mod = {0}, sec = {0};
    bbytes(&mod, "\0asm", 4);
    bput(&mod, 1); bput(&mod, 0); bput(&mod, 0); bput(&mod, 0);
    /* type */
    sec.n = 0;
    buleb(&sec, nwtypes);
    for (int t = 0; t < nwtypes; t++) {
        bput(&sec, 0x60);
        buleb(&sec, wtypes[t][0]);
        for (int k = 0; k < wtypes[t][0]; k++) bput(&sec, W_I32);
        buleb(&sec, wtypes[t][1]);
        if (wtypes[t][1]) bput(&sec, W_I32);
    }
    wsection(&mod, 1, &sec);
    /* import */
    sec.n = 0;
    buleb(&sec, W_NIMPORT);
    for (int i = 0; i < W_NIMPORT; i++) {
        bname(&sec, "iruka");
        bname(&sec, wimports[i].name);
        bput(&sec, 0x00);
        buleb(&sec, imp_type[i]);
    }
    wsection(&mod, 2, &sec);
    /* function */
    sec.n = 0;
    buleb(&sec, nwfuncs);
    for (int i = 0; i < nwfuncs; i++) buleb(&sec, func_type[i]);
    wsection(&mod, 3, &sec);
    /* memory: 16 pages */
    sec.n = 0;
    buleb(&sec, 1);
    bput(&sec, 0x00);
    buleb(&sec, 16);
    wsection(&mod, 5, &sec);
    /* global: $sp = 4096 */
    sec.n = 0;
    buleb(&sec, 1);
    bput(&sec, W_I32);
    bput(&sec, 0x01);
    bput(&sec, 0x41); bsleb(&sec, 4096);
    bput(&sec, W_END);
    wsection(&mod, 6, &sec);
    /* export: main + memory */
    sec.n = 0;
    buleb(&sec, 2);
    int main_idx = -1;
    for (int i = 0; i < nwfuncs; i++)
        if (!strcmp(wfuncs[i]->sval, "main")) main_idx = i;
    if (main_idx < 0) error(0, "no main function for wasm export");
    bname(&sec, "main");
    bput(&sec, 0x00);
    buleb(&sec, W_NIMPORT + main_idx);
    bname(&sec, "memory");
    bput(&sec, 0x02);
    buleb(&sec, 0);
    wsection(&mod, 7, &sec);
    /* code */
    sec.n = 0;
    buleb(&sec, nwfuncs);
    for (int i = 0; i < nwfuncs; i++) {
        Buf body = {0};
        wgen_func_body(wfuncs[i], &body);
        buleb(&sec, body.n);
        bbytes(&sec, body.p, body.n);
        free(body.p);
    }
    wsection(&mod, 10, &sec);
    /* data: string literals */
    if (wstrs) {
        int n = 0;
        for (WStr *s = wstrs; s; s = s->next) n++;
        sec.n = 0;
        buleb(&sec, n);
        for (WStr *s = wstrs; s; s = s->next) {
            bput(&sec, 0x00);
            bput(&sec, 0x41); bsleb(&sec, s->addr);
            bput(&sec, W_END);
            buleb(&sec, strlen(s->text) + 1);
            bbytes(&sec, s->text, strlen(s->text) + 1);
        }
        wsection(&mod, 11, &sec);
    }
    fwrite(mod.p, 1, mod.n, out);
    free(mod.p);
    free(sec.p);
}

static void dump_ast(Node *n, int depth) {
    static const char *names[] = {
        "function", "parameter", "block", "var", "assign", "if", "while",
        "return", "println", "integer", "boolean", "string", "name", "index",
        "call", "binary", "unary"
    };
    static const char *ops[] = {
        [T_AND]="and", [T_OR]="or", [T_NOT]="not", [T_PLUS]="+", [T_MINUS]="-",
        [T_STAR]="*", [T_SLASH]="/", [T_PERCENT]="%", [T_EQ]="==", [T_NE]="!=",
        [T_LT]="<", [T_GT]=">", [T_LE]="<=", [T_GE]=">=", [T_PRINT]="print"
    };
    for (; n; n = n->next) {
        fprintf(out, "%*s%s", depth * 2, "", names[n->kind]);
        if (n->sval) fprintf(out, " %s", n->sval);
        if (n->op) fprintf(out, " %s", ops[n->op]);
        if (n->kind == N_INTLIT || n->kind == N_BOOLLIT) fprintf(out, " %ld", n->ival);
        if (n->kind == N_VARDECL || n->kind == N_PARAM || n->kind == N_FUNC) {
            if (n->type.kind == TY_ARRAY) fprintf(out, " int[%d]", n->type.len);
            else fprintf(out, " %s", type_name(n->type));
        }
        fputc('\n', out);
        dump_ast(n->a, depth+1);
        dump_ast(n->b, depth+1);
        dump_ast(n->c, depth+1);
    }
}

int main(int argc, char **argv) {
    const char *input = NULL, *output = NULL;
    int dump = 0, wasm = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--dump-ast")) dump = 1;
        else if (!strcmp(argv[i], "-finstrument-print")) instrument_print = 1;
        else if (!strcmp(argv[i], "-fstatic-link-reg")) static_link_reg = 1;
        else if (!strcmp(argv[i], "--wasm")) wasm = 1;
        else if (!strcmp(argv[i], "-O0")) opt_level = 0;
        else if (!strcmp(argv[i], "-o") && i+1 < argc) output = argv[++i];
        else if (!input && argv[i][0] != '-') input = argv[i];
        else goto usage;
    }
    if (!input || (instrument_print && (dump || wasm)) ||
        (static_link_reg && wasm)) goto usage;
    FILE *in = fopen(input, "rb");
    if (!in) { perror(input); return 1; }
    if (fseek(in, 0, SEEK_END)) { perror(input); return 1; }
    long len = ftell(in);
    if (len < 0 || fseek(in, 0, SEEK_SET)) { perror(input); return 1; }
    char *buf = xalloc((size_t)len + 1);
    if (fread(buf, 1, len, in) != (size_t)len) { perror(input); return 1; }
    fclose(in);
    src = buf;
    next_token();
    Node *prog = parse_program();
    sema_program(prog);
    out = output ? fopen(output, "w") : stdout;
    if (!out) { perror(output); return 1; }
    if (dump) dump_ast(prog, 0);
    else if (wasm) {
        if (opt_level >= 3) fold_constants(prog);
        if (opt_level >= 5) dse_program(prog);
        gen_wasm_program(prog);
    } else {
        if (opt_level >= 3) fold_constants(prog);
        if (opt_level >= 5) dse_program(prog);
        if (opt_level >= 6) {
            gen_ir_program(prog);
        } else {
            gen_program(prog);
        }
        if (instrument_print) {
            emit("\t.section __DATA,__mod_init_func,mod_init_funcs");
            emit("\t.p2align 3");
            emit("\t.quad _iruka_profile_start");
        }
        flush_pending();
    }
    if (ferror(out) || fclose(out)) { perror("irukac output"); return 1; }
    return 0;
usage:
    fprintf(stderr, "usage: irukac [--dump-ast] [--wasm] [-finstrument-print] [-fstatic-link-reg] [-O0] [-o path] source.iruka\n");
    return 1;
}
