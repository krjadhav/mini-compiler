/* wendc - compiler for the Wend toy language, targeting AArch64 macOS.
 *
 * Pipeline: lex -> parse (recursive descent) -> sema (scopes, types,
 * overload mangling, frame offsets) -> codegen (AArch64 asm to stdout).
 *
 * Build: cc -Wall -Wextra -std=c11 -O2 wendc.c -o wendc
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
        if (!base) { fprintf(stderr, "wendc: out of memory\n"); exit(1); }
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
    fprintf(stderr, "wendc: line %d: ", line);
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

/* look up a variable (innermost scope wins) */
static Symbol *lookup_var(const char *name) {
    for (Scope *sc = cur_scope; sc; sc = sc->parent)
        for (Symbol *s = sc->syms; s; s = s->next)
            if (!s->is_func && strcmp(s->name, name) == 0) return s;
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
static int opt_level = 5;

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
    emit("\tadrp x9, _wend_display@PAGE");
    emit("\tadd x9, x9, _wend_display@PAGEOFF");
}

/* x9 := address of the frame that owns symbol s */
static void gen_frame_base(Symbol *s) {
    if (s->depth == cur_depth) {
        emit("\tmov x9, x29");
    } else {
        gen_display_addr();
        emit("\tldr x9, [x9, #%d]", s->depth * 8);
    }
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
        emit("\tbl _%s", e->mangled);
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
            emit("\tbl _wend_print%s_str", s->op ? "" : "ln");
        } else {
            gen_expr(s->a);
            emit("\tbl _wend_print%s_%s", s->op ? "" : "ln", type_name(s->a->type));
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
    gen_display_addr();
    emit("\tldr x11, [x9, #%d]", cur_depth * 8);
    emit("\tstr x11, [x29, #-8]");
    emit("\tstr x29, [x9, #%d]", cur_depth * 8);
    int i = 0;
    for (Node *p = f->a; p; p = p->next)
        emit("\tstr w%d, [x29, #%d]", i++, p->sym->offset);
    gen_stmt(f->b, ret);
    emit("\tmov w0, #0");
    emit("%s:", ret);
    gen_display_addr();
    emit("\tldr x11, [x29, #-8]");
    emit("\tstr x11, [x9, #%d]", cur_depth * 8);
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
    emit("\t.zerofill __DATA,__bss,_wend_display,%d,3", MAX_DEPTH * 8);
}

static int literal(Node *n) {
    return n->kind == N_INTLIT || n->kind == N_BOOLLIT;
}

/* Evaluate using widened arithmetic, then truncate to a Wend word.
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
        if (!dse.set) { fprintf(stderr, "wendc: out of memory\n"); exit(1); }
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
    int dump = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--dump-ast")) dump = 1;
        else if (!strcmp(argv[i], "-O0")) opt_level = 0;
        else if (!strcmp(argv[i], "-o") && i+1 < argc) output = argv[++i];
        else if (!input && argv[i][0] != '-') input = argv[i];
        else goto usage;
    }
    if (!input) goto usage;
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
    else {
        if (opt_level >= 3) fold_constants(prog);
        if (opt_level >= 5) dse_program(prog);
        gen_program(prog);
        flush_pending();
    }
    if (ferror(out) || fclose(out)) { perror("wendc output"); return 1; }
    return 0;
usage:
    fprintf(stderr, "usage: wendc [--dump-ast] [-o path] source.wend\n");
    return 1;
}
