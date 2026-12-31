/* SPDX-License-Identifier: AGPL-3.0-only */
/* GCC, con -march=native en una CPU con FMA, funde a*b + c en una sola instrucción (-ffp-contract=fast es su valor por
 * omisión) y el resultado cambia en el último bit. En esta unidad eso mueve las coordenadas de los sombreados y, con
 * ellas, píxeles enteros en las funciones tipo 4 caóticas (un punto del borde de un conjunto escapa o no). Sin fundir,
 * x86-64 da los mismos bits que arm64, donde clang no funde nada aquí. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC optimize("fp-contract=off")
/* Con el signo de los ceros, que cambia el cuadrante de atan: con -ffast-math, GCC da por iguales cuentas que solo se distinguen
 * en él (x - -0 y x) y, sin SSE4.1, imita floor, ceil y trunc sin el de -0. */
#include "color/kripta_cmyk.h" /* antes: la misma cuenta que en los demás ficheros */
#pragma GCC optimize("signed-zeros")
#endif
#include "bp_internal.h"
#if defined(KRIPTA_P6)
/* Los sombreados de tipo 1 se reparten con bp_p_repartir (grupo persistente de hilos). */
#include "sistema/kripta_hilos_trozos.h"
#endif

#include <ctype.h>
#include <float.h>
#include <limits.h>
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#if defined(__x86_64__) && ((defined(__linux__) && !defined(__ANDROID__)) || defined(_WIN32)) /* AVX2, si la CPU lo tiene */
/* Memoria del código: se pide para escribir y luego se pasa a ejecutar, nunca las dos cosas a la vez. */
#ifdef _WIN32
static void *jit_mem_pedir(size_t n) { return VirtualAlloc(NULL, n, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE); }
static bool jit_mem_ejecutar(void *p, size_t n) { DWORD antes = 0; return VirtualProtect(p, n, PAGE_EXECUTE_READ, &antes) != 0; }
static void jit_mem_soltar(void *p, size_t n) { (void)n; VirtualFree(p, 0, MEM_RELEASE); }
#else
#include <sys/mman.h>
static void *jit_mem_pedir(size_t n) {
    void *p = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return p == MAP_FAILED ? NULL : p;
}
static bool jit_mem_ejecutar(void *p, size_t n) { return mprotect(p, n, PROT_READ | PROT_EXEC) == 0; }
#define jit_mem_soltar munmap
#endif
#define BP_PS_HAVE_JIT 1
#define BP_PS_JIT_CPU bp_x86_v3() /* el JIT de x86-64 escribe AVX2 */
#define BP_PS_HAVE_JIT_X64 1
#define BP_PS_HAVE_JIT_A64 0
#elif defined(__aarch64__) && (defined(__APPLE__) || defined(__linux__))
#include <sys/mman.h>
#ifdef __APPLE__
#include <libkern/OSCacheControl.h>
#endif
#define jit_mem_soltar munmap
#define BP_PS_HAVE_JIT 1
#define BP_PS_JIT_CPU 1
#define BP_PS_HAVE_JIT_X64 0
#define BP_PS_HAVE_JIT_A64 1
#else
#define BP_PS_HAVE_JIT 0
#define BP_PS_HAVE_JIT_X64 0
#define BP_PS_HAVE_JIT_A64 0
#endif

#if defined(__GNUC__) || defined(__clang__)
typedef double v4d __attribute__((vector_size(32)));
#pragma GCC diagnostic ignored "-Wpsabi" /* v4d por valor, solo entre funciones estáticas */
#endif

/* =========================================================================
 * Constants & Limits
 * ========================================================================= */

#define BP_PS_STACK_MAX    256
#define BP_PS_IR_REGS_MAX  512
#define BP_PS_SLOT_MAX     64
#define PS_LLAVES_MAX      64      /* niveles de llaves de las rutas que se llaman a sí mismas */
#define BP_PS_DEG_TO_RAD   (M_PI / 180.0)
#define BP_PS_RAD_TO_DEG   (180.0 / M_PI)

/* =========================================================================
 * Function Representation
 * ========================================================================= */

typedef enum bp_func_kind {
    BP_FUNC_IDENTITY = 0,
    BP_FUNC_TYPE0,
    BP_FUNC_TYPE2,
    BP_FUNC_TYPE3,
    BP_FUNC_TYPE4
} bp_func_kind;

/* Forward declaration for Type 4 bytecode */
typedef struct bp_ps_prog bp_ps_prog;

struct bp_ps_func {
    bp_func_kind kind;
    int usos;           /* cuántas funciones del tipo 3 la llevan, además de quien la leyó primero */
    int alto;           /* niveles de funciones del tipo 3 que tiene debajo */
    bool por_pixel;     /* bp_func_por_pixel */
    int n_in;
    int n_out;
    double *domain;     /* 2 * n_in */
    double *range;      /* 2 * n_out, or NULL if absent */
    union {
        struct {
            int *size;          /* n_in */
            size_t *stride;     /* n_in */
            int bits_per_sample;
            double *encode;     /* 2 * n_in */
            double *decode;     /* 2 * n_out */
            uint8_t *samples;
            size_t samples_len;
        } t0;
        struct {
            double *c0;         /* n_out */
            double *c1;         /* n_out */
            double exponent;
        } t2;
        struct {
            int k;
            bp_ps_func **funcs; /* k */
            double *bounds;     /* k - 1 */
            double *encode;     /* 2 * k */
        } t3;
        struct {
            bp_ps_prog *prog;
        } t4;
    } u;
};

/* Un número de la calculadora en int32 o int64. Convertir en C un double que no cabe es indefinido (x86 y ARM dan
 * valores distintos): se acota a los extremos y un NaN da 0, como en ARM. cvi no pasa por aquí: es trunc(). */
static inline int32_t ps_i32(double v) {
    /* sin saltos: los bucles de cuatro y ocho en ocho se vectorizan */
    v = v == v ? v : 0.0;
    v = v > -2147483648.0 ? v : -2147483648.0;
    v = v < 2147483647.0 ? v : 2147483647.0;
    return (int32_t)v;
}

static inline int64_t ps_i64(double v) {
    return v >= 9223372036854775808.0 ? INT64_MAX : v >= -9223372036854775808.0 ? (int64_t)v : v < 0.0 ? INT64_MIN : 0;
}

/* idiv y mod: 0 con divisor 0. El divisor -1 va aparte porque INT64_MIN / -1 se sale de int64_t y en x86 para el
 * proceso; da la vuelta, como en ARM. */
static inline double ps_idiv(double a, double b) {
    const int64_t ia = ps_i64(a), ib = ps_i64(b);
    if (ib == 0) return 0.0;
    return ib == -1 ? (double)(int64_t)(0 - (uint64_t)ia) : (double)(ia / ib);
}

static inline double ps_mod(double a, double b) {
    const int64_t ia = ps_i64(a), ib = ps_i64(b);
    return ib == 0 || ib == -1 ? 0.0 : (double)(ia % ib);
}

/* =========================================================================
 * Type 4 PostScript AST
 * ========================================================================= */

typedef enum ps_op_id {
    PS_OP_ABS = 0,
    PS_OP_ADD,
    PS_OP_ATAN,
    PS_OP_CEILING,
    PS_OP_COS,
    PS_OP_CVI,
    PS_OP_CVR,
    PS_OP_DIV,
    PS_OP_EXP,
    PS_OP_FLOOR,
    PS_OP_IDIV,
    PS_OP_LN,
    PS_OP_LOG,
    PS_OP_MOD,
    PS_OP_MUL,
    PS_OP_NEG,
    PS_OP_ROUND,
    PS_OP_SIN,
    PS_OP_SQRT,
    PS_OP_SUB,
    PS_OP_TRUNCATE,
    PS_OP_AND,
    PS_OP_BITSHIFT,
    PS_OP_EQ,
    PS_OP_GE,
    PS_OP_GT,
    PS_OP_LE,
    PS_OP_LT,
    PS_OP_NE,
    PS_OP_NOT,
    PS_OP_OR,
    PS_OP_XOR,
    PS_OP_IF,
    PS_OP_IFELSE,
    PS_OP_COPY,
    PS_OP_DUP,
    PS_OP_EXCH,
    PS_OP_INDEX,
    PS_OP_POP,
    PS_OP_ROLL
} ps_op_id;

typedef enum ps_ast_kind {
    PS_AST_NUM = 0,
    PS_AST_BOOL,
    PS_AST_OP,
    PS_AST_PROC
} ps_ast_kind;

/* 16 bytes: la longitud de un procedimiento va junto a kind y no en la unión, que así cabe en 8. Los programas
 * grandes tienen millones de nodos y cada página nueva de la arena cuesta un fallo de página. */
typedef struct ps_ast_node ps_ast_node;
struct ps_ast_node {
    ps_ast_kind kind;
    int len;                /* PS_AST_PROC: número de items */
    union {
        double num;
        int bval;
        ps_op_id op;
        ps_ast_node *items; /* PS_AST_PROC */
    } u;
};

typedef struct ps_ast_chunk {
    struct ps_ast_chunk *next;
    int used;
    int cap;
    ps_ast_node data[];
} ps_ast_chunk;

typedef struct ps_ast_arena {
    ps_ast_chunk *head;
} ps_ast_arena;

typedef struct ps_ast_scratch {
    ps_ast_node *items;
    int len;
    int cap;
} ps_ast_scratch;

static void ps_ast_arena_free(ps_ast_arena *a) {
    ps_ast_chunk *c = a->head;
    while (c) {
        ps_ast_chunk *next = c->next;
        free(c);
        c = next;
    }
    a->head = NULL;
}

static ps_ast_node *ps_ast_arena_alloc(ps_ast_arena *a, int count) {
    if (count <= 0) return NULL;
    ps_ast_chunk *c = a->head;
    if (!c || c->used + count > c->cap) {
        int cap = (count > 16384) ? count : 16384;
        ps_ast_chunk *nc = (ps_ast_chunk *)malloc(sizeof(ps_ast_chunk) + (size_t)cap * sizeof(ps_ast_node));
        if (!nc) return NULL;
        nc->next = c;
        nc->used = 0;
        nc->cap = cap;
        a->head = nc;
        c = nc;
    }
    ps_ast_node *p = &c->data[c->used];
    c->used += count;
    return p;
}

static inline bool ps_scr_push(ps_ast_scratch *s, ps_ast_node node) {
    if (s->len >= s->cap) {
        int ncap = s->cap ? s->cap * 2 : 1024;
        ps_ast_node *ni = (ps_ast_node *)realloc(s->items, (size_t)ncap * sizeof(ps_ast_node));
        if (!ni) return false;
        s->items = ni;
        s->cap = ncap;
    }
    s->items[s->len++] = node;
    return true;
}

/* Character classification table: 1 = ws, 2 = delim */
static const uint8_t ps_char_cls[256] = {
    [0]=1, ['\t']=1, ['\n']=1, ['\f']=1, ['\r']=1, [' ']=1,
    ['{']=2, ['}']=2, ['[']=2, [']']=2, ['(']=2, [')']=2,
    ['<']=2, ['>']=2, ['/']=2, ['%']=2
};

static inline bool ps_is_delim(uint8_t c) { return ps_char_cls[c] == 2; }

static inline bool ps_lookup_op(const char *tok, size_t len, ps_op_id *out_op, bool *out_is_bool, int *out_bval) {
    *out_is_bool = false;
    *out_bval = 0;
    switch (len) {
        case 2:
            switch (tok[0]) {
                case 'e': if (tok[1] == 'q') { *out_op = PS_OP_EQ; return true; } break;
                case 'g':
                    if (tok[1] == 'e') { *out_op = PS_OP_GE; return true; }
                    if (tok[1] == 't') { *out_op = PS_OP_GT; return true; }
                    break;
                case 'i': if (tok[1] == 'f') { *out_op = PS_OP_IF; return true; } break;
                case 'l':
                    if (tok[1] == 'e') { *out_op = PS_OP_LE; return true; }
                    if (tok[1] == 'n') { *out_op = PS_OP_LN; return true; }
                    if (tok[1] == 't') { *out_op = PS_OP_LT; return true; }
                    break;
                case 'n': if (tok[1] == 'e') { *out_op = PS_OP_NE; return true; } break;
                case 'o': if (tok[1] == 'r') { *out_op = PS_OP_OR; return true; } break;
            }
            return false;
        case 3:
            switch (tok[0]) {
                case 'a':
                    if (tok[1] == 'b' && tok[2] == 's') { *out_op = PS_OP_ABS; return true; }
                    if (tok[1] == 'd' && tok[2] == 'd') { *out_op = PS_OP_ADD; return true; }
                    if (tok[1] == 'n' && tok[2] == 'd') { *out_op = PS_OP_AND; return true; }
                    break;
                case 'c':
                    if (tok[1] == 'o' && tok[2] == 's') { *out_op = PS_OP_COS; return true; }
                    if (tok[1] == 'v' && tok[2] == 'i') { *out_op = PS_OP_CVI; return true; }
                    if (tok[1] == 'v' && tok[2] == 'r') { *out_op = PS_OP_CVR; return true; }
                    break;
                case 'd':
                    if (tok[1] == 'i' && tok[2] == 'v') { *out_op = PS_OP_DIV; return true; }
                    if (tok[1] == 'u' && tok[2] == 'p') { *out_op = PS_OP_DUP; return true; }
                    break;
                case 'e': if (tok[1] == 'x' && tok[2] == 'p') { *out_op = PS_OP_EXP; return true; } break;
                case 'l': if (tok[1] == 'o' && tok[2] == 'g') { *out_op = PS_OP_LOG; return true; } break;
                case 'm':
                    if (tok[1] == 'o' && tok[2] == 'd') { *out_op = PS_OP_MOD; return true; }
                    if (tok[1] == 'u' && tok[2] == 'l') { *out_op = PS_OP_MUL; return true; }
                    break;
                case 'n':
                    if (tok[1] == 'e' && tok[2] == 'g') { *out_op = PS_OP_NEG; return true; }
                    if (tok[1] == 'o' && tok[2] == 't') { *out_op = PS_OP_NOT; return true; }
                    break;
                case 'p': if (tok[1] == 'o' && tok[2] == 'p') { *out_op = PS_OP_POP; return true; } break;
                case 's':
                    if (tok[1] == 'i' && tok[2] == 'n') { *out_op = PS_OP_SIN; return true; }
                    if (tok[1] == 'u' && tok[2] == 'b') { *out_op = PS_OP_SUB; return true; }
                    break;
                case 'x': if (tok[1] == 'o' && tok[2] == 'r') { *out_op = PS_OP_XOR; return true; } break;
            }
            return false;
        case 4:
            if (memcmp(tok, "exch", 4) == 0) { *out_op = PS_OP_EXCH; return true; }
            if (memcmp(tok, "copy", 4) == 0) { *out_op = PS_OP_COPY; return true; }
            if (memcmp(tok, "roll", 4) == 0) { *out_op = PS_OP_ROLL; return true; }
            if (memcmp(tok, "atan", 4) == 0) { *out_op = PS_OP_ATAN; return true; }
            if (memcmp(tok, "idiv", 4) == 0) { *out_op = PS_OP_IDIV; return true; }
            if (memcmp(tok, "sqrt", 4) == 0) { *out_op = PS_OP_SQRT; return true; }
            if (memcmp(tok, "true", 4) == 0) { *out_is_bool = true; *out_bval = 1; return true; }
            return false;
        case 5:
            if (memcmp(tok, "index", 5) == 0) { *out_op = PS_OP_INDEX; return true; }
            if (memcmp(tok, "floor", 5) == 0) { *out_op = PS_OP_FLOOR; return true; }
            if (memcmp(tok, "round", 5) == 0) { *out_op = PS_OP_ROUND; return true; }
            if (memcmp(tok, "false", 5) == 0) { *out_is_bool = true; *out_bval = 0; return true; }
            return false;
        case 6:
            if (memcmp(tok, "ifelse", 6) == 0) { *out_op = PS_OP_IFELSE; return true; }
            return false;
        case 7:
            if (memcmp(tok, "ceiling", 7) == 0) { *out_op = PS_OP_CEILING; return true; }
            return false;
        case 8:
            if (memcmp(tok, "truncate", 8) == 0) { *out_op = PS_OP_TRUNCATE; return true; }
            if (memcmp(tok, "bitshift", 8) == 0) { *out_op = PS_OP_BITSHIFT; return true; }
            return false;
        default:
            return false;
    }
}

static bool ps_try_parse_number(const char *tok, size_t len, double *out) {
    if (len == 0 || len > 127) return false;
    uint8_t c0 = (uint8_t)tok[0];
    if (len == 1) {
        if (c0 >= '0' && c0 <= '9') { *out = (double)(c0 - '0'); return true; }
        return false;
    }
    if (len == 2) {
        uint8_t c1 = (uint8_t)tok[1];
        if (c0 >= '0' && c0 <= '9' && c1 >= '0' && c1 <= '9') {
            *out = (double)((c0 - '0') * 10 + (c1 - '0'));
            return true;
        }
        if (c0 == '-' && c1 >= '0' && c1 <= '9') {
            *out = -(double)(c1 - '0');
            return true;
        }
    }
    if (!((c0 >= '0' && c0 <= '9') || c0 == '-' || c0 == '+' || c0 == '.')) return false;

    /* Entero decimal de hasta 18 cifras con signo opcional: lo mismo que da bp_leer_numero con él
     * (entero exacto en uint64_t, a double y el signo), sin copiar el token ni recorrerlo tres veces. */
    size_t d0 = (c0 == '-' || c0 == '+') ? 1u : 0u;
    if (len > d0 && len - d0 <= 18) {
        uint64_t iv = 0;
        size_t k = d0;
        while (k < len && tok[k] >= '0' && tok[k] <= '9') iv = iv * 10u + (uint64_t)(tok[k++] - '0');
        if (k == len) {
            double v = (double)iv;
            *out = (c0 == '-') ? -v : v;
            return true;
        }
    }

    char buf[128];
    memcpy(buf, tok, len);
    buf[len] = '\0';

    /* Check radix integer base#digits only if '#' is present */
    bool has_hash = false;
    for (size_t k = 0; k < len; k++) {
        if (tok[k] == '#') { has_hash = true; break; }
    }
    if (has_hash) {
        const char *hash = (const char *)memchr(buf, '#', len);
        if (hash && hash > buf && hash[1] != '\0') {
            int base = 0;
            for (const char *p = buf; p < hash; p++) {
                if (*p < '0' || *p > '9') return false;
                base = base * 10 + (*p - '0');
                if (base > 36) return false;
            }
            if (base < 2) return false;
            uint64_t val = 0;
            for (const char *p = hash + 1; *p; p++) {
                int d = -1;
                if (*p >= '0' && *p <= '9') d = *p - '0';
                else if (*p >= 'a' && *p <= 'z') d = 10 + (*p - 'a');
                else if (*p >= 'A' && *p <= 'Z') d = 10 + (*p - 'A');
                if (d < 0 || d >= base) return false;
                val = val * (uint64_t)base + (uint64_t)d;
            }
            *out = (double)val;
            return true;
        }
        return false;
    }

    const char *p = buf;
    if (*p == '+' || *p == '-') p++;
    bool has_digit = false;
    while (*p >= '0' && *p <= '9') { has_digit = true; p++; }
    if (*p == '.') {
        p++;
        while (*p >= '0' && *p <= '9') { has_digit = true; p++; }
    }
    if (!has_digit) return false;
    if (*p == 'e' || *p == 'E') {
        p++;
        if (*p == '+' || *p == '-') p++;
        bool exp_digit = false;
        while (*p >= '0' && *p <= '9') { exp_digit = true; p++; }
        if (!exp_digit) return false;
    }
    if (*p != '\0') return false;

    return bp_leer_numero((const uint8_t *)buf, (const uint8_t *)buf + len, out, NULL) == (const uint8_t *)buf + len;
}

static inline void ps_skip_ws_comments(const uint8_t *src, size_t len, size_t *pos) {
    size_t p = *pos;
    while (p < len) {
        uint8_t c = src[p];
        if (ps_char_cls[c] == 1) {
            p++;
        } else if (c == '%') {
            p++;
            while (p < len && src[p] != '\n' && src[p] != '\r') p++;
        } else {
            break;
        }
    }
    *pos = p;
}

#ifdef KRIPTA_OF1_PS
/* OF1_PS (Kripta Studios, 2026-12-18). Memoria de procedimientos { ... } con el mismo texto: el análisis solo depende
 * de los bytes del procedimiento y de su profundidad, así que dos con los mismos bytes a la misma profundidad dan el
 * mismo AST y el mismo éxito. Si un tramo ya se analizó con éxito, se reutiliza su nodo (los items se comparten: nadie
 * escribe en el AST después de analizarlo). El fin del tramo se busca con las reglas del analizador: '{' y '}' son
 * delimitadores y solo los oculta un comentario '%' (hasta '\n' o '\r'). Solo para programas de al menos
 * OF1_PS_MIN_PROG bytes y tramos de al menos OF1_PS_MIN_TRAMO. */
#define OF1_PS_MIN_PROG 4096u
#define OF1_PS_MIN_TRAMO 32u
#define OF1_PS_HUECOS 1024u
typedef struct of1_ps_entrada {
    uint64_t h;
    const uint8_t *p;
    size_t n;
    int depth;
    ps_ast_node nodo;
} of1_ps_entrada;
static _Thread_local of1_ps_entrada *of1_ps_tabla;

/* p apunta justo después de '{'. Devuelve la posición tras el '}' que lo cierra, o 0. */
static size_t of1_ps_fin(const uint8_t *src, size_t len, size_t p) {
    int prof = 1;
    while (p < len) {
        uint8_t c = src[p++];
        if (c == '{') {
            prof++;
        } else if (c == '}') {
            if (--prof == 0) return p;
        } else if (c == '%') {
            while (p < len && src[p] != '\n' && src[p] != '\r') p++;
        }
    }
    return 0;
}

static uint64_t of1_ps_hash(const uint8_t *p, size_t n, int depth) {
    uint64_t h = 0x9e3779b97f4a7c15ULL ^ ((uint64_t)n * 0xbf58476d1ce4e5b9ULL) ^ (uint64_t)(uint32_t)depth;
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        uint64_t v;
        memcpy(&v, p + i, 8);
        h = (h ^ v) * 0x94d049bb133111ebULL;
        h ^= h >> 29;
    }
    uint64_t v = 0;
    memcpy(&v, p + i, n - i);
    h = (h ^ v) * 0x94d049bb133111ebULL;
    return h ^ (h >> 31);
}
#endif

#if defined(KRIPTA_Q1_PSMEM)
#include "funciones/kripta_ps_memoria_ast.inc"
#endif

/* Formas equivalentes de if/ifelse, al leer (las ven todas las rutas): «true {A} if» y «true {A} {B} ifelse» son
 * A; «false {A} if» no es nada; «false {A} {B} ifelse» es B; «{A} {} ifelse» es «{A} if»; «{} if» es «pop». Los
 * items de A o B se copian (no se escriben). El número de items no pasa del de símbolos del texto. */
static bool ps_peep_if(ps_ast_scratch *scr, int base) {
    ps_ast_node *t = scr->items + scr->len;
    int n = scr->len - base;
    if (n < 2 || t[-1].kind != PS_AST_OP || (t[-1].u.op != PS_OP_IF && t[-1].u.op != PS_OP_IFELSE)) return true;
    bool ie = (t[-1].u.op == PS_OP_IFELSE);
    int np = ie ? 2 : 1;
    if (n < np + 1 || t[-2].kind != PS_AST_PROC || (ie && t[-3].kind != PS_AST_PROC)) return true;
    if (n >= np + 2 && t[-np - 2].kind == PS_AST_BOOL) {
        const ps_ast_node *p = &t[-np - 1];
        bool vale = t[-np - 2].u.bval != 0;
        if (!vale) p = ie ? &t[-2] : NULL;
        scr->len -= np + 2;
        if (!p) return true;
        ps_ast_node q = *p;
        for (int i = 0; i < q.len; i++)
            if (!ps_scr_push(scr, q.u.items[i]) || !ps_peep_if(scr, base)) return false;
        return true;
    }
    if (ie && t[-2].len == 0) {
        scr->len--;
        t[-2] = (ps_ast_node){PS_AST_OP, 0, {.op = PS_OP_IF}};
        return ps_peep_if(scr, base);
    }
    if (!ie && t[-2].len == 0) {
        scr->len--;
        t[-2] = (ps_ast_node){PS_AST_OP, 0, {.op = PS_OP_POP}};
    }
    return true;
}

static bool ps_parse_proc(const uint8_t *src, size_t len, size_t *pos, ps_ast_node *out_proc,
                          ps_ast_arena *arena, ps_ast_scratch *scr, int depth) {
    if (depth > PS_LLAVES_MAX) return false;    /* lo hace ps_compila_hondo */
    memset(out_proc, 0, sizeof(*out_proc));
    out_proc->kind = PS_AST_PROC;
    int base = scr->len;

    while (*pos < len) {
        size_t pos_cur = *pos;
        if (pos_cur < len && src[pos_cur] == ' ') {
            pos_cur++;
            while (pos_cur < len && src[pos_cur] == ' ') pos_cur++;
            *pos = pos_cur;
        }
        if (pos_cur >= len || ps_char_cls[src[pos_cur]] == 1 || src[pos_cur] == '%') {
            ps_skip_ws_comments(src, len, pos);
        }
        if (*pos >= len) {
            scr->len = base;
            return false;
        }
        uint8_t c = src[*pos];
        if (c == '}') {
            (*pos)++;
#ifdef KRIPTA_Q1_PSMEM
            /* Q1_PSMEM: el trozo de scr pasa a la arena como nodos del raíz (kripta_ps_memoria_ast.inc). */
            if (depth == 0 && base == 0 && q1_psm_entregar(out_proc, arena, scr)) return true;
#endif
            int count = scr->len - base;
            if (count > 0) {
                ps_ast_node *items = ps_ast_arena_alloc(arena, count);
                if (!items) { scr->len = base; return false; }
                memcpy(items, scr->items + base, (size_t)count * sizeof(ps_ast_node));
                out_proc->u.items = items;
                out_proc->len = count;
            }
            scr->len = base;
            return true;
        }
        if (c == '{') {
            (*pos)++;
            ps_ast_node sub;
#ifdef KRIPTA_OF1_PS
            of1_ps_entrada *of1_e = NULL;
            uint64_t of1_h = 0;
            size_t of1_ini = *pos, of1_fin = 0;
            if (of1_ps_tabla) {
                of1_fin = of1_ps_fin(src, len, of1_ini);
                if (of1_fin != 0 && of1_fin - of1_ini >= OF1_PS_MIN_TRAMO) {
                    of1_h = of1_ps_hash(src + of1_ini, of1_fin - of1_ini, depth + 1);
                    of1_e = &of1_ps_tabla[of1_h & (OF1_PS_HUECOS - 1u)];
                    if (of1_e->p && of1_e->h == of1_h && of1_e->n == of1_fin - of1_ini &&
                        of1_e->depth == depth + 1 && memcmp(of1_e->p, src + of1_ini, of1_e->n) == 0) {
                        *pos = of1_fin;
                        if (!ps_scr_push(scr, of1_e->nodo)) {
                            scr->len = base;
                            return false;
                        }
                        continue;
                    }
                }
            }
#endif
            if (!ps_parse_proc(src, len, pos, &sub, arena, scr, depth + 1)) {
                scr->len = base;
                return false;
            }
#ifdef KRIPTA_OF1_PS
            if (of1_e && *pos == of1_fin) {
                of1_e->h = of1_h;
                of1_e->p = src + of1_ini;
                of1_e->n = of1_fin - of1_ini;
                of1_e->depth = depth + 1;
                of1_e->nodo = sub;
            }
#endif
            if (!ps_scr_push(scr, sub)) {
                scr->len = base;
                return false;
            }
            continue;
        }
        if (ps_is_delim(c)) {
            (*pos)++;
            continue;
        }
        size_t start = *pos;
        size_t p = start + 1;
        while (p < len && ps_char_cls[src[p]] == 0) p++;
        *pos = p;
        size_t tlen = p - start;
        const char *tok = (const char *)(src + start);

        ps_ast_node item;
        item.len = 0;
        double num = 0.0;
        ps_op_id op;
        bool is_bool = false;
        int bval = 0;
        if (tlen == 1 && c >= '0' && c <= '9') {
            item.kind = PS_AST_NUM;
            item.u.num = (double)(c - '0');
        } else if (((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.') &&
                   ps_try_parse_number(tok, tlen, &num)) {
            item.kind = PS_AST_NUM;
            item.u.num = num;
        } else if (ps_lookup_op(tok, tlen, &op, &is_bool, &bval)) {
            if (is_bool) {
                item.kind = PS_AST_BOOL;
                item.u.bval = bval;
            } else {
                item.kind = PS_AST_OP;
                item.u.op = op;
            }
        } else {
            scr->len = base;
            return false;
        }
        if (!ps_scr_push(scr, item) || !ps_peep_if(scr, base)) {
            scr->len = base;
            return false;
        }
    }

    scr->len = base;
    return false;
}

static bool ps_parse_program(const uint8_t *src, size_t len, ps_ast_node *root,
                             ps_ast_arena *arena, ps_ast_scratch *scr) {
    size_t pos = 0;
    ps_skip_ws_comments(src, len, &pos);
    if (pos >= len || src[pos] != '{') return false;
    pos++;
#ifdef KRIPTA_Q1_PSMEM
    /* Q1_PSMEM: scr es un trozo de la arena reservado de una vez. La llamada de dentro no vuelve a entrar (activo). */
    if (len >= Q1_PSM_MIN_PROG && len <= Q1_PSM_MAX_PROG && !q1_psm.activo && !scr->items && scr->cap == 0 &&
        scr->len == 0) {
        ps_ast_chunk *q1_c = (ps_ast_chunk *)malloc(sizeof(ps_ast_chunk) + (len + 2u) * sizeof(ps_ast_node));
        if (q1_c) {
            q1_c->next = NULL;
            q1_c->used = 0;
            q1_c->cap = (int)(len + 2u);
            q1_psm.activo = 1;
            q1_psm.trozo = q1_c;
            scr->items = q1_c->data;
            scr->cap = (int)(len + 2u);
            bool q1_ok = ps_parse_program(src, len, root, arena, scr);
            if (q1_psm.trozo) {   /* no se entregó (fallo): scr vacía y fuera el trozo */
                scr->items = NULL;
                scr->len = 0;
                scr->cap = 0;
                free(q1_psm.trozo);
            }
            q1_psm.activo = 0;
            q1_psm.trozo = NULL;
            return q1_ok;
        }
    }
#endif
#ifdef KRIPTA_OF1_PS
    if (len >= OF1_PS_MIN_PROG && !of1_ps_tabla) {
        of1_ps_tabla = (of1_ps_entrada *)calloc(OF1_PS_HUECOS, sizeof(of1_ps_entrada));
        bool of1_ok = ps_parse_proc(src, len, &pos, root, arena, scr, 0);
        free(of1_ps_tabla);
        of1_ps_tabla = NULL;
        return of1_ok;
    }
#endif
    return ps_parse_proc(src, len, &pos, root, arena, scr, 0);
}

/* =========================================================================
 * Canonical Symbolic Expression DAG (Hash-Consed)
 * ========================================================================= */

/* Las unarias usan a; de DAG_ADD a DAG_SELECT, a y b (y DAG_SELECT, también c). */
typedef enum dag_op {
    DAG_CONST = 0,
    DAG_SLOT,       /* a = slot index from entry top-of-stack (0 = top) */
    DAG_NEG,
    DAG_ABS,
    DAG_SQRT,
    DAG_SIN,
    DAG_COS,
    DAG_LN,
    DAG_LOG,
    DAG_FLOOR,
    DAG_CEIL,
    DAG_ROUND,
    DAG_TRUNC,
    DAG_CVI,
    DAG_LNOT,       /* is_bool = 1 */
    DAG_BNOT,
    DAG_ADD,        /* commutative */
    DAG_MUL,        /* commutative */
    DAG_DIV,
    DAG_IDIV,
    DAG_MOD,
    DAG_EXP,
    DAG_ATAN,
    DAG_EQ,         /* commutative, is_bool = 1 */
    DAG_LT,         /* is_bool = 1 */
    DAG_LE,         /* is_bool = 1 */
    DAG_LAND,       /* commutative, is_bool = 1 */
    DAG_LOR,        /* commutative, is_bool = 1 */
    DAG_LXOR,       /* commutative, is_bool = 1 */
    DAG_BAND,       /* commutative */
    DAG_BOR,        /* commutative */
    DAG_BXOR,       /* commutative */
    DAG_BITSHIFT,
    DAG_SELECT      /* c ? a : b */
} dag_op;

typedef struct dag_node {
    dag_op op;
    bool is_bool;
    uint16_t max_slot;
    double cval;
    int a;
    int b;
    int c;
    uint64_t hash;
    bool tiene_sel;     /* el nodo o alguno de sus operandos es DAG_SELECT */
} dag_node;

#define F1_GUARDAS_MAX 16   /* guardas por resumen estricto (F1) */
typedef struct sym_dag {
    dag_node *nodes;
    int len;
    int cap;
    int *ht;        /* Open-addressing hash table: stores node_idx + 1 (0 = empty) */
    int ht_cap;     /* Power of 2 */
    int slot_ids[16];
    /* Modo estricto de F1 */
    bool f1_strict;     /* resumen válido para un tramo (ver f1_strict_*) */
    bool f1_bad;        /* se pidió una operación no admitida en modo estricto */
    bool f1_guardas;    /* admite las reescrituras con guarda (ver f1_strict_*) */
    bool f1_sel;        /* admite DAG_SELECT (if/ifelse de un tramo, ver f1_resumen_tramo) */
    int f1_n_nan, f1_n_cero;
    int f1_nan[F1_GUARDAS_MAX];    /* operandos que no pueden ser NaN */
    int f1_cero[F1_GUARDAS_MAX];   /* nodos que pueden diferir en el signo de un cero */
    bool f1_cero_lleno;            /* faltó sitio en f1_cero: el resumen con guardas no vale */
} sym_dag;

static inline uint64_t hash_mix64(uint64_t x) {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}

static inline uint64_t dag_compute_hash(const dag_node *n) {
    uint64_t h = ((uint64_t)n->op * 0x9e3779b97f4a7c15ULL) ^ (uint64_t)n->is_bool;
    if (n->op == DAG_CONST) {
        uint64_t bits = 0;
        double v = (n->cval == 0.0) ? 0.0 : n->cval;
        memcpy(&bits, &v, 8);
        h ^= bits * 0xbf58476d1ce4e5b9ULL;
    } else {
        h ^= (uint64_t)(uint32_t)n->a * 0x517cc1b727220a95ULL;
        h ^= (uint64_t)(uint32_t)n->b * 0x2545F4914F6CDD1DULL;
        h ^= (uint64_t)(uint32_t)n->c * 0x94d049bb133111ebULL;
    }
    h ^= h >> 30;
    h *= 0xbf58476d1ce4e5b9ULL;
    return h ^ (h >> 31);
}

static void dag_init(sym_dag *d) {
    memset(d, 0, sizeof(*d));
    for (int i = 0; i < 16; i++) d->slot_ids[i] = -1;
}

static void dag_free(sym_dag *d) {
    free(d->nodes);
    free(d->ht);
    memset(d, 0, sizeof(*d));
}

static bool dag_rehash(sym_dag *d, int new_cap) {
    int *nht = (int *)calloc((size_t)new_cap, sizeof(int));
    if (!nht) return false;
    int mask = new_cap - 1;
    for (int i = 0; i < d->len; i++) {
        uint64_t h = d->nodes[i].hash;
        int idx = (int)(h & (uint64_t)mask);
        while (nht[idx] != 0) {
            idx = (idx + 1) & mask;
        }
        nht[idx] = i + 1;
    }
    free(d->ht);
    d->ht = nht;
    d->ht_cap = new_cap;
    return true;
}

static int dag_intern(sym_dag *d, dag_node n) {
    n.hash = dag_compute_hash(&n);

    if (d->ht_cap == 0) {
        if (!dag_rehash(d, 256)) return -1;
    } else if ((d->len + 1) * 2 >= d->ht_cap) {
        if (!dag_rehash(d, d->ht_cap * 2)) return -1;
    }

    int mask = d->ht_cap - 1;
    int idx = (int)(n.hash & (uint64_t)mask);
    while (d->ht[idx] != 0) {
        int id = d->ht[idx] - 1;
        const dag_node *e = &d->nodes[id];
        if (e->hash == n.hash && e->op == n.op && e->is_bool == n.is_bool) {
            if (n.op == DAG_CONST) {
                uint64_t b1 = 0, b2 = 0;
                memcpy(&b1, &e->cval, 8);
                memcpy(&b2, &n.cval, 8);
                if (b1 == b2) return id;
            } else if (e->a == n.a && e->b == n.b && e->c == n.c) {
                return id;
            }
        }
        idx = (idx + 1) & mask;
    }

    if (d->len >= d->cap) {
        int ncap = d->cap ? d->cap * 2 : 128;
        dag_node *nn = (dag_node *)realloc(d->nodes, (size_t)ncap * sizeof(dag_node));
        if (!nn) return -1;
        d->nodes = nn;
        d->cap = ncap;
    }
    if (n.op == DAG_CONST) {
        n.max_slot = 0;
    } else if (n.op == DAG_SLOT) {
        n.max_slot = (uint16_t)(n.a + 1);
    } else {
        uint16_t ms = (n.a >= 0) ? d->nodes[n.a].max_slot : 0;
        if (n.op >= DAG_ADD && n.op <= DAG_SELECT && n.b >= 0 && d->nodes[n.b].max_slot > ms) {
            ms = d->nodes[n.b].max_slot;
        }
        if (n.op == DAG_SELECT && n.c >= 0 && d->nodes[n.c].max_slot > ms) {
            ms = d->nodes[n.c].max_slot;
        }
        n.max_slot = ms;
        bool bin = n.op >= DAG_ADD;
        n.tiene_sel = n.op == DAG_SELECT || (n.a >= 0 && d->nodes[n.a].tiene_sel) ||
                      (bin && n.b >= 0 && d->nodes[n.b].tiene_sel) || (n.op == DAG_SELECT && n.c >= 0 && d->nodes[n.c].tiene_sel);
    }
    int id = d->len++;
    d->nodes[id] = n;
    d->ht[idx] = id + 1;
    return id;
}

static int dag_const(sym_dag *d, double v, bool is_bool) {
    dag_node n = {DAG_CONST, is_bool, 0, v, 0, 0, 0, 0, false};
    return dag_intern(d, n);
}

static inline int dag_slot(sym_dag *d, int slot) {
    if (slot >= 0 && slot < 16 && d->slot_ids[slot] >= 0) return d->slot_ids[slot];
    dag_node n = {DAG_SLOT, false, 0, 0.0, slot, 0, 0, 0, false};
    int id = dag_intern(d, n);
    if (id >= 0 && slot >= 0 && slot < 16) d->slot_ids[slot] = id;
    return id;
}

static double ps_round_val(double x) {
    return floor(x + 0.5);
}

/* a/d, y +0 si d es ±0 (como los JIT). En esa rama no vale 0.0: con -ffast-math (ceros sin signo) el compilador
 * puede poner el divisor en su lugar, -0 si d lo es, y lo hace o no según cada copia. fabs(d) es siempre +0. */
static inline double ps_div(double a, double d) { return (d != 0.0) ? a / d : fabs(d); }

static double ps_atan_deg(double num, double den) {
    double deg = atan2(num, den) * BP_PS_RAD_TO_DEG;
    if (deg < 0.0) deg += 360.0;
    if (deg >= 360.0) deg -= 360.0;
    return deg;
}

static double ps_bitshift_val(double a, double b) {
    uint32_t ua = (uint32_t)ps_i32(a);
    int sh = ps_i32(b);
    uint32_t res = 0;
    if (sh >= 0) {
        if (sh < 32) res = ua << sh;
    } else {
        if (sh > -32) res = ua >> -sh;
    }
    return (double)(int32_t)res;
}

static int dag_make_unary(sym_dag *d, dag_op op, int a);
static int dag_make_binary(sym_dag *d, dag_op op, int a, int b);

static bool dag_cero_neg(double v) {
    uint64_t u;
    memcpy(&u, &v, 8);
    return u == 0x8000000000000000ull;
}

#if defined(KRIPTA_F1)
/* F1: constructores del DAG en modo estricto. Dos bloques con el mismo resumen estricto
 * dan los mismos bits que el intérprete para cualquier entrada: solo se pliegan constantes (con
 * las mismas funciones), se ordenan los operandos de + y * (conmutativas en IEEE-754) y se usan
 * reescrituras exactas que crean un nodo aritmético (bandera de booleano 0, como el intérprete):
 * a+a -> 2*a, x*-1 -> -x, (-x)*(-y) -> x*y, (-x)*c -> x*(-c), -(c*x) -> (-c)*x, x/-1 -> -x,
 * x/2^k -> x*2^-k; las comparaciones van a a<b y a<=b (a>b es b<a y a>=b es b<=a, también con
 * NaN) y not(not(c)) es c. Identidades que devuelven un operando, solo si no es booleano (el resultado
 * del intérprete lleva bandera 0): x*1, 1*x, x/1, x+(-0) (y x-0, que es x+(-0)) y --x, que son x en todos
 * sus bits (también -0, Inf y NaN). abs no ve el signo de su operando: |-x|, |-c*x| y ||x|| son |x|, |c*x| y |x|, y
 * |-(p + q)| es |p + q|, así que de |a - b| y |b - a| queda siempre la misma (f1_abs_de). Con booleanos constantes:
 * c xor true -> not c, c xor false, c and true y
 * c or false -> c, c and false -> false, c or true -> true. Nada que no valga con -0, Inf o NaN (x*0,
 * x+(-x), a==a) ni reasociaciones. Con f1_guardas, dos reescrituras más, exactas salvo en un caso que se apunta como
 * guarda y que el ejecutor comprueba en cada vuelta (si se da, rehace la vuelta con el intérprete):
 * not(a<b) -> b<=a y not(a<=b) -> b<a, salvo si a o b es NaN (f1_nan); y -(p + q) -> (-p) + (-q) si
 * alguno de los dos cambia de signo sin un nodo más, que difiere solo en el signo de un resultado cero (f1_cero;
 * ver f1_cero_visita); y x+0 -> x, que solo difiere si x es -0 (x se apunta en f1_cero; sin guarda, y también sin
 * f1_guardas, si x nunca es -0: f1_nunca_cero_neg).
 * Operaciones lógicas o de bits (salvo las de arriba), select (if anidados, salvo con f1_sel) y exp con
 * algún operando no constante marcan f1_bad: el bloque no entra en un tramo. */
static int f1_strict_intern(sym_dag *d, dag_op op, int a, int b, bool is_bool) {
    bool commutative = (op == DAG_ADD || op == DAG_MUL || op == DAG_EQ);
    if (commutative && a > b) {
        int t = a; a = b; b = t;
    }
    dag_node n = {op, is_bool, 0, 0.0, a, b, 0, 0, false};
    return dag_intern(d, n);
}

static int f1_strict_binary(sym_dag *d, dag_op op, int a, int b);
static int f1_strict_unary(sym_dag *d, dag_op op, int a);

/* El valor del nodo x nunca es -0: booleano, constante que no lo es, abs, x*x, o suma con un sumando que nunca lo
 * es (con redondeo al más cercano, a + b = -0 solo si a y b son -0). */
static bool f1_nunca_cero_neg(const sym_dag *d, int x, int prof) {
    const dag_node *n = &d->nodes[x];
    if (n->is_bool || n->op == DAG_ABS || (n->op == DAG_MUL && n->a == n->b)) return true;
    if (n->op == DAG_CONST) return !dag_cero_neg(n->cval);
    if (n->op != DAG_ADD || prof > 8) return false;
    return f1_nunca_cero_neg(d, n->a, prof + 1) || f1_nunca_cero_neg(d, n->b, prof + 1);
}

/* Guardas NaN de los dos operandos de una comparación (una constante no la necesita, salvo que sea
 * NaN: entonces no se reescribe). */
static bool f1_guarda_nan(sym_dag *d, int x, int y) {
    const dag_node *nx = &d->nodes[x], *ny = &d->nodes[y];
    if ((nx->op == DAG_CONST && isnan(nx->cval)) || (ny->op == DAG_CONST && isnan(ny->cval))) return false;
    if (d->f1_n_nan + 2 > F1_GUARDAS_MAX) return false;
    if (nx->op != DAG_CONST) d->f1_nan[d->f1_n_nan++] = x;
    if (ny->op != DAG_CONST) d->f1_nan[d->f1_n_nan++] = y;
    return true;
}

/* Cambiar de signo x no crea un nodo de más: x es -y, una constante o un producto por una constante. */
static bool f1_neg_libre(const sym_dag *d, int x) {
    const dag_node *n = &d->nodes[x];
    return n->op == DAG_NEG || n->op == DAG_CONST ||
           (n->op == DAG_MUL && (d->nodes[n->a].op == DAG_CONST || d->nodes[n->b].op == DAG_CONST));
}

/* x sin su signo, si se le puede quitar sin crear más nodos: el operando de un abs. */
static int f1_abs_de(sym_dag *d, int x) {
    const dag_node n = d->nodes[x];
    if ((n.op == DAG_NEG || n.op == DAG_ABS) && !d->nodes[n.a].is_bool) return f1_abs_de(d, n.a);
    if (n.op == DAG_MUL) {
        const dag_node na = d->nodes[n.a], nb = d->nodes[n.b];
        if (na.op == DAG_CONST && signbit(na.cval)) return dag_make_binary(d, DAG_MUL, dag_const(d, -na.cval, false), n.b);
        if (nb.op == DAG_CONST && signbit(nb.cval)) return dag_make_binary(d, DAG_MUL, n.a, dag_const(d, -nb.cval, false));
    }
    if (n.op != DAG_ADD) return x;
    const bool ma = d->nodes[n.a].op == DAG_NEG, mb = d->nodes[n.b].op == DAG_NEG;
    if (!ma && !mb) return x;
    if (ma != mb) {
        /* a - b: se deja como está si a es el nodo más antiguo y no cambia de signo gratis */
        const int suma = ma ? n.b : n.a, resta = d->nodes[ma ? n.a : n.b].a;
        if (suma < resta && !f1_neg_libre(d, suma)) return x;
    }
    return dag_make_binary(d, DAG_ADD, dag_make_unary(d, DAG_NEG, n.a), dag_make_unary(d, DAG_NEG, n.b));
}

static int f1_strict_unary(sym_dag *d, dag_op op, int a) {
    if (op == DAG_ABS) {
        a = f1_abs_de(d, a);
        if (a < 0) return -1;
    }
    const dag_node *na = &d->nodes[a];
    switch (op) {
        case DAG_NEG: case DAG_ABS: case DAG_SQRT: case DAG_SIN: case DAG_COS: case DAG_LN:
        case DAG_LOG: case DAG_FLOOR: case DAG_CEIL: case DAG_ROUND: case DAG_TRUNC: case DAG_CVI:
            break;
        case DAG_LNOT:
            if (na->is_bool) break;
            d->f1_bad = true;
            break;
        default:
            d->f1_bad = true;
            break;
    }
    if (na->op == DAG_CONST) {
        double v = na->cval;
        switch (op) {
            case DAG_NEG:   return dag_const(d, -v, false);
            case DAG_ABS:   return dag_const(d, fabs(v), false);
            case DAG_SQRT:  return dag_const(d, v >= 0.0 ? sqrt(v) : 0.0, false);
            case DAG_SIN:   return dag_const(d, sin(v * BP_PS_DEG_TO_RAD), false);
            case DAG_COS:   return dag_const(d, cos(v * BP_PS_DEG_TO_RAD), false);
            case DAG_LN:    return dag_const(d, v > 0.0 ? log(v) : 0.0, false);
            case DAG_LOG:   return dag_const(d, v > 0.0 ? log10(v) : 0.0, false);
            case DAG_FLOOR: return dag_const(d, floor(v), false);
            case DAG_CEIL:  return dag_const(d, ceil(v), false);
            case DAG_ROUND: return dag_const(d, ps_round_val(v), false);
            case DAG_TRUNC: return dag_const(d, trunc(v), false);
            case DAG_CVI:   return dag_const(d, trunc(v), false);
            case DAG_LNOT:  return dag_const(d, (v == 0.0) ? 1.0 : 0.0, true);
            default: break;
        }
    }
    if (op == DAG_NEG && na->op == DAG_NEG && !d->nodes[na->a].is_bool) return na->a;
    if (op == DAG_NEG && na->op == DAG_MUL) {
        if (d->nodes[na->a].op == DAG_CONST) {
            int x = na->b, k = dag_const(d, -d->nodes[na->a].cval, false);
            return dag_make_binary(d, DAG_MUL, k, x);
        }
        if (d->nodes[na->b].op == DAG_CONST) {
            int x = na->a, k = dag_const(d, -d->nodes[na->b].cval, false);
            return dag_make_binary(d, DAG_MUL, x, k);
        }
    }
    if (op == DAG_NEG && na->op == DAG_ADD && d->f1_guardas && d->f1_n_cero < F1_GUARDAS_MAX &&
        (f1_neg_libre(d, na->a) || f1_neg_libre(d, na->b))) {
        /* -(p + q) -> (-p) + (-q): así -(b - a) y a - b, o -(x + -c·y) y c·y - x, dan el mismo nodo */
        int p = na->a, q = na->b;
        int np = (d->nodes[p].op == DAG_NEG) ? d->nodes[p].a : dag_make_unary(d, DAG_NEG, p);
        int nq = (d->nodes[q].op == DAG_NEG) ? d->nodes[q].a : dag_make_unary(d, DAG_NEG, q);
        int r = dag_make_binary(d, DAG_ADD, np, nq);
        /* Esas llamadas también ponen guardas: si ya no cabe la de r, -(p + q) se queda como está. */
        if (r < 0 || d->f1_n_cero < F1_GUARDAS_MAX) {
            if (r >= 0) d->f1_cero[d->f1_n_cero++] = r;
            return r;
        }
    }
    if (op == DAG_LNOT) {
        /* not de un booleano: el valor 0/1 y la bandera 1 son los del intérprete */
        if (na->op == DAG_LNOT) return na->a;
        if ((na->op == DAG_LT || na->op == DAG_LE) && d->f1_guardas) {
            int x = na->a, y = na->b;
            dag_op nop = (na->op == DAG_LT) ? DAG_LE : DAG_LT;
            if (f1_guarda_nan(d, x, y)) return f1_strict_binary(d, nop, y, x);
        }
    }
    dag_node n = {op, op == DAG_LNOT, 0, 0.0, a, 0, 0, 0, false};
    return dag_intern(d, n);
}

static bool f1_cero_esta(const sym_dag *d, int x) {
    for (int k = 0; k < d->f1_n_cero; k++) if (d->f1_cero[k] == x) return true;
    return false;
}

/* r es lo que queda de op(a, b), b = -1 si solo hay a. Si a o b están en f1_cero y r ya no los usa (-(-x) -> x, -(k*x) -> (-k)*x,
 * -x * -y -> x*y), r también puede diferir en el signo de un cero: se apunta. */
static int f1_cero_hereda(sym_dag *d, int r, dag_op op, int a, int b) {
    if (r < 0 || d->f1_n_cero == 0 || (op != DAG_NEG && op != DAG_MUL)) return r;
    const dag_node *n = &d->nodes[r];
    const bool dentro = n->op != DAG_CONST && n->op != DAG_SLOT;
    const bool salta_a = f1_cero_esta(d, a) && r != a && !(dentro && (n->a == a || n->b == a));
    const bool salta_b = b >= 0 && f1_cero_esta(d, b) && r != b && !(dentro && (n->a == b || n->b == b));
    if ((!salta_a && !salta_b) || f1_cero_esta(d, r)) return r;
    if (d->f1_n_cero < F1_GUARDAS_MAX) d->f1_cero[d->f1_n_cero++] = r;
    else d->f1_cero_lleno = true;
    return r;
}

static int f1_strict_binary(sym_dag *d, dag_op op, int a, int b) {
    const dag_node *na = &d->nodes[a];
    const dag_node *nb = &d->nodes[b];
    switch (op) {
        case DAG_ADD: case DAG_MUL: case DAG_DIV: case DAG_IDIV: case DAG_MOD:
        case DAG_ATAN: case DAG_EQ: case DAG_LT: case DAG_LE:
            break;
        case DAG_LXOR: case DAG_LAND: case DAG_LOR: {
            /* operandos booleanos (sym_exec_items); con uno constante, el resultado es el otro, su not o una constante */
            int k = (na->op == DAG_CONST) ? a : (nb->op == DAG_CONST) ? b : -1;
            if (k < 0) {
                d->f1_bad = true;
                break;
            }
            int x = (k == a) ? b : a;
            if (d->nodes[x].op == DAG_CONST) {
                bool p = d->nodes[a].cval != 0.0, q = d->nodes[b].cval != 0.0;
                return dag_const(d, (op == DAG_LXOR ? p != q : op == DAG_LAND ? p && q : p || q) ? 1.0 : 0.0, true);
            }
            bool v = d->nodes[k].cval != 0.0;
            if (op == DAG_LXOR) return v ? f1_strict_unary(d, DAG_LNOT, x) : x;
            if (op == DAG_LAND) return v ? x : dag_const(d, 0.0, true);
            return v ? dag_const(d, 1.0, true) : x;
        }
        case DAG_EXP:
            /* solo se admite plegado entre constantes */
            if (na->op != DAG_CONST || nb->op != DAG_CONST) d->f1_bad = true;
            break;
        default:
            d->f1_bad = true;
            break;
    }
    if (na->op == DAG_CONST && nb->op == DAG_CONST) {
        double va = na->cval, vb = nb->cval;
        switch (op) {
            case DAG_ADD:  return dag_const(d, va + vb, false);
            case DAG_MUL:  return dag_const(d, va * vb, false);
            case DAG_DIV:  return dag_const(d, ps_div(va, vb), false);
            case DAG_IDIV: return dag_const(d, ps_idiv(va, vb), false);
            case DAG_MOD:  return dag_const(d, ps_mod(va, vb), false);
            case DAG_EXP:  return dag_const(d, pow(va, vb), false);
            case DAG_ATAN: return dag_const(d, ps_atan_deg(va, vb), false);
            case DAG_EQ:   return dag_const(d, va == vb ? 1.0 : 0.0, true);
            case DAG_LT:   return dag_const(d, va < vb ? 1.0 : 0.0, true);
            case DAG_LE:   return dag_const(d, va <= vb ? 1.0 : 0.0, true);
            default: break;
        }
    }
    switch (op) {
        case DAG_ADD:
            if (a == b) return dag_make_binary(d, DAG_MUL, dag_const(d, 2.0, false), a);
            for (int s = 0; s < 2; s++) {
                const dag_node *k = s ? na : nb;
                int x = s ? b : a;
                if (k->op != DAG_CONST || k->cval != 0.0 || d->nodes[x].is_bool) continue;
                if (dag_cero_neg(k->cval) || f1_nunca_cero_neg(d, x, 0)) return x;
                if (d->f1_guardas && d->f1_n_cero < F1_GUARDAS_MAX) {
                    d->f1_cero[d->f1_n_cero++] = x;
                    return x;
                }
            }
            break;
        case DAG_MUL:
            if (na->op == DAG_CONST && na->cval == 1.0 && !nb->is_bool) return b;
            if (nb->op == DAG_CONST && nb->cval == 1.0 && !na->is_bool) return a;
            if (na->op == DAG_CONST && na->cval == -1.0) return dag_make_unary(d, DAG_NEG, b);
            if (nb->op == DAG_CONST && nb->cval == -1.0) return dag_make_unary(d, DAG_NEG, a);
            if (na->op == DAG_NEG && nb->op == DAG_NEG) return dag_make_binary(d, DAG_MUL, na->a, nb->a);
            if (na->op == DAG_NEG && nb->op == DAG_CONST) {
                int x = na->a, k = dag_const(d, -nb->cval, false);
                return dag_make_binary(d, DAG_MUL, x, k);
            }
            if (nb->op == DAG_NEG && na->op == DAG_CONST) {
                int x = nb->a, k = dag_const(d, -na->cval, false);
                return dag_make_binary(d, DAG_MUL, x, k);
            }
            break;
        case DAG_DIV:
            if (nb->op == DAG_CONST) {
                double c = nb->cval;
                if (c == 1.0 && !na->is_bool) return a;
                if (c == -1.0) return dag_make_unary(d, DAG_NEG, a);
                if (c == 2.0 || c == 4.0 || c == 8.0 || c == 16.0 || c == 0.5 || c == 0.25) {
                    return dag_make_binary(d, DAG_MUL, a, dag_const(d, 1.0 / c, false));
                }
            }
            break;
        case DAG_LT:
            if (a == b) return dag_const(d, 0.0, true);
            break;
        default:
            break;
    }
    return f1_strict_intern(d, op, a, b, op == DAG_EQ || op == DAG_LT || op == DAG_LE);
}
#endif

static int dag_make_unary(sym_dag *d, dag_op op, int a) {
    if (a < 0) return -1;
#if defined(KRIPTA_F1)
    if (d->f1_strict) return f1_cero_hereda(d, f1_strict_unary(d, op, a), op, a, -1);
#endif
    const dag_node *na = &d->nodes[a];
    if (na->op == DAG_CONST) {
        double v = na->cval;
        switch (op) {
            case DAG_NEG:   return dag_const(d, -v, false);
            case DAG_ABS:   return dag_const(d, fabs(v), false);
            case DAG_SQRT:  return dag_const(d, v >= 0.0 ? sqrt(v) : 0.0, false);
            case DAG_SIN:   return dag_const(d, sin(v * BP_PS_DEG_TO_RAD), false);
            case DAG_COS:   return dag_const(d, cos(v * BP_PS_DEG_TO_RAD), false);
            case DAG_LN:    return dag_const(d, v > 0.0 ? log(v) : 0.0, false);
            case DAG_LOG:   return dag_const(d, v > 0.0 ? log10(v) : 0.0, false);
            case DAG_FLOOR: return dag_const(d, floor(v), false);
            case DAG_CEIL:  return dag_const(d, ceil(v), false);
            case DAG_ROUND: return dag_const(d, ps_round_val(v), false);
            case DAG_TRUNC: return dag_const(d, trunc(v), false);
            case DAG_CVI:   return dag_const(d, trunc(v), false);
            case DAG_LNOT:  return dag_const(d, (v == 0.0) ? 1.0 : 0.0, true);
            case DAG_BNOT:  return dag_const(d, (double)(~ps_i32(v)), false);
            default: break;
        }
    }

    if (op == DAG_NEG) {
        if (na->op == DAG_NEG && !d->nodes[na->a].is_bool) return na->a;
        if (na->op == DAG_MUL && d->nodes[na->a].op == DAG_CONST) {
            int x = na->b, k = dag_const(d, -d->nodes[na->a].cval, false);
            return dag_make_binary(d, DAG_MUL, k, x);
        }
        if (na->op == DAG_MUL && d->nodes[na->b].op == DAG_CONST) {
            int x = na->a, k = dag_const(d, -d->nodes[na->b].cval, false);
            return dag_make_binary(d, DAG_MUL, x, k);
        }
    }
    if (op == DAG_LNOT) {
        if (na->op == DAG_LNOT) return na->a;
        /* De Morgan: not(or(not(X), not(Y))) -> and(X, Y) */
        if (na->op == DAG_LOR && d->nodes[na->a].op == DAG_LNOT && d->nodes[na->b].op == DAG_LNOT) {
            return dag_make_binary(d, DAG_LAND, d->nodes[na->a].a, d->nodes[na->b].a);
        }
        if (na->op == DAG_LAND && d->nodes[na->a].op == DAG_LNOT && d->nodes[na->b].op == DAG_LNOT) {
            return dag_make_binary(d, DAG_LOR, d->nodes[na->a].a, d->nodes[na->b].a);
        }
    }

    bool is_bool = (op == DAG_LNOT);
    dag_node n = {op, is_bool, 0, 0.0, a, 0, 0, 0, false};
    return dag_intern(d, n);
}

static int dag_make_binary(sym_dag *d, dag_op op, int a, int b) {
    if (a < 0 || b < 0) return -1;
#if defined(KRIPTA_F1)
    if (d->f1_strict) return f1_cero_hereda(d, f1_strict_binary(d, op, a, b), op, a, b);
#endif
    const dag_node *na = &d->nodes[a];
    const dag_node *nb = &d->nodes[b];

    if (na->op == DAG_CONST && nb->op == DAG_CONST) {
        double va = na->cval, vb = nb->cval;
        switch (op) {
            case DAG_ADD:      return dag_const(d, va + vb, false);
            case DAG_MUL:      return dag_const(d, va * vb, false);
            case DAG_DIV:      return dag_const(d, ps_div(va, vb), false);
            case DAG_IDIV:     return dag_const(d, ps_idiv(va, vb), false);
            case DAG_MOD:      return dag_const(d, ps_mod(va, vb), false);
            case DAG_EXP:      return dag_const(d, pow(va, vb), false);
            case DAG_ATAN:     return dag_const(d, ps_atan_deg(va, vb), false);
            case DAG_EQ:       return dag_const(d, va == vb ? 1.0 : 0.0, true);
            case DAG_LT:       return dag_const(d, va < vb ? 1.0 : 0.0, true);
            case DAG_LE:       return dag_const(d, va <= vb ? 1.0 : 0.0, true);
            case DAG_LAND:     return dag_const(d, (va != 0.0 && vb != 0.0) ? 1.0 : 0.0, true);
            case DAG_LOR:      return dag_const(d, (va != 0.0 || vb != 0.0) ? 1.0 : 0.0, true);
            case DAG_LXOR:     return dag_const(d, ((va != 0.0) != (vb != 0.0)) ? 1.0 : 0.0, true);
            case DAG_BAND:     return dag_const(d, (double)(ps_i32(va) & ps_i32(vb)), false);
            case DAG_BOR:      return dag_const(d, (double)(ps_i32(va) | ps_i32(vb)), false);
            case DAG_BXOR:     return dag_const(d, (double)(ps_i32(va) ^ ps_i32(vb)), false);
            case DAG_BITSHIFT: return dag_const(d, ps_bitshift_val(va, vb), false);
            default: break;
        }
    }

    /* Solo reescrituras exactas en IEEE-754 (también con -0, Inf y NaN) y con la bandera de booleano del
     * intérprete: los bloques repetidos tienen que dar los mismos bits que el código plano. */
    switch (op) {
        case DAG_ADD:
            if (na->op == DAG_CONST && dag_cero_neg(na->cval) && !nb->is_bool) return b;
            if (nb->op == DAG_CONST && dag_cero_neg(nb->cval) && !na->is_bool) return a;
            if (a == b) return dag_make_binary(d, DAG_MUL, dag_const(d, 2.0, false), a);
            break;
        case DAG_MUL:
            if (na->op == DAG_CONST && na->cval == 1.0 && !nb->is_bool) return b;
            if (nb->op == DAG_CONST && nb->cval == 1.0 && !na->is_bool) return a;
            if (na->op == DAG_CONST && na->cval == -1.0) return dag_make_unary(d, DAG_NEG, b);
            if (nb->op == DAG_CONST && nb->cval == -1.0) return dag_make_unary(d, DAG_NEG, a);
            if (na->op == DAG_NEG && nb->op == DAG_NEG) {
                return dag_make_binary(d, DAG_MUL, na->a, nb->a);
            }
            if (na->op == DAG_NEG && nb->op == DAG_CONST) {
                int x = na->a, k = dag_const(d, -nb->cval, false);
                return dag_make_binary(d, DAG_MUL, x, k);
            }
            if (nb->op == DAG_NEG && na->op == DAG_CONST) {
                int x = nb->a, k = dag_const(d, -na->cval, false);
                return dag_make_binary(d, DAG_MUL, x, k);
            }
            break;
        case DAG_DIV:
            if (nb->op == DAG_CONST) {
                double c = nb->cval;
                if (c == 1.0 && !na->is_bool) return a;
                if (c == -1.0) return dag_make_unary(d, DAG_NEG, a);
                if (c == 2.0 || c == 4.0 || c == 8.0 || c == 16.0 || c == 0.5 || c == 0.25) {
                    return dag_make_binary(d, DAG_MUL, a, dag_const(d, 1.0 / c, false));
                }
            }
            break;
        case DAG_LT:
            if (a == b) return dag_const(d, 0.0, true);
            break;
        case DAG_LAND:
            if (na->op == DAG_CONST) return (na->cval != 0.0) ? b : dag_const(d, 0.0, true);
            if (nb->op == DAG_CONST) return (nb->cval != 0.0) ? a : dag_const(d, 0.0, true);
            if (a == b) return a;
            if ((na->op == DAG_LNOT && na->a == b) || (nb->op == DAG_LNOT && nb->a == a)) {
                return dag_const(d, 0.0, true);
            }
            break;
        case DAG_LOR:
            if (na->op == DAG_CONST) return (na->cval != 0.0) ? dag_const(d, 1.0, true) : b;
            if (nb->op == DAG_CONST) return (nb->cval != 0.0) ? dag_const(d, 1.0, true) : a;
            if (a == b) return a;
            if ((na->op == DAG_LNOT && na->a == b) || (nb->op == DAG_LNOT && nb->a == a)) {
                return dag_const(d, 1.0, true);
            }
            break;
        case DAG_LXOR:
            if (na->op == DAG_CONST) return (na->cval != 0.0) ? dag_make_unary(d, DAG_LNOT, b) : b;
            if (nb->op == DAG_CONST) return (nb->cval != 0.0) ? dag_make_unary(d, DAG_LNOT, a) : a;
            if (a == b) return dag_const(d, 0.0, true);
            break;
        default:
            break;
    }

    bool commutative = (op == DAG_ADD || op == DAG_MUL || op == DAG_EQ ||
                        op == DAG_LAND || op == DAG_LOR || op == DAG_LXOR ||
                        op == DAG_BAND || op == DAG_BOR || op == DAG_BXOR);
    if (commutative && a > b) {
        int tmp = a; a = b; b = tmp;
    }

    bool is_bool = (op == DAG_EQ || op == DAG_LT || op == DAG_LE || op == DAG_LAND || op == DAG_LOR || op == DAG_LXOR);
    dag_node n = {op, is_bool, 0, 0.0, a, b, 0, 0, false};
    return dag_intern(d, n);
}

static int dag_make_select(sym_dag *d, int cond, int tval, int fval) {
    if (cond < 0 || tval < 0 || fval < 0) return -1;
    if (d->nodes[cond].op == DAG_CONST) {
        return (d->nodes[cond].cval != 0.0) ? tval : fval;
    }
    if (tval == fval) return tval;
#if defined(KRIPTA_F1)
    if (d->f1_strict && !d->f1_sel) d->f1_bad = true;
#endif
    if (d->nodes[cond].op == DAG_LNOT) {
        cond = d->nodes[cond].a;
        int tmp = tval; tval = fval; fval = tmp;
    }
    bool is_bool = d->nodes[tval].is_bool && d->nodes[fval].is_bool;
    dag_node n = {DAG_SELECT, is_bool, 0, 0.0, cond, tval, fval, 0, false};
    return dag_intern(d, n);
}

/* =========================================================================
 * Symbolic Stack Execution
 * ========================================================================= */

typedef struct sym_state {
    sym_dag *dag;
    int stk[BP_PS_STACK_MAX];
    int sp;
    int base_depth;     /* Number of initial S[0..base_depth-1] slots materialized */
} sym_state;

/* Todo lo que hay en stk[0..sp) es un nodo del DAG. Los constructores dan -1 si falta memoria, y eso no entra: la función que lo
 * encuentra devuelve false, el bloque se queda sin resumen y se compila en código plano, que calcula lo mismo. */

/* add huecos más por debajo de la pila. */
static bool sym_hondar(sym_state *st, int add) {
    if (st->sp + add > BP_PS_STACK_MAX) return false;
    memmove(st->stk + add, st->stk, (size_t)st->sp * sizeof(int));
    for (int i = 0; i < add; i++) {
        if ((st->stk[i] = dag_slot(st->dag, st->base_depth + add - 1 - i)) < 0) return false;
    }
    st->base_depth += add;
    st->sp += add;
    return true;
}

static bool sym_init(sym_state *st, sym_dag *dag, int initial_depth) {
    st->dag = dag;
    st->base_depth = 0;
    st->sp = 0;
    return sym_hondar(st, initial_depth);
}

static bool sym_ensure(sym_state *st, int need_sp) {
    return need_sp <= st->sp || sym_hondar(st, need_sp - st->sp);
}

static bool sym_sync_base(sym_state *st, int target_base) {
    return target_base <= st->base_depth || sym_hondar(st, target_base - st->base_depth);
}

static bool sym_exec_items(sym_state *st, const ps_ast_node *items, int len, int depth) {
    if (depth > 32) return false;
    for (int i = 0; i < len; i++) {
        const ps_ast_node *it = &items[i];
        if (it->kind == PS_AST_NUM) {
            if (st->sp >= BP_PS_STACK_MAX) return false;
            if ((st->stk[st->sp] = dag_const(st->dag, it->u.num, false)) < 0) return false;
            st->sp++;
            continue;
        }
        if (it->kind == PS_AST_BOOL) {
            if (st->sp >= BP_PS_STACK_MAX) return false;
            if ((st->stk[st->sp] = dag_const(st->dag, it->u.bval ? 1.0 : 0.0, true)) < 0) return false;
            st->sp++;
            continue;
        }
        if (it->kind == PS_AST_PROC) {
            if (i + 1 < len && items[i + 1].kind == PS_AST_OP && items[i + 1].u.op == PS_OP_IF) {
                if (!sym_ensure(st, 1)) return false;
                int cond = st->stk[--st->sp];
                sym_state saved = *st;
                if (!sym_exec_items(st, it->u.items, it->len, depth + 1)) return false;
                if (st->base_depth > saved.base_depth) {
                    if (!sym_sync_base(&saved, st->base_depth)) return false;
                }
                if (st->sp != saved.sp) return false;
                for (int k = 0; k < st->sp; k++) {
                    st->stk[k] = dag_make_select(st->dag, cond, st->stk[k], saved.stk[k]);
                    if (st->stk[k] < 0) return false;
                }
                i++; /* consume IF */
                continue;
            }
            if (i + 2 < len && items[i + 1].kind == PS_AST_PROC &&
                items[i + 2].kind == PS_AST_OP && items[i + 2].u.op == PS_OP_IFELSE) {
                if (!sym_ensure(st, 1)) return false;
                int cond = st->stk[--st->sp];
                sym_state t_st = *st;
                sym_state f_st = *st;
                if (!sym_exec_items(&t_st, it->u.items, it->len, depth + 1)) return false;
                if (!sym_exec_items(&f_st, items[i + 1].u.items, items[i + 1].len, depth + 1)) return false;
                int max_base = (t_st.base_depth > f_st.base_depth) ? t_st.base_depth : f_st.base_depth;
                if (!sym_sync_base(&t_st, max_base)) return false;
                if (!sym_sync_base(&f_st, max_base)) return false;
                if (t_st.sp != f_st.sp) return false;
                st->base_depth = max_base;
                st->sp = t_st.sp;
                for (int k = 0; k < st->sp; k++) {
                    st->stk[k] = dag_make_select(st->dag, cond, t_st.stk[k], f_st.stk[k]);
                    if (st->stk[k] < 0) return false;
                }
                i += 2; /* consume false_proc and IFELSE */
                continue;
            }
            return false;
        }

        ps_op_id op = it->u.op;
        switch (op) {
            case PS_OP_POP:
                if (!sym_ensure(st, 1)) return false;
                st->sp--;
                break;
            case PS_OP_DUP:
                if (!sym_ensure(st, 1) || st->sp >= BP_PS_STACK_MAX) return false;
                st->stk[st->sp] = st->stk[st->sp - 1];
                st->sp++;
                break;
            case PS_OP_EXCH: {
                if (!sym_ensure(st, 2)) return false;
                int tmp = st->stk[st->sp - 1];
                st->stk[st->sp - 1] = st->stk[st->sp - 2];
                st->stk[st->sp - 2] = tmp;
                break;
            }
            case PS_OP_INDEX: {
                if (!sym_ensure(st, 1)) return false;
                int n_id = st->stk[--st->sp];
                if (st->dag->nodes[n_id].op != DAG_CONST) return false;
                int n = ps_i32(st->dag->nodes[n_id].cval);
                if (n < 0 || n >= BP_PS_STACK_MAX - 1) return false;
                if (!sym_ensure(st, n + 1) || st->sp >= BP_PS_STACK_MAX) return false;
                st->stk[st->sp] = st->stk[st->sp - 1 - n];
                st->sp++;
                break;
            }
            case PS_OP_COPY: {
                if (!sym_ensure(st, 1)) return false;
                int n_id = st->stk[--st->sp];
                if (st->dag->nodes[n_id].op != DAG_CONST) return false;
                int n = ps_i32(st->dag->nodes[n_id].cval);
                if (n < 0 || n > BP_PS_STACK_MAX / 2) return false;
                if (!sym_ensure(st, n) || st->sp + n > BP_PS_STACK_MAX) return false;
                for (int k = 0; k < n; k++) {
                    st->stk[st->sp + k] = st->stk[st->sp - n + k];
                }
                st->sp += n;
                break;
            }
            case PS_OP_ROLL: {
                if (!sym_ensure(st, 2)) return false;
                int j_id = st->stk[--st->sp];
                int n_id = st->stk[--st->sp];
                if (st->dag->nodes[n_id].op != DAG_CONST || st->dag->nodes[j_id].op != DAG_CONST) return false;
                int n = ps_i32(st->dag->nodes[n_id].cval);
                int j = ps_i32(st->dag->nodes[j_id].cval);
                if (n < 0 || n > BP_PS_STACK_MAX) return false;
                if (n <= 1) break;
                if (!sym_ensure(st, n)) return false;
                int k = ((j % n) + n) % n;
                if (k == 0) break;
                int tmp[BP_PS_STACK_MAX];
                int start = st->sp - n;
                for (int p = 0; p < n; p++) {
                    tmp[(p + k) % n] = st->stk[start + p];
                }
                memcpy(st->stk + start, tmp, (size_t)n * sizeof(int));
                break;
            }
            /* Unary */
            case PS_OP_ABS:
            case PS_OP_CEILING:
            case PS_OP_COS:
            case PS_OP_CVI:
            case PS_OP_CVR:
            case PS_OP_FLOOR:
            case PS_OP_LN:
            case PS_OP_LOG:
            case PS_OP_NEG:
            case PS_OP_ROUND:
            case PS_OP_SIN:
            case PS_OP_SQRT:
            case PS_OP_TRUNCATE:
            case PS_OP_NOT: {
                if (!sym_ensure(st, 1)) return false;
                int a = st->stk[--st->sp];
                int res = -1;
                if (op == PS_OP_CVR) {
                    res = a;
#if defined(KRIPTA_F1)
                    if (st->dag->f1_strict && (st->dag->nodes[a].op == DAG_SLOT || st->dag->nodes[a].is_bool)) {
                        st->dag->f1_bad = true;
                    }
#endif
                } else if (op == PS_OP_NOT) {
                    res = dag_make_unary(st->dag, st->dag->nodes[a].is_bool ? DAG_LNOT : DAG_BNOT, a);
                } else {
                    dag_op dop = DAG_ABS;
                    switch (op) {
                        case PS_OP_ABS:      dop = DAG_ABS; break;
                        case PS_OP_CEILING:  dop = DAG_CEIL; break;
                        case PS_OP_COS:      dop = DAG_COS; break;
                        case PS_OP_CVI:      dop = DAG_CVI; break;
                        case PS_OP_FLOOR:    dop = DAG_FLOOR; break;
                        case PS_OP_LN:       dop = DAG_LN; break;
                        case PS_OP_LOG:      dop = DAG_LOG; break;
                        case PS_OP_NEG:      dop = DAG_NEG; break;
                        case PS_OP_ROUND:    dop = DAG_ROUND; break;
                        case PS_OP_SIN:      dop = DAG_SIN; break;
                        case PS_OP_SQRT:     dop = DAG_SQRT; break;
                        case PS_OP_TRUNCATE: dop = DAG_TRUNC; break;
                        default: break;
                    }
                    res = dag_make_unary(st->dag, dop, a);
                }
                if (res < 0) return false;
                st->stk[st->sp++] = res;
                break;
            }
            /* Binary */
            case PS_OP_ADD:
            case PS_OP_SUB:
            case PS_OP_MUL:
            case PS_OP_DIV:
            case PS_OP_IDIV:
            case PS_OP_MOD:
            case PS_OP_EXP:
            case PS_OP_ATAN:
            case PS_OP_EQ:
            case PS_OP_NE:
            case PS_OP_LT:
            case PS_OP_LE:
            case PS_OP_GT:
            case PS_OP_GE:
            case PS_OP_AND:
            case PS_OP_OR:
            case PS_OP_XOR:
            case PS_OP_BITSHIFT: {
                if (!sym_ensure(st, 2)) return false;
                int b = st->stk[--st->sp];
                int a = st->stk[--st->sp];
                int res = -1;
                switch (op) {
                    case PS_OP_ADD:      res = dag_make_binary(st->dag, DAG_ADD, a, b); break;
                    case PS_OP_SUB:      res = dag_make_binary(st->dag, DAG_ADD, a, dag_make_unary(st->dag, DAG_NEG, b)); break;
                    case PS_OP_MUL:      res = dag_make_binary(st->dag, DAG_MUL, a, b); break;
                    case PS_OP_DIV:      res = dag_make_binary(st->dag, DAG_DIV, a, b); break;
                    case PS_OP_IDIV:     res = dag_make_binary(st->dag, DAG_IDIV, a, b); break;
                    case PS_OP_MOD:      res = dag_make_binary(st->dag, DAG_MOD, a, b); break;
                    case PS_OP_EXP:      res = dag_make_binary(st->dag, DAG_EXP, a, b); break;
                    case PS_OP_ATAN:     res = dag_make_binary(st->dag, DAG_ATAN, a, b); break;
                    case PS_OP_EQ:       res = dag_make_binary(st->dag, DAG_EQ, a, b); break;
                    case PS_OP_NE:       res = dag_make_unary(st->dag, DAG_LNOT, dag_make_binary(st->dag, DAG_EQ, a, b)); break;
                    case PS_OP_LT:       res = dag_make_binary(st->dag, DAG_LT, a, b); break;
                    case PS_OP_GT:       res = dag_make_binary(st->dag, DAG_LT, b, a); break;
                    /* a<=b tal cual (not(b<a) no es lo mismo con NaN) */
                    case PS_OP_LE:       res = dag_make_binary(st->dag, DAG_LE, a, b); break;
                    case PS_OP_GE:       res = dag_make_binary(st->dag, DAG_LE, b, a); break;
                    case PS_OP_BITSHIFT: res = dag_make_binary(st->dag, DAG_BITSHIFT, a, b); break;
                    case PS_OP_AND:
                        res = dag_make_binary(st->dag, (st->dag->nodes[a].is_bool && st->dag->nodes[b].is_bool) ? DAG_LAND : DAG_BAND, a, b);
                        break;
                    case PS_OP_OR:
                        res = dag_make_binary(st->dag, (st->dag->nodes[a].is_bool && st->dag->nodes[b].is_bool) ? DAG_LOR : DAG_BOR, a, b);
                        break;
                    case PS_OP_XOR:
                        res = dag_make_binary(st->dag, (st->dag->nodes[a].is_bool && st->dag->nodes[b].is_bool) ? DAG_LXOR : DAG_BXOR, a, b);
                        break;
                    default: break;
                }
                if (res < 0) return false;
                st->stk[st->sp++] = res;
                break;
            }
            default:
                return false;
        }
    }
    return true;
}

typedef struct if_summary {
    int cond_expr;
    int K;
    int out_exprs[BP_PS_SLOT_MAX];
    int max_slot_read;
    uint64_t fingerprint;
    /* Guardas del modo estricto (las pone F1; no cuentan para summaries_equal): nodos que no pueden ser
     * NaN y huecos de salida que no pueden ser cero (ver f1_strict_*). */
    int n_nan;
    int nan_nodes[F1_GUARDAS_MAX];
    uint64_t cero_slots;
} if_summary;

static bool try_summarize_if(sym_dag *dag,
                             const ps_ast_node *cond_items, int cond_len,
                             const ps_ast_node *body_items, int body_len,
                             if_summary *out) {
    if (cond_len <= 0) return false;
    sym_state cst;
    if (!sym_init(&cst, dag, 8) || !sym_exec_items(&cst, cond_items, cond_len, 0)) return false;
    if (cst.sp != cst.base_depth + 1) return false;
    /* Verify underlying stack slots are completely unchanged */
    for (int i = 0; i < cst.base_depth; i++) {
        int expected = dag_slot(dag, cst.base_depth - 1 - i);
        if (cst.stk[i] != expected) return false;
    }
    int cond_expr = cst.stk[cst.sp - 1];

    sym_state bst;
    if (!sym_init(&bst, dag, 8) || !sym_exec_items(&bst, body_items, body_len, 0)) return false;
    if (bst.sp != bst.base_depth) return false;

    /* Find minimal modified top-of-stack depth K */
    int K = 0;
    for (int j = 0; j < bst.base_depth; j++) {
        int expected = dag_slot(dag, j);
        if (expected < 0) return false;
        int actual = bst.stk[bst.sp - 1 - j];
        if (actual != expected) K = j + 1;
    }
    if (K > BP_PS_SLOT_MAX) return false;

    out->cond_expr = cond_expr;
    out->K = K;
    out->n_nan = 0;
    out->cero_slots = 0;
    for (int j = 0; j < K; j++) {
        out->out_exprs[j] = bst.stk[bst.sp - 1 - j];
    }

    int max_slot = K;
    if ((int)dag->nodes[cond_expr].max_slot > max_slot) max_slot = dag->nodes[cond_expr].max_slot;
    for (int j = 0; j < K; j++) {
        if ((int)dag->nodes[out->out_exprs[j]].max_slot > max_slot) {
            max_slot = dag->nodes[out->out_exprs[j]].max_slot;
        }
    }
    if (max_slot > BP_PS_SLOT_MAX) return false;
    out->max_slot_read = max_slot;

    uint64_t fp = hash_mix64((uint64_t)K * 0x9e3779b97f4a7c15ULL ^ (uint64_t)(uint32_t)cond_expr);
    for (int j = 0; j < K; j++) {
        fp = hash_mix64(fp ^ (uint64_t)(uint32_t)out->out_exprs[j]);
    }
    out->fingerprint = fp;
    return true;
}

static bool summaries_equal(const if_summary *a, const if_summary *b) {
    if (a->fingerprint != b->fingerprint || a->K != b->K || a->cond_expr != b->cond_expr) return false;
    for (int j = 0; j < a->K; j++) {
        if (a->out_exprs[j] != b->out_exprs[j]) return false;
    }
    return true;
}

/* =========================================================================
 * Bytecode + 3-Address Register-IR
 * ========================================================================= */

#if defined(KRIPTA_R2_BRENT)
/* R2_BRENT: x + n·d igual que n sumas «x += d» seguidas. Por producto si x y d son enteros y todo
 * cabe por debajo de 2^52 (entonces cada suma es exacta); si no, una a una (volatile: sin reasociar). */
static double r2_cnt_suma(double x, uint64_t n, double d) {
    if (n == 0) return x;
    const double lim = 4503599627370496.0;
    if (x == floor(x) && d == floor(d) && fabs(x) < lim && fabs(d) < lim && (double)n < lim &&
        (double)n * fabs(d) < lim - fabs(x))
        return x + (double)n * d;
    volatile double acc = x;
    for (uint64_t k = 0; k < n; k++) acc = acc + d;
    return acc;
}
#define R2_CNT(x, n, d) r2_cnt_suma((x), (uint64_t)(n), (d))
/* R2_BRENT: tras el salto, las vueltas de fase van desde la instrucción 0, con las de la condición: el cuerpo puede
 * leer temporales que calcula ella (subexpresiones comunes). La condición es cierta en todo el ciclo, así que no se
 * mira. */
#define R2_FASE0(ri) 0
#else
#define R2_CNT(x, n, d) ((x) + (double)(n) * (d))
#define R2_FASE0(ri) ((ri)->n_cond_insns)
#endif

typedef enum ir_op {
    IR_NEG = 0, IR_ABS, IR_SQRT, IR_SIN, IR_COS, IR_EXP, IR_LN, IR_LOG,
    IR_FLOOR, IR_CEIL, IR_ROUND, IR_TRUNC, IR_CVI,
    IR_ADD, IR_SUB, IR_MUL, IR_DIV, IR_IDIV, IR_MOD, IR_ATAN,
    IR_EQ, IR_LT, IR_LE, IR_LNOT, IR_LAND, IR_LOR, IR_LXOR,
    IR_BNOT, IR_BAND, IR_BOR, IR_BXOR, IR_BITSHIFT,
    IR_SELECT
} ir_op;

typedef struct ir_insn {
    ir_op op;
    uint16_t dst;
    uint16_t a;
    uint16_t b;
    uint16_t c;
} ir_insn;

#if defined(__GNUC__) || defined(__clang__)
#if BP_PS_HAVE_JIT_A64
typedef void (*bp_jit_repeat2_fn)(double (*reg2)[2], double (*out2)[2], const void *ri);
#else
typedef void (*bp_jit_repeat4_fn)(v4d *reg, v4d *out_slots, const void *ri);
#endif
#endif

typedef struct repeat_if_info {
    uint64_t repeat_count;
    int R;              /* Total entry stack slots read/written */
    int K;              /* Modified top-of-stack slots */
    int n_consts;
    double *consts;
    ir_insn *insns;
    int n_cond_insns;
    int n_insns;
    int cond_reg;
    int out_regs[BP_PS_SLOT_MAX];
    bool out_is_bool[BP_PS_SLOT_MAX];
    int n_cnt;
    int cnt_slots[BP_PS_SLOT_MAX];
    double cnt_deltas[BP_PS_SLOT_MAX];
    int n_nc;
    int nc_slots[BP_PS_SLOT_MAX];
    int total_regs;
    int fin;            /* pc tras el código plano de los mismos bloques, que va detrás de BC_REPEAT_IF */
#if defined(__GNUC__) || defined(__clang__)
#if BP_PS_HAVE_JIT_A64
    bp_jit_repeat2_fn jit_fn;
#else
    bp_jit_repeat4_fn jit_fn;
#endif
#endif
    void *jit_mem;
    size_t jit_size;
} repeat_if_info;

typedef enum bc_op {
    BC_PUSH_NUM = 0,
    BC_PUSH_BOOL,
    BC_OP,
    BC_JZ,
    BC_JMP,
    BC_REPEAT_IF
#if defined(KRIPTA_F1)
    , BC_REPEAT_SEQ   /* tramo F1: f1_eval_batch lo ejecuta por lotes; los demás intérpretes siguen por el código plano */
#endif
} bc_op;

typedef struct bc_insn {
    bc_op kind;
    union {
        double num;
        int bval;
        ps_op_id op;
        int target;
        int repeat_idx;
    } u;
} bc_insn;

struct bp_ps_prog {
    struct ps_recta *recta; /* kripta_ps_recta.inc; NULL, si no se puede */
    bc_insn *code;
    int code_len;
    int code_cap;
    repeat_if_info *repeats;
    int repeats_len;
    int repeats_cap;
#if defined(KRIPTA_F1)
    struct f1_seq *f1_seqs;
    int f1_n;
    int f1_cap;
    int f1_mode;        /* 1: compilado por f1_compile (tramos exactos) */
    bool f1_sin_plano;  /* los tramos no llevan detrás su código plano: solo vale para KP3_DIRECTO */
    uint8_t *f1_texto;  /* con f1_sin_plano: el texto, por si hay que compilarlo entero (suyo) */
    size_t f1_texto_n;
    int f1_bloques, f1_plano;   /* bloques if/ifelse de primer nivel y cuántos quedan fuera de los tramos */
    struct e1_prog *e1; /* E1: el mismo programa, por lotes y con enteros (NULL si no entra) */
#endif
};

#if defined(KRIPTA_F1)
static void f1_free_seqs(bp_ps_prog *p);
static void e1_free(struct e1_prog *e);
#endif
static void ps_prog_free(bp_ps_prog *p) {
    if (!p) return;
#if defined(KRIPTA_F1)
    f1_free_seqs(p);
    free(p->f1_texto);
    e1_free(p->e1);
#endif
    free(p->code);
    for (int i = 0; i < p->repeats_len; i++) {
        free(p->repeats[i].consts);
        free(p->repeats[i].insns);
#if BP_PS_HAVE_JIT
        if (p->repeats[i].jit_mem) jit_mem_soltar(p->repeats[i].jit_mem, p->repeats[i].jit_size);
#endif
    }
    free(p->repeats);
    free(p->recta);
    free(p);
}

/* Hueco para una instrucción más al final del código (crece por duplicación); NULL si no hay memoria. */
static bc_insn *bc_slot(bp_ps_prog *p) {
    if (p->code_len >= p->code_cap) {
        int ncap = p->code_cap ? p->code_cap * 2 : 64;
        bc_insn *nc = (bc_insn *)realloc(p->code, (size_t)ncap * sizeof(bc_insn));
        if (!nc) return NULL;
        p->code = nc;
        p->code_cap = ncap;
    }
    return &p->code[p->code_len++];
}

static bool bc_emit(bp_ps_prog *p, bc_insn insn) {
    bc_insn *d = bc_slot(p);
    if (!d) return false;
    *d = insn;
    return true;
}

/* Recursive DAG -> 3-address IR emitter with memoization */
typedef struct ir_builder {
    const sym_dag *dag;
    int *node_reg;      /* -1 if uncompiled */
    int R;
    double *consts;
    int n_consts;
    int consts_cap;
    ir_insn *insns;
    int n_insns;
    int insns_cap;
    int next_reg;
} ir_builder;

static int ir_add_const(ir_builder *b, double v) {
    for (int i = 0; i < b->n_consts; i++) {
        uint64_t b1 = 0, b2 = 0;
        memcpy(&b1, &b->consts[i], 8);
        memcpy(&b2, &v, 8);
        if (b1 == b2) return b->R + i;
    }
    if (b->n_consts >= b->consts_cap) {
        int ncap = b->consts_cap ? b->consts_cap * 2 : 16;
        double *nc = (double *)realloc(b->consts, (size_t)ncap * sizeof(double));
        if (!nc) return -1;
        b->consts = nc;
        b->consts_cap = ncap;
    }
    int idx = b->n_consts++;
    b->consts[idx] = v;
    return b->R + idx;
}

static bool ir_push_insn(ir_builder *b, ir_insn insn) {
    if (b->n_insns >= b->insns_cap) {
        int ncap = b->insns_cap ? b->insns_cap * 2 : 32;
        ir_insn *ni = (ir_insn *)realloc(b->insns, (size_t)ncap * sizeof(ir_insn));
        if (!ni) return false;
        b->insns = ni;
        b->insns_cap = ncap;
    }
    b->insns[b->n_insns++] = insn;
    return true;
}

/* Note: constant regs are allocated at R .. R + n_consts - 1, and temp regs start AFTER all constants!
 * To avoid shifting temp register indices when new constants are discovered, we first collect all
 * constants in a pre-pass, then set next_reg = R + n_consts! */
static bool ir_collect_consts(ir_builder *b, int node_id, uint8_t *vis) {
    if (node_id < 0 || vis[node_id]) return true;
    vis[node_id] = 1;
    const dag_node *n = &b->dag->nodes[node_id];
    if (n->op == DAG_CONST) {
        return ir_add_const(b, n->cval) >= 0;
    }
    if (n->op == DAG_SLOT) return true;
    if (!ir_collect_consts(b, n->a, vis)) return false;
    if (n->op >= DAG_ADD && n->op <= DAG_SELECT) {
        if (!ir_collect_consts(b, n->b, vis)) return false;
    }
    if (n->op == DAG_SELECT) {
        if (!ir_collect_consts(b, n->c, vis)) return false;
    }
    return true;
}

static int ir_emit_node(ir_builder *b, int node_id) {
    if (node_id < 0) return -1;
    if (b->node_reg[node_id] >= 0) return b->node_reg[node_id];

    const dag_node *n = &b->dag->nodes[node_id];
    if (n->op == DAG_CONST) {
        int r = ir_add_const(b, n->cval);
        b->node_reg[node_id] = r;
        return r;
    }
    if (n->op == DAG_SLOT) {
        b->node_reg[node_id] = n->a;
        return n->a;
    }

    /* a + (-z) y (-z) + a son a - z (la misma operación en IEEE). Sin FMA: mismos redondeos que el intérprete. */
    if (n->op == DAG_ADD) {
        const dag_node *na = &b->dag->nodes[n->a];
        const dag_node *nb = &b->dag->nodes[n->b];
        if (nb->op == DAG_NEG && b->node_reg[n->b] < 0) {
            int ra = ir_emit_node(b, n->a);
            int rz = ir_emit_node(b, nb->a);
            if (ra < 0 || rz < 0 || b->next_reg >= BP_PS_IR_REGS_MAX) return -1;
            int dst = b->next_reg++;
            if (!ir_push_insn(b, (ir_insn){IR_SUB, (uint16_t)dst, (uint16_t)ra, (uint16_t)rz, 0})) return -1;
            b->node_reg[node_id] = dst;
            return dst;
        }
        if (na->op == DAG_NEG && b->node_reg[n->a] < 0) {
            int rb = ir_emit_node(b, n->b);
            int rz = ir_emit_node(b, na->a);
            if (rb < 0 || rz < 0 || b->next_reg >= BP_PS_IR_REGS_MAX) return -1;
            int dst = b->next_reg++;
            if (!ir_push_insn(b, (ir_insn){IR_SUB, (uint16_t)dst, (uint16_t)rb, (uint16_t)rz, 0})) return -1;
            b->node_reg[node_id] = dst;
            return dst;
        }
    }

    int ra = ir_emit_node(b, n->a);
    if (ra < 0) return -1;
    int rb = 0, rc = 0;
    if (n->op >= DAG_ADD && n->op <= DAG_SELECT) {
        rb = ir_emit_node(b, n->b);
        if (rb < 0) return -1;
    }
    if (n->op == DAG_SELECT) {
        rc = ir_emit_node(b, n->c);
        if (rc < 0) return -1;
    }
    if (b->next_reg >= BP_PS_IR_REGS_MAX) return -1;

    ir_op iop = IR_ADD;
    switch (n->op) {
        case DAG_NEG:      iop = IR_NEG; break;
        case DAG_ABS:      iop = IR_ABS; break;
        case DAG_SQRT:     iop = IR_SQRT; break;
        case DAG_SIN:      iop = IR_SIN; break;
        case DAG_COS:      iop = IR_COS; break;
        case DAG_EXP:      iop = IR_EXP; break;
        case DAG_LN:       iop = IR_LN; break;
        case DAG_LOG:      iop = IR_LOG; break;
        case DAG_FLOOR:    iop = IR_FLOOR; break;
        case DAG_CEIL:     iop = IR_CEIL; break;
        case DAG_ROUND:    iop = IR_ROUND; break;
        case DAG_TRUNC:    iop = IR_TRUNC; break;
        case DAG_CVI:      iop = IR_CVI; break;
        case DAG_ADD:      iop = IR_ADD; break;
        case DAG_MUL:      iop = IR_MUL; break;
        case DAG_DIV:      iop = IR_DIV; break;
        case DAG_IDIV:     iop = IR_IDIV; break;
        case DAG_MOD:      iop = IR_MOD; break;
        case DAG_ATAN:     iop = IR_ATAN; break;
        case DAG_EQ:       iop = IR_EQ; break;
        case DAG_LT:       iop = IR_LT; break;
        case DAG_LE:       iop = IR_LE; break;
        case DAG_LNOT:     iop = IR_LNOT; break;
        case DAG_LAND:     iop = IR_LAND; break;
        case DAG_LOR:      iop = IR_LOR; break;
        case DAG_LXOR:     iop = IR_LXOR; break;
        case DAG_BNOT:     iop = IR_BNOT; break;
        case DAG_BAND:     iop = IR_BAND; break;
        case DAG_BOR:      iop = IR_BOR; break;
        case DAG_BXOR:     iop = IR_BXOR; break;
        case DAG_BITSHIFT: iop = IR_BITSHIFT; break;
        case DAG_SELECT:   iop = IR_SELECT; break;
        default: return -1;
    }

    int dst = b->next_reg++;
    if (!ir_push_insn(b, (ir_insn){iop, (uint16_t)dst, (uint16_t)ra, (uint16_t)rb, (uint16_t)rc})) return -1;
    b->node_reg[node_id] = dst;
    return dst;
}

static void mark_slots_used(const sym_dag *d, int node_id, int skip_slot, uint8_t *vis, bool *used) {
    if (node_id < 0 || vis[node_id]) return;
    vis[node_id] = 1;
    const dag_node *n = &d->nodes[node_id];
    if (n->op == DAG_CONST) return;
    if (n->op == DAG_SLOT) {
        if (n->a != skip_slot && n->a >= 0 && n->a < BP_PS_SLOT_MAX) {
            used[n->a] = true;
        }
        return;
    }
    mark_slots_used(d, n->a, skip_slot, vis, used);
    if (n->op >= DAG_ADD && n->op <= DAG_SELECT) {
        mark_slots_used(d, n->b, skip_slot, vis, used);
    }
    if (n->op == DAG_SELECT) {
        mark_slots_used(d, n->c, skip_slot, vis, used);
    }
}

#if BP_PS_HAVE_JIT_X64
static bool jit_compile_repeat4(repeat_if_info *ri);
#elif BP_PS_HAVE_JIT_A64
static bool jit_compile_repeat2_a64(repeat_if_info *ri);
#endif

static bool build_repeat_if_info(const sym_dag *dag, const if_summary *sum, uint64_t repeat_count, repeat_if_info *out) {
    memset(out, 0, sizeof(*out));
    out->repeat_count = repeat_count;
    out->R = sum->max_slot_read;
    out->K = sum->K;

    /* Analyze linear counters among 0..K-1 */
    bool used_other[BP_PS_SLOT_MAX] = {0};
    uint8_t *vis = (uint8_t *)calloc((size_t)dag->len + 1, 1);
    if (!vis) return false;
    mark_slots_used(dag, sum->cond_expr, -1, vis, used_other);
    for (int j = 0; j < sum->K; j++) {
        memset(vis, 0, (size_t)dag->len + 1);
        mark_slots_used(dag, sum->out_exprs[j], j, vis, used_other);
    }

    for (int j = 0; j < sum->K; j++) {
        out->out_is_bool[j] = dag->nodes[sum->out_exprs[j]].is_bool;
        bool is_counter = false;
        double delta = 0.0;
        if (!used_other[j]) {
            const dag_node *on = &dag->nodes[sum->out_exprs[j]];
            if (on->op == DAG_SLOT && on->a == j) {
                is_counter = true;
                delta = 0.0;
            } else if (on->op == DAG_ADD) {
                const dag_node *na = &dag->nodes[on->a];
                const dag_node *nb = &dag->nodes[on->b];
                if (na->op == DAG_SLOT && na->a == j && nb->op == DAG_CONST) {
                    is_counter = true;
                    delta = nb->cval;
                } else if (nb->op == DAG_SLOT && nb->a == j && na->op == DAG_CONST) {
                    is_counter = true;
                    delta = na->cval;
                }
            }
        }
        if (is_counter) {
            out->cnt_slots[out->n_cnt] = j;
            out->cnt_deltas[out->n_cnt] = delta;
            out->n_cnt++;
        } else {
            out->nc_slots[out->n_nc++] = j;
        }
    }

    ir_builder b;
    memset(&b, 0, sizeof(b));
    b.dag = dag;
    b.R = out->R;
    b.node_reg = (int *)malloc((size_t)dag->len * sizeof(int));
    if (!b.node_reg) {
        free(vis);
        return false;
    }
    for (int i = 0; i < dag->len; i++) b.node_reg[i] = -1;

    memset(vis, 0, (size_t)dag->len + 1);
    bool ok = ir_collect_consts(&b, sum->cond_expr, vis);
    for (int j = 0; ok && j < out->n_nc; j++) {
        ok = ir_collect_consts(&b, sum->out_exprs[out->nc_slots[j]], vis);
    }
    free(vis);
    if (!ok) {
        free(b.node_reg);
        free(b.consts);
        return false;
    }

    b.next_reg = b.R + b.n_consts;
    if (b.next_reg >= BP_PS_IR_REGS_MAX) {
        free(b.node_reg);
        free(b.consts);
        return false;
    }

    int cond_reg = ir_emit_node(&b, sum->cond_expr);
    if (cond_reg < 0) {
        free(b.node_reg);
        free(b.consts);
        free(b.insns);
        return false;
    }
    int n_cond_insns = b.n_insns;

    for (int j = 0; j < sum->K; j++) {
        /* Skip emitting IR for pure linear counter slots since they update via cnt_deltas */
        bool is_cnt = false;
        for (int c = 0; c < out->n_cnt; c++) {
            if (out->cnt_slots[c] == j) { is_cnt = true; break; }
        }
        if (is_cnt) {
            out->out_regs[j] = j;
            continue;
        }
        int r = ir_emit_node(&b, sum->out_exprs[j]);
        if (r < 0) {
            free(b.node_reg);
                free(b.consts);
            free(b.insns);
            return false;
        }
        out->out_regs[j] = r;
    }

    free(b.node_reg);
    out->consts = b.consts;
    out->n_consts = b.n_consts;
    out->insns = b.insns;
    out->n_cond_insns = n_cond_insns;
    out->n_insns = b.n_insns;
    out->cond_reg = cond_reg;
    out->total_regs = b.next_reg;
#if BP_PS_HAVE_JIT_X64
    if (bp_x86_v3()) {
        jit_compile_repeat4(out);
    }
#elif BP_PS_HAVE_JIT_A64
    jit_compile_repeat2_a64(out);
#endif
    return true;
}

/* =========================================================================
 * Compiler: AST -> Optimized Bytecode (with Canonical Loop Rolling)
 * ========================================================================= */

static bool compile_proc_items(bp_ps_prog *prog, const ps_ast_node *items, int len, int depth);

/* La instrucción se escribe en su hueco, no en la pila para copiarla: dos escrituras estrechas seguidas de una lectura
 * de 16 bytes no se reenvían dentro de la CPU y la lectura tendría que esperar. */
static bool emit_straight_item(bp_ps_prog *prog, const ps_ast_node *it) {
    if (it->kind == PS_AST_PROC) return false;
    bc_insn *bi = bc_slot(prog);
    if (!bi) return false;
    memset(bi, 0, sizeof(*bi));
    if (it->kind == PS_AST_NUM) {
        bi->kind = BC_PUSH_NUM;
        bi->u.num = it->u.num;
    } else if (it->kind == PS_AST_BOOL) {
        bi->kind = BC_PUSH_BOOL;
        bi->u.bval = it->u.bval;
    } else {
        bi->kind = BC_OP;
        bi->u.op = it->u.op;
    }
    return true;
}

static bool emit_single_if(bp_ps_prog *prog, const ps_ast_node *proc, int depth) {
    int jz_idx = prog->code_len;
    bc_insn jz = {BC_JZ, {.target = 0}};
    if (!bc_emit(prog, jz)) return false;
    if (!compile_proc_items(prog, proc->u.items, proc->len, depth + 1)) return false;
    prog->code[jz_idx].u.target = prog->code_len;
    return true;
}

static bool emit_ifelse(bp_ps_prog *prog, const ps_ast_node *tproc, const ps_ast_node *fproc, int depth) {
    int jz_idx = prog->code_len;
    bc_insn jz = {BC_JZ, {.target = 0}};
    if (!bc_emit(prog, jz)) return false;
    if (!compile_proc_items(prog, tproc->u.items, tproc->len, depth + 1)) return false;
    int jmp_idx = prog->code_len;
    bc_insn jmp = {BC_JMP, {.target = 0}};
    if (!bc_emit(prog, jmp)) return false;
    prog->code[jz_idx].u.target = prog->code_len;
    if (!compile_proc_items(prog, fproc->u.items, fproc->len, depth + 1)) return false;
    prog->code[jmp_idx].u.target = prog->code_len;
    return true;
}

/* «{} {cuerpo} ifelse» o «{cuerpo} {} ifelse» en items[i..i+2]: lo que reescribe normalize_proc_items. */
static bool is_empty_branch_ifelse(const ps_ast_node *src, int src_len, int i) {
    return i + 2 < src_len && src[i].kind == PS_AST_PROC && src[i + 1].kind == PS_AST_PROC &&
           src[i + 2].kind == PS_AST_OP && src[i + 2].u.op == PS_OP_IFELSE &&
           (src[i].len == 0 || src[i + 1].len == 0);
}

/* Aplana los ifelse con una rama vacía en una copia temporal de los items. Si no hay ninguno,
 * *out_items queda en NULL y se usan los de origen: la copia solo tocaría memoria nueva. */
static bool normalize_proc_items(const ps_ast_node *src, int src_len, ps_ast_node **out_items, int *out_len) {
    *out_items = NULL;
    *out_len = src_len;
    int first = 0;
    while (first < src_len && !is_empty_branch_ifelse(src, src_len, first)) first++;
    if (first >= src_len) return true;
    ps_ast_node *arr = (ps_ast_node *)malloc((size_t)(src_len * 2 + 1) * sizeof(ps_ast_node));
    if (!arr) return false;
    memcpy(arr, src, (size_t)first * sizeof(ps_ast_node));
    int len = first;
    for (int i = first; i < src_len; i++) {
        if (i + 2 < src_len &&
            src[i].kind == PS_AST_PROC &&
            src[i + 1].kind == PS_AST_PROC &&
            src[i + 2].kind == PS_AST_OP &&
            src[i + 2].u.op == PS_OP_IFELSE) {
            if (src[i].len == 0) {
                /* {} { body } ifelse -> not { body } if */
                arr[len++] = (ps_ast_node){PS_AST_OP, 0, {.op = PS_OP_NOT}};
                arr[len++] = src[i + 1];
                arr[len++] = (ps_ast_node){PS_AST_OP, 0, {.op = PS_OP_IF}};
                i += 2;
                continue;
            }
        }
        arr[len++] = src[i];
    }
    *out_items = arr;
    *out_len = len;
    return true;
}

static bool is_straight_line_item(const ps_ast_node *it) {
    return it->kind == PS_AST_NUM || it->kind == PS_AST_BOOL ||
           (it->kind == PS_AST_OP && it->u.op != PS_OP_IF && it->u.op != PS_OP_IFELSE);
}

/* Estimate net stack delta of a straight-line slice (returns false if dynamic copy/roll) */
static bool estimate_straight_delta(const ps_ast_node *items, int len, int *out_delta) {
    int sp = 0;
    for (int i = 0; i < len; i++) {
        const ps_ast_node *it = &items[i];
        if (it->kind == PS_AST_NUM || it->kind == PS_AST_BOOL) {
            sp++;
            continue;
        }
        if (it->kind != PS_AST_OP) return false;
        switch (it->u.op) {
            case PS_OP_POP:
                sp--;
                break;
            case PS_OP_DUP:
                sp++;
                break;
            case PS_OP_EXCH:
                break;
            case PS_OP_INDEX:
                /* Pops n, pushes item -> net 0 */
                break;
            case PS_OP_COPY:
                /* Con más de lo que cabe en la pila, copy no copia nada */
                if (i > 0 && items[i - 1].kind == PS_AST_NUM && fabs(items[i - 1].u.num) <= BP_PS_STACK_MAX) {
                    /* Previous push (+1) was n, COPY pops n (-1) and pushes n */
                    sp += (int)items[i - 1].u.num - 1;
                } else {
                    return false;
                }
                break;
            case PS_OP_ROLL:
                /* Pops n and j -> net -2 */
                sp -= 2;
                break;
            case PS_OP_ABS: case PS_OP_CEILING: case PS_OP_COS: case PS_OP_CVI:
            case PS_OP_CVR: case PS_OP_FLOOR: case PS_OP_LN: case PS_OP_LOG:
            case PS_OP_NEG: case PS_OP_ROUND: case PS_OP_SIN: case PS_OP_SQRT:
            case PS_OP_TRUNCATE: case PS_OP_NOT:
                break;
            default:
                sp--;
                break;
        }
    }
    *out_delta = sp;
    return true;
}

static uint64_t ast_slice_hash(const ps_ast_node *items, int len) {
    uint64_t h = (uint64_t)(uint32_t)len * 0x9e3779b97f4a7c15ULL;
    for (int i = 0; i < len; i++) {
        uint64_t v = (uint64_t)items[i].kind;
        if (items[i].kind == PS_AST_NUM) {
            uint64_t nb = 0;
            memcpy(&nb, &items[i].u.num, 8);
            v ^= nb * 0xbf58476d1ce4e5b9ULL;
        } else if (items[i].kind == PS_AST_BOOL) {
            v ^= (uint64_t)items[i].u.bval * 0x94d049bb133111ebULL;
        } else if (items[i].kind == PS_AST_OP) {
            v ^= (uint64_t)items[i].u.op * 0x517cc1b727220a95ULL;
        } else {
            v ^= ast_slice_hash(items[i].u.items, items[i].len);
        }
        h = (h ^ v) * 0x9e3779b97f4a7c15ULL;
        h ^= h >> 27;
    }
    return h;
}

static bool ast_slice_eq(const ps_ast_node *a, int alen, const ps_ast_node *b, int blen) {
    if (alen != blen) return false;
#ifdef KRIPTA_OF1_PS
    if (a == b) return true; /* items compartidos por OF1_PS */
#endif
    for (int i = 0; i < alen; i++) {
        if (a[i].kind != b[i].kind) return false;
        switch (a[i].kind) {
            case PS_AST_NUM: {
                uint64_t b1 = 0, b2 = 0;
                memcpy(&b1, &a[i].u.num, 8);
                memcpy(&b2, &b[i].u.num, 8);
                if (b1 != b2) return false;
                break;
            }
            case PS_AST_BOOL:
                if (a[i].u.bval != b[i].u.bval) return false;
                break;
            case PS_AST_OP:
                if (a[i].u.op != b[i].u.op) return false;
                break;
            case PS_AST_PROC:
                if (!ast_slice_eq(a[i].u.items, a[i].len,
                                  b[i].u.items, b[i].len)) return false;
                break;
        }
    }
    return true;
}

typedef struct if_match_memo {
    uint64_t hash;
    const ps_ast_node *cond_items;
    int cond_len;
    const ps_ast_node *body_items;
    int body_len;
} if_match_memo;

static bool compile_proc_items(bp_ps_prog *prog, const ps_ast_node *raw_items, int raw_len, int depth) {
    if (depth > PS_LLAVES_MAX) return false;
    ps_ast_node *norm = NULL;
    int len = 0;
    if (!normalize_proc_items(raw_items, raw_len, &norm, &len)) return false;
    const ps_ast_node *items = norm ? norm : raw_items;

    int cur = 0;
    while (cur < len) {
        /* Scan straight-line prefix until PROC or IF/IFELSE */
        int p0 = cur;
        while (p0 < len && is_straight_line_item(&items[p0])) p0++;

        if (p0 >= len) {
            for (int k = cur; k < len; k++) {
                if (!emit_straight_item(prog, &items[k])) { free(norm); return false; }
            }
            cur = len;
            break;
        }

        /* Check if p0 starts a { body } if */
        bool is_if0 = (p0 + 1 < len && items[p0].kind == PS_AST_PROC &&
                       items[p0 + 1].kind == PS_AST_OP && items[p0 + 1].u.op == PS_OP_IF);

        if (!is_if0) {
            /* Emit straight-line prefix, then handle ifelse or malformed proc */
            for (int k = cur; k < p0; k++) {
                if (!emit_straight_item(prog, &items[k])) { free(norm); return false; }
            }
            if (p0 + 2 < len && items[p0].kind == PS_AST_PROC &&
                items[p0 + 1].kind == PS_AST_PROC &&
                items[p0 + 2].kind == PS_AST_OP && items[p0 + 2].u.op == PS_OP_IFELSE) {
                if (!emit_ifelse(prog, &items[p0], &items[p0 + 1], depth)) { free(norm); return false; }
                cur = p0 + 3;
                continue;
            }
            free(norm);
            return false;
        }

        /* Look ahead for a second consecutive { body } if separated only by straight-line items */
        int p1 = p0 + 2;
        while (p1 < len && is_straight_line_item(&items[p1])) p1++;
        bool is_if1 = (p1 + 1 < len && items[p1].kind == PS_AST_PROC &&
                       items[p1 + 1].kind == PS_AST_OP && items[p1 + 1].u.op == PS_OP_IF);

        if (!is_if1) {
            for (int k = cur; k < p0; k++) {
                if (!emit_straight_item(prog, &items[k])) { free(norm); return false; }
            }
            if (!emit_single_if(prog, &items[p0], depth)) { free(norm); return false; }
            cur = p0 + 2;
            continue;
        }

        /* Summarize if_1 in a shared canonical DAG */
        sym_dag dag;
        dag_init(&dag);
        if_summary sum1;
        if (!try_summarize_if(&dag, items + p0 + 2, p1 - (p0 + 2),
                              items[p1].u.items, items[p1].len, &sum1)) {
            dag_free(&dag);
            for (int k = cur; k < p0; k++) {
                if (!emit_straight_item(prog, &items[k])) { free(norm); return false; }
            }
            if (!emit_single_if(prog, &items[p0], depth)) { free(norm); return false; }
            cur = p0 + 2;
            continue;
        }

        /* Find a suffix of [cur .. p0-1] that matches sum1 */
        int split_c = -1;
        int search_min = (p0 - cur > 256) ? (p0 - 256) : cur;
        for (int c = p0 - 1; c >= search_min; c--) {
            int est_delta = 0;
            if (estimate_straight_delta(items + c, p0 - c, &est_delta) && est_delta != 1) {
                continue;
            }
            if_summary sum0;
            if (try_summarize_if(&dag, items + c, p0 - c,
                                 items[p0].u.items, items[p0].len, &sum0) &&
                summaries_equal(&sum0, &sum1)) {
                split_c = c;
                break;
            }
        }

        if (split_c < 0) {
            /* if_0 doesn't match if_1; emit if_0 normally and advance to p0+2 so if_1 can match if_2! */
            dag_free(&dag);
            for (int k = cur; k < p0; k++) {
                if (!emit_straight_item(prog, &items[k])) { free(norm); return false; }
            }
            if (!emit_single_if(prog, &items[p0], depth)) { free(norm); return false; }
            cur = p0 + 2;
            continue;
        }

        /* Both if_0 and if_1 matched! Emit setup [cur .. split_c - 1] */
        for (int k = cur; k < split_c; k++) {
            if (!emit_straight_item(prog, &items[k])) { dag_free(&dag); free(norm); return false; }
        }

        uint64_t rep_count = 2;
        int end_pos = p1 + 2;

        if_match_memo match_memo[64];
        memset(match_memo, 0, sizeof(match_memo));
#ifdef KRIPTA_OF1_PS
        const ps_ast_node *of1_ult_b = NULL;
        int of1_ult_bl = -1;
        uint64_t of1_ult_bh = 0;
#endif

        /* Roll all subsequent matching consecutive if blocks */
        while (end_pos < len) {
            int pm = end_pos;
            while (pm < len && is_straight_line_item(&items[pm])) pm++;
            if (!(pm + 1 < len && items[pm].kind == PS_AST_PROC &&
                  items[pm + 1].kind == PS_AST_OP && items[pm + 1].u.op == PS_OP_IF)) {
                break;
            }
            const ps_ast_node *c_items = items + end_pos;
            int c_len = pm - end_pos;
            const ps_ast_node *b_items = items[pm].u.items;
            int b_len = items[pm].len;
#ifdef KRIPTA_OF1_PS
            /* Con OF1_PS los bloques seguidos suelen compartir los items del cuerpo: vale el último hash. */
            uint64_t of1_bh;
            if (b_items == of1_ult_b && b_len == of1_ult_bl) {
                of1_bh = of1_ult_bh;
            } else {
                of1_bh = ast_slice_hash(b_items, b_len);
                of1_ult_b = b_items;
                of1_ult_bl = b_len;
                of1_ult_bh = of1_bh;
            }
            uint64_t mh = ast_slice_hash(c_items, c_len) ^ (of1_bh * 0xbf58476d1ce4e5b9ULL);
#else
            uint64_t mh = ast_slice_hash(c_items, c_len) ^ (ast_slice_hash(b_items, b_len) * 0xbf58476d1ce4e5b9ULL);
#endif
            if (mh == 0) mh = 1;
            if_match_memo *me = &match_memo[mh & 63u];
            if (me->hash == mh &&
                ast_slice_eq(me->cond_items, me->cond_len, c_items, c_len) &&
                ast_slice_eq(me->body_items, me->body_len, b_items, b_len)) {
                rep_count++;
                end_pos = pm + 2;
                continue;
            }
            if_summary sum_m;
            if (!try_summarize_if(&dag, c_items, c_len, b_items, b_len, &sum_m) ||
                !summaries_equal(&sum_m, &sum1)) {
                break;
            }
            me->hash = mh;
            me->cond_items = c_items;
            me->cond_len = c_len;
            me->body_items = b_items;
            me->body_len = b_len;
            rep_count++;
            end_pos = pm + 2;
        }

        repeat_if_info rinfo;
        if (build_repeat_if_info(&dag, &sum1, rep_count, &rinfo)) {
            if (prog->repeats_len >= prog->repeats_cap) {
                int ncap = prog->repeats_cap ? prog->repeats_cap * 2 : 8;
                repeat_if_info *nr = (repeat_if_info *)realloc(prog->repeats, (size_t)ncap * sizeof(repeat_if_info));
                if (!nr) {
                    free(rinfo.consts);
                    free(rinfo.insns);
                    dag_free(&dag);
                    free(norm);
                    return false;
                }
                prog->repeats = nr;
                prog->repeats_cap = ncap;
            }
            int ridx = prog->repeats_len++;
            prog->repeats[ridx] = rinfo;
            bc_insn rbc = {BC_REPEAT_IF, {.repeat_idx = ridx}};
            dag_free(&dag);
            if (!bc_emit(prog, rbc)) {
                free(norm);
                return false;
            }
            /* Detrás, los mismos bloques en código plano: el resumen supone huecos numéricos a la entrada y, si
             * la pila no lo cumple (un booleano, menos huecos), se ejecutan estos (ver repeat_if_apto). */
            for (int k = split_c; k < end_pos; k++) {
                bool ok = (items[k].kind == PS_AST_PROC) ? emit_single_if(prog, &items[k++], depth)
                                                          : emit_straight_item(prog, &items[k]);
                if (!ok) { free(norm); return false; }
            }
            prog->repeats[ridx].fin = prog->code_len;
            cur = end_pos;
        } else {
            /* Fallback: emit unrolled if register budget exceeded */
            dag_free(&dag);
            for (int k = split_c; k < p0; k++) {
                if (!emit_straight_item(prog, &items[k])) { free(norm); return false; }
            }
            if (!emit_single_if(prog, &items[p0], depth)) { free(norm); return false; }
            cur = p0 + 2;
        }
    }

    free(norm);
    return true;
}

#if defined(KRIPTA_F1)
#include "funciones/kripta_ps_tramos_compila.inc"
#include "funciones/kripta_ps_cuadratica_texto.inc"

#endif

#include "funciones/kripta_ps_llaves_hondas.inc"

#if !defined(KRIPTA_E1)   /* con E1 lo hace e1_ps_compile_bytes */
static bp_ps_prog *ps_compile_bytes(const uint8_t *src, size_t len) {
    ps_ast_node root;
    ps_ast_arena arena = {0};
    ps_ast_scratch scr = {0};
    if (!ps_parse_program(src, len, &root, &arena, &scr)) {
        free(scr.items);
        ps_ast_arena_free(&arena);
        return ps_compila_hondo(src, len);
    }
    free(scr.items);

    bp_ps_prog *prog = (bp_ps_prog *)calloc(1, sizeof(bp_ps_prog));
    if (!prog) {
        ps_ast_arena_free(&arena);
        return NULL;
    }

    if (!compile_proc_items(prog, root.u.items, root.len, 0)) {
        ps_ast_arena_free(&arena);
        ps_prog_free(prog);
        return NULL;
    }

    ps_ast_arena_free(&arena);
    return prog;
}
#endif

/* =========================================================================
 * Type 4 Runtime: Bytecode VM + Register-IR + Early Exit + Brent Detection
 * ========================================================================= */

static inline void exec_ir_range(const ir_insn *insns, int start, int end, double *reg) {
    for (int i = start; i < end; i++) {
        const ir_insn *in = &insns[i];
        double a = reg[in->a];
        double b = reg[in->b];
        switch (in->op) {
            case IR_NEG:      reg[in->dst] = -a; break;
            case IR_ABS:      reg[in->dst] = fabs(a); break;
            case IR_SQRT:     reg[in->dst] = (a >= 0.0) ? sqrt(a) : 0.0; break;
            case IR_SIN:      reg[in->dst] = sin(a * BP_PS_DEG_TO_RAD); break;
            case IR_COS:      reg[in->dst] = cos(a * BP_PS_DEG_TO_RAD); break;
            case IR_EXP:      reg[in->dst] = pow(a, b); break;
            case IR_LN:       reg[in->dst] = (a > 0.0) ? log(a) : 0.0; break;
            case IR_LOG:      reg[in->dst] = (a > 0.0) ? log10(a) : 0.0; break;
            case IR_FLOOR:    reg[in->dst] = floor(a); break;
            case IR_CEIL:     reg[in->dst] = ceil(a); break;
            case IR_ROUND:    reg[in->dst] = ps_round_val(a); break;
            case IR_TRUNC:    reg[in->dst] = trunc(a); break;
            case IR_CVI:      reg[in->dst] = trunc(a); break;
            case IR_ADD:      reg[in->dst] = a + b; break;
            case IR_SUB:      reg[in->dst] = a - b; break;
            case IR_MUL:      reg[in->dst] = a * b; break;
            case IR_DIV:      reg[in->dst] = ps_div(a, b); break;
            case IR_IDIV:     reg[in->dst] = ps_idiv(a, b); break;
            case IR_MOD:      reg[in->dst] = ps_mod(a, b); break;
            case IR_ATAN:     reg[in->dst] = ps_atan_deg(a, b); break;
            case IR_EQ:       reg[in->dst] = (a == b) ? 1.0 : 0.0; break;
            case IR_LT:       reg[in->dst] = (a < b) ? 1.0 : 0.0; break;
            case IR_LE:       reg[in->dst] = (a <= b) ? 1.0 : 0.0; break;
            case IR_LNOT:     reg[in->dst] = (a == 0.0) ? 1.0 : 0.0; break;
            case IR_LAND:     reg[in->dst] = (a != 0.0 && b != 0.0) ? 1.0 : 0.0; break;
            case IR_LOR:      reg[in->dst] = (a != 0.0 || b != 0.0) ? 1.0 : 0.0; break;
            case IR_LXOR:     reg[in->dst] = ((a != 0.0) != (b != 0.0)) ? 1.0 : 0.0; break;
            case IR_BNOT:     reg[in->dst] = (double)(~ps_i32(a)); break;
            case IR_BAND:     reg[in->dst] = (double)(ps_i32(a) & ps_i32(b)); break;
            case IR_BOR:      reg[in->dst] = (double)(ps_i32(a) | ps_i32(b)); break;
            case IR_BXOR:     reg[in->dst] = (double)(ps_i32(a) ^ ps_i32(b)); break;
            case IR_BITSHIFT: reg[in->dst] = ps_bitshift_val(a, b); break;
            case IR_SELECT:   reg[in->dst] = (reg[in->a] != 0.0) ? reg[in->b] : reg[in->c]; break;
        }
    }
}

/* El resumen de los bloques repetidos supone R huecos a la entrada y todos numéricos (DAG_SLOT tiene bandera 0):
 * not, and, or y xor eligen entre lógico y de bits por esa bandera. Si no, va el código plano que sigue. */
static bool repeat_if_apto(const repeat_if_info *ri, const uint8_t *is_bool, int sp) {
    if (sp < ri->R) return false;
    for (int j = 0; j < ri->R; j++) {
        if (is_bool[sp - 1 - j]) return false;
    }
    return true;
}

static void exec_repeat_if(const repeat_if_info *ri, double *stack, uint8_t *is_bool, int sp) {
    int base = sp - 1;
    double reg[BP_PS_IR_REGS_MAX];
    for (int j = 0; j < ri->R; j++) {
        reg[j] = stack[base - j];
    }
    for (int j = 0; j < ri->n_consts; j++) {
        reg[ri->R + j] = ri->consts[j];
    }

    bool use_brent = (ri->n_cnt > 0 && ri->repeat_count >= 64);
    double snap[BP_PS_SLOT_MAX];
    uint64_t brent_power = 1;
    uint64_t brent_lam = 0;
    if (use_brent) {
        for (int j = 0; j < ri->n_nc; j++) {
            int s = ri->nc_slots[j];
            snap[s] = reg[s];
        }
    }

    uint64_t rep = ri->repeat_count;
    double next_nc[BP_PS_SLOT_MAX];

    for (uint64_t it = 0; it < rep; it++) {
        exec_ir_range(ri->insns, 0, ri->n_cond_insns, reg);
        if (reg[ri->cond_reg] == 0.0) {
            break; /* Early exit: pure/stateless, so all remaining iterations are false */
        }

        if (ri->n_nc == 0) {
            uint64_t rem = rep - it;
            for (int j = 0; j < ri->n_cnt; j++) {
                reg[ri->cnt_slots[j]] = R2_CNT(reg[ri->cnt_slots[j]], rem, ri->cnt_deltas[j]);
            }
            break;
        }

        exec_ir_range(ri->insns, ri->n_cond_insns, ri->n_insns, reg);
        for (int j = 0; j < ri->n_nc; j++) {
            int s = ri->nc_slots[j];
            next_nc[s] = reg[ri->out_regs[s]];
        }
        for (int j = 0; j < ri->n_nc; j++) {
            int s = ri->nc_slots[j];
            reg[s] = next_nc[s];
        }
        for (int j = 0; j < ri->n_cnt; j++) {
            reg[ri->cnt_slots[j]] += ri->cnt_deltas[j];
        }

        if (use_brent) {
            brent_lam++;
            if (it >= 16) {
                bool match = true;
                for (int j = 0; j < ri->n_nc; j++) {
                    int s = ri->nc_slots[j];
#if defined(KRIPTA_R2_BRENT)
                    if (memcmp(&reg[s], &snap[s], sizeof(double)) != 0) {
#else
                    if (fabs(reg[s] - snap[s]) > 1e-13) {
#endif
                        match = false;
                        break;
                    }
                }
                if (match) {
                    uint64_t rem = rep - 1ULL - it;
                    uint64_t phase = rem % brent_lam;
                    for (uint64_t p = 0; p < phase; p++) {
                        exec_ir_range(ri->insns, R2_FASE0(ri), ri->n_insns, reg);
                        for (int j = 0; j < ri->n_nc; j++) {
                            int s = ri->nc_slots[j];
                            next_nc[s] = reg[ri->out_regs[s]];
                        }
                        for (int j = 0; j < ri->n_nc; j++) {
                            int s = ri->nc_slots[j];
                            reg[s] = next_nc[s];
                        }
                    }
                    for (int j = 0; j < ri->n_cnt; j++) {
                        reg[ri->cnt_slots[j]] = R2_CNT(reg[ri->cnt_slots[j]], rem, ri->cnt_deltas[j]);
                    }
                    break;
                }
            }
            if (brent_lam == brent_power) {
                for (int j = 0; j < ri->n_nc; j++) {
                    int s = ri->nc_slots[j];
                    snap[s] = reg[s];
                }
                brent_power *= 2;
                brent_lam = 0;
            }
        }
    }

    for (int j = 0; j < ri->K; j++) {
        stack[base - j] = reg[j];
        is_bool[base - j] = ri->out_is_bool[j] ? 1 : 0;
    }
}

#if defined(KRIPTA_F1)
static bool f1_seq_feasible(const bp_ps_prog *prog, int idx, int sp);
/* El intérprete, de pc hasta len; con stop, se para en un BC_REPEAT_SEQ ejecutable y devuelve su posición (si no, -1 al
 * terminar). */
static int f1_exec_core(const bp_ps_prog *prog, int pc, int len, double *stack, uint8_t *is_bool, int *sp_io, bool stop) {
    int sp = *sp_io;
#else
static void ps_prog_exec_from(const bp_ps_prog *prog, int pc, double *stack, uint8_t *is_bool, int sp,
                              double *out, int n_out) {
    int len = prog->code_len;
#endif
    const bc_insn *code = prog->code;

    while (pc < len) {
        const bc_insn *bi = &code[pc++];
        switch (bi->kind) {
            case BC_PUSH_NUM:
                if (sp < BP_PS_STACK_MAX) {
                    stack[sp] = bi->u.num;
                    is_bool[sp] = 0;
                    sp++;
                }
                break;
            case BC_PUSH_BOOL:
                if (sp < BP_PS_STACK_MAX) {
                    stack[sp] = bi->u.bval ? 1.0 : 0.0;
                    is_bool[sp] = 1;
                    sp++;
                }
                break;
            case BC_JZ:
                if (sp > 0) {
                    double cond = stack[--sp];
                    if (cond == 0.0) pc = bi->u.target;
                }
                break;
            case BC_JMP:
                pc = bi->u.target;
                break;
            case BC_REPEAT_IF: {
                const repeat_if_info *ri = &prog->repeats[bi->u.repeat_idx];
                if (repeat_if_apto(ri, is_bool, sp)) {
                    exec_repeat_if(ri, stack, is_bool, sp);
                    pc = ri->fin;
                }
                break;
            }
#if defined(KRIPTA_F1)
            case BC_REPEAT_SEQ:
                if (stop && f1_seq_feasible(prog, bi->u.repeat_idx, sp)) {
                    *sp_io = sp;
                    return pc - 1;
                }
                break;
#endif
            case BC_OP:
                switch (bi->u.op) {
                    case PS_OP_ABS:
                        if (sp >= 1) { stack[sp - 1] = fabs(stack[sp - 1]); is_bool[sp - 1] = 0; }
                        break;
                    case PS_OP_ADD:
                        if (sp >= 2) { stack[sp - 2] += stack[sp - 1]; is_bool[sp - 2] = 0; sp--; }
                        break;
                    case PS_OP_ATAN:
                        if (sp >= 2) {
                            stack[sp - 2] = ps_atan_deg(stack[sp - 2], stack[sp - 1]);
                            is_bool[sp - 2] = 0;
                            sp--;
                        }
                        break;
                    case PS_OP_CEILING:
                        if (sp >= 1) { stack[sp - 1] = ceil(stack[sp - 1]); is_bool[sp - 1] = 0; }
                        break;
                    case PS_OP_COS:
                        if (sp >= 1) { stack[sp - 1] = cos(stack[sp - 1] * BP_PS_DEG_TO_RAD); is_bool[sp - 1] = 0; }
                        break;
                    case PS_OP_CVI:
                        if (sp >= 1) { stack[sp - 1] = trunc(stack[sp - 1]); is_bool[sp - 1] = 0; }
                        break;
                    case PS_OP_CVR:
                        if (sp >= 1) { is_bool[sp - 1] = 0; }
                        break;
                    case PS_OP_DIV:
                        if (sp >= 2) {
                            stack[sp - 2] = ps_div(stack[sp - 2], stack[sp - 1]);
                            is_bool[sp - 2] = 0;
                            sp--;
                        }
                        break;
                    case PS_OP_EXP:
                        if (sp >= 2) {
                            stack[sp - 2] = pow(stack[sp - 2], stack[sp - 1]);
                            is_bool[sp - 2] = 0;
                            sp--;
                        }
                        break;
                    case PS_OP_FLOOR:
                        if (sp >= 1) { stack[sp - 1] = floor(stack[sp - 1]); is_bool[sp - 1] = 0; }
                        break;
                    case PS_OP_IDIV:
                        if (sp >= 2) {
                            stack[sp - 2] = ps_idiv(stack[sp - 2], stack[sp - 1]);
                            is_bool[sp - 2] = 0;
                            sp--;
                        }
                        break;
                    case PS_OP_LN:
                        if (sp >= 1) {
                            double a = stack[sp - 1];
                            stack[sp - 1] = (a > 0.0) ? log(a) : 0.0;
                            is_bool[sp - 1] = 0;
                        }
                        break;
                    case PS_OP_LOG:
                        if (sp >= 1) {
                            double a = stack[sp - 1];
                            stack[sp - 1] = (a > 0.0) ? log10(a) : 0.0;
                            is_bool[sp - 1] = 0;
                        }
                        break;
                    case PS_OP_MOD:
                        if (sp >= 2) {
                            stack[sp - 2] = ps_mod(stack[sp - 2], stack[sp - 1]);
                            is_bool[sp - 2] = 0;
                            sp--;
                        }
                        break;
                    case PS_OP_MUL:
                        if (sp >= 2) { stack[sp - 2] *= stack[sp - 1]; is_bool[sp - 2] = 0; sp--; }
                        break;
                    case PS_OP_NEG:
                        if (sp >= 1) { stack[sp - 1] = -stack[sp - 1]; is_bool[sp - 1] = 0; }
                        break;
                    case PS_OP_ROUND:
                        if (sp >= 1) { stack[sp - 1] = ps_round_val(stack[sp - 1]); is_bool[sp - 1] = 0; }
                        break;
                    case PS_OP_SIN:
                        if (sp >= 1) { stack[sp - 1] = sin(stack[sp - 1] * BP_PS_DEG_TO_RAD); is_bool[sp - 1] = 0; }
                        break;
                    case PS_OP_SQRT:
                        if (sp >= 1) {
                            double a = stack[sp - 1];
                            stack[sp - 1] = (a >= 0.0) ? sqrt(a) : 0.0;
                            is_bool[sp - 1] = 0;
                        }
                        break;
                    case PS_OP_SUB:
                        if (sp >= 2) { stack[sp - 2] -= stack[sp - 1]; is_bool[sp - 2] = 0; sp--; }
                        break;
                    case PS_OP_TRUNCATE:
                        if (sp >= 1) { stack[sp - 1] = trunc(stack[sp - 1]); is_bool[sp - 1] = 0; }
                        break;
                    case PS_OP_AND:
                        if (sp >= 2) {
                            if (is_bool[sp - 2] && is_bool[sp - 1]) {
                                stack[sp - 2] = (stack[sp - 2] != 0.0 && stack[sp - 1] != 0.0) ? 1.0 : 0.0;
                                is_bool[sp - 2] = 1;
                            } else {
                                stack[sp - 2] = (double)(ps_i32(stack[sp - 2]) & ps_i32(stack[sp - 1]));
                                is_bool[sp - 2] = 0;
                            }
                            sp--;
                        }
                        break;
                    case PS_OP_OR:
                        if (sp >= 2) {
                            if (is_bool[sp - 2] && is_bool[sp - 1]) {
                                stack[sp - 2] = (stack[sp - 2] != 0.0 || stack[sp - 1] != 0.0) ? 1.0 : 0.0;
                                is_bool[sp - 2] = 1;
                            } else {
                                stack[sp - 2] = (double)(ps_i32(stack[sp - 2]) | ps_i32(stack[sp - 1]));
                                is_bool[sp - 2] = 0;
                            }
                            sp--;
                        }
                        break;
                    case PS_OP_XOR:
                        if (sp >= 2) {
                            if (is_bool[sp - 2] && is_bool[sp - 1]) {
                                stack[sp - 2] = ((stack[sp - 2] != 0.0) != (stack[sp - 1] != 0.0)) ? 1.0 : 0.0;
                                is_bool[sp - 2] = 1;
                            } else {
                                stack[sp - 2] = (double)(ps_i32(stack[sp - 2]) ^ ps_i32(stack[sp - 1]));
                                is_bool[sp - 2] = 0;
                            }
                            sp--;
                        }
                        break;
                    case PS_OP_NOT:
                        if (sp >= 1) {
                            if (is_bool[sp - 1]) {
                                stack[sp - 1] = (stack[sp - 1] == 0.0) ? 1.0 : 0.0;
                                is_bool[sp - 1] = 1;
                            } else {
                                stack[sp - 1] = (double)(~ps_i32(stack[sp - 1]));
                                is_bool[sp - 1] = 0;
                            }
                        }
                        break;
                    case PS_OP_BITSHIFT:
                        if (sp >= 2) {
                            stack[sp - 2] = ps_bitshift_val(stack[sp - 2], stack[sp - 1]);
                            is_bool[sp - 2] = 0;
                            sp--;
                        }
                        break;
                    case PS_OP_EQ:
                        if (sp >= 2) {
                            stack[sp - 2] = (stack[sp - 2] == stack[sp - 1]) ? 1.0 : 0.0;
                            is_bool[sp - 2] = 1;
                            sp--;
                        }
                        break;
                    case PS_OP_NE:
                        if (sp >= 2) {
                            stack[sp - 2] = (stack[sp - 2] != stack[sp - 1]) ? 1.0 : 0.0;
                            is_bool[sp - 2] = 1;
                            sp--;
                        }
                        break;
                    case PS_OP_LT:
                        if (sp >= 2) {
                            stack[sp - 2] = (stack[sp - 2] < stack[sp - 1]) ? 1.0 : 0.0;
                            is_bool[sp - 2] = 1;
                            sp--;
                        }
                        break;
                    case PS_OP_LE:
                        if (sp >= 2) {
                            stack[sp - 2] = (stack[sp - 2] <= stack[sp - 1]) ? 1.0 : 0.0;
                            is_bool[sp - 2] = 1;
                            sp--;
                        }
                        break;
                    case PS_OP_GT:
                        if (sp >= 2) {
                            stack[sp - 2] = (stack[sp - 2] > stack[sp - 1]) ? 1.0 : 0.0;
                            is_bool[sp - 2] = 1;
                            sp--;
                        }
                        break;
                    case PS_OP_GE:
                        if (sp >= 2) {
                            stack[sp - 2] = (stack[sp - 2] >= stack[sp - 1]) ? 1.0 : 0.0;
                            is_bool[sp - 2] = 1;
                            sp--;
                        }
                        break;
                    case PS_OP_DUP:
                        if (sp >= 1 && sp < BP_PS_STACK_MAX) {
                            stack[sp] = stack[sp - 1];
                            is_bool[sp] = is_bool[sp - 1];
                            sp++;
                        }
                        break;
                    case PS_OP_POP:
                        if (sp >= 1) sp--;
                        break;
                    case PS_OP_EXCH:
                        if (sp >= 2) {
                            double t = stack[sp - 1];
                            uint8_t tb = is_bool[sp - 1];
                            stack[sp - 1] = stack[sp - 2];
                            is_bool[sp - 1] = is_bool[sp - 2];
                            stack[sp - 2] = t;
                            is_bool[sp - 2] = tb;
                        }
                        break;
                    case PS_OP_INDEX:
                        if (sp >= 1) {
                            int n = ps_i32(stack[--sp]);
                            if (n >= 0 && n < sp && sp < BP_PS_STACK_MAX) {
                                stack[sp] = stack[sp - 1 - n];
                                is_bool[sp] = is_bool[sp - 1 - n];
                                sp++;
                            }
                        }
                        break;
                    case PS_OP_COPY:
                        if (sp >= 1) {
                            int n = ps_i32(stack[--sp]);
                            if (n > 0 && n <= sp && sp + n <= BP_PS_STACK_MAX) {
                                for (int k = 0; k < n; k++) {
                                    stack[sp + k] = stack[sp - n + k];
                                    is_bool[sp + k] = is_bool[sp - n + k];
                                }
                                sp += n;
                            }
                        }
                        break;
                    case PS_OP_ROLL:
                        if (sp >= 2) {
                            int j = ps_i32(stack[--sp]);
                            int n = ps_i32(stack[--sp]);
                            if (n > 1 && n <= sp) {
                                int k = ((j % n) + n) % n;
                                if (k != 0) {
                                    double tmp[BP_PS_STACK_MAX];
                                    uint8_t tmpb[BP_PS_STACK_MAX];
                                    int start = sp - n;
                                    for (int p = 0; p < n; p++) {
                                        int dst = (p + k) % n;
                                        tmp[dst] = stack[start + p];
                                        tmpb[dst] = is_bool[start + p];
                                    }
                                    memcpy(stack + start, tmp, (size_t)n * sizeof(double));
                                    memcpy(is_bool + start, tmpb, (size_t)n);
                                }
                            }
                        }
                        break;
                    default:
                        break;
                }
                break;
        }
    }

#if defined(KRIPTA_F1)
    *sp_io = sp;
    return -1;
}

static void f1_copy_out(const double *stack, int sp, double *out, int n_out) {
#endif
    int avail = sp;
    int base = (avail >= n_out) ? (avail - n_out) : 0;
    for (int i = 0; i < n_out; i++) {
        out[i] = (base + i < avail) ? stack[base + i] : 0.0;
    }
}

#if defined(KRIPTA_F1)
static void ps_prog_exec_from(const bp_ps_prog *prog, int pc, double *stack, uint8_t *is_bool, int sp,
                              double *out, int n_out) {
    f1_exec_core(prog, pc, prog->code_len, stack, is_bool, &sp, false);
    f1_copy_out(stack, sp, out, n_out);
}
#endif

static void ps_prog_exec(const bp_ps_prog *prog, const double *in, int n_in, double *out, int n_out) {
    double stack[BP_PS_STACK_MAX];
    uint8_t is_bool[BP_PS_STACK_MAX];
    int sp = 0;
    for (int i = 0; i < n_in && sp < BP_PS_STACK_MAX; i++) {
        stack[sp] = in[i];
        is_bool[sp] = 0;
        sp++;
    }
    ps_prog_exec_from(prog, 0, stack, is_bool, sp, out, n_out);
}
#include "funciones/kripta_ps_recta.inc" /* lo mismo, sin mover la pila, si el programa no tiene saltos */

#if defined(__GNUC__) || defined(__clang__)

#if BP_PS_HAVE_JIT_X64
static void jit_handle_exit4(const repeat_if_info *ri, const v4d *reg, v4d *out_slots, uint32_t exited, uint64_t it) {
    for (int l = 0; l < 4; l++) {
        if (exited & (1u << l)) {
            for (int j = 0; j < ri->K; j++) {
                out_slots[j][l] = reg[j][l];
            }
            for (int c = 0; c < ri->n_cnt; c++) {
                int s = ri->cnt_slots[c];
                out_slots[s][l] = R2_CNT(reg[s][l], it, ri->cnt_deltas[c]);
            }
        }
    }
}

static uint32_t jit_handle_brent4(const repeat_if_info *ri, const v4d *reg, v4d *out_slots,
                                  uint32_t masks, uint64_t it, uint64_t brent_lam) {
    uint32_t bmask = masks & 0xFu;
    uint32_t active = (masks >> 8) & 0xFu;
    uint64_t rem = ri->repeat_count - 1ULL - it;
    uint64_t phase = rem % brent_lam;
    for (int l = 0; l < 4; l++) {
        if (!(bmask & (1u << l))) continue;
        double lreg[64];
        double next_nc[BP_PS_SLOT_MAX];
        for (int r = 0; r < ri->R + ri->n_consts; r++) lreg[r] = reg[r][l];
        for (uint64_t p = 0; p < phase; p++) {
            exec_ir_range(ri->insns, R2_FASE0(ri), ri->n_insns, lreg);
            for (int j = 0; j < ri->n_nc; j++) {
                int s = ri->nc_slots[j];
                next_nc[s] = lreg[ri->out_regs[s]];
            }
            for (int j = 0; j < ri->n_nc; j++) {
                int s = ri->nc_slots[j];
                lreg[s] = next_nc[s];
            }
        }
        for (int j = 0; j < ri->n_cnt; j++) {
            int s = ri->cnt_slots[j];
            lreg[s] = R2_CNT(lreg[s], ri->repeat_count, ri->cnt_deltas[j]);
        }
        for (int j = 0; j < ri->K; j++) {
            out_slots[j][l] = lreg[j];
        }
    }
    return active & ~bmask;
}

typedef struct {
    double one;
    double tol;
    uint64_t abs_mask;
    uint64_t neg_zero;
} jit_const_pool;

static const jit_const_pool g_jit_consts = {
    1.0, 1e-13, 0x7fffffffffffffffULL, 0x8000000000000000ULL
};

typedef struct { uint8_t *buf; size_t len, cap; bool err; } jit_buf;

/* comprobaciones de límites adaptadas de kret-pdf-engine arena-5f0974a (commit 5f0974a), © no0bie, AGPL-3.0-only, src/funciones/bp_ps.c. */
static void jb_u8(jit_buf *j, uint8_t b) { if (j->err || j->len >= j->cap) { j->err = true; return; } j->buf[j->len++] = b; }
static void jb_u32(jit_buf *j, uint32_t v) { if (j->err || j->len > j->cap || j->cap - j->len < 4) { j->err = true; return; } memcpy(j->buf + j->len, &v, 4); j->len += 4; }
static void jb_u64(jit_buf *j, uint64_t v) { if (j->err || j->len > j->cap || j->cap - j->len < 8) { j->err = true; return; } memcpy(j->buf + j->len, &v, 8); j->len += 8; }
static void jb_patch32(jit_buf *j, size_t at, int64_t v) {
    if (j->err || at > j->cap || j->cap - at < 4 || v < INT32_MIN || v > INT32_MAX) { j->err = true; return; }
    int32_t v32 = (int32_t)v;
    memcpy(j->buf + at, &v32, 4);
}
/* Salto corto (rel8); si no cabe, error y no hay JIT. */
static void jb_patch8(jit_buf *j, size_t at, int64_t v) {
    if (j->err || at >= j->cap || v < -128 || v > 127) { j->err = true; return; }
    j->buf[at] = (uint8_t)(int8_t)v;
}

static void jb_bytes(jit_buf *j, const char *b, size_t n) { for (size_t i = 0; i < n; i++) jb_u8(j, (uint8_t)b[i]); }
#define JB_COD(j, b) jb_bytes((j), (b), sizeof(b) - 1)
/* El código generado sigue la convención de SysV; en Windows, un puente a la entrada y otro en cada llamada a C. Escritos
 * aquí y no con el atributo sysv_abi: GCC 15 para Windows no compila un fichero de este tamaño que lo use. jit_llama
 * empieza con vzeroupper: C está compilado para SSE2, y quien llama tiene a salvo todos los ymm que necesita. */
#ifdef _WIN32
static void jb_xmm(jit_buf *j, uint8_t op) {           /* movups de xmm6-xmm15, que en Windows son de quien llama */
    for (int k = 6; k < 16; k++) {
        if (k >= 8) jb_u8(j, 0x44);
        jb_u8(j, 0x0F); jb_u8(j, op); jb_u8(j, (uint8_t)(0x84 | (k & 7) << 3)); jb_u8(j, 0x24);
        jb_u32(j, (uint32_t)(16 * (k - 6)));
    }
}
static void jit_entrada(jit_buf *j) {
    JB_COD(j, "\x57\x56\x48\x81\xEC\xA8\0\0\0");           /* push rdi; push rsi; sub rsp, 168 */
    jb_xmm(j, 0x11);
    JB_COD(j, "\x48\x89\xCF\x48\x89\xD6\x4C\x89\xC2\x4C\x89\xC9");      /* mov rdi, rcx; rsi, rdx; rdx, r8; rcx, r9 */
    JB_COD(j, "\x4C\x8B\x84\x24\xE0\0\0\0\xE8");            /* mov r8, [rsp + 224]; call lo que sigue al puente */
    const size_t salto = j->len;
    jb_u32(j, 0);
    jb_xmm(j, 0x10);
    JB_COD(j, "\x48\x81\xC4\xA8\0\0\0\x5E\x5F\xC3");         /* add rsp, 168; pop rsi; pop rdi; ret */
    jb_patch32(j, salto, (int64_t)j->len - (int64_t)(salto + 4));
}
static void jit_llama(jit_buf *j, uintptr_t f) {
    JB_COD(j, "\xC5\xF8\x77\x48\x83\xEC\x30\x4C\x89\x44\x24\x20\x4C\x89\x4C\x24\x28");   /* vzeroupper; sub rsp, 48; mov [rsp + 32], r8; [rsp + 40], r9 */
    JB_COD(j, "\x49\x89\xC9\x49\x89\xD0\x48\x89\xF2\x48\x89\xF9\x48\xB8");   /* mov r9, rcx; r8, rdx; rdx, rsi; rcx, rdi; rax, f */
    jb_u64(j, f);
    JB_COD(j, "\xFF\xD0\x48\x83\xC4\x30");                  /* call rax; add rsp, 48 */
}
#else
#define jit_entrada(j) ((void)0)
static void jit_llama(jit_buf *j, uintptr_t f) { JB_COD(j, "\xC5\xF8\x77\x48\xB8"); jb_u64(j, f); JB_COD(j, "\xFF\xD0"); }
#endif

static void vex3(jit_buf *j, int reg, int rm, int vvvv, int L, int pp, int mmmmm, int W, uint8_t op) {
    uint8_t R = (reg & 8) ? 0 : 1;
    uint8_t B = (rm & 8) ? 0 : 1;
    uint8_t b1 = (uint8_t)((R << 7) | (1 << 6) | (B << 5) | (mmmmm & 0x1F));
    uint8_t b2 = (uint8_t)(((W & 1) << 7) | (((~vvvv) & 0xF) << 3) | ((L & 1) << 2) | (pp & 3));
    jb_u8(j, 0xC4); jb_u8(j, b1); jb_u8(j, b2); jb_u8(j, op);
}
static void vex_rr(jit_buf *j, int dst, int src1, int src2, int mmmmm, int pp, int W, uint8_t op) {
    vex3(j, dst, src2, src1, 1, pp, mmmmm, W, op);
    jb_u8(j, (uint8_t)(0xC0 | ((dst & 7) << 3) | (src2 & 7)));
}
static void vex_rm_disp32(jit_buf *j, int reg, int src1, int base, int32_t disp, int mmmmm, int pp, int W, uint8_t op) {
    vex3(j, reg, base, src1, 1, pp, mmmmm, W, op);
    jb_u8(j, (uint8_t)(0x80 | ((reg & 7) << 3) | (base & 7)));
    jb_u32(j, (uint32_t)disp);
}
static void vex_rsp_disp32(jit_buf *j, int reg, int src1, int32_t disp, int mmmmm, int pp, int W, uint8_t op) {
    vex3(j, reg, 4, src1, 1, pp, mmmmm, W, op);
    jb_u8(j, (uint8_t)(0x84 | ((reg & 7) << 3)));
    jb_u8(j, 0x24);
    jb_u32(j, (uint32_t)disp);
}
static void emit_vbroadcast_r9_d8(jit_buf *j, int dst, int8_t disp8) {
    vex3(j, dst, 9, 0, 1, 1, 2, 0, 0x19);
    jb_u8(j, (uint8_t)(0x41 | ((dst & 7) << 3)));
    jb_u8(j, (uint8_t)disp8);
}

static void emit_vmovapd_rr(jit_buf *j, int dst, int src) { if (dst != src) vex_rr(j, dst, 0, src, 1, 1, 0, 0x28); }
/* Sin exigir alineación: los v4d de quien llama están en su pila, y GCC para Windows no la alinea a 32 bytes (fallo 54412). */
static void emit_vmovupd_load(jit_buf *j, int dst, int base, int32_t disp) { vex_rm_disp32(j, dst, 0, base, disp, 1, 1, 0, 0x10); }
static void emit_vmovupd_store(jit_buf *j, int base, int32_t disp, int src) { vex_rm_disp32(j, src, 0, base, disp, 1, 1, 0, 0x11); }
static void emit_vmovapd_rsp_load(jit_buf *j, int dst, int32_t disp) { vex_rsp_disp32(j, dst, 0, disp, 1, 1, 0, 0x28); }
static void emit_vmovapd_rsp_store(jit_buf *j, int32_t disp, int src) { vex_rsp_disp32(j, src, 0, disp, 1, 1, 0, 0x29); }

static void emit_vxorpd(jit_buf *j, int d, int a, int b) { vex_rr(j, d, a, b, 1, 1, 0, 0x57); }
static void emit_vandpd(jit_buf *j, int d, int a, int b) { vex_rr(j, d, a, b, 1, 1, 0, 0x54); }
static void emit_vorpd(jit_buf *j, int d, int a, int b)  { vex_rr(j, d, a, b, 1, 1, 0, 0x56); }
static void emit_vaddpd(jit_buf *j, int d, int a, int b) { vex_rr(j, d, a, b, 1, 1, 0, 0x58); }
static void emit_vsubpd(jit_buf *j, int d, int a, int b) { vex_rr(j, d, a, b, 1, 1, 0, 0x5C); }
static void emit_vmulpd(jit_buf *j, int d, int a, int b) { vex_rr(j, d, a, b, 1, 1, 0, 0x59); }
static void emit_vdivpd(jit_buf *j, int d, int a, int b) { vex_rr(j, d, a, b, 1, 1, 0, 0x5E); }
static void emit_vsqrtpd(jit_buf *j, int d, int src)     { vex_rr(j, d, 0, src, 1, 1, 0, 0x51); }
static void emit_vcmppd(jit_buf *j, int d, int a, int b, uint8_t imm) { vex_rr(j, d, a, b, 1, 1, 0, 0xC2); jb_u8(j, imm); }
static void emit_vblendvpd(jit_buf *j, int d, int f, int t, int mask) {
    vex_rr(j, d, f, t, 3, 1, 0, 0x4B); jb_u8(j, (uint8_t)((mask & 0xF) << 4));
}
static void emit_vmovmskpd(jit_buf *j, int src) { vex_rr(j, 0, 0, src, 1, 1, 0, 0x50); }

static int jit_load_reg(jit_buf *j, const int *loc, int r, int scratch_ymm) {
    if (loc[r] >= 0) return loc[r];
    emit_vmovupd_load(j, scratch_ymm, 14, r * 32);
    return scratch_ymm;
}
static int jit_dst_reg(const int *loc, int r, int scratch_ymm) { return (loc[r] >= 0) ? loc[r] : scratch_ymm; }
static void jit_store_if_spill(jit_buf *j, const int *loc, int r, int ymm_used) {
    if (loc[r] < 0) emit_vmovupd_store(j, 14, r * 32, ymm_used);
}

static bool jit_op_supported(ir_op op) {
    switch (op) {
        case IR_NEG: case IR_ABS: case IR_SQRT: case IR_ADD: case IR_SUB:
        case IR_MUL: case IR_DIV: case IR_EQ: case IR_LT: case IR_LE: case IR_LNOT:
        case IR_LAND: case IR_LOR: case IR_LXOR: case IR_SELECT:
            return true;
        default: return false;
    }
}

static void emit_ir_insn_avx2(jit_buf *j, const ir_insn *in, const int *loc) {
    int ydst = jit_dst_reg(loc, in->dst, 13);
    int ya = jit_load_reg(j, loc, in->a, 14);
    int yb = 0;
    if (in->op >= IR_ADD && in->op != IR_LNOT) yb = jit_load_reg(j, loc, in->b, 15);
    switch (in->op) {
        case IR_ADD: emit_vaddpd(j, ydst, ya, yb); break;
        case IR_SUB: emit_vsubpd(j, ydst, ya, yb); break;
        case IR_MUL: emit_vmulpd(j, ydst, ya, yb); break;
        case IR_DIV:
            emit_vdivpd(j, 14, ya, yb);
            emit_vcmppd(j, 15, yb, 12, 4);
            emit_vandpd(j, ydst, 14, 15);
            break;
        case IR_NEG:
            emit_vbroadcast_r9_d8(j, 15, 24); emit_vxorpd(j, ydst, ya, 15); break;
        case IR_ABS:
            emit_vbroadcast_r9_d8(j, 15, 16); emit_vandpd(j, ydst, ya, 15); break;
        case IR_SQRT:
            /* sqrt(a) si a >= 0 (también -0, que da -0); si no, +0 */
            emit_vcmppd(j, 15, ya, 12, 13);
            emit_vsqrtpd(j, 14, ya);
            emit_vandpd(j, ydst, 14, 15);
            break;
        /* comparaciones: la máscara se hace antes de cargar 1.0, porque b puede estar en el ymm15 de reserva */
        case IR_LT:
            emit_vcmppd(j, ydst, ya, yb, 1); emit_vbroadcast_r9_d8(j, 14, 0); emit_vandpd(j, ydst, ydst, 14); break;
        case IR_LE:
            emit_vcmppd(j, ydst, ya, yb, 2); emit_vbroadcast_r9_d8(j, 14, 0); emit_vandpd(j, ydst, ydst, 14); break;
        case IR_EQ:
            emit_vcmppd(j, ydst, ya, yb, 0); emit_vbroadcast_r9_d8(j, 14, 0); emit_vandpd(j, ydst, ydst, 14); break;
        case IR_LNOT:
            emit_vbroadcast_r9_d8(j, 15, 0); emit_vcmppd(j, ydst, ya, 12, 0); emit_vandpd(j, ydst, ydst, 15); break;
        case IR_LAND:
            emit_vcmppd(j, 14, ya, 12, 4); emit_vcmppd(j, 15, yb, 12, 4);
            emit_vandpd(j, 14, 14, 15); emit_vbroadcast_r9_d8(j, 15, 0); emit_vandpd(j, ydst, 14, 15); break;
        case IR_LOR:
            emit_vcmppd(j, 14, ya, 12, 4); emit_vcmppd(j, 15, yb, 12, 4);
            emit_vorpd(j, 14, 14, 15); emit_vbroadcast_r9_d8(j, 15, 0); emit_vandpd(j, ydst, 14, 15); break;
        case IR_LXOR:
            emit_vcmppd(j, 14, ya, 12, 4); emit_vcmppd(j, 15, yb, 12, 4);
            emit_vxorpd(j, 14, 14, 15); emit_vbroadcast_r9_d8(j, 15, 0); emit_vandpd(j, ydst, 14, 15); break;
        case IR_SELECT: {
            int yc = jit_load_reg(j, loc, in->c, 13);
            emit_vcmppd(j, 14, ya, 12, 4); emit_vblendvpd(j, ydst, yc, yb, 14); break;
        }
        default: break;
    }
    jit_store_if_spill(j, loc, in->dst, ydst);
}

static bool jit_compile_repeat4(repeat_if_info *ri) {
    if (ri->total_regs > 64 || ri->n_nc == 0 || ri->repeat_count == 0) return false;
    for (int i = 0; i < ri->n_insns; i++) if (!jit_op_supported(ri->insns[i].op)) return false;

    int loc[64];
    for (int r = 0; r < 64; r++) loc[r] = -1;
    int first_use[64], last_use[64];
    bool live_loop[64] = {0};
    bool is_pure_cnt[64] = {0};
    for (int c = 0; c < ri->n_cnt; c++) is_pure_cnt[ri->cnt_slots[c]] = true;
    for (int r = 0; r < ri->total_regs; r++) { first_use[r] = 100000; last_use[r] = -1; }
    for (int r = 0; r < ri->R; r++) {
        if (!is_pure_cnt[r]) live_loop[r] = true;
    }
    for (int j = 0; j < ri->n_nc; j++) live_loop[ri->out_regs[ri->nc_slots[j]]] = true;
    for (int i = 0; i < ri->n_insns; i++) {
        const ir_insn *in = &ri->insns[i];
        int ops[4] = { in->dst, in->a, in->b, in->c };
        int nops = (in->op == IR_SELECT) ? 4 : ((in->op >= IR_ADD && in->op != IR_LNOT) ? 3 : 2);
        for (int k = 0; k < nops; k++) {
            int r = ops[k];
            if (r < ri->R && is_pure_cnt[r]) live_loop[r] = true;
            if (r >= ri->R && r < ri->R + ri->n_consts) live_loop[r] = true;
            if (i < first_use[r]) first_use[r] = i;
            if (i > last_use[r]) last_use[r] = i;
        }
    }
    if (ri->cond_reg >= 0 && ri->n_cond_insns - 1 > last_use[ri->cond_reg]) last_use[ri->cond_reg] = ri->n_cond_insns - 1;
    /* Las salidas se copian al estado después de la última instrucción: hasta entonces su registro no se
     * puede dar a otro temporal (si no, un temporal posterior, como la condición de un if anidado, las pisa). */
    for (int k = 0; k < ri->n_nc; k++) {
        int r = ri->out_regs[ri->nc_slots[k]];
        if (r >= ri->R + ri->n_consts) last_use[r] = ri->n_insns;
    }

    int next_ymm = 0;
    for (int r = 0; r < ri->R + ri->n_consts && next_ymm < 12; r++) if (live_loop[r]) loc[r] = next_ymm++;
    int reg_busy_until[12];
    for (int y = 0; y < 12; y++) reg_busy_until[y] = (y < next_ymm) ? 100000 : -1;
    for (int r = ri->R + ri->n_consts; r < ri->total_regs; r++) {
        if (last_use[r] < 0) continue;
        for (int y = next_ymm; y < 12; y++) {
            if (reg_busy_until[y] < first_use[r]) { loc[r] = y; reg_busy_until[y] = last_use[r]; break; }
        }
    }
    int max_ymm_used = 0;
    for (int r = 0; r < ri->total_regs; r++) if (loc[r] + 1 > max_ymm_used) max_ymm_used = loc[r] + 1;

    int snap_ymm[BP_PS_SLOT_MAX];
    for (int k = 0; k < ri->n_nc; k++) snap_ymm[k] = -1;
    bool use_brent = (ri->n_cnt > 0 && ri->repeat_count >= 64);
    if (use_brent) {
        for (int k = 0; k < ri->n_nc; k++) {
            if (max_ymm_used < 12) snap_ymm[k] = max_ymm_used++;
        }
    }

    size_t cap = ((size_t)ri->n_insns * 64 + 2048 + 4095) & ~(size_t)4095;
    uint8_t *code = (uint8_t *)jit_mem_pedir(cap);
    if (!code) return false;
    jit_buf jb = { code, 0, cap, false };
    jit_buf *j = &jb;
    jit_entrada(j);

    int snap_off = 32;
    int nctmp_off = snap_off + ri->n_nc * 32;
    int ysave_off = nctmp_off + ri->n_nc * 32;
    int frame_bytes = (ysave_off + 12 * 32 + 31) & ~31;

    jb_u8(j, 0x53); jb_u8(j, 0x55);
    jb_u8(j, 0x41); jb_u8(j, 0x54); jb_u8(j, 0x41); jb_u8(j, 0x55);
    jb_u8(j, 0x41); jb_u8(j, 0x56); jb_u8(j, 0x41); jb_u8(j, 0x57);
    jb_u8(j, 0x48); jb_u8(j, 0x89); jb_u8(j, 0xE5);
    jb_u8(j, 0x48); jb_u8(j, 0x83); jb_u8(j, 0xE4); jb_u8(j, 0xE0);
    jb_u8(j, 0x48); jb_u8(j, 0x81); jb_u8(j, 0xEC); jb_u32(j, (uint32_t)frame_bytes);

    jb_u8(j, 0x49); jb_u8(j, 0x89); jb_u8(j, 0xFE);
    jb_u8(j, 0x49); jb_u8(j, 0x89); jb_u8(j, 0xF7);
    jb_u8(j, 0x49); jb_u8(j, 0x89); jb_u8(j, 0xD4);
    jb_u8(j, 0x41); jb_u8(j, 0xBD); jb_u32(j, 0x0F);
    jb_u8(j, 0x31); jb_u8(j, 0xDB);
    jb_u8(j, 0x49); jb_u8(j, 0xB8); jb_u64(j, ri->repeat_count);
    jb_u8(j, 0x49); jb_u8(j, 0xB9); jb_u64(j, (uint64_t)(uintptr_t)&g_jit_consts);

    emit_vxorpd(j, 12, 12, 12);
    for (int r = 0; r < ri->R + ri->n_consts; r++) {
        if (loc[r] >= 0) emit_vmovupd_load(j, loc[r], 14, r * 32);
    }

    if (use_brent) {
        jb_u8(j, 0x31); jb_u8(j, 0xF6);
        jb_u8(j, 0xBF); jb_u32(j, 1);
        for (int k = 0; k < ri->n_nc; k++) {
            int s = ri->nc_slots[k];
            int ys = jit_load_reg(j, loc, s, 13);
            if (snap_ymm[k] >= 0) emit_vmovapd_rr(j, snap_ymm[k], ys);
            else emit_vmovapd_rsp_store(j, snap_off + k * 32, ys);
        }
    }

    bool nc_no_alias = true;
    for (int k = 0; k < ri->n_nc; k++) {
        int out_r = ri->out_regs[ri->nc_slots[k]];
        for (int m = 0; m < ri->n_nc; m++) {
            if (m != k && out_r == ri->nc_slots[m]) { nc_no_alias = false; break; }
        }
    }

    bool direct_cond_cmp = false;
    if (ri->n_cond_insns > 0) {
        const ir_insn *last_c = &ri->insns[ri->n_cond_insns - 1];
        if (last_c->dst == ri->cond_reg && (last_c->op == IR_LT || last_c->op == IR_EQ)) {
            bool used_in_body = false;
            for (int i = ri->n_cond_insns; i < ri->n_insns; i++) {
                if (ri->insns[i].a == ri->cond_reg || ri->insns[i].b == ri->cond_reg || ri->insns[i].c == ri->cond_reg) {
                    used_in_body = true; break;
                }
            }
            if (!used_in_body) direct_cond_cmp = true;
        }
    }

    size_t loop_top = j->len;
    int cond_emit_end = direct_cond_cmp ? (ri->n_cond_insns - 1) : ri->n_cond_insns;
    for (int i = 0; i < cond_emit_end; i++) emit_ir_insn_avx2(j, &ri->insns[i], loc);

    if (direct_cond_cmp) {
        const ir_insn *lc = &ri->insns[ri->n_cond_insns - 1];
        int ya = jit_load_reg(j, loc, lc->a, 14);
        int yb = jit_load_reg(j, loc, lc->b, 15);
        emit_vcmppd(j, 13, ya, yb, (lc->op == IR_LT) ? 1 : 0);
        emit_vmovmskpd(j, 13);
    } else {
        int ycond = jit_load_reg(j, loc, ri->cond_reg, 13);
        emit_vcmppd(j, 13, ycond, 12, 4);
        emit_vmovmskpd(j, 13);
    }
    jb_u8(j, 0xF7); jb_u8(j, 0xD0);
    jb_u8(j, 0x44); jb_u8(j, 0x21); jb_u8(j, 0xE8);
    jb_u8(j, 0x0F); jb_u8(j, 0x85); size_t jnz_exit_patch = j->len; jb_u32(j, 0);
    size_t after_exit_ret = j->len;

    for (int i = ri->n_cond_insns; i < ri->n_insns; i++) emit_ir_insn_avx2(j, &ri->insns[i], loc);

    if (nc_no_alias) {
        for (int k = 0; k < ri->n_nc; k++) {
            int s = ri->nc_slots[k];
            int ysrc = jit_load_reg(j, loc, ri->out_regs[s], 13);
            int ydst = jit_dst_reg(loc, s, 13);
            emit_vmovapd_rr(j, ydst, ysrc);
            jit_store_if_spill(j, loc, s, ydst);
        }
    } else {
        for (int k = 0; k < ri->n_nc; k++) {
            int s = ri->nc_slots[k];
            int ysrc = jit_load_reg(j, loc, ri->out_regs[s], 13);
            emit_vmovapd_rsp_store(j, nctmp_off + k * 32, ysrc);
        }
        for (int k = 0; k < ri->n_nc; k++) {
            int s = ri->nc_slots[k];
            int ydst = jit_dst_reg(loc, s, 13);
            emit_vmovapd_rsp_load(j, ydst, nctmp_off + k * 32);
            jit_store_if_spill(j, loc, s, ydst);
        }
    }

    size_t jnz_brent_patch = 0, after_brent_ret = 0;
    if (use_brent) {
        jb_u8(j, 0x48); jb_u8(j, 0xFF); jb_u8(j, 0xC6);
        jb_u8(j, 0x48); jb_u8(j, 0x83); jb_u8(j, 0xFB); jb_u8(j, 16);
        jb_u8(j, 0x7C); size_t jl_skip_brent = j->len; jb_u8(j, 0);

        emit_vbroadcast_r9_d8(j, 14, 16);
        emit_vbroadcast_r9_d8(j, 15, 8);
        for (int k = 0; k < ri->n_nc; k++) {
            int s = ri->nc_slots[k];
            int ys = jit_load_reg(j, loc, s, 13);
            /* VPCMPEQQ: igualdad de los 64 bits */
            if (snap_ymm[k] >= 0) vex_rr(j, 13, ys, snap_ymm[k], 2, 1, 0, 0x29);
            else vex_rsp_disp32(j, 13, ys, snap_off + k * 32, 2, 1, 0, 0x29);
            emit_vmovmskpd(j, 13);
            if (k == 0) { jb_u8(j, 0x89); jb_u8(j, 0xC1); }
            else { jb_u8(j, 0x21); jb_u8(j, 0xC1); }
        }
        jb_u8(j, 0x44); jb_u8(j, 0x85); jb_u8(j, 0xE9);
        jb_u8(j, 0x0F); jb_u8(j, 0x85); jnz_brent_patch = j->len; jb_u32(j, 0);
        after_brent_ret = j->len;

        jb_patch8(j, jl_skip_brent, (int64_t)j->len - (int64_t)(jl_skip_brent + 1));

        jb_u8(j, 0x48); jb_u8(j, 0x39); jb_u8(j, 0xFE);
        jb_u8(j, 0x75); size_t jne_snap = j->len; jb_u8(j, 0);
        for (int k = 0; k < ri->n_nc; k++) {
            int s = ri->nc_slots[k];
            int ys = jit_load_reg(j, loc, s, 13);
            if (snap_ymm[k] >= 0) emit_vmovapd_rr(j, snap_ymm[k], ys);
            else emit_vmovapd_rsp_store(j, snap_off + k * 32, ys);
        }
        jb_u8(j, 0x48); jb_u8(j, 0xD1); jb_u8(j, 0xE7);
        jb_u8(j, 0x31); jb_u8(j, 0xF6);
        jb_patch8(j, jne_snap, (int64_t)j->len - (int64_t)(jne_snap + 1));
    }

    jb_u8(j, 0x48); jb_u8(j, 0xFF); jb_u8(j, 0xC3);
    jb_u8(j, 0x4C); jb_u8(j, 0x39); jb_u8(j, 0xC3);
    jb_u8(j, 0x0F); jb_u8(j, 0x82);
    jb_u32(j, (uint32_t)(int32_t)((int64_t)loop_top - (int64_t)(j->len + 4)));

    jb_u8(j, 0x45); jb_u8(j, 0x85); jb_u8(j, 0xED);
    jb_u8(j, 0x0F); jb_u8(j, 0x84); size_t jz_done = j->len; jb_u32(j, 0);
    for (int r = 0; r < ri->K; r++) if (loc[r] >= 0) emit_vmovupd_store(j, 14, r * 32, loc[r]);
    jb_u8(j, 0x4C); jb_u8(j, 0x89); jb_u8(j, 0xE7);
    jb_u8(j, 0x4C); jb_u8(j, 0x89); jb_u8(j, 0xF6);
    jb_u8(j, 0x4C); jb_u8(j, 0x89); jb_u8(j, 0xFA);
    jb_u8(j, 0x44); jb_u8(j, 0x89); jb_u8(j, 0xE9);
    jb_u8(j, 0x4D); jb_u8(j, 0x89); jb_u8(j, 0xC0); /* mov r8, r8 (r8 is repeat_count) */
    jit_llama(j, (uintptr_t)jit_handle_exit4);

    size_t l_done = j->len;
    jb_patch32(j, jz_done, (int64_t)l_done - (int64_t)(jz_done + 4));
    JB_COD(j, "\xC5\xF8\x77");                                    /* vzeroupper */
    jb_u8(j, 0x48); jb_u8(j, 0x89); jb_u8(j, 0xEC);
    jb_u8(j, 0x41); jb_u8(j, 0x5F); jb_u8(j, 0x41); jb_u8(j, 0x5E);
    jb_u8(j, 0x41); jb_u8(j, 0x5D); jb_u8(j, 0x41); jb_u8(j, 0x5C);
    jb_u8(j, 0x5D); jb_u8(j, 0x5B); jb_u8(j, 0xC3);

    jb_patch32(j, jnz_exit_patch, (int64_t)j->len - (int64_t)(jnz_exit_patch + 4));
    jb_u8(j, 0x89); jb_u8(j, 0xC1);
    jb_u8(j, 0xF7); jb_u8(j, 0xD1);
    jb_u8(j, 0x41); jb_u8(j, 0x21); jb_u8(j, 0xCD);
    for (int y = 0; y < max_ymm_used; y++) emit_vmovapd_rsp_store(j, ysave_off + y * 32, y);
    for (int r = 0; r < ri->K; r++) if (loc[r] >= 0) emit_vmovupd_store(j, 14, r * 32, loc[r]);
    jb_u8(j, 0x48); jb_u8(j, 0x89); jb_u8(j, 0x74); jb_u8(j, 0x24); jb_u8(j, 8);
    jb_u8(j, 0x48); jb_u8(j, 0x89); jb_u8(j, 0x7C); jb_u8(j, 0x24); jb_u8(j, 16);
    jb_u8(j, 0x89); jb_u8(j, 0xC1);
    jb_u8(j, 0x4C); jb_u8(j, 0x89); jb_u8(j, 0xE7);
    jb_u8(j, 0x4C); jb_u8(j, 0x89); jb_u8(j, 0xF6);
    jb_u8(j, 0x4C); jb_u8(j, 0x89); jb_u8(j, 0xFA);
    jb_u8(j, 0x49); jb_u8(j, 0x89); jb_u8(j, 0xD8); /* mov r8, rbx (it) */
    jit_llama(j, (uintptr_t)jit_handle_exit4);
    jb_u8(j, 0x45); jb_u8(j, 0x85); jb_u8(j, 0xED);
    jb_u8(j, 0x0F); jb_u8(j, 0x84); jb_u32(j, (uint32_t)(int32_t)((int64_t)l_done - (int64_t)(j->len + 4)));
    jb_u8(j, 0x48); jb_u8(j, 0x8B); jb_u8(j, 0x74); jb_u8(j, 0x24); jb_u8(j, 8);
    jb_u8(j, 0x48); jb_u8(j, 0x8B); jb_u8(j, 0x7C); jb_u8(j, 0x24); jb_u8(j, 16);
    jb_u8(j, 0x49); jb_u8(j, 0xB8); jb_u64(j, ri->repeat_count);
    jb_u8(j, 0x49); jb_u8(j, 0xB9); jb_u64(j, (uint64_t)(uintptr_t)&g_jit_consts);
    for (int y = 0; y < max_ymm_used; y++) emit_vmovapd_rsp_load(j, y, ysave_off + y * 32);
    emit_vxorpd(j, 12, 12, 12);
    jb_u8(j, 0xE9); jb_u32(j, (uint32_t)(int32_t)((int64_t)after_exit_ret - (int64_t)(j->len + 4)));

    if (use_brent) {
        jb_patch32(j, jnz_brent_patch, (int64_t)j->len - (int64_t)(jnz_brent_patch + 4));
        jb_u8(j, 0x44); jb_u8(j, 0x21); jb_u8(j, 0xE9);
        for (int y = 0; y < max_ymm_used; y++) emit_vmovapd_rsp_store(j, ysave_off + y * 32, y);
        for (int r = 0; r < ri->R + ri->n_consts; r++) if (loc[r] >= 0) emit_vmovupd_store(j, 14, r * 32, loc[r]);
        jb_u8(j, 0x48); jb_u8(j, 0x89); jb_u8(j, 0x74); jb_u8(j, 0x24); jb_u8(j, 8);
        jb_u8(j, 0x48); jb_u8(j, 0x89); jb_u8(j, 0x7C); jb_u8(j, 0x24); jb_u8(j, 16);
        jb_u8(j, 0x45); jb_u8(j, 0xC1); jb_u8(j, 0xE5); jb_u8(j, 0x08);
        jb_u8(j, 0x44); jb_u8(j, 0x09); jb_u8(j, 0xE9);
        jb_u8(j, 0x4C); jb_u8(j, 0x89); jb_u8(j, 0xE7);
        jb_u8(j, 0x4C); jb_u8(j, 0x89); jb_u8(j, 0xF6);
        jb_u8(j, 0x4C); jb_u8(j, 0x89); jb_u8(j, 0xFA);
        jb_u8(j, 0x49); jb_u8(j, 0x89); jb_u8(j, 0xD8);
        jb_u8(j, 0x4C); jb_u8(j, 0x8B); jb_u8(j, 0x4C); jb_u8(j, 0x24); jb_u8(j, 8);
        jit_llama(j, (uintptr_t)jit_handle_brent4);
        jb_u8(j, 0x41); jb_u8(j, 0x89); jb_u8(j, 0xC5);
        jb_u8(j, 0x45); jb_u8(j, 0x85); jb_u8(j, 0xED);
        jb_u8(j, 0x0F); jb_u8(j, 0x84); jb_u32(j, (uint32_t)(int32_t)((int64_t)l_done - (int64_t)(j->len + 4)));
        jb_u8(j, 0x48); jb_u8(j, 0x8B); jb_u8(j, 0x74); jb_u8(j, 0x24); jb_u8(j, 8);
        jb_u8(j, 0x48); jb_u8(j, 0x8B); jb_u8(j, 0x7C); jb_u8(j, 0x24); jb_u8(j, 16);
        jb_u8(j, 0x49); jb_u8(j, 0xB8); jb_u64(j, ri->repeat_count);
        jb_u8(j, 0x49); jb_u8(j, 0xB9); jb_u64(j, (uint64_t)(uintptr_t)&g_jit_consts);
        for (int y = 0; y < max_ymm_used; y++) emit_vmovapd_rsp_load(j, y, ysave_off + y * 32);
        emit_vxorpd(j, 12, 12, 12);
        jb_u8(j, 0xE9); jb_u32(j, (uint32_t)(int32_t)((int64_t)after_brent_ret - (int64_t)(j->len + 4)));
    }

    if (j->err || !jit_mem_ejecutar(code, cap)) { jit_mem_soltar(code, cap); return false; }
    ri->jit_fn = (bp_jit_repeat4_fn)(uintptr_t)code;
    ri->jit_mem = code;
    ri->jit_size = cap;
    return true;
}
#elif BP_PS_HAVE_JIT_A64
static void jit_handle_exit2(const repeat_if_info *ri, const double (*reg2)[2], double (*out2)[2],
                             uint32_t exited, uint64_t it) {
    for (int l = 0; l < 2; l++) {
        if (exited & (1u << l)) {
            for (int j = 0; j < ri->K; j++) out2[j][l] = reg2[j][l];
            for (int c = 0; c < ri->n_cnt; c++) {
                int s = ri->cnt_slots[c];
                out2[s][l] = R2_CNT(reg2[s][l], it, ri->cnt_deltas[c]);
            }
        }
    }
}

static uint32_t jit_handle_brent2(const repeat_if_info *ri, const double (*reg2)[2], double (*out2)[2],
                                  uint32_t masks, uint64_t it, uint64_t brent_lam) {
    uint32_t bmask = masks & 0x3u;
    uint32_t active = (masks >> 8) & 0x3u;
    uint64_t rem = ri->repeat_count - 1ULL - it;
    uint64_t phase = rem % brent_lam;
    for (int l = 0; l < 2; l++) {
        if (!(bmask & (1u << l))) continue;
        double lreg[64];
        double next_nc[BP_PS_SLOT_MAX];
        for (int r = 0; r < ri->R + ri->n_consts; r++) lreg[r] = reg2[r][l];
        for (uint64_t p = 0; p < phase; p++) {
            exec_ir_range(ri->insns, R2_FASE0(ri), ri->n_insns, lreg);
            for (int j = 0; j < ri->n_nc; j++) {
                int s = ri->nc_slots[j];
                next_nc[s] = lreg[ri->out_regs[s]];
            }
            for (int j = 0; j < ri->n_nc; j++) {
                int s = ri->nc_slots[j];
                lreg[s] = next_nc[s];
            }
        }
        for (int j = 0; j < ri->n_cnt; j++) {
            int s = ri->cnt_slots[j];
            lreg[s] = R2_CNT(lreg[s], ri->repeat_count, ri->cnt_deltas[j]);
        }
        for (int j = 0; j < ri->K; j++) out2[j][l] = lreg[j];
    }
    return active & ~bmask;
}

typedef struct {
    double one[2];
    double tol[2];
    uint64_t bits[2];
} jit_const_pool_a64;

static const _Alignas(16) jit_const_pool_a64 g_jit_consts_a64 = {
    { 1.0, 1.0 },
    { 1e-13, 1e-13 },
    { 1ULL, 2ULL }
};

typedef struct { uint32_t *buf; size_t len, cap; bool err; } a64_buf;

/* comprobaciones de límites adaptadas de kret-pdf-engine arena-5f0974a (commit 5f0974a), © no0bie, AGPL-3.0-only, src/funciones/bp_ps.c. */
static void a64_emit(a64_buf *j, uint32_t insn) {
    if (j->err || j->len >= j->cap) { j->err = true; return; }
    j->buf[j->len++] = insn;
}
static void a64_patch_imm19(a64_buf *j, size_t idx, size_t target) {
    if (j->err || idx >= j->cap) { j->err = true; return; }
    int64_t d = (int64_t)target - (int64_t)idx;
    if (d < -262144 || d > 262143) { j->err = true; return; }
    j->buf[idx] |= ((uint32_t)(int32_t)d & 0x7FFFFu) << 5;
}
static void a64_patch_imm26(a64_buf *j, size_t idx, size_t target) {
    if (j->err || idx >= j->cap) { j->err = true; return; }
    int64_t d = (int64_t)target - (int64_t)idx;
    if (d < -33554432 || d > 33554431) { j->err = true; return; }
    j->buf[idx] |= ((uint32_t)(int32_t)d & 0x3FFFFFFu);
}

static void a64_mov_u64(a64_buf *j, int rd, uint64_t val) {
    a64_emit(j, 0xD2800000u | ((uint32_t)(val & 0xFFFFu) << 5) | (uint32_t)rd);
    if ((val >> 16) & 0xFFFFu)
        a64_emit(j, 0xF2A00000u | ((uint32_t)((val >> 16) & 0xFFFFu) << 5) | (uint32_t)rd);
    if ((val >> 32) & 0xFFFFu)
        a64_emit(j, 0xF2C00000u | ((uint32_t)((val >> 32) & 0xFFFFu) << 5) | (uint32_t)rd);
    if ((val >> 48) & 0xFFFFu)
        a64_emit(j, 0xF2E00000u | ((uint32_t)((val >> 48) & 0xFFFFu) << 5) | (uint32_t)rd);
}
static void a64_mov_x(a64_buf *j, int rd, int rm) { a64_emit(j, 0xAA0003E0u | ((uint32_t)rm << 16) | (uint32_t)rd); }
static void a64_ldr_q(a64_buf *j, int qt, int xn, int byte_off) {
    if (byte_off < 0 || (byte_off & 15) != 0 || (byte_off >> 4) > 4095) { j->err = true; return; }
    a64_emit(j, 0x3DC00000u | ((((uint32_t)byte_off >> 4) & 0xFFFu) << 10) | ((uint32_t)xn << 5) | (uint32_t)qt);
}
static void a64_str_q(a64_buf *j, int qt, int xn, int byte_off) {
    if (byte_off < 0 || (byte_off & 15) != 0 || (byte_off >> 4) > 4095) { j->err = true; return; }
    a64_emit(j, 0x3D800000u | ((((uint32_t)byte_off >> 4) & 0xFFFu) << 10) | ((uint32_t)xn << 5) | (uint32_t)qt);
}
static void a64_stp_x(a64_buf *j, int t1, int t2, int xn, int byte_off) {
    if ((byte_off & 7) != 0 || (byte_off >> 3) < -64 || (byte_off >> 3) > 63) { j->err = true; return; }
    a64_emit(j, 0xA9000000u | ((((uint32_t)(byte_off >> 3)) & 0x7Fu) << 15) | ((uint32_t)t2 << 10) | ((uint32_t)xn << 5) | (uint32_t)t1);
}
static void a64_ldp_x(a64_buf *j, int t1, int t2, int xn, int byte_off) {
    if ((byte_off & 7) != 0 || (byte_off >> 3) < -64 || (byte_off >> 3) > 63) { j->err = true; return; }
    a64_emit(j, 0xA9400000u | ((((uint32_t)(byte_off >> 3)) & 0x7Fu) << 15) | ((uint32_t)t2 << 10) | ((uint32_t)xn << 5) | (uint32_t)t1);
}
static void a64_stp_q(a64_buf *j, int t1, int t2, int xn, int byte_off) {
    if ((byte_off & 15) != 0 || (byte_off >> 4) < -64 || (byte_off >> 4) > 63) { j->err = true; return; }
    a64_emit(j, 0xAD000000u | ((((uint32_t)(byte_off >> 4)) & 0x7Fu) << 15) | ((uint32_t)t2 << 10) | ((uint32_t)xn << 5) | (uint32_t)t1);
}
static void a64_ldp_q(a64_buf *j, int t1, int t2, int xn, int byte_off) {
    if ((byte_off & 15) != 0 || (byte_off >> 4) < -64 || (byte_off >> 4) > 63) { j->err = true; return; }
    a64_emit(j, 0xAD400000u | ((((uint32_t)(byte_off >> 4)) & 0x7Fu) << 15) | ((uint32_t)t2 << 10) | ((uint32_t)xn << 5) | (uint32_t)t1);
}
static void a64_fadd(a64_buf *j, int d, int n, int m)  { a64_emit(j, 0x4E60D400u | ((uint32_t)m << 16) | ((uint32_t)n << 5) | (uint32_t)d); }
static void a64_fsub(a64_buf *j, int d, int n, int m)  { a64_emit(j, 0x4EE0D400u | ((uint32_t)m << 16) | ((uint32_t)n << 5) | (uint32_t)d); }
static void a64_fmul(a64_buf *j, int d, int n, int m)  { a64_emit(j, 0x6E60DC00u | ((uint32_t)m << 16) | ((uint32_t)n << 5) | (uint32_t)d); }
static void a64_fdiv(a64_buf *j, int d, int n, int m)  { a64_emit(j, 0x6E60FC00u | ((uint32_t)m << 16) | ((uint32_t)n << 5) | (uint32_t)d); }
static void a64_fneg(a64_buf *j, int d, int n)         { a64_emit(j, 0x6EE0F800u | ((uint32_t)n << 5) | (uint32_t)d); }
static void a64_fabs(a64_buf *j, int d, int n)         { a64_emit(j, 0x4EE0F800u | ((uint32_t)n << 5) | (uint32_t)d); }
static void a64_fsqrt(a64_buf *j, int d, int n)        { a64_emit(j, 0x6EE1F800u | ((uint32_t)n << 5) | (uint32_t)d); }
static void a64_fcmeq(a64_buf *j, int d, int n, int m) { a64_emit(j, 0x4E60E400u | ((uint32_t)m << 16) | ((uint32_t)n << 5) | (uint32_t)d); }
static void a64_fcmge(a64_buf *j, int d, int n, int m) { a64_emit(j, 0x6E60E400u | ((uint32_t)m << 16) | ((uint32_t)n << 5) | (uint32_t)d); }
static void a64_fcmgt(a64_buf *j, int d, int n, int m) { a64_emit(j, 0x6EE0E400u | ((uint32_t)m << 16) | ((uint32_t)n << 5) | (uint32_t)d); }
static void a64_andv(a64_buf *j, int d, int n, int m)  { a64_emit(j, 0x4E201C00u | ((uint32_t)m << 16) | ((uint32_t)n << 5) | (uint32_t)d); }
static void a64_bicv(a64_buf *j, int d, int n, int m)  { a64_emit(j, 0x4E601C00u | ((uint32_t)m << 16) | ((uint32_t)n << 5) | (uint32_t)d); }
static void a64_orrv(a64_buf *j, int d, int n, int m)  { a64_emit(j, 0x4EA01C00u | ((uint32_t)m << 16) | ((uint32_t)n << 5) | (uint32_t)d); }
static void a64_eorv(a64_buf *j, int d, int n, int m)  { a64_emit(j, 0x6E201C00u | ((uint32_t)m << 16) | ((uint32_t)n << 5) | (uint32_t)d); }
static void a64_bslv(a64_buf *j, int d, int n, int m)  { a64_emit(j, 0x6E601C00u | ((uint32_t)m << 16) | ((uint32_t)n << 5) | (uint32_t)d); }
static void a64_vmov(a64_buf *j, int d, int n)         { if (d != n) a64_orrv(j, d, n, n); }
static void a64_addp_2d(a64_buf *j, int d, int n)      { a64_emit(j, 0x5EF1B800u | ((uint32_t)n << 5) | (uint32_t)d); }
static void a64_fmov_ws(a64_buf *j, int wd, int sn)    { a64_emit(j, 0x1E260000u | ((uint32_t)sn << 5) | (uint32_t)wd); }

static bool jit_op_supported_a64(ir_op op) {
    switch (op) {
        case IR_NEG: case IR_ABS: case IR_SQRT: case IR_ADD: case IR_SUB:
        case IR_MUL: case IR_DIV: case IR_EQ: case IR_LT: case IR_LE: case IR_LNOT:
        case IR_LAND: case IR_LOR: case IR_LXOR: case IR_SELECT:
            return true;
        default: return false;
    }
}

static int a64_load_reg(a64_buf *j, const int *loc, int r, int scratch) {
    if (loc[r] >= 0) return loc[r];
    a64_ldr_q(j, scratch, 19, r * 16);
    return scratch;
}
static int a64_dst_reg(const int *loc, int r, int scratch) {
    return (loc[r] >= 0) ? loc[r] : scratch;
}
static void a64_store_if_spill(a64_buf *j, const int *loc, int r, int vreg) {
    if (loc[r] < 0) a64_str_q(j, vreg, 19, r * 16);
}

static void emit_ir_insn_a64(a64_buf *j, const ir_insn *in, const int *loc) {
    int vd = a64_dst_reg(loc, in->dst, 29);
    int va = a64_load_reg(j, loc, in->a, 29);
    int vb = 0;
    if (in->op >= IR_ADD && in->op != IR_LNOT) vb = a64_load_reg(j, loc, in->b, 30);
    switch (in->op) {
        case IR_ADD: a64_fadd(j, vd, va, vb); break;
        case IR_SUB: a64_fsub(j, vd, va, vb); break;
        case IR_MUL: a64_fmul(j, vd, va, vb); break;
        case IR_DIV:
            a64_fdiv(j, 31, va, vb);
            a64_fcmeq(j, 30, vb, 26);
            a64_bicv(j, vd, 31, 30);
            break;
        case IR_NEG:  a64_fneg(j, vd, va); break;
        case IR_ABS:  a64_fabs(j, vd, va); break;
        case IR_SQRT:
            /* sqrt(a) si a >= 0 (también -0, que da -0); si no, +0 */
            a64_fcmge(j, 30, va, 26);
            a64_fsqrt(j, 29, va);
            a64_andv(j, vd, 29, 30);
            break;
        case IR_LT:
            a64_fcmgt(j, 29, vb, va);
            a64_andv(j, vd, 29, 27);
            break;
        case IR_LE:
            a64_fcmge(j, 29, vb, va);
            a64_andv(j, vd, 29, 27);
            break;
        case IR_EQ:
            a64_fcmeq(j, 29, va, vb);
            a64_andv(j, vd, 29, 27);
            break;
        case IR_LNOT:
            a64_fcmeq(j, 29, va, 26);
            a64_andv(j, vd, 29, 27);
            break;
        case IR_LAND:
            a64_fcmeq(j, 29, va, 26);
            a64_fcmeq(j, 30, vb, 26);
            a64_orrv(j, 29, 29, 30);
            a64_bicv(j, vd, 27, 29);
            break;
        case IR_LOR:
            a64_fcmeq(j, 29, va, 26);
            a64_fcmeq(j, 30, vb, 26);
            a64_andv(j, 29, 29, 30);
            a64_bicv(j, vd, 27, 29);
            break;
        case IR_LXOR:
            a64_fcmeq(j, 29, va, 26);
            a64_fcmeq(j, 30, vb, 26);
            a64_eorv(j, 29, 29, 30);
            a64_andv(j, vd, 29, 27);
            break;
        case IR_SELECT: {
            int vc = a64_load_reg(j, loc, in->c, 31);
            a64_fcmeq(j, 29, va, 26); /* ~0 where a==0 (select c), 0 where a!=0 (select b) */
            a64_bslv(j, 29, vc, vb);
            a64_vmov(j, vd, 29);
            break;
        }
        default: break;
    }
    a64_store_if_spill(j, loc, in->dst, vd);
}

static bool jit_compile_repeat2_a64(repeat_if_info *ri) {
    if (ri->total_regs > 64 || ri->n_nc == 0 || ri->repeat_count == 0) return false;
    for (int i = 0; i < ri->n_insns; i++) if (!jit_op_supported_a64(ri->insns[i].op)) return false;

    int loc[64];
    for (int r = 0; r < 64; r++) loc[r] = -1;
    int first_use[64], last_use[64];
    bool live_loop[64] = {0};
    bool is_pure_cnt[64] = {0};
    for (int c = 0; c < ri->n_cnt; c++) is_pure_cnt[ri->cnt_slots[c]] = true;
    for (int r = 0; r < ri->total_regs; r++) { first_use[r] = 100000; last_use[r] = -1; }
    for (int r = 0; r < ri->R; r++) if (!is_pure_cnt[r]) live_loop[r] = true;
    for (int j = 0; j < ri->n_nc; j++) live_loop[ri->out_regs[ri->nc_slots[j]]] = true;
    for (int i = 0; i < ri->n_insns; i++) {
        const ir_insn *in = &ri->insns[i];
        int ops[4] = { in->dst, in->a, in->b, in->c };
        int nops = (in->op == IR_SELECT) ? 4 : ((in->op >= IR_ADD && in->op != IR_LNOT) ? 3 : 2);
        for (int k = 0; k < nops; k++) {
            int r = ops[k];
            if (r < ri->R && is_pure_cnt[r]) live_loop[r] = true;
            if (r >= ri->R && r < ri->R + ri->n_consts) live_loop[r] = true;
            if (i < first_use[r]) first_use[r] = i;
            if (i > last_use[r]) last_use[r] = i;
        }
    }
    if (ri->cond_reg >= 0 && ri->n_cond_insns - 1 > last_use[ri->cond_reg]) last_use[ri->cond_reg] = ri->n_cond_insns - 1;
    /* Las salidas se copian al estado después de la última instrucción: hasta entonces su registro no se
     * puede dar a otro temporal (si no, un temporal posterior, como la condición de un if anidado, las pisa). */
    for (int k = 0; k < ri->n_nc; k++) {
        int r = ri->out_regs[ri->nc_slots[k]];
        if (r >= ri->R + ri->n_consts) last_use[r] = ri->n_insns;
    }

    /* v0..v24 available for IR regs + Brent snapshots (v25={1,2}, v26=0, v27=1, v28=1e-13, v29..v31 scratch) */
    bool use_brent = (ri->n_cnt > 0 && ri->repeat_count >= 64);
    int ir_v_cap = 25;
    if (use_brent) {
        int want_snap = ri->n_nc < 4 ? ri->n_nc : 4;
        ir_v_cap = 25 - want_snap;
    }

    int next_v = 0;
    for (int r = 0; r < ri->R + ri->n_consts && next_v < ir_v_cap; r++) if (live_loop[r]) loc[r] = next_v++;
    int reg_busy_until[25];
    for (int v = 0; v < 25; v++) reg_busy_until[v] = (v < next_v) ? 100000 : -1;
    for (int r = ri->R + ri->n_consts; r < ri->total_regs; r++) {
        if (last_use[r] < 0) continue;
        for (int v = next_v; v < ir_v_cap; v++) {
            if (reg_busy_until[v] < first_use[r]) { loc[r] = v; reg_busy_until[v] = last_use[r]; break; }
        }
    }
    int max_v_used = next_v;
    for (int r = 0; r < ri->total_regs; r++) if (loc[r] >= max_v_used) max_v_used = loc[r] + 1;

    int snap_v[BP_PS_SLOT_MAX];
    for (int k = 0; k < ri->n_nc; k++) snap_v[k] = -1;
    if (use_brent) {
        for (int k = 0; k < ri->n_nc; k++) {
            if (max_v_used < 25) snap_v[k] = max_v_used++;
        }
    }

    int qsave_off = 224;
    int snap_off = qsave_off + max_v_used * 16;
    int nctmp_off = snap_off + ri->n_nc * 16;
    int frame_bytes = (nctmp_off + ri->n_nc * 16 + 15) & ~15;
    if (frame_bytes > 4080) return false;

    size_t cap = ((size_t)ri->n_insns * 32u + 4096u + 4095u) & ~(size_t)4095u;
#ifdef __APPLE__
    void *code = mmap(NULL, cap, PROT_READ | PROT_WRITE | PROT_EXEC,
                      MAP_PRIVATE | MAP_ANON | MAP_JIT, -1, 0);
#else
    void *code = mmap(NULL, cap, PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
#endif
    if (code == MAP_FAILED) return false;

#ifdef __APPLE__
    pthread_jit_write_protect_np(0);
#endif
    a64_buf jb = { (uint32_t *)code, 0, cap / sizeof(uint32_t), false };
    a64_buf *j = &jb;

    /* Prologue: sub sp, sp, #frame_bytes; save x19..x30 and q8..q15 */
    a64_emit(j, 0xD1000000u | (((uint32_t)frame_bytes & 0xFFFu) << 10) | (31u << 5) | 31u);
    a64_stp_x(j, 19, 20, 31, 0);
    a64_stp_x(j, 21, 22, 31, 16);
    a64_stp_x(j, 23, 24, 31, 32);
    a64_stp_x(j, 25, 26, 31, 48);
    a64_stp_x(j, 27, 28, 31, 64);
    a64_stp_x(j, 29, 30, 31, 80);
    a64_stp_q(j, 8, 9, 31, 96);
    a64_stp_q(j, 10, 11, 31, 128);
    a64_stp_q(j, 12, 13, 31, 160);
    a64_stp_q(j, 14, 15, 31, 192);

    a64_mov_x(j, 19, 0); /* x19 = reg2 */
    a64_mov_x(j, 20, 1); /* x20 = out2 */
    a64_mov_x(j, 21, 2); /* x21 = ri */
    a64_mov_u64(j, 22, 0ULL); /* x22 = it */
    a64_mov_u64(j, 23, ri->repeat_count); /* x23 = rep */
    a64_mov_u64(j, 24, 3ULL); /* x24 = active (0x3) */
    a64_mov_u64(j, 27, (uint64_t)(uintptr_t)&g_jit_consts_a64);

    /* Load fixed SIMD constants */
    a64_ldr_q(j, 27, 27, 0);   /* v27 = {1.0, 1.0} */
    a64_ldr_q(j, 28, 27, 16);  /* v28 = {1e-13, 1e-13} */
    a64_ldr_q(j, 25, 27, 32);  /* v25 = {1ULL, 2ULL} */
    a64_eorv(j, 26, 26, 26);   /* v26 = {0.0, 0.0} */

    for (int r = 0; r < ri->R + ri->n_consts; r++) {
        if (loc[r] >= 0) a64_ldr_q(j, loc[r], 19, r * 16);
    }

    if (use_brent) {
        a64_mov_u64(j, 25, 1ULL); /* brent_power = 1 */
        a64_mov_u64(j, 26, 0ULL); /* brent_lam = 0 */
        for (int k = 0; k < ri->n_nc; k++) {
            int s = ri->nc_slots[k];
            int vs = a64_load_reg(j, loc, s, 29);
            if (snap_v[k] >= 0) a64_vmov(j, snap_v[k], vs);
            else a64_str_q(j, vs, 31, snap_off + k * 16);
        }
    }

    bool nc_no_alias = true;
    for (int k = 0; k < ri->n_nc; k++) {
        int out_r = ri->out_regs[ri->nc_slots[k]];
        for (int m = 0; m < ri->n_nc; m++) {
            if (m != k && out_r == ri->nc_slots[m]) { nc_no_alias = false; break; }
        }
    }

    bool direct_cond_cmp = false;
    if (ri->n_cond_insns > 0) {
        const ir_insn *last_c = &ri->insns[ri->n_cond_insns - 1];
        if (last_c->dst == ri->cond_reg && (last_c->op == IR_LT || last_c->op == IR_EQ)) {
            bool used_in_body = false;
            for (int i = ri->n_cond_insns; i < ri->n_insns; i++) {
                if (ri->insns[i].a == ri->cond_reg || ri->insns[i].b == ri->cond_reg || ri->insns[i].c == ri->cond_reg) {
                    used_in_body = true; break;
                }
            }
            if (!used_in_body) direct_cond_cmp = true;
        }
    }

    size_t loop_top = j->len;
    int cond_emit_end = direct_cond_cmp ? (ri->n_cond_insns - 1) : ri->n_cond_insns;
    for (int i = 0; i < cond_emit_end; i++) emit_ir_insn_a64(j, &ri->insns[i], loc);

    if (direct_cond_cmp) {
        const ir_insn *lc = &ri->insns[ri->n_cond_insns - 1];
        int va = a64_load_reg(j, loc, lc->a, 29);
        int vb = a64_load_reg(j, loc, lc->b, 30);
        if (lc->op == IR_LT) a64_fcmgt(j, 29, vb, va); /* ~0 where a < b (continue) */
        else                 a64_fcmeq(j, 29, va, vb); /* ~0 where a == b (continue) */
        a64_bicv(j, 29, 25, 29); /* {1, 2} & ~continue = exited bitmask */
    } else {
        int vc = a64_load_reg(j, loc, ri->cond_reg, 29);
        a64_fcmeq(j, 29, vc, 26); /* ~0 where cond == 0 (exited) */
        a64_andv(j, 29, 29, 25);  /* {1, 2} & exited */
    }
    a64_addp_2d(j, 29, 29);
    a64_fmov_ws(j, 9, 29);                        /* w9 = raw_exited */
    a64_emit(j, 0x0A000000u | (9u << 16) | (24u << 5) | 10u); /* and w10, w24, w9 */
    size_t cbnz_exit_idx = j->len;
    a64_emit(j, 0x35000000u | 10u);               /* cbnz w10, slow_exit */
    size_t after_exit_ret = j->len;

    for (int i = ri->n_cond_insns; i < ri->n_insns; i++) emit_ir_insn_a64(j, &ri->insns[i], loc);

    if (nc_no_alias) {
        for (int k = 0; k < ri->n_nc; k++) {
            int s = ri->nc_slots[k];
            int vsrc = a64_load_reg(j, loc, ri->out_regs[s], 29);
            int vdst = a64_dst_reg(loc, s, 29);
            a64_vmov(j, vdst, vsrc);
            a64_store_if_spill(j, loc, s, vdst);
        }
    } else {
        for (int k = 0; k < ri->n_nc; k++) {
            int s = ri->nc_slots[k];
            int vsrc = a64_load_reg(j, loc, ri->out_regs[s], 29);
            a64_str_q(j, vsrc, 31, nctmp_off + k * 16);
        }
        for (int k = 0; k < ri->n_nc; k++) {
            int s = ri->nc_slots[k];
            int vdst = a64_dst_reg(loc, s, 29);
            a64_ldr_q(j, vdst, 31, nctmp_off + k * 16);
            a64_store_if_spill(j, loc, s, vdst);
        }
    }

    size_t cbnz_brent_idx = 0, after_brent_ret = 0;
    if (use_brent) {
        a64_emit(j, 0x91000400u | (26u << 5) | 26u); /* add x26, x26, #1 */
        a64_emit(j, 0xF100001Fu | (16u << 10) | (22u << 5)); /* cmp x22, #16 */
        size_t blo_skip_brent = j->len;
        a64_emit(j, 0x54000003u); /* b.lo skip_brent */

        for (int k = 0; k < ri->n_nc; k++) {
            int s = ri->nc_slots[k];
            int vs = a64_load_reg(j, loc, s, 29);
            int vsnap = snap_v[k];
            if (vsnap < 0) { a64_ldr_q(j, 31, 31, snap_off + k * 16); vsnap = 31; }
#if defined(KRIPTA_R2_BRENT)
            /* CMEQ .2D: igualdad de los 64 bits */
            a64_emit(j, 0x6EE08C00u | ((uint32_t)vsnap << 16) | ((uint32_t)vs << 5) | 29u);
#else
            a64_fsub(j, 29, vs, vsnap);
            a64_fabs(j, 29, 29);
            a64_fcmge(j, 29, 28, 29); /* 1e-13 >= |diff| */
#endif
            if (k == 0) a64_vmov(j, 30, 29);
            else        a64_andv(j, 30, 30, 29);
        }
        a64_andv(j, 30, 30, 25);
        a64_addp_2d(j, 30, 30);
        a64_fmov_ws(j, 9, 30);
        a64_emit(j, 0x0A000000u | (9u << 16) | (24u << 5) | 10u); /* and w10, w24, w9 */
        cbnz_brent_idx = j->len;
        a64_emit(j, 0x35000000u | 10u); /* cbnz w10, slow_brent */
        after_brent_ret = j->len;

        a64_patch_imm19(j, blo_skip_brent, j->len);

        a64_emit(j, 0xEB00001Fu | (25u << 16) | (26u << 5)); /* cmp x26, x25 */
        size_t bne_snap = j->len;
        a64_emit(j, 0x54000001u); /* b.ne skip_snap */
        for (int k = 0; k < ri->n_nc; k++) {
            int s = ri->nc_slots[k];
            int vs = a64_load_reg(j, loc, s, 29);
            if (snap_v[k] >= 0) a64_vmov(j, snap_v[k], vs);
            else a64_str_q(j, vs, 31, snap_off + k * 16);
        }
        a64_emit(j, 0xD37FF800u | (25u << 5) | 25u); /* lsl x25, x25, #1 */
        a64_mov_u64(j, 26, 0ULL);                     /* brent_lam = 0 */
        a64_patch_imm19(j, bne_snap, j->len);
    }

    a64_emit(j, 0x91000400u | (22u << 5) | 22u);             /* add x22, x22, #1 */
    a64_emit(j, 0xEB00001Fu | (23u << 16) | (22u << 5));     /* cmp x22, x23 */
    size_t blo_loop = j->len;
    a64_emit(j, 0x54000003u);                                 /* b.lo loop_top */
    a64_patch_imm19(j, blo_loop, loop_top);

    /* Normal loop end: flush remaining active lanes */
    size_t cbz_done = j->len;
    a64_emit(j, 0x34000000u | 24u);                           /* cbz w24, l_done */
    for (int r = 0; r < ri->K; r++) if (loc[r] >= 0) a64_str_q(j, loc[r], 19, r * 16);
    a64_mov_x(j, 0, 21);
    a64_mov_x(j, 1, 19);
    a64_mov_x(j, 2, 20);
    a64_mov_x(j, 3, 24);
    a64_mov_x(j, 4, 23);
    a64_mov_u64(j, 9, (uint64_t)(uintptr_t)jit_handle_exit2);
    a64_emit(j, 0xD63F0000u | (9u << 5));                     /* blr x9 */

    size_t l_done = j->len;
    a64_patch_imm19(j, cbz_done, l_done);
    a64_ldp_q(j, 14, 15, 31, 192);
    a64_ldp_q(j, 12, 13, 31, 160);
    a64_ldp_q(j, 10, 11, 31, 128);
    a64_ldp_q(j, 8, 9, 31, 96);
    a64_ldp_x(j, 29, 30, 31, 80);
    a64_ldp_x(j, 27, 28, 31, 64);
    a64_ldp_x(j, 25, 26, 31, 48);
    a64_ldp_x(j, 23, 24, 31, 32);
    a64_ldp_x(j, 21, 22, 31, 16);
    a64_ldp_x(j, 19, 20, 31, 0);
    a64_emit(j, 0x91000000u | (((uint32_t)frame_bytes & 0xFFFu) << 10) | (31u << 5) | 31u);
    a64_emit(j, 0xD65F03C0u);                                 /* ret */

    /* Cold path: slow_exit (w10 = exited, w24 = active) */
    a64_patch_imm19(j, cbnz_exit_idx, j->len);
    a64_emit(j, 0x0A200000u | (10u << 16) | (24u << 5) | 24u); /* bic w24, w24, w10 */
    for (int v = 0; v < max_v_used; v++) a64_str_q(j, v, 31, qsave_off + v * 16);
    for (int r = 0; r < ri->K; r++) if (loc[r] >= 0) a64_str_q(j, loc[r], 19, r * 16);
    a64_mov_x(j, 0, 21);
    a64_mov_x(j, 1, 19);
    a64_mov_x(j, 2, 20);
    a64_mov_x(j, 3, 10);
    a64_mov_x(j, 4, 22);
    a64_mov_u64(j, 9, (uint64_t)(uintptr_t)jit_handle_exit2);
    a64_emit(j, 0xD63F0000u | (9u << 5));
    size_t cbz_exit_done = j->len;
    a64_emit(j, 0x34000000u | 24u);                           /* cbz w24, l_done */
    a64_patch_imm19(j, cbz_exit_done, l_done);
    for (int v = 0; v < max_v_used; v++) a64_ldr_q(j, v, 31, qsave_off + v * 16);
    a64_ldr_q(j, 27, 27, 0);
    a64_ldr_q(j, 28, 27, 16);
    a64_ldr_q(j, 25, 27, 32);
    a64_eorv(j, 26, 26, 26);
    size_t b_exit_ret = j->len;
    a64_emit(j, 0x14000000u);
    a64_patch_imm26(j, b_exit_ret, after_exit_ret);

    /* Cold path: slow_brent (w10 = bmask, w24 = active) */
    if (use_brent) {
        a64_patch_imm19(j, cbnz_brent_idx, j->len);
        for (int v = 0; v < max_v_used; v++) a64_str_q(j, v, 31, qsave_off + v * 16);
        for (int r = 0; r < ri->R + ri->n_consts; r++) if (loc[r] >= 0) a64_str_q(j, loc[r], 19, r * 16);
        a64_emit(j, 0x2A000000u | (24u << 16) | (8u << 10) | (10u << 5) | 10u); /* orr w10, w10, w24, lsl #8 */
        a64_mov_x(j, 0, 21);
        a64_mov_x(j, 1, 19);
        a64_mov_x(j, 2, 20);
        a64_mov_x(j, 3, 10);
        a64_mov_x(j, 4, 22);
        a64_mov_x(j, 5, 26);
        a64_mov_u64(j, 9, (uint64_t)(uintptr_t)jit_handle_brent2);
        a64_emit(j, 0xD63F0000u | (9u << 5));
        a64_mov_x(j, 24, 0);
        size_t cbz_brent_done = j->len;
        a64_emit(j, 0x34000000u | 24u);
        a64_patch_imm19(j, cbz_brent_done, l_done);
        for (int v = 0; v < max_v_used; v++) a64_ldr_q(j, v, 31, qsave_off + v * 16);
        a64_ldr_q(j, 27, 27, 0);
        a64_ldr_q(j, 28, 27, 16);
        a64_ldr_q(j, 25, 27, 32);
        a64_eorv(j, 26, 26, 26);
        size_t b_brent_ret = j->len;
        a64_emit(j, 0x14000000u);
        a64_patch_imm26(j, b_brent_ret, after_brent_ret);
    }

#ifdef __APPLE__
    pthread_jit_write_protect_np(1);
    if (j->err) { munmap(code, cap); return false; }
    sys_icache_invalidate(code, j->len * sizeof(uint32_t));
#else
    if (j->err || mprotect(code, cap, PROT_READ | PROT_EXEC) != 0) { munmap(code, cap); return false; }
    __builtin___clear_cache((char *)code, (char *)code + j->len * sizeof(uint32_t));
#endif
    ri->jit_fn = (bp_jit_repeat2_fn)(uintptr_t)code;
    ri->jit_mem = code;
    ri->jit_size = cap;
    return true;
}
#endif /* BP_PS_HAVE_JIT_X64, BP_PS_HAVE_JIT_A64 */

/* Los vectores, por dirección: la llama la copia AVX2 de ps_prog_exec4, que por valor los pasaría de otra manera. */
BP_X86_FIRMA static void exec_ir4_slow_val(ir_op op, const v4d *pa, const v4d *pb, v4d *pd) {
    const v4d a = *pa, b = *pb;
    v4d d = {0, 0, 0, 0};
    switch (op) {
        case IR_SIN:      for (int l = 0; l < 4; l++) d[l] = sin(a[l] * BP_PS_DEG_TO_RAD); break;
        case IR_COS:      for (int l = 0; l < 4; l++) d[l] = cos(a[l] * BP_PS_DEG_TO_RAD); break;
        case IR_EXP:      for (int l = 0; l < 4; l++) d[l] = pow(a[l], b[l]); break;
        case IR_LN:       for (int l = 0; l < 4; l++) d[l] = (a[l] > 0.0) ? log(a[l]) : 0.0; break;
        case IR_LOG:      for (int l = 0; l < 4; l++) d[l] = (a[l] > 0.0) ? log10(a[l]) : 0.0; break;
        case IR_FLOOR:    for (int l = 0; l < 4; l++) d[l] = floor(a[l]); break;
        case IR_CEIL:     for (int l = 0; l < 4; l++) d[l] = ceil(a[l]); break;
        case IR_ROUND:    for (int l = 0; l < 4; l++) d[l] = ps_round_val(a[l]); break;
        case IR_TRUNC:    for (int l = 0; l < 4; l++) d[l] = trunc(a[l]); break;
        case IR_CVI:      for (int l = 0; l < 4; l++) d[l] = trunc(a[l]); break;
        case IR_IDIV:     for (int l = 0; l < 4; l++) d[l] = ps_idiv(a[l], b[l]); break;
        case IR_MOD:      for (int l = 0; l < 4; l++) d[l] = ps_mod(a[l], b[l]); break;
        case IR_ATAN:     for (int l = 0; l < 4; l++) d[l] = ps_atan_deg(a[l], b[l]); break;
        case IR_BNOT:     for (int l = 0; l < 4; l++) d[l] = (double)(~ps_i32(a[l])); break;
        case IR_BAND:     for (int l = 0; l < 4; l++) d[l] = (double)(ps_i32(a[l]) & ps_i32(b[l])); break;
        case IR_BOR:      for (int l = 0; l < 4; l++) d[l] = (double)(ps_i32(a[l]) | ps_i32(b[l])); break;
        case IR_BXOR:     for (int l = 0; l < 4; l++) d[l] = (double)(ps_i32(a[l]) ^ ps_i32(b[l])); break;
        case IR_BITSHIFT: for (int l = 0; l < 4; l++) d[l] = ps_bitshift_val(a[l], b[l]); break;
        default: break;
    }
    *pd = d;
}

static inline void exec_ir4_range(const ir_insn * restrict insns, int start, int end, v4d * restrict reg) {
    for (int i = start; i < end; i++) {
        const ir_insn in = insns[i];
        v4d a = reg[in.a];
        v4d b = reg[in.b];
        switch (in.op) {
            case IR_NEG:    reg[in.dst] = -a; break;
            case IR_ABS:    for (int l = 0; l < 4; l++) reg[in.dst][l] = fabs(a[l]); break;
            case IR_SQRT:   for (int l = 0; l < 4; l++) reg[in.dst][l] = (a[l] >= 0.0) ? sqrt(a[l]) : 0.0; break;
            case IR_ADD:    reg[in.dst] = a + b; break;
            case IR_SUB:    reg[in.dst] = a - b; break;
            case IR_MUL:    reg[in.dst] = a * b; break;
            case IR_DIV:    for (int l = 0; l < 4; l++) reg[in.dst][l] = ps_div(a[l], b[l]); break;
            case IR_EQ:     for (int l = 0; l < 4; l++) reg[in.dst][l] = (a[l] == b[l]) ? 1.0 : 0.0; break;
            case IR_LT:     for (int l = 0; l < 4; l++) reg[in.dst][l] = (a[l] < b[l]) ? 1.0 : 0.0; break;
            case IR_LE:     for (int l = 0; l < 4; l++) reg[in.dst][l] = (a[l] <= b[l]) ? 1.0 : 0.0; break;
            case IR_LNOT:   for (int l = 0; l < 4; l++) reg[in.dst][l] = (a[l] == 0.0) ? 1.0 : 0.0; break;
            case IR_LAND:   for (int l = 0; l < 4; l++) reg[in.dst][l] = (a[l] != 0.0 && b[l] != 0.0) ? 1.0 : 0.0; break;
            case IR_LOR:    for (int l = 0; l < 4; l++) reg[in.dst][l] = (a[l] != 0.0 || b[l] != 0.0) ? 1.0 : 0.0; break;
            case IR_LXOR:   for (int l = 0; l < 4; l++) reg[in.dst][l] = ((a[l] != 0.0) != (b[l] != 0.0)) ? 1.0 : 0.0; break;
            case IR_SELECT: {
                v4d c = reg[in.c];
                for (int l = 0; l < 4; l++) reg[in.dst][l] = (a[l] != 0.0) ? b[l] : c[l];
                break;
            }
            default:        exec_ir4_slow_val(in.op, &a, &b, &reg[in.dst]); break;
        }
    }
}

static void exec_repeat_if4(const repeat_if_info *ri, v4d *stack4, uint8_t (*is_bool4)[4], int sp) {
    int base = sp - 1;
    if (ri->total_regs > 64) {
        for (int l = 0; l < 4; l++) {
            double ls[BP_PS_STACK_MAX];
            uint8_t lb[BP_PS_STACK_MAX];
            for (int k = 0; k < sp; k++) { ls[k] = stack4[k][l]; lb[k] = is_bool4[k][l]; }
            exec_repeat_if(ri, ls, lb, sp);
            for (int j = 0; j < ri->K; j++) {
                stack4[base - j][l] = ls[base - j];
                is_bool4[base - j][l] = lb[base - j];
            }
        }
        return;
    }

    _Alignas(32) v4d reg[64];
    _Alignas(32) v4d out_slots[BP_PS_SLOT_MAX];
    for (int j = 0; j < ri->R; j++) reg[j] = stack4[base - j];
    for (int j = 0; j < ri->n_consts; j++) {
        double c = ri->consts[j];
        reg[ri->R + j] = (v4d){c, c, c, c};
    }

#if BP_PS_HAVE_JIT_X64
    if (ri->jit_fn) {
        ri->jit_fn(reg, out_slots, ri);
        for (int j = 0; j < ri->K; j++) {
            stack4[base - j] = out_slots[j];
            uint8_t b = ri->out_is_bool[j] ? 1 : 0;
            for (int l = 0; l < 4; l++) is_bool4[base - j][l] = b;
        }
        return;
    }
#elif BP_PS_HAVE_JIT_A64
    if (ri->jit_fn) {
        _Alignas(16) double reg2[64][2];
        _Alignas(16) double out2[BP_PS_SLOT_MAX][2];
        for (int half = 0; half < 2; half++) {
            int l0 = half * 2;
            for (int r = 0; r < ri->R + ri->n_consts; r++) {
                reg2[r][0] = reg[r][l0];
                reg2[r][1] = reg[r][l0 + 1];
            }
            ri->jit_fn(reg2, out2, ri);
            for (int j = 0; j < ri->K; j++) {
                stack4[base - j][l0]     = out2[j][0];
                stack4[base - j][l0 + 1] = out2[j][1];
            }
        }
        for (int j = 0; j < ri->K; j++) {
            uint8_t b = ri->out_is_bool[j] ? 1 : 0;
            for (int l = 0; l < 4; l++) is_bool4[base - j][l] = b;
        }
        return;
    }
#endif

    bool use_brent = (ri->n_cnt > 0 && ri->repeat_count >= 64);
    v4d snap[BP_PS_SLOT_MAX];
    if (use_brent) {
        for (int j = 0; j < ri->n_nc; j++) {
            int s = ri->nc_slots[j];
            snap[s] = reg[s];
        }
    }
    uint64_t brent_power = 1, brent_lam = 0;
    uint64_t rep = ri->repeat_count;
    unsigned active = 0xFu;
    v4d next_nc[BP_PS_SLOT_MAX];

    for (uint64_t it = 0; it < rep; it++) {
        exec_ir4_range(ri->insns, 0, ri->n_cond_insns, reg);
        unsigned cmask = 0;
        for (int l = 0; l < 4; l++) if (reg[ri->cond_reg][l] != 0.0) cmask |= (1u << l);
        unsigned exited = active & ~cmask;
        if (exited) {
            for (int l = 0; l < 4; l++) {
                if (exited & (1u << l)) {
                    for (int j = 0; j < ri->K; j++) out_slots[j][l] = reg[j][l];
                }
            }
            active &= cmask;
            if (!active) break;
        }
        if (ri->n_nc == 0) {
            uint64_t rem = rep - it;
            for (int j = 0; j < ri->n_cnt; j++) {
#if defined(KRIPTA_R2_BRENT)
                for (int l = 0; l < 4; l++)
                    ((double *)&reg[ri->cnt_slots[j]])[l] = R2_CNT(((double *)&reg[ri->cnt_slots[j]])[l], rem, ri->cnt_deltas[j]);
#else
                double d = (double)rem * ri->cnt_deltas[j];
                reg[ri->cnt_slots[j]] += (v4d){d, d, d, d};
#endif
            }
            for (int l = 0; l < 4; l++) {
                if (active & (1u << l)) {
                    for (int j = 0; j < ri->K; j++) out_slots[j][l] = reg[j][l];
                }
            }
            active = 0;
            break;
        }
        exec_ir4_range(ri->insns, ri->n_cond_insns, ri->n_insns, reg);
        for (int j = 0; j < ri->n_nc; j++) {
            int s = ri->nc_slots[j];
            next_nc[s] = reg[ri->out_regs[s]];
        }
        for (int j = 0; j < ri->n_nc; j++) {
            int s = ri->nc_slots[j];
            reg[s] = next_nc[s];
        }
        for (int j = 0; j < ri->n_cnt; j++) {
            double d = ri->cnt_deltas[j];
            reg[ri->cnt_slots[j]] += (v4d){d, d, d, d};
        }
        if (use_brent) {
            brent_lam++;
            if (it >= 16) {
                unsigned bmask = active;
                for (int j = 0; j < ri->n_nc; j++) {
                    int s = ri->nc_slots[j];
                    v4d diff = reg[s] - snap[s];
                    for (int l = 0; l < 4; l++) {
#if defined(KRIPTA_R2_BRENT)
                        (void)diff;
                        if ((bmask & (1u << l)) &&
                            memcmp(&((const double *)&reg[s])[l], &((const double *)&snap[s])[l], sizeof(double)) != 0)
                            bmask &= ~(1u << l);
#else
                        if ((bmask & (1u << l)) && fabs(diff[l]) > 1e-13) bmask &= ~(1u << l);
#endif
                    }
                    if (!bmask) break;
                }
                if (bmask) {
                    uint64_t rem = rep - 1ULL - it;
                    uint64_t phase = rem % brent_lam;
                    for (int l = 0; l < 4; l++) {
                        if (!(bmask & (1u << l))) continue;
                        double lreg[64];
                        double lnnc[BP_PS_SLOT_MAX];
                        for (int r = 0; r < ri->R + ri->n_consts; r++) lreg[r] = reg[r][l];
                        for (uint64_t p = 0; p < phase; p++) {
                            exec_ir_range(ri->insns, R2_FASE0(ri), ri->n_insns, lreg);
                            for (int j = 0; j < ri->n_nc; j++) {
                                int s = ri->nc_slots[j];
                                lnnc[s] = lreg[ri->out_regs[s]];
                            }
                            for (int j = 0; j < ri->n_nc; j++) {
                                int s = ri->nc_slots[j];
                                lreg[s] = lnnc[s];
                            }
                        }
                        for (int j = 0; j < ri->n_cnt; j++) {
                            lreg[ri->cnt_slots[j]] = R2_CNT(lreg[ri->cnt_slots[j]], rem, ri->cnt_deltas[j]);
                        }
                        for (int j = 0; j < ri->K; j++) out_slots[j][l] = lreg[j];
                    }
                    active &= ~bmask;
                    if (!active) break;
                }
            }
            if (brent_lam == brent_power) {
                for (int j = 0; j < ri->n_nc; j++) {
                    int s = ri->nc_slots[j];
                    snap[s] = reg[s];
                }
                brent_power *= 2;
                brent_lam = 0;
            }
        }
    }
    if (active) {
        for (int l = 0; l < 4; l++) {
            if (active & (1u << l)) {
                for (int j = 0; j < ri->K; j++) out_slots[j][l] = reg[j][l];
            }
        }
    }
    for (int j = 0; j < ri->K; j++) {
        stack4[base - j] = out_slots[j];
        uint8_t b = ri->out_is_bool[j] ? 1 : 0;
        for (int l = 0; l < 4; l++) is_bool4[base - j][l] = b;
    }
}

static void ps_prog_finish_lanes(const bp_ps_prog *prog, const int pc_lane[4],
                                 v4d *stack4, uint8_t (*is_bool4)[4], int sp,
                                 double out4[][4], int n_out) {
    for (int l = 0; l < 4; l++) {
        double ls[BP_PS_STACK_MAX];
        uint8_t lb[BP_PS_STACK_MAX];
        double lout[32];
        for (int k = 0; k < sp; k++) {
            ls[k] = stack4[k][l];
            lb[k] = is_bool4[k][l];
        }
        ps_prog_exec_from(prog, pc_lane[l], ls, lb, sp, lout, n_out);
        for (int i = 0; i < n_out; i++) out4[i][l] = lout[i];
    }
}

static void ps_prog_exec4(const bp_ps_prog *prog, const double in4[][4], int n_in,
                          double out4[][4], int n_out) {
    v4d stack4[BP_PS_STACK_MAX];
    uint8_t is_bool4[BP_PS_STACK_MAX][4];
    int sp = 0;

    for (int i = 0; i < n_in && sp < BP_PS_STACK_MAX; i++) {
        stack4[sp] = (v4d){in4[i][0], in4[i][1], in4[i][2], in4[i][3]};
        is_bool4[sp][0] = is_bool4[sp][1] = is_bool4[sp][2] = is_bool4[sp][3] = 0;
        sp++;
    }

    int pc = 0;
    int len = prog->code_len;
    const bc_insn *code = prog->code;

    while (pc < len) {
        const bc_insn *bi = &code[pc++];
        switch (bi->kind) {
            case BC_PUSH_NUM:
                if (sp < BP_PS_STACK_MAX) {
                    double v = bi->u.num;
                    stack4[sp] = (v4d){v, v, v, v};
                    is_bool4[sp][0] = is_bool4[sp][1] = is_bool4[sp][2] = is_bool4[sp][3] = 0;
                    sp++;
                }
                break;
            case BC_PUSH_BOOL:
                if (sp < BP_PS_STACK_MAX) {
                    double v = bi->u.bval ? 1.0 : 0.0;
                    stack4[sp] = (v4d){v, v, v, v};
                    is_bool4[sp][0] = is_bool4[sp][1] = is_bool4[sp][2] = is_bool4[sp][3] = 1;
                    sp++;
                }
                break;
            case BC_JZ:
                if (sp > 0) {
                    v4d cond = stack4[--sp];
                    unsigned tmask = 0;
                    for (int l = 0; l < 4; l++) if (cond[l] != 0.0) tmask |= (1u << l);
                    if (tmask == 0xFu) {
                        /* all true */
                    } else if (tmask == 0u) {
                        pc = bi->u.target;
                    } else {
                        int pcs[4];
                        for (int l = 0; l < 4; l++) pcs[l] = (tmask & (1u << l)) ? pc : bi->u.target;
                        ps_prog_finish_lanes(prog, pcs, stack4, is_bool4, sp, out4, n_out);
                        return;
                    }
                }
                break;
            case BC_JMP:
                pc = bi->u.target;
                break;
            case BC_REPEAT_IF: {
                const repeat_if_info *ri = &prog->repeats[bi->u.repeat_idx];
                bool apto = sp >= ri->R;   /* repeat_if_apto en los 4 carriles */
                for (int j = 0; apto && j < ri->R; j++) {
                    const uint8_t *b = is_bool4[sp - 1 - j];
                    apto = !(b[0] | b[1] | b[2] | b[3]);
                }
                if (apto) {
                    exec_repeat_if4(ri, stack4, is_bool4, sp);
                    pc = ri->fin;
                }
                break;
            }
#if defined(KRIPTA_F1)
            case BC_REPEAT_SEQ:
                break;
#endif
            case BC_OP:
                switch (bi->u.op) {
                    case PS_OP_ABS:
                        if (sp >= 1) {
                            for (int l = 0; l < 4; l++) { stack4[sp - 1][l] = fabs(stack4[sp - 1][l]); is_bool4[sp - 1][l] = 0; }
                        }
                        break;
                    case PS_OP_ADD:
                        if (sp >= 2) {
                            stack4[sp - 2] += stack4[sp - 1];
                            is_bool4[sp - 2][0] = is_bool4[sp - 2][1] = is_bool4[sp - 2][2] = is_bool4[sp - 2][3] = 0;
                            sp--;
                        }
                        break;
                    case PS_OP_ATAN:
                        if (sp >= 2) {
                            for (int l = 0; l < 4; l++) { stack4[sp - 2][l] = ps_atan_deg(stack4[sp - 2][l], stack4[sp - 1][l]); is_bool4[sp - 2][l] = 0; }
                            sp--;
                        }
                        break;
                    case PS_OP_CEILING:
                        if (sp >= 1) { for (int l = 0; l < 4; l++) { stack4[sp - 1][l] = ceil(stack4[sp - 1][l]); is_bool4[sp - 1][l] = 0; } }
                        break;
                    case PS_OP_COS:
                        if (sp >= 1) { for (int l = 0; l < 4; l++) { stack4[sp - 1][l] = cos(stack4[sp - 1][l] * BP_PS_DEG_TO_RAD); is_bool4[sp - 1][l] = 0; } }
                        break;
                    case PS_OP_CVI:
                        if (sp >= 1) { for (int l = 0; l < 4; l++) { stack4[sp - 1][l] = trunc(stack4[sp - 1][l]); is_bool4[sp - 1][l] = 0; } }
                        break;
                    case PS_OP_CVR:
                        if (sp >= 1) { is_bool4[sp - 1][0] = is_bool4[sp - 1][1] = is_bool4[sp - 1][2] = is_bool4[sp - 1][3] = 0; }
                        break;
                    case PS_OP_DIV:
                        if (sp >= 2) {
                            for (int l = 0; l < 4; l++) {
                                stack4[sp - 2][l] = ps_div(stack4[sp - 2][l], stack4[sp - 1][l]);
                                is_bool4[sp - 2][l] = 0;
                            }
                            sp--;
                        }
                        break;
                    case PS_OP_EXP:
                        if (sp >= 2) {
                            for (int l = 0; l < 4; l++) { stack4[sp - 2][l] = pow(stack4[sp - 2][l], stack4[sp - 1][l]); is_bool4[sp - 2][l] = 0; }
                            sp--;
                        }
                        break;
                    case PS_OP_FLOOR:
                        if (sp >= 1) { for (int l = 0; l < 4; l++) { stack4[sp - 1][l] = floor(stack4[sp - 1][l]); is_bool4[sp - 1][l] = 0; } }
                        break;
                    case PS_OP_IDIV:
                        if (sp >= 2) {
                            for (int l = 0; l < 4; l++) {
                                stack4[sp - 2][l] = ps_idiv(stack4[sp - 2][l], stack4[sp - 1][l]);
                                is_bool4[sp - 2][l] = 0;
                            }
                            sp--;
                        }
                        break;
                    case PS_OP_LN:
                        if (sp >= 1) { for (int l = 0; l < 4; l++) { double a = stack4[sp - 1][l]; stack4[sp - 1][l] = (a > 0.0) ? log(a) : 0.0; is_bool4[sp - 1][l] = 0; } }
                        break;
                    case PS_OP_LOG:
                        if (sp >= 1) { for (int l = 0; l < 4; l++) { double a = stack4[sp - 1][l]; stack4[sp - 1][l] = (a > 0.0) ? log10(a) : 0.0; is_bool4[sp - 1][l] = 0; } }
                        break;
                    case PS_OP_MOD:
                        if (sp >= 2) {
                            for (int l = 0; l < 4; l++) {
                                stack4[sp - 2][l] = ps_mod(stack4[sp - 2][l], stack4[sp - 1][l]);
                                is_bool4[sp - 2][l] = 0;
                            }
                            sp--;
                        }
                        break;
                    case PS_OP_MUL:
                        if (sp >= 2) {
                            stack4[sp - 2] *= stack4[sp - 1];
                            is_bool4[sp - 2][0] = is_bool4[sp - 2][1] = is_bool4[sp - 2][2] = is_bool4[sp - 2][3] = 0;
                            sp--;
                        }
                        break;
                    case PS_OP_NEG:
                        if (sp >= 1) {
                            stack4[sp - 1] = -stack4[sp - 1];
                            is_bool4[sp - 1][0] = is_bool4[sp - 1][1] = is_bool4[sp - 1][2] = is_bool4[sp - 1][3] = 0;
                        }
                        break;
                    case PS_OP_ROUND:
                        if (sp >= 1) { for (int l = 0; l < 4; l++) { stack4[sp - 1][l] = ps_round_val(stack4[sp - 1][l]); is_bool4[sp - 1][l] = 0; } }
                        break;
                    case PS_OP_SIN:
                        if (sp >= 1) { for (int l = 0; l < 4; l++) { stack4[sp - 1][l] = sin(stack4[sp - 1][l] * BP_PS_DEG_TO_RAD); is_bool4[sp - 1][l] = 0; } }
                        break;
                    case PS_OP_SQRT:
                        if (sp >= 1) { for (int l = 0; l < 4; l++) { double a = stack4[sp - 1][l]; stack4[sp - 1][l] = (a >= 0.0) ? sqrt(a) : 0.0; is_bool4[sp - 1][l] = 0; } }
                        break;
                    case PS_OP_SUB:
                        if (sp >= 2) {
                            stack4[sp - 2] -= stack4[sp - 1];
                            is_bool4[sp - 2][0] = is_bool4[sp - 2][1] = is_bool4[sp - 2][2] = is_bool4[sp - 2][3] = 0;
                            sp--;
                        }
                        break;
                    case PS_OP_TRUNCATE:
                        if (sp >= 1) { for (int l = 0; l < 4; l++) { stack4[sp - 1][l] = trunc(stack4[sp - 1][l]); is_bool4[sp - 1][l] = 0; } }
                        break;
                    case PS_OP_AND:
                        if (sp >= 2) {
                            for (int l = 0; l < 4; l++) {
                                if (is_bool4[sp - 2][l] && is_bool4[sp - 1][l]) {
                                    stack4[sp - 2][l] = (stack4[sp - 2][l] != 0.0 && stack4[sp - 1][l] != 0.0) ? 1.0 : 0.0;
                                    is_bool4[sp - 2][l] = 1;
                                } else {
                                    stack4[sp - 2][l] = (double)(ps_i32(stack4[sp - 2][l]) & ps_i32(stack4[sp - 1][l]));
                                    is_bool4[sp - 2][l] = 0;
                                }
                            }
                            sp--;
                        }
                        break;
                    case PS_OP_OR:
                        if (sp >= 2) {
                            for (int l = 0; l < 4; l++) {
                                if (is_bool4[sp - 2][l] && is_bool4[sp - 1][l]) {
                                    stack4[sp - 2][l] = (stack4[sp - 2][l] != 0.0 || stack4[sp - 1][l] != 0.0) ? 1.0 : 0.0;
                                    is_bool4[sp - 2][l] = 1;
                                } else {
                                    stack4[sp - 2][l] = (double)(ps_i32(stack4[sp - 2][l]) | ps_i32(stack4[sp - 1][l]));
                                    is_bool4[sp - 2][l] = 0;
                                }
                            }
                            sp--;
                        }
                        break;
                    case PS_OP_XOR:
                        if (sp >= 2) {
                            for (int l = 0; l < 4; l++) {
                                if (is_bool4[sp - 2][l] && is_bool4[sp - 1][l]) {
                                    stack4[sp - 2][l] = ((stack4[sp - 2][l] != 0.0) != (stack4[sp - 1][l] != 0.0)) ? 1.0 : 0.0;
                                    is_bool4[sp - 2][l] = 1;
                                } else {
                                    stack4[sp - 2][l] = (double)(ps_i32(stack4[sp - 2][l]) ^ ps_i32(stack4[sp - 1][l]));
                                    is_bool4[sp - 2][l] = 0;
                                }
                            }
                            sp--;
                        }
                        break;
                    case PS_OP_NOT:
                        if (sp >= 1) {
                            for (int l = 0; l < 4; l++) {
                                if (is_bool4[sp - 1][l]) {
                                    stack4[sp - 1][l] = (stack4[sp - 1][l] == 0.0) ? 1.0 : 0.0;
                                    is_bool4[sp - 1][l] = 1;
                                } else {
                                    stack4[sp - 1][l] = (double)(~ps_i32(stack4[sp - 1][l]));
                                    is_bool4[sp - 1][l] = 0;
                                }
                            }
                        }
                        break;
                    case PS_OP_BITSHIFT:
                        if (sp >= 2) {
                            for (int l = 0; l < 4; l++) { stack4[sp - 2][l] = ps_bitshift_val(stack4[sp - 2][l], stack4[sp - 1][l]); is_bool4[sp - 2][l] = 0; }
                            sp--;
                        }
                        break;
                    case PS_OP_EQ:
                        if (sp >= 2) { for (int l = 0; l < 4; l++) { stack4[sp - 2][l] = (stack4[sp - 2][l] == stack4[sp - 1][l]) ? 1.0 : 0.0; is_bool4[sp - 2][l] = 1; } sp--; }
                        break;
                    case PS_OP_NE:
                        if (sp >= 2) { for (int l = 0; l < 4; l++) { stack4[sp - 2][l] = (stack4[sp - 2][l] != stack4[sp - 1][l]) ? 1.0 : 0.0; is_bool4[sp - 2][l] = 1; } sp--; }
                        break;
                    case PS_OP_LT:
                        if (sp >= 2) { for (int l = 0; l < 4; l++) { stack4[sp - 2][l] = (stack4[sp - 2][l] < stack4[sp - 1][l]) ? 1.0 : 0.0; is_bool4[sp - 2][l] = 1; } sp--; }
                        break;
                    case PS_OP_LE:
                        if (sp >= 2) { for (int l = 0; l < 4; l++) { stack4[sp - 2][l] = (stack4[sp - 2][l] <= stack4[sp - 1][l]) ? 1.0 : 0.0; is_bool4[sp - 2][l] = 1; } sp--; }
                        break;
                    case PS_OP_GT:
                        if (sp >= 2) { for (int l = 0; l < 4; l++) { stack4[sp - 2][l] = (stack4[sp - 2][l] > stack4[sp - 1][l]) ? 1.0 : 0.0; is_bool4[sp - 2][l] = 1; } sp--; }
                        break;
                    case PS_OP_GE:
                        if (sp >= 2) { for (int l = 0; l < 4; l++) { stack4[sp - 2][l] = (stack4[sp - 2][l] >= stack4[sp - 1][l]) ? 1.0 : 0.0; is_bool4[sp - 2][l] = 1; } sp--; }
                        break;
                    case PS_OP_DUP:
                        if (sp >= 1 && sp < BP_PS_STACK_MAX) {
                            stack4[sp] = stack4[sp - 1];
                            memcpy(is_bool4[sp], is_bool4[sp - 1], 4);
                            sp++;
                        }
                        break;
                    case PS_OP_POP:
                        if (sp >= 1) sp--;
                        break;
                    case PS_OP_EXCH:
                        if (sp >= 2) {
                            v4d t = stack4[sp - 1];
                            uint8_t tb[4]; memcpy(tb, is_bool4[sp - 1], 4);
                            stack4[sp - 1] = stack4[sp - 2];
                            memcpy(is_bool4[sp - 1], is_bool4[sp - 2], 4);
                            stack4[sp - 2] = t;
                            memcpy(is_bool4[sp - 2], tb, 4);
                        }
                        break;
                    case PS_OP_INDEX:
                        if (sp >= 1) {
                            int n0 = ps_i32(stack4[sp - 1][0]);
                            if (n0 == ps_i32(stack4[sp - 1][1]) && n0 == ps_i32(stack4[sp - 1][2]) && n0 == ps_i32(stack4[sp - 1][3])) {
                                sp--;
                                if (n0 >= 0 && n0 < sp && sp < BP_PS_STACK_MAX) {
                                    stack4[sp] = stack4[sp - 1 - n0];
                                    memcpy(is_bool4[sp], is_bool4[sp - 1 - n0], 4);
                                    sp++;
                                }
                            } else {
                                int pcs[4] = {pc - 1, pc - 1, pc - 1, pc - 1};
                                ps_prog_finish_lanes(prog, pcs, stack4, is_bool4, sp, out4, n_out);
                                return;
                            }
                        }
                        break;
                    case PS_OP_COPY:
                        if (sp >= 1) {
                            int n0 = ps_i32(stack4[sp - 1][0]);
                            if (n0 == ps_i32(stack4[sp - 1][1]) && n0 == ps_i32(stack4[sp - 1][2]) && n0 == ps_i32(stack4[sp - 1][3])) {
                                sp--;
                                if (n0 > 0 && n0 <= sp && sp + n0 <= BP_PS_STACK_MAX) {
                                    for (int k = 0; k < n0; k++) {
                                        stack4[sp + k] = stack4[sp - n0 + k];
                                        memcpy(is_bool4[sp + k], is_bool4[sp - n0 + k], 4);
                                    }
                                    sp += n0;
                                }
                            } else {
                                int pcs[4] = {pc - 1, pc - 1, pc - 1, pc - 1};
                                ps_prog_finish_lanes(prog, pcs, stack4, is_bool4, sp, out4, n_out);
                                return;
                            }
                        }
                        break;
                    case PS_OP_ROLL:
                        if (sp >= 2) {
                            int j0 = ps_i32(stack4[sp - 1][0]), n0 = ps_i32(stack4[sp - 2][0]);
                            bool same = (j0 == ps_i32(stack4[sp - 1][1]) && j0 == ps_i32(stack4[sp - 1][2]) && j0 == ps_i32(stack4[sp - 1][3]) &&
                                         n0 == ps_i32(stack4[sp - 2][1]) && n0 == ps_i32(stack4[sp - 2][2]) && n0 == ps_i32(stack4[sp - 2][3]));
                            if (same) {
                                sp -= 2;
                                if (n0 > 1 && n0 <= sp) {
                                    int k = ((j0 % n0) + n0) % n0;
                                    if (k != 0) {
                                        v4d tmp[BP_PS_STACK_MAX];
                                        uint8_t tmpb[BP_PS_STACK_MAX][4];
                                        int start = sp - n0;
                                        for (int p = 0; p < n0; p++) {
                                            int dst = (p + k) % n0;
                                            tmp[dst] = stack4[start + p];
                                            memcpy(tmpb[dst], is_bool4[start + p], 4);
                                        }
                                        memcpy(stack4 + start, tmp, (size_t)n0 * sizeof(v4d));
                                        memcpy(is_bool4 + start, tmpb, (size_t)n0 * 4);
                                    }
                                }
                            } else {
                                int pcs[4] = {pc - 1, pc - 1, pc - 1, pc - 1};
                                ps_prog_finish_lanes(prog, pcs, stack4, is_bool4, sp, out4, n_out);
                                return;
                            }
                        }
                        break;
                    default:
                        break;
                }
                break;
        }
    }

    int avail = sp;
    int base = (avail >= n_out) ? (avail - n_out) : 0;
    for (int i = 0; i < n_out; i++) {
        if (base + i < avail) {
            for (int l = 0; l < 4; l++) out4[i][l] = stack4[base + i][l];
        } else {
            out4[i][0] = out4[i][1] = out4[i][2] = out4[i][3] = 0.0;
        }
    }
}
BP_X86_VERSION(void, ps_prog_exec4, (const bp_ps_prog *prog, const double in4[][4], int n_in, double out4[][4], int n_out),
               (prog, in4, n_in, out4, n_out))
#endif /* __GNUC__ || __clang__ */

/* =========================================================================
 * PDF Function Helpers & Compilation (Type 0, 2, 3, 4)
 * ========================================================================= */

static double *read_num_array(bp_doc *doc, bp_arena *arena, bp_val *arr_val, int *out_len) {
    arr_val = bp_resolve(doc, arena, arr_val);
    if (!arr_val || arr_val->type != BP_VAL_ARRAY || arr_val->u.arr.len <= 0) {
        *out_len = 0;
        return NULL;
    }
    int n = arr_val->u.arr.len;
    double *res = (double *)malloc((size_t)n * sizeof(double));
    if (!res) { *out_len = 0; return NULL; }
    for (int i = 0; i < n; i++) {
        bp_val *item = bp_resolve(doc, arena, arr_val->u.arr.items[i]);
        res[i] = bp_val_num(item, 0.0);
    }
    *out_len = n;
    return res;
}

static inline uint32_t read_sample_bits_be(const uint8_t *buf, size_t buf_len, size_t bit_off, int bps) {
    size_t byte_off = bit_off >> 3;
    int bit_in_byte = (int)(bit_off & 7u);
    if (bps == 8 && bit_in_byte == 0) {
        return (byte_off < buf_len) ? (uint32_t)buf[byte_off] : 0u;
    }
    if (bps == 16 && bit_in_byte == 0) {
        return (byte_off + 1 < buf_len) ? (((uint32_t)buf[byte_off] << 8) | (uint32_t)buf[byte_off + 1]) : 0u;
    }
    uint64_t acc = 0;
    int bits_needed = bit_in_byte + bps;
    int bytes_to_read = (bits_needed + 7) >> 3;
    for (int i = 0; i < bytes_to_read; i++) {
        uint8_t b = (byte_off + (size_t)i < buf_len) ? buf[byte_off + (size_t)i] : 0u;
        acc = (acc << 8) | b;
    }
    int shift = bytes_to_read * 8 - bits_needed;
    uint64_t mask = (bps == 32) ? 0xFFFFFFFFULL : ((1ULL << bps) - 1ULL);
    return (uint32_t)((acc >> shift) & mask);
}

static inline double lerp_domain(double x, double d0, double d1, double e0, double e1) {
    double denom = d1 - d0;
    if (fabs(denom) < 1e-300) return e0;
    return e0 + (x - d0) * (e1 - e0) / denom;
}

#define BP_FUNC_POCAS_ENTRADAS 12 /* hasta estas, todas las esquinas de la celda, aunque alguna no pese nada */
#define BP_FUNC_ABIERTA ((size_t)1 << 24) /* bytes que pueden ocupar las muestras al pasarlas a 8 o 16 bits */
static void bp_muestras_abrir(bp_ps_func *fn);
#if defined(KRIPTA_E1)
static bp_ps_prog *e1_ps_compile_bytes(const uint8_t *src, size_t len, const bp_ps_func *fn, int directo);
#endif
#define BP_FUNC_MAX_PROF 16

/* Las funciones de las del tipo 3 que se están leyendo, por su número de objeto (o, si van dentro de una lista /Functions
 * que es un objeto, por el de la lista y su puesto en ella): cada una se lee una vez y la comparten todas las que la citan. Una que repite la siguiente ocho veces, y así diez niveles, serían mil millones de copias. */
typedef struct func_leida {
    int num;
    int puesto;     /* en la lista, desde 1; 0 si num es la función */
    bool hecha;     /* si no, se está leyendo: citarla ahora es un ciclo */
    bp_ps_func *fn; /* NULL: no vale */
} func_leida;
typedef struct func_leidas {
    func_leida *v;  /* tabla abierta de cap (potencia de 2) huecos, con num 0 en los libres */
    int n, cap;
} func_leidas;

#define FUNC_LEIDA_HUECO(num, puesto) ((unsigned)(num) * 2654435761u + (unsigned)(puesto) * 2246822519u)
/* La entrada de num y puesto, nueva (num 0) si no estaba; NULL sin memoria. Vale hasta la siguiente llamada. */
static func_leida *func_leidas_buscar(func_leidas *t, int num, int puesto) {
    if (2 * (t->n + 1) > t->cap) {
        const int cap = t->cap ? 2 * t->cap : 32;
        func_leida *v = (func_leida *)calloc((size_t)cap, sizeof(func_leida));
        if (!v) return NULL;
        for (int i = 0; i < t->cap; i++) {
            if (!t->v[i].num) continue;
            unsigned h = FUNC_LEIDA_HUECO(t->v[i].num, t->v[i].puesto);
            while (v[h & (unsigned)(cap - 1)].num) h++;
            v[h & (unsigned)(cap - 1)] = t->v[i];
        }
        free(t->v);
        t->v = v;
        t->cap = cap;
    }
    for (unsigned h = FUNC_LEIDA_HUECO(num, puesto);; h++) {
        func_leida *e = &t->v[h & (unsigned)(t->cap - 1)];
        if (!e->num || (e->num == num && e->puesto == puesto)) return e;
    }
}

static bp_ps_func *func_compile_internal(bp_doc *doc, bp_arena *arena, bp_val *func_val, int depth, int directo,
                                         func_leidas *leidas);

/* La función f, la i de la lista /Functions (lista, sin resolver) de una del tipo 3 que está en el nivel depth - 1. */
static bp_ps_func *func_compile_hija(bp_doc *doc, bp_arena *arena, bp_val *f, const bp_val *lista, int i, int depth,
                                     func_leidas *leidas) {
    const bool citada = f && f->type == BP_VAL_REF;
    const int num = citada ? f->u.ref.num : lista && lista->type == BP_VAL_REF ? lista->u.ref.num : 0, puesto = citada ? 0 : i + 1;
    if (num <= 0) return func_compile_internal(doc, arena, f, depth, 0, leidas);
    func_leida *e = func_leidas_buscar(leidas, num, puesto);
    if (!e) return NULL;
    if (e->num) {
        if (!e->hecha || !e->fn || depth + e->fn->alto > BP_FUNC_MAX_PROF) return NULL;
        e->fn->usos++;
        return e->fn;
    }
    *e = (func_leida){.num = num, .puesto = puesto};
    leidas->n++;
    bp_ps_func *fn = func_compile_internal(doc, arena, f, depth, 0, leidas);
    e = func_leidas_buscar(leidas, num, puesto);
    if (e && e->num) {
        e->hecha = true;
        e->fn = fn;
    }
    return fn;
}

static bp_ps_func *func_compile_internal(bp_doc *doc, bp_arena *arena, bp_val *func_val, int depth, int directo,
                                         func_leidas *leidas) {
    (void)directo;     /* sin E1 no hay KP3_DIRECTO */
    if (!func_val || depth > BP_FUNC_MAX_PROF) return NULL;
    func_val = bp_resolve(doc, arena, func_val);
    if (!func_val) return NULL;

    if (bp_val_is_name(func_val, "Identity")) {
        bp_ps_func *fn = (bp_ps_func *)calloc(1, sizeof(bp_ps_func));
        if (!fn) return NULL;
        fn->kind = BP_FUNC_IDENTITY;
        fn->n_in = 1;
        fn->n_out = 1;
        return fn;
    }

    bp_val *dict = NULL;
    bp_val *stm = NULL;
    if (func_val->type == BP_VAL_DICT) {
        dict = func_val;
    } else if (func_val->type == BP_VAL_STREAM) {
        stm = func_val;
        dict = func_val->u.stream.dict;
    } else {
        return NULL;
    }
    if (!dict || dict->type != BP_VAL_DICT) return NULL;

    bp_val *ftype_v = bp_dict_get_resolved(doc, arena, dict, "FunctionType");
    if (!ftype_v) return NULL;
    int ftype = (int)bp_val_int(ftype_v, -1);

    int dom_len = 0;
    double *domain = read_num_array(doc, arena, bp_dict_get(dict, "Domain"), &dom_len);
    if (!domain || dom_len < 2 || (dom_len & 1) != 0) {
        free(domain);
        return NULL;
    }

    int rng_len = 0;
    double *range = read_num_array(doc, arena, bp_dict_get(dict, "Range"), &rng_len);
    if (range && (rng_len < 2 || (rng_len & 1) != 0)) {
        free(range);
        range = NULL;
        rng_len = 0;
    }

    bp_ps_func *fn = (bp_ps_func *)calloc(1, sizeof(bp_ps_func));
    if (!fn) {
        free(domain);
        free(range);
        return NULL;
    }
    fn->n_in = dom_len / 2;
    fn->domain = domain;
    fn->range = range;

    if (ftype == 2) {
        fn->kind = BP_FUNC_TYPE2;
        fn->u.t2.exponent = bp_val_num(bp_dict_get_resolved(doc, arena, dict, "N"), 1.0);
        int c0_len = 0, c1_len = 0;
        double *c0 = read_num_array(doc, arena, bp_dict_get(dict, "C0"), &c0_len);
        double *c1 = read_num_array(doc, arena, bp_dict_get(dict, "C1"), &c1_len);
        int n_out = 1;
        if (c0_len > 0) n_out = c0_len;
        else if (c1_len > 0) n_out = c1_len;
        else if (rng_len > 0) n_out = rng_len / 2;
        fn->n_out = n_out;
        if (range && rng_len < 2 * n_out) { /* bp_func_eval lee un par por salida */
            free(range);
            fn->range = NULL;
        }

        fn->u.t2.c0 = (double *)calloc((size_t)n_out, sizeof(double));
        fn->u.t2.c1 = (double *)calloc((size_t)n_out, sizeof(double));
        if (!fn->u.t2.c0 || !fn->u.t2.c1) {
            free(c0); free(c1);
            bp_func_free(fn);
            return NULL;
        }
        for (int j = 0; j < n_out; j++) {
            fn->u.t2.c0[j] = (c0 && j < c0_len) ? c0[j] : 0.0;
            fn->u.t2.c1[j] = (c1 && j < c1_len) ? c1[j] : 1.0;
        }
        free(c0);
        free(c1);
        return fn;
    }

    if (ftype == 3) {
        fn->kind = BP_FUNC_TYPE3;
        bp_val *funcs_arr = bp_dict_get_resolved(doc, arena, dict, "Functions");
        if (!funcs_arr || funcs_arr->type != BP_VAL_ARRAY || funcs_arr->u.arr.len <= 0) {
            bp_func_free(fn);
            return NULL;
        }
        int k = funcs_arr->u.arr.len;
        fn->u.t3.k = k;
        fn->u.t3.funcs = (bp_ps_func **)calloc((size_t)k, sizeof(bp_ps_func *));
        if (!fn->u.t3.funcs) {
            bp_func_free(fn);
            return NULL;
        }
        for (int i = 0; i < k; i++) {
            fn->u.t3.funcs[i] = func_compile_hija(doc, arena, funcs_arr->u.arr.items[i], bp_dict_get(dict, "Functions"), i, depth + 1, leidas);
            if (!fn->u.t3.funcs[i]) {
                bp_func_free(fn);
                return NULL;
            }
            if (fn->u.t3.funcs[i]->alto >= fn->alto) fn->alto = fn->u.t3.funcs[i]->alto + 1;
        }
        int b_len = 0;
        fn->u.t3.bounds = read_num_array(doc, arena, bp_dict_get(dict, "Bounds"), &b_len);
        if (k > 1 && (!fn->u.t3.bounds || b_len < k - 1)) {
            bp_func_free(fn);
            return NULL;
        }
        int enc_len = 0;
        fn->u.t3.encode = read_num_array(doc, arena, bp_dict_get(dict, "Encode"), &enc_len);
        if (!fn->u.t3.encode || enc_len < 2 * k) {
            bp_func_free(fn);
            return NULL;
        }
        fn->n_out = (rng_len > 0) ? (rng_len / 2) : fn->u.t3.funcs[0]->n_out;
        return fn;
    }

    if (ftype == 0) {
        if (!stm || !range) { bp_func_free(fn); return NULL; }
        fn->kind = BP_FUNC_TYPE0;
        fn->n_out = rng_len / 2;

        int sz_len = 0;
        double *sz_d = read_num_array(doc, arena, bp_dict_get(dict, "Size"), &sz_len);
        if (!sz_d || sz_len < fn->n_in) {
            free(sz_d);
            bp_func_free(fn);
            return NULL;
        }
        fn->u.t0.size = (int *)malloc((size_t)fn->n_in * sizeof(int));
        fn->u.t0.stride = (size_t *)malloc((size_t)fn->n_in * sizeof(size_t));
        if (!fn->u.t0.size || !fn->u.t0.stride) {
            free(sz_d);
            bp_func_free(fn);
            return NULL;
        }
        size_t stride = 1;
        for (int i = 0; i < fn->n_in; i++) {
            int s = (int)bp_clampd(sz_d[i], 1.0, 16777216.0); /* también si no cabe en un int */
            fn->u.t0.size[i] = s;
            fn->u.t0.stride[i] = stride;
            stride *= (size_t)s;
        }
        free(sz_d);

        int bps = (int)bp_val_int(bp_dict_get_resolved(doc, arena, dict, "BitsPerSample"), 8);
        if (bps != 1 && bps != 2 && bps != 4 && bps != 8 && bps != 12 && bps != 16 && bps != 24 && bps != 32) {
            bp_func_free(fn);
            return NULL;
        }
        fn->u.t0.bits_per_sample = bps;

        int enc_len = 0;
        fn->u.t0.encode = read_num_array(doc, arena, bp_dict_get(dict, "Encode"), &enc_len);
        if (!fn->u.t0.encode || enc_len < 2 * fn->n_in) {
            free(fn->u.t0.encode);
            fn->u.t0.encode = (double *)malloc((size_t)(2 * fn->n_in) * sizeof(double));
            if (!fn->u.t0.encode) { bp_func_free(fn); return NULL; }
            for (int i = 0; i < fn->n_in; i++) {
                fn->u.t0.encode[2 * i] = 0.0;
                fn->u.t0.encode[2 * i + 1] = (double)(fn->u.t0.size[i] - 1);
            }
        }

        int dec_len = 0;
        fn->u.t0.decode = read_num_array(doc, arena, bp_dict_get(dict, "Decode"), &dec_len);
        if (!fn->u.t0.decode || dec_len < 2 * fn->n_out) {
            free(fn->u.t0.decode);
            fn->u.t0.decode = (double *)malloc((size_t)(2 * fn->n_out) * sizeof(double));
            if (!fn->u.t0.decode) { bp_func_free(fn); return NULL; }
            memcpy(fn->u.t0.decode, range, (size_t)(2 * fn->n_out) * sizeof(double));
        }

        size_t raw_len = 0;
        uint8_t *raw = bp_decode_stream(doc, arena, stm, &raw_len);
        if (!raw || raw_len == 0) {
            free(raw);
            bp_func_free(fn);
            return NULL;
        }
        fn->u.t0.samples = (uint8_t *)malloc(raw_len);
        if (!fn->u.t0.samples) {
            free(raw);
            bp_func_free(fn);
            return NULL;
        }
        memcpy(fn->u.t0.samples, raw, raw_len);
        free(raw);
        fn->u.t0.samples_len = raw_len;
        bp_muestras_abrir(fn);
        return fn;
    }

    if (ftype == 4) {
        if (!stm || !range) { bp_func_free(fn); return NULL; }
        fn->kind = BP_FUNC_TYPE4;
        fn->n_out = rng_len / 2;

        size_t raw_len = 0;
        uint8_t *raw = bp_decode_stream(doc, arena, stm, &raw_len);
        if (!raw || raw_len == 0) {
            free(raw);
            bp_func_free(fn);
            return NULL;
        }
#if defined(KRIPTA_E1)
        fn->u.t4.prog = e1_ps_compile_bytes(raw, raw_len, fn, directo);
        if (fn->u.t4.prog && fn->u.t4.prog->f1_sin_plano) {
            fn->u.t4.prog->f1_texto = raw;
            fn->u.t4.prog->f1_texto_n = raw_len;
            raw = NULL;
        }
#else
        fn->u.t4.prog = ps_compile_bytes(raw, raw_len);
#endif
        free(raw);
        if (!fn->u.t4.prog) {
            bp_func_free(fn);
            return NULL;
        }
        fn->u.t4.prog->recta = ps_recta_hacer(fn->u.t4.prog, fn->n_in, fn->n_out);
        return fn;
    }

    bp_func_free(fn);
    return NULL;
}

/* directo: ver e1_ps_compile_bytes. */
static bp_ps_func *func_compile_modo(bp_doc *doc, bp_arena *arena, bp_val *func_val, int directo) {
    bp_arena local_arena;
    bp_arena *use_arena = arena;
    if (!use_arena) {
        bp_arena_init(&local_arena, 64 * 1024);
        use_arena = &local_arena;
    }
    func_leidas leidas = {0};
    bp_ps_func *fn = func_compile_internal(doc, use_arena, func_val, 0, directo, &leidas);
    free(leidas.v);
    if (!arena) {
        bp_arena_free(&local_arena);
    }
    return fn;
}

bp_ps_func *bp_func_compile(bp_doc *doc, bp_arena *arena, bp_val *func_val) {
    return func_compile_modo(doc, arena, func_val, 0);
}

int bp_func_entradas(const bp_ps_func *fn) { return fn->n_in; }
void bp_func_dominio(const bp_ps_func *fn, double d[2]) {
    d[0] = fn->domain[0];
    d[1] = fn->domain[1];
}

static size_t func_bytes(const bp_ps_func *fn, int *quedan) {
    if (!fn) return 0;
    /* se repiten unas dentro de otras: como si no cupiera */
    if (--*quedan < 0) return (size_t)((uint64_t)1 << (sizeof(size_t) > 4u ? 40 : 30));
    size_t n = sizeof(*fn) + 256u + ((size_t)fn->n_in + (size_t)fn->n_out) * 64u;
    if (fn->kind == BP_FUNC_TYPE0) n += fn->u.t0.samples_len;
    if (fn->kind == BP_FUNC_TYPE4 && fn->u.t4.prog) { /* el código, y otro tanto por cada forma en la que se ejecuta */
        n += 4u * (size_t)fn->u.t4.prog->code_cap * sizeof(bc_insn) + 4u * (size_t)fn->u.t4.prog->repeats_cap * sizeof(repeat_if_info);
    }
    for (int i = 0; fn->kind == BP_FUNC_TYPE3 && fn->u.t3.funcs && i < fn->u.t3.k; i++) {
        n += func_bytes(fn->u.t3.funcs[i], quedan);
        if (*quedan < 0) break;
    }
    return n;
}

size_t bp_func_bytes(const bp_ps_func *fn) {
    int quedan = 4096;
    return func_bytes(fn, &quedan);
}

void bp_func_free(bp_ps_func *fn) {
    if (!fn || fn->usos-- > 0) return;
    free(fn->domain);
    free(fn->range);
    switch (fn->kind) {
        case BP_FUNC_TYPE0:
            free(fn->u.t0.size);
            free(fn->u.t0.stride);
            free(fn->u.t0.encode);
            free(fn->u.t0.decode);
            free(fn->u.t0.samples);
            break;
        case BP_FUNC_TYPE2:
            free(fn->u.t2.c0);
            free(fn->u.t2.c1);
            break;
        case BP_FUNC_TYPE3:
            if (fn->u.t3.funcs) {
                for (int i = 0; i < fn->u.t3.k; i++) {
                    bp_func_free(fn->u.t3.funcs[i]);
                }
                free(fn->u.t3.funcs);
            }
            free(fn->u.t3.bounds);
            free(fn->u.t3.encode);
            break;
        case BP_FUNC_TYPE4:
            ps_prog_free(fn->u.t4.prog);
            break;
        case BP_FUNC_IDENTITY:
            break;
    }
    free(fn);
}

/* =========================================================================
 * PDF Function Evaluation (Thread-Safe, Stateless)
 * ========================================================================= */

#define BP_FUNC_TROZO 4096          /* valores que se suman de una vez */
#define BP_FUNC_SUELTAS 13          /* entradas que se interpolan de dos en dos trozos, como mucho */
#define BP_FUNC_FUERA 32            /* las que pueden no interpolarse: más tintas no hay */
#define BP_FUNC_EMPEZAR 128         /* empezar un trozo cuesta como sumar tantos valores */
#define BP_FUNC_COLOR (1u << 21)    /* valores que se suman por color, como mucho */
#define BP_FUNC_PIXEL (1u << 19)    /* y si es por píxel: no más de lo que cuesta un color de doce entradas */

void bp_func_por_pixel(bp_ps_func *fn) {
    if (fn) fn->por_pixel = true;
}

typedef struct {
    const bp_ps_func *fn;
    size_t n;                      /* valores de cada trozo */
    size_t paso[BP_FUNC_SUELTAS];  /* de las entradas que se interpolan de dos en dos trozos: de una muestra a la siguiente */
    double frac[BP_FUNC_SUELTAS];
    float suma[BP_FUNC_TROZO];
} bp_func_celda;

/* Suma en c->suma los trozos que dejan libres las k primeras entradas sueltas, desde la muestra i y con el peso w. */
static void bp_func_esquinas(bp_func_celda *c, int k, size_t i, double w) {
    const bp_ps_func *fn = c->fn;
    const size_t bps = (size_t)fn->u.t0.bits_per_sample, bit = i * (size_t)fn->n_out * bps, len = fn->u.t0.samples_len;
    if (bit / 8u >= len) return; /* de aquí en adelante no hay datos: valen 0 */
    if (k > 0) {
        bp_func_esquinas(c, k - 1, i, w * (1.0 - c->frac[k - 1]));
        bp_func_esquinas(c, k - 1, i + c->paso[k - 1], w * c->frac[k - 1]);
        return;
    }
    const float uno = (float)(w / (double)((1ull << bps) - 1ull));
    float *restrict suma = c->suma;
    size_t n = c->n;
    if (bps == 8) {
        const uint8_t *restrict m = fn->u.t0.samples + bit / 8u;
        if (n > len - bit / 8u) n = len - bit / 8u;
        for (size_t j = 0; j < n; j++) suma[j] += uno * (float)m[j];
    } else if (bps == 16) {
        const uint8_t *restrict m = fn->u.t0.samples + bit / 8u;
        if (n > (len - bit / 8u) / 2u) n = (len - bit / 8u) / 2u;
        for (size_t j = 0; j < n; j++) suma[j] += uno * (float)(m[2 * j] << 8 | m[2 * j + 1]);
    } else if (bps < 8) { /* 1, 2 o 4: ninguna pasa de un byte a otro */
        const uint8_t *restrict m = fn->u.t0.samples;
        const unsigned alto = (1u << bps) - 1u;
        if (n > (len * 8u - bit) / bps) n = (len * 8u - bit) / bps;
        for (size_t j = 0, b = bit; j < n; j++, b += bps) suma[j] += uno * (float)((unsigned)m[b / 8u] >> (8u - bps - b % 8u) & alto);
    } else {
        for (size_t j = 0; j < n; j++) suma[j] += uno * (float)read_sample_bits_be(fn->u.t0.samples, len, bit + j * bps, (int)bps);
    }
}

/* Las muestras de una función de muchas entradas, en 8 bits (iguales, si son de 1, 2 o 4) o en 16: de otra manera habría que sacarlas bit a
 * bit en cada color. Si no caben, se quedan como están. */
static void bp_muestras_abrir(bp_ps_func *fn) {
    const int bps = fn->u.t0.bits_per_sample, nuevos = bps < 8 ? 8 : 16;
    if (fn->n_in <= BP_FUNC_POCAS_ENTRADAS || bps == 8 || bps == 16) return;
    const size_t n = fn->u.t0.samples_len * 8u / (size_t)bps, bytes = n * (size_t)nuevos / 8u;
    uint8_t *m = n > 0 && bytes <= BP_FUNC_ABIERTA ? (uint8_t *)malloc(bytes) : NULL;
    if (!m) return;
    const uint64_t tope = (1ull << bps) - 1ull, alto = (1ull << nuevos) - 1ull;
    for (size_t i = 0; i < n; i++) {
        const uint64_t v = ((uint64_t)read_sample_bits_be(fn->u.t0.samples, fn->u.t0.samples_len, i * (size_t)bps, bps) * alto + tope / 2u) / tope;
        if (nuevos == 16) m[2 * i] = (uint8_t)(v >> 8);
        m[nuevos == 16 ? 2 * i + 1 : i] = (uint8_t)v;
    }
    free(fn->u.t0.samples);
    fn->u.t0.samples = m;
    fn->u.t0.samples_len = bytes;
    fn->u.t0.bits_per_sample = nuevos;
}

static uint32_t bp_muestra_de(const bp_ps_func *fn, size_t i, size_t salida) {
    const size_t bps = (size_t)fn->u.t0.bits_per_sample;
    return read_sample_bits_be(fn->u.t0.samples, fn->u.t0.samples_len, (i * (size_t)fn->n_out + salida) * bps, (int)bps);
}

/* Una función muestreada de muchas entradas (7.10.2), en sale de 0 a 1 y sin /Decode. Las primeras entradas van enteras en cada trozo, con
 * todas sus muestras seguidas, y se interpolan al final: sobran las que no son vecinas del color, pero sumarlas cuesta menos que saltarlas.
 * De las demás, se suman dos trozos por cada una que cae entre dos muestras. Si son más de las que caben en BP_FUNC_COLOR o BP_FUNC_PIXEL,
 * las que más cerca están de una muestra se quedan con ella, y lo que falta hasta su valor se pone con lo que cambia la función en cada una
 * de ellas, desde la muestra más cercana al color. Eso pide unas tres muestras en cada una de quince entradas, o dos en dieciocho. */
static void bp_muchas_entradas(const bp_ps_func *fn, const double *cin, double *sale) {
    const size_t salidas = (size_t)fn->n_out;
    if (salidas > BP_FUNC_TROZO) return; /* un color no tiene tantas */
    bp_func_celda c;
    c.fn = fn;
    c.n = salidas;
    const int bps = fn->u.t0.bits_per_sample;
    const size_t coste = bps == 8 || bps == 16 ? 1u : bps < 8 ? 8u : 64u; /* de sacar una muestra */
    struct { size_t abajo, tramo; double f; } junta[32]; /* las del trozo: de cada una sale al menos el doble de valores */
    int juntas = 0, k = 0, fuera = 0, sueltas = -1;
    size_t i = 0, cerca = 0, paso_fuera[BP_FUNC_FUERA]; /* de las que se quedan fuera: hacia la muestra que no toman */
    double falta[BP_FUNC_FUERA];
    for (int d = 0; d < fn->n_in; d++) {
        const size_t muestras = fn->u.t0.size[d] < 2 ? 1u : (size_t)fn->u.t0.size[d];
        if (muestras < 2) continue;
        const double *dom = fn->domain + 2 * d, *cod = fn->u.t0.encode + 2 * d;
        const double e = bp_clampd(lerp_domain(cin[d], dom[0], dom[1], cod[0], cod[1]), 0.0, (double)(muestras - 1));
        const double abajo = fmin(floor(e), (double)(muestras - 2));
        double f = e - abajo;
        size_t paso = fn->u.t0.stride[d];
        if (sueltas < 0 && muestras <= BP_FUNC_TROZO / c.n && (muestras - 2u) * c.n * coste < BP_FUNC_EMPEZAR) {
            junta[juntas].abajo = (size_t)abajo * c.n;
            junta[juntas].tramo = c.n;
            junta[juntas++].f = f;
            c.n *= muestras;
            cerca += ((size_t)abajo + (f >= 0.5)) * paso;
            continue;
        }
        if (sueltas < 0) /* la primera que no va en el trozo: las siguientes tampoco */
            for (sueltas = 0; sueltas < BP_FUNC_SUELTAS && (BP_FUNC_EMPEZAR + c.n * coste) << (sueltas + 1) <= (fn->por_pixel ? BP_FUNC_PIXEL : BP_FUNC_COLOR);) sueltas++;
        i += (size_t)abajo * paso;
        if (f > 0.0 && f < 1.0 && k == sueltas) { /* sale la que está más cerca de una muestra, que puede ser esta */
            int q = 0;
            for (int h = 1; h < k; h++) if (fabs(c.frac[h] - 0.5) > fabs(c.frac[q] - 0.5)) q = h;
            if (k > 0 && fabs(c.frac[q] - 0.5) > fabs(f - 0.5)) {
                const double f1 = c.frac[q];
                const size_t p1 = c.paso[q];
                c.frac[q] = f;
                c.paso[q] = paso;
                f = f1;
                paso = p1;
            }
            const bool alta = f >= 0.5;
            if (fuera < BP_FUNC_FUERA) {
                paso_fuera[fuera] = alta ? (size_t)0 - paso : paso;
                falta[fuera++] = alta ? 1.0 - f : f;
            }
            f = alta ? 1.0 : 0.0;
        }
        if (f == 1.0) i += paso;
        if (f == 0.0 || f == 1.0) continue;
        c.paso[k] = paso;
        c.frac[k++] = f;
    }
    memset(c.suma, 0, c.n * sizeof(float));
    bp_func_esquinas(&c, k, i, 1.0);
    for (int h = juntas - 1; h >= 0; h--) {
        const float f = (float)junta[h].f;
        const size_t tramo = junta[h].tramo;
        const float *a = c.suma + junta[h].abajo, *b = a + tramo; /* a no va por detrás de lo que se escribe */
        for (size_t j = 0; j < tramo; j++) c.suma[j] = a[j] + f * (b[j] - a[j]);
    }
    for (size_t j = 0; j < salidas; j++) sale[j] = c.suma[j];
    if (!fuera) return;
    i += cerca;
    for (int h = 0; h < k; h++) if (c.frac[h] >= 0.5) i += c.paso[h];
    const double uno = 1.0 / (double)((1ull << bps) - 1ull);
    for (size_t j = 0; j < salidas; j++) {
        const double v = (double)bp_muestra_de(fn, i, j);
        for (int h = 0; h < fuera; h++) sale[j] += falta[h] * uno * ((double)bp_muestra_de(fn, i + paso_fuera[h], j) - v);
    }
}

void bp_func_eval(const bp_ps_func *fn, const double *in, int n_in, double *out, int n_out) {
    if (!out || n_out <= 0) return;
    if (!fn) {
        for (int j = 0; j < n_out; j++) out[j] = 0.0;
        return;
    }
    if (fn->kind == BP_FUNC_IDENTITY) {
        for (int j = 0; j < n_out; j++) {
            out[j] = (in && j < n_in) ? in[j] : 0.0;
        }
        return;
    }

    int m = fn->n_in;
    int n = fn->n_out;
    /* Las de tipo 2 y 3 dan cada salida por separado: con miles en /C0, solo las que se piden. */
    if ((fn->kind == BP_FUNC_TYPE2 || fn->kind == BP_FUNC_TYPE3) && n > n_out) n = n_out;
    double cin_buf[32];
    double *cin = (m <= 32) ? cin_buf : (double *)malloc((size_t)m * sizeof(double));
    if (!cin) {
        for (int j = 0; j < n_out; j++) out[j] = 0.0;
        return;
    }
    for (int i = 0; i < m; i++) {
        double v = (in && i < n_in) ? in[i] : 0.0;
        double d0 = fn->domain[2 * i];
        double d1 = fn->domain[2 * i + 1];
        cin[i] = (d0 <= d1) ? bp_clampd(v, d0, d1) : bp_clampd(v, d1, d0);
    }

    double cout_buf[32];
    double *cout = (n <= 32) ? cout_buf : (double *)malloc((size_t)n * sizeof(double));
    if (!cout) {
        if (cin != cin_buf) free(cin);
        for (int j = 0; j < n_out; j++) out[j] = 0.0;
        return;
    }
    for (int j = 0; j < n; j++) cout[j] = 0.0;

    switch (fn->kind) {
        case BP_FUNC_TYPE2: {
            double x = cin[0];
            double N = fn->u.t2.exponent;
            double t;
            if (N == 1.0) t = x;
            else if (N == 2.0) t = x * x;
            else if (N == 0.0) t = 1.0;
            else t = pow(x, N);
            if (isnan(t)) t = 0.0;
            for (int j = 0; j < n; j++) {
                cout[j] = fn->u.t2.c0[j] + t * (fn->u.t2.c1[j] - fn->u.t2.c0[j]);
            }
            break;
        }
        case BP_FUNC_TYPE3: {
            double x = cin[0];
            int k = fn->u.t3.k;
            int idx = 0;
            while (idx < k - 1 && x >= fn->u.t3.bounds[idx]) idx++;
            double sub_lo = (idx == 0) ? fn->domain[0] : fn->u.t3.bounds[idx - 1];
            double sub_hi = (idx == k - 1) ? fn->domain[1] : fn->u.t3.bounds[idx];
            double xp = lerp_domain(x, sub_lo, sub_hi, fn->u.t3.encode[2 * idx], fn->u.t3.encode[2 * idx + 1]);
            bp_func_eval(fn->u.t3.funcs[idx], &xp, 1, cout, n);
            break;
        }
        case BP_FUNC_TYPE0: {
            if (m > BP_FUNC_POCAS_ENTRADAS) {
                bp_muchas_entradas(fn, cin, cout);
                break;
            }
            int i0[BP_FUNC_POCAS_ENTRADAS], i1[BP_FUNC_POCAS_ENTRADAS];
            double frac[BP_FUNC_POCAS_ENTRADAS];
            for (int d = 0; d < m; d++) {
                double e = lerp_domain(cin[d], fn->domain[2 * d], fn->domain[2 * d + 1],
                                       fn->u.t0.encode[2 * d], fn->u.t0.encode[2 * d + 1]);
                int sz = fn->u.t0.size[d];
                e = bp_clampd(e, 0.0, (double)(sz - 1));
                int lo = (int)floor(e);
                if (lo < 0) lo = 0;
                if (lo >= sz) lo = sz - 1;
                int hi = (lo + 1 < sz) ? (lo + 1) : lo;
                i0[d] = lo;
                i1[d] = hi;
                frac[d] = e - (double)lo;
            }
            int bps = fn->u.t0.bits_per_sample;
            double inv_max = 1.0 / (double)((1ULL << bps) - 1ULL);

            int corners = 1 << m;
            for (int mask = 0; mask < corners; mask++) {
                double w = 1.0;
                size_t sidx = 0;
                for (int d = 0; d < m; d++) {
                    if (mask & (1 << d)) {
                        w *= frac[d];
                        sidx += (size_t)i1[d] * fn->u.t0.stride[d];
                    } else {
                        w *= (1.0 - frac[d]);
                        sidx += (size_t)i0[d] * fn->u.t0.stride[d];
                    }
                }
                if (w == 0.0) continue;
                size_t base_bit = sidx * (size_t)n * (size_t)bps;
                for (int j = 0; j < n; j++) {
                    uint32_t raw = read_sample_bits_be(fn->u.t0.samples, fn->u.t0.samples_len,
                                                       base_bit + (size_t)j * (size_t)bps, bps);
                    cout[j] += w * ((double)raw * inv_max);
                }
            }

            for (int j = 0; j < n; j++) {
                double d0 = fn->u.t0.decode[2 * j];
                double d1 = fn->u.t0.decode[2 * j + 1];
                cout[j] = d0 + cout[j] * (d1 - d0);
            }
            break;
        }
        case BP_FUNC_TYPE4: {
            if (fn->u.t4.prog->recta) ps_recta_eval(fn->u.t4.prog->recta, cin, cout);
            else ps_prog_exec(fn->u.t4.prog, cin, m, cout, n);
            break;
        }
        case BP_FUNC_IDENTITY:
            break;
    }

    if (fn->range) {
        for (int j = 0; j < n; j++) {
            double r0 = fn->range[2 * j];
            double r1 = fn->range[2 * j + 1];
            cout[j] = (r0 <= r1) ? bp_clampd(cout[j], r0, r1) : bp_clampd(cout[j], r1, r0);
        }
    }

    int copy_n = (n < n_out) ? n : n_out;
    for (int j = 0; j < copy_n; j++) out[j] = cout[j];
    for (int j = copy_n; j < n_out; j++) out[j] = 0.0;

    if (cin != cin_buf) free(cin);
    if (cout != cout_buf) free(cout);
}

static void bp_func_eval4(const bp_ps_func *fn, const double in4[][4], int n_in,
                          double out4[][4], int n_out) {
    if (!out4 || n_out <= 0) return;
    if (!fn) {
        for (int j = 0; j < n_out; j++) out4[j][0] = out4[j][1] = out4[j][2] = out4[j][3] = 0.0;
        return;
    }
#if defined(__GNUC__) || defined(__clang__)
    if (fn->kind == BP_FUNC_TYPE4 && fn->n_in <= 16 && fn->n_out <= 16) {
        int m = fn->n_in;
        int n = fn->n_out;
        double cin4[16][4];
        double cout4[16][4];
        for (int i = 0; i < m; i++) {
            double d0 = fn->domain[2 * i];
            double d1 = fn->domain[2 * i + 1];
            double lo = (d0 <= d1) ? d0 : d1;
            double hi = (d0 <= d1) ? d1 : d0;
            for (int l = 0; l < 4; l++) {
                double v = (in4 && i < n_in) ? in4[i][l] : 0.0;
                cin4[i][l] = bp_clampd(v, lo, hi);
            }
        }
        BP_X86_FN(ps_prog_exec4)(fn->u.t4.prog, cin4, m, cout4, n);
        if (fn->range) {
            for (int j = 0; j < n; j++) {
                double r0 = fn->range[2 * j];
                double r1 = fn->range[2 * j + 1];
                double lo = (r0 <= r1) ? r0 : r1;
                double hi = (r0 <= r1) ? r1 : r0;
                for (int l = 0; l < 4; l++) cout4[j][l] = bp_clampd(cout4[j][l], lo, hi);
            }
        }
        int copy_n = (n < n_out) ? n : n_out;
        for (int j = 0; j < copy_n; j++) memcpy(out4[j], cout4[j], 4 * sizeof(double));
        for (int j = copy_n; j < n_out; j++) out4[j][0] = out4[j][1] = out4[j][2] = out4[j][3] = 0.0;
        return;
    }
#endif
    for (int l = 0; l < 4; l++) {
        double lin[16], lout[16];
        double *ip = (n_in <= 16) ? lin : (double *)malloc((size_t)n_in * sizeof(double));
        double *op = (n_out <= 16) ? lout : (double *)malloc((size_t)n_out * sizeof(double));
        for (int i = 0; i < n_in; i++) ip[i] = in4[i][l];
        bp_func_eval(fn, ip, n_in, op, n_out);
        for (int j = 0; j < n_out; j++) out4[j][l] = op[j];
        if (ip != lin) free(ip);
        if (op != lout) free(op);
    }
}

/* =========================================================================
 * Type 1 (Function-Based) Shading Renderer
 * ========================================================================= */

typedef enum sh_cs_kind {
    SH_CS_GRAY = 1,
    SH_CS_RGB  = 3,
    SH_CS_CMYK = 4,
    SH_CS_CALGRAY = 8 | 1,
    SH_CS_CALRGB = 8 | 3,
    SH_CS_TINTAS = 8 | 4 /* un ICCBased de cuatro tintas, con su perfil */
} sh_cs_kind;
#define SH_COMPS(cs) ((int)(cs) & 7) /* sus componentes */

/* Una coordenada del sombreado que solo depende de una de la página (sh1_ejes): ((x·q / p + pos) - m)·inv, con x el centro del
 * píxel y p / q la escala de la página. */
typedef struct sh1_eje {
    double p, q, pos, m, inv;
} sh1_eje;

typedef struct sh_type1_ctx {
    bp_surface *surf;
    const uint8_t *clip_mask;
    int clip_w;
    int clip_h;
    bp_mat inv;
    bp_mat directa;
    double tol_u, tol_v, det;
    int x0, y0, ancho; /* en una ventana: dónde empieza en la página, y el ancho de ésta. inv y directa son las de la página */
    double du[4], dv[4]; /* de un píxel a los tres que le siguen */
    bool ejes, girado;   /* u y v salen de eje: u, de la columna, y v, de la fila; o al revés, si está girado */
    sh1_eje eje[2];
    double *columnas;    /* sh1_columnas: la que cambia con la columna, desde la x0 & ~3 de la página; NULL, se calcula cada vez */
    bp_mat sh_mat;
    bool has_bbox;
    double bbox[4];
    double dom[4];
    sh_cs_kind cs_kind;
    kripta_cal cal; /* si es CalGray o CalRGB, o un ICCBased con perfil */
    int n_funcs;
    bp_ps_func *funcs[4];
    float alpha;
    bp_blend_mode bm;
    int next_y;
#if defined(KRIPTA_F1)
    bool f1;            /* todas las funciones son programas F1 */
    bool e1;            /* todas las funciones tienen programa E1 */
#endif
} sh_type1_ctx;

static __attribute__((noinline)) void sh_cal_rgb(const sh_type1_ctx *ctx, const double *comp, float *r, float *g, float *b) {
    if (ctx->cs_kind == SH_CS_TINTAS) {
        const float tintas[4] = {(float)comp[0], (float)comp[1], (float)comp[2], (float)comp[3]};
        float v[3];
        kripta_cmyk_perfil_rgb(ctx->cal.tintas, tintas, v);
        *r = v[0]; *g = v[1]; *b = v[2];
        return;
    }
    const int k = ctx->cs_kind == SH_CS_CALRGB;
    float rgb[3] = {(float)comp[0], (float)comp[k], (float)comp[2 * k]};
    kripta_cal_rgb(&ctx->cal, rgb);
    *r = rgb[0]; *g = rgb[1]; *b = rgb[2];
}

static void sh_comp_to_rgb(const sh_type1_ctx *ctx, const double *comp, int n_comp, float *r, float *g, float *b) {
    const sh_cs_kind cs = ctx->cs_kind;
    if (cs > SH_CS_CMYK) {
        sh_cal_rgb(ctx, comp, r, g, b);
    } else if (cs == SH_CS_GRAY && n_comp >= 1) {
        float v = bp_clampf((float)comp[0], 0.0f, 1.0f);
        *r = *g = *b = v;
    } else if (cs == SH_CS_CMYK && n_comp >= 4) {
        const float tintas[4] = {(float)comp[0], (float)comp[1], (float)comp[2], (float)comp[3]};
        float rgb[3];
        kripta_cmyk_rgb(tintas, rgb);
        *r = rgb[0]; *g = rgb[1]; *b = rgb[2];
    } else {
        *r = (n_comp >= 1) ? bp_clampf((float)comp[0], 0.0f, 1.0f) : 0.0f;
        *g = (n_comp >= 2) ? bp_clampf((float)comp[1], 0.0f, 1.0f) : *r;
        *b = (n_comp >= 3) ? bp_clampf((float)comp[2], 0.0f, 1.0f) : *r;
    }
}

static inline void sh_write_pixel(bp_surface *surf, int idx, float sr, float sg, float sb,
                                  uint8_t mask_val, bool fast_opaque, float alpha, bp_blend_mode bm) {
    if (fast_opaque && mask_val == 255 && surf->rgba[idx * 4 + 3] == 1.0f) {
        surf->rgba[idx * 4 + 0] = sr;
        surf->rgba[idx * 4 + 1] = sg;
        surf->rgba[idx * 4 + 2] = sb;
        surf->rgba[idx * 4 + 3] = 1.0f;
    } else {
        float eff_a = alpha * ((float)mask_val * (1.0f / 255.0f));
        bp_composite_pixel(surf, idx, sr, sg, sb, eff_a, bm);
    }
}

/* Diferencia de productos compensada. El término c*d se redondea una vez y se recupera su error con fma. */
static inline double sh1_dif_productos(double a, double b, double c, double d) {
    volatile double cd = c * d;
    return bp_fma(a, b, -cd) + bp_fma(-c, d, cd);
}

/* Resta compensada (FastTwoSum). Se conserva aparte la fracción de la traslación que desaparece al
 * restarla del centro del píxel. Los redondeos intermedios deben respetarse incluso con -ffast-math. */
static inline double sh1_resta(double a, double b, double *error) {
    volatile double s = a - b;
    if (fabs(a) >= fabs(b)) {
        volatile double t = a - s;
        *error = t - b;
    } else {
        volatile double t = s + b;
        *error = a - t;
    }
    return s;
}

/* En un sombreado de tipo 1 la función puede ser discontinua (ISO 32000-1, 8.7.4.5.2). Si la suma de la
 * traslación de la inversa cancela las cifras de u o v, el último bit puede cambiar el signo o dejar el
 * punto fuera de /Domain. Deshacer entonces la traslación antes de resolver el sistema. La cota solo
 * decide cuándo volver a calcular la coordenada, nunca fuerza a cero un punto cercano. */
static void sh1_origen(const sh_type1_ctx *ctx, int px, int py, double *u, double *v) {
    bool cu = fabs(*u) < ctx->tol_u, cv = fabs(*v) < ctx->tol_v;
    if ((!cu && !cv) || !(fabs(ctx->det) >= 1e-300)) return;
    bp_mat m = ctx->directa;
    double ex, ey;
    double x = sh1_resta((double)px + 0.5, m.e, &ex);
    double y = sh1_resta((double)py + 0.5, m.f, &ey);
    if (cu) {
        double r = (sh1_dif_productos(m.d, x, m.c, y) + sh1_dif_productos(m.d, ex, m.c, ey)) / ctx->det;
        if (isfinite(r)) *u = r;
    }
    if (cv) {
        double r = (sh1_dif_productos(m.a, y, m.b, x) + sh1_dif_productos(m.a, ey, m.b, ex)) / ctx->det;
        if (isfinite(r)) *v = r;
    }
}

/* Píxeles de una fila en que u o v pueden estar en la zona de duda de sh1_origen. A lo largo de la fila son
 * lineales, así que hay un tramo [ini, fin) por coordenada; van por orden de comienzo. */
typedef struct sh1_duda {
    int ini[2], fin[2];
} sh1_duda;

/* Tramo de |u + a * (px + 0.5)| < tol en [0, w), con dos píxeles de margen para los redondeos. */
static void sh1_duda_eje(double a, double u, double tol, int w, int *ini, int *fin) {
    double t = 2.0 * tol;
    *ini = w;
    *fin = w;
    if (fabs(u) > fabs(a) * (w + 1.0) + t) return;
    if (t >= fabs(a)) {     /* la zona mide más de un píxel, o la fila es paralela al eje */
        *ini = 0;
        return;
    }
    double c = -u / a;      /* aquí |c| < w + 2 */
    if (c >= w + 3.0) return;
    *ini = c > 3.0 ? (int)c - 3 : 0;
    *fin = c > 0.0 ? (int)c + 3 : 3;
}

/* De la fila que en x = 0 está en (u, v). */
static sh1_duda sh1_duda_fila(const sh_type1_ctx *ctx, double u, double v) {
    int w = ctx->ancho, iu, fu, iv, fv;
    sh1_duda_eje(ctx->inv.a, u, ctx->tol_u, w, &iu, &fu);
    sh1_duda_eje(ctx->inv.b, v, ctx->tol_v, w, &iv, &fv);
    return iu <= iv ? (sh1_duda){{iu, iv}, {fu, fv}} : (sh1_duda){{iv, iu}, {fv, fu}};
}

static __attribute__((noinline)) void sh1_duda_lote(const sh_type1_ctx *ctx, sh1_duda *d, int px, int py,
                                                    double uv[2][4]) {
    for (int l = 0; l < 4; l++) sh1_origen(ctx, px + l, py, &uv[0][l], &uv[1][l]);
    if (px + 4 < d->fin[0]) return;
    d->ini[0] = d->ini[1];
    d->fin[0] = d->fin[1];
    d->ini[1] = d->fin[1] = INT_MAX;
}

/* Los lotes de la fila, de izquierda a derecha. La copia deja uv en registros en los demás lotes. */
static inline void sh1_origen4(const sh_type1_ctx *ctx, sh1_duda *d, int px, int py, double uv[2][4]) {
    if (__builtin_expect(px + 3 < d->ini[0], 1)) return;
    double t[2][4];
    memcpy(t, uv, sizeof(t));
    sh1_duda_lote(ctx, d, px, py, t);
    memcpy(uv, t, sizeof(t));
}

/* Una pareja (u, v). SH1_FIJAR: ya redondeada, el compilador no puede reordenar ni fundir lo que sigue (cada compilador tiene
 * activa una de las dos barreras). */
typedef double sh1_par __attribute__((vector_size(16)));
#define SH1_FIJAR(p) do { BP_FIJARF(p); BP_PRODUCTO_SUELTO(p); } while (0)

/* La coordenada e en los centros c. El divisor se lee cada vez: si no, clang en x86-64 ve que dos grupos dividen por lo mismo, y multiplica
 * por su inverso, que no da los mismos bits. */
static inline __attribute__((always_inline)) sh1_par sh1_en_eje(const sh1_eje *e, sh1_par c) {
    const double escala = *(const volatile double *)&e->p;
    sh1_par p = {escala, escala};
    SH1_FIJAR(p);
    c *= (sh1_par){e->q, e->q};
    SH1_FIJAR(c);
    c /= p;
    SH1_FIJAR(c);
    c += (sh1_par){e->pos, e->pos};
    SH1_FIJAR(c);
    c -= (sh1_par){e->m, e->m};
    SH1_FIJAR(c);
    c *= (sh1_par){e->inv, e->inv};
    SH1_FIJAR(c);
    return c;
}

/* En los cuatro centros desde c. */
static __attribute__((noinline)) void sh1_en_eje4(const sh1_eje *e, double c, double t[4]) {
    const sh1_par p = sh1_en_eje(e, (sh1_par){c, c + 1.0}), q = sh1_en_eje(e, (sh1_par){c + 2.0, c + 3.0});
    t[0] = p[0], t[1] = p[1], t[2] = q[0], t[3] = q[1];
}

/* Una fila de la superficie, en la página: su centro, sus tramos de duda y, por ejes, la coordenada que no cambia en ella. */
typedef struct sh1_fila {
    double y, fija;
    sh1_duda duda;
} sh1_fila;

static inline sh1_fila sh1_fila_de(const sh_type1_ctx *ctx, int py) {
    const double y = (double)(py + ctx->y0) + 0.5;
    double u, v;
    bp_mat_apply(ctx->inv, 0.0, y, &u, &v);
    return (sh1_fila){y, ctx->ejes ? sh1_en_eje(&ctx->eje[!ctx->girado], (sh1_par){y, y})[0] : 0.0, sh1_duda_fila(ctx, u, v)};
}

/* Los puntos de los píxeles x a x + 3 de la página, con x múltiplo de 4. Cada redondeo está escrito, para que todos los caminos
 * entreguen los mismos bits; clang en arm64 funde la segunda suma. */
static inline __attribute__((always_inline)) void sh1_grupo(const sh_type1_ctx *ctx, const sh1_fila *f, int x, double uv[2][4]) {
    const bp_mat *i = &ctx->inv;
    const double c = (double)x + 0.5, y = f->y;
    if (ctx->ejes) {
        double t[4];
        if (ctx->columnas) memcpy(t, ctx->columnas + (x - (ctx->x0 & ~3)), sizeof(t));
        else sh1_en_eje4(&ctx->eje[ctx->girado], c, t);
        double *var = uv[ctx->girado], *fija = uv[!ctx->girado];
        for (int l = 0; l < 4; l++) var[l] = t[l];
        for (int l = 0; l < 4; l++) fija[l] = f->fija;
        return;
    }
    sh1_par p = (sh1_par){i->a, i->b} * (sh1_par){c, c};
    SH1_FIJAR(p);
    if (BP_CLANG_A64) {
        p = (sh1_par){bp_fma(i->c, y, p[0]), bp_fma(i->d, y, p[1])};
    } else {
        sh1_par q = (sh1_par){i->c, i->d} * (sh1_par){y, y};
        SH1_FIJAR(q);
        p += q;
    }
    SH1_FIJAR(p);
    p += (sh1_par){i->e, i->f};
    SH1_FIJAR(p);
    const double u = p[0], v = p[1];
    for (int l = 0; l < 4; l++) uv[0][l] = u + ctx->du[l];
    for (int l = 0; l < 4; l++) uv[1][l] = v + ctx->dv[l];
}

/* Los de los n píxeles desde px, uno a uno: cada uno, del grupo de cuatro que le toca en la página. */
static __attribute__((noinline)) void sh1_sueltos(const sh_type1_ctx *ctx, const sh1_fila *f, int px, int py, int n, double uv[2][4]) {
    double t[2][4];
    for (int l = 0; l < n; l++) {
        const int x = px + l + ctx->x0;
        if (l == 0 || (x & 3) == 0) sh1_grupo(ctx, f, x & ~3, t);
        uv[0][l] = t[0][x & 3];
        uv[1][l] = t[1][x & 3];
        sh1_origen(ctx, x, py + ctx->y0, &uv[0][l], &uv[1][l]);
    }
}

/* Los de los cuatro píxeles desde px, de izquierda a derecha. */
static inline __attribute__((always_inline)) void sh1_cuatro(const sh_type1_ctx *ctx, sh1_fila *f, int px, int py, double uv[2][4]) {
    const int x = px + ctx->x0;
    if (__builtin_expect((x & 3) != 0, 0)) {
        sh1_sueltos(ctx, f, px, py, 4, uv);
        return;
    }
    sh1_grupo(ctx, f, x, uv);
    sh1_origen4(ctx, &f->duda, x, py + ctx->y0, uv);
}

/* ¿Cae el punto en /BBox y en /Domain, ya ensanchados (sh1_bordes)? Fuera de /Domain no se pinta: el /Background es del patrón
 * (bp_patron_con_fondo), no del sombreado. */
static inline __attribute__((always_inline)) bool sh1_dentro(const sh_type1_ctx *ctx, double u, double v) {
    if (ctx->has_bbox) {
        double x, y;
        bp_mat_apply(ctx->sh_mat, u, v, &x, &y);
        if (x < ctx->bbox[0] || x > ctx->bbox[2] || y < ctx->bbox[1] || y > ctx->bbox[3]) return false;
    }
    return !(u < ctx->dom[0] || u > ctx->dom[1] || v < ctx->dom[2] || v > ctx->dom[3]);
}

/* ¿Se pintan los cuatro, sin que falte ninguno? */
static inline __attribute__((always_inline)) bool sh1_dentro4(const sh_type1_ctx *ctx, const uint8_t m[4], double uv[2][4]) {
    if (m[0] == 0 || m[1] == 0 || m[2] == 0 || m[3] == 0) return false;
    if (ctx->has_bbox) {
        for (int l = 0; l < 4; l++)
            if (!sh1_dentro(ctx, uv[0][l], uv[1][l])) return false;
        return true;
    }
    const double a = ctx->dom[0], b = ctx->dom[1], c = ctx->dom[2], d = ctx->dom[3];
    long long fuera = 0;
    for (int l = 0; l < 4; l++) fuera |= -(long long)(uv[0][l] < a) | -(long long)(uv[0][l] > b);
    for (int l = 0; l < 4; l++) fuera |= -(long long)(uv[1][l] < c) | -(long long)(uv[1][l] > d);
    return fuera == 0;
}

/* |v| como fracción p / q, con el signo en p: la escala de la página suele serlo (1008 / 1000) y en doble no cabe. La de términos
 * más pequeños a menos de cuatro ulp; false si pide un denominador de más de 2^20. */
static bool sh1_fraccion(double v, sh1_eje *e) {
    const double x = fabs(v);
    if (!(x > 0.0 && x < 0x1p20)) return false;
    double r = x, p0 = 1.0, q0 = 0.0, p = floor(x), q = 1.0;
    while (fabs(p / q - x) > 4.0 * DBL_EPSILON * x) {
        r = 1.0 / (r - floor(r));
        const double k = floor(r), p1 = k * p + p0, q1 = k * q + q0;
        if (!(q1 <= 0x1p20)) return false;
        p0 = p, q0 = q;
        p = p1, q = q1;
    }
    e->p = copysign(p, v);
    e->q = q;
    return true;
}

/* La coordenada que se estira por escala y va a pos, los dos de la página; y m_escala y m, de la matriz del sombreado. */
static bool sh1_eje_de(sh1_eje *e, double escala, double pos, double m_escala, double m) {
    if (!sh1_fraccion(escala, e)) return false;
    volatile double t = pos * e->q;
    t = t / e->p;
    e->pos = -t;
    e->m = m;
    t = 1.0 / m_escala;
    e->inv = t;
    /* pos - m se redondea en su última cifra: con dos desplazamientos enormes que se anulan, el punto se iría a otro píxel y no
     * casaría con sh1_duda_fila. Hasta aquí, ese redondeo no llega a 2^-11 píxeles; más allá, la cuenta con las dos matrices juntas. */
    return isfinite(e->inv) && (fabs(e->pos) + fabs(m)) * fabs(escala) < 0x1p40;
}

/* Si las dos matrices solo estiran, o la del sombreado además cambia los ejes, cada coordenada se calcula por su lado: el centro
 * del píxel se lleva a la página y de ahí al sombreado. Si no, con la inversa de las dos juntas. */
static bool sh1_ejes(sh_type1_ctx *ctx, bp_mat pag) {
    const bp_mat m = ctx->sh_mat;
    ctx->girado = m.a == 0.0 && m.d == 0.0;
    if (pag.b != 0.0 || pag.c != 0.0 || !(ctx->girado || (m.b == 0.0 && m.c == 0.0))) return false;
    if (ctx->girado) return sh1_eje_de(&ctx->eje[0], pag.d, pag.f, m.b, m.f) && sh1_eje_de(&ctx->eje[1], pag.a, pag.e, m.c, m.e);
    return sh1_eje_de(&ctx->eje[0], pag.a, pag.e, m.a, m.e) && sh1_eje_de(&ctx->eje[1], pag.d, pag.f, m.d, m.f);
}

/* Prepara la coordenada de cada columna, que es la misma en todas las filas. Hay que liberar ctx->columnas. */
static void sh1_columnas(sh_type1_ctx *ctx) {
    const int x0 = ctx->x0 & ~3, n = ((ctx->x0 + ctx->surf->w - 1) | 3) - x0 + 1;
    if (!ctx->ejes || !(ctx->columnas = (double *)malloc((size_t)n * sizeof(double)))) return;
    for (int i = 0; i < n; i += 4) sh1_en_eje4(&ctx->eje[ctx->girado], (double)(x0 + i) + 0.5, ctx->columnas + i);
}

static void sh1_pasos(sh_type1_ctx *ctx) {
    for (int l = 0; l < 4; l++) {
        ctx->du[l] = l * ctx->inv.a;
        ctx->dv[l] = l * ctx->inv.b;
    }
}

/* La geometría: en una ventana, la de la página, para que cada píxel dé los mismos bits en las dos. sh_mat ya está. */
static bool sh1_geometria(sh_type1_ctx *ctx, bp_mat ctm) {
    int e[2];
    const bool ventana = bp_vt_pagina(ctx->surf, &ctm, &ctx->x0, &ctx->y0);
    bp_vt_medidas_de(ctx->surf, ventana, e);
    const bp_mat m = ctx->directa = bp_mat_mul(ctx->sh_mat, ctm);
    if (!bp_mat_invert(m, &ctx->inv)) return false;
    ctx->ancho = e[0];
    /* Margen para redondeos en los productos, las sumas de cada fila y los incrementos de los lotes. */
    const double sx = 8.0 * DBL_EPSILON * (e[0] + fabs(m.e)), sy = 8.0 * DBL_EPSILON * (e[1] + fabs(m.f));
    ctx->tol_u = sx * fabs(ctx->inv.a) + sy * fabs(ctx->inv.c);
    ctx->tol_v = sx * fabs(ctx->inv.b) + sy * fabs(ctx->inv.d);
    ctx->det = sh1_dif_productos(m.a, m.d, m.b, m.c);
    sh1_pasos(ctx);
    ctx->ejes = sh1_ejes(ctx, ctm);
    if (!ctx->ejes) {
        ctx->girado = false;
        return true;
    }
    /* Por ejes se redondean además los dos desplazamientos por separado, aunque juntos se anulen. */
    ctx->tol_u += 8.0 * DBL_EPSILON * (fabs(ctx->eje[0].pos) + fabs(ctx->eje[0].m)) * fabs(ctx->eje[0].inv);
    ctx->tol_v += 8.0 * DBL_EPSILON * (fabs(ctx->eje[1].pos) + fabs(ctx->eje[1].m)) * fabs(ctx->eje[1].inv);
    return true;
}

/* Los bordes de /Domain y de /BBox son del sombreado (ISO 32000-1, 8.7.4.3 y 8.7.4.5.2). Si uno pasa justo por centros de píxel, el
 * redondeo de u y v lo dejaría fuera: los dos se ensanchan lo que mide ese error, y nunca más de 2^-10 píxeles.
 * Menos en el cero de /Domain: ahí el lado del punto es exacto (sh1_origen). */
static void sh1_bordes(sh_type1_ctx *ctx) {
    const bp_mat i = ctx->inv, m = ctx->sh_mat;
    const double pu = 0x1p-10 * (fabs(i.a) + fabs(i.c)), pv = 0x1p-10 * (fabs(i.b) + fabs(i.d));
    const double tu = fmin(ctx->tol_u, pu), tv = fmin(ctx->tol_v, pv);
    if (ctx->has_bbox) {
        /* x e y vuelven de u y v: su error, y el de deshacer la traslación de la matriz */
        const double *c = ctx->bbox;
        const double tx = fabs(m.a) * tu + fabs(m.c) * tv + 8.0 * DBL_EPSILON * (fabs(m.e) + fmax(fabs(c[0]), fabs(c[2])));
        const double ty = fabs(m.b) * tu + fabs(m.d) * tv + 8.0 * DBL_EPSILON * (fabs(m.f) + fmax(fabs(c[1]), fabs(c[3])));
        const double px = fabs(m.a) * pu + fabs(m.c) * pv, py = fabs(m.b) * pu + fabs(m.d) * pv;
        ctx->bbox[0] -= fmin(tx, px), ctx->bbox[2] += fmin(tx, px);
        ctx->bbox[1] -= fmin(ty, py), ctx->bbox[3] += fmin(ty, py);
    }
    for (int i = 0; i < 4; i++)
        if (ctx->dom[i] != 0.0) ctx->dom[i] += (i & 1 ? 1.0 : -1.0) * (i < 2 ? tu : tv);
}

static void render_sh1_punto(const sh_type1_ctx *ctx, int py, int px, uint8_t mask_val, double u, double v, bool fast_opaque,
                             int n_comp) {
    if (mask_val == 0 || !sh1_dentro(ctx, u, v)) return;
    double uv[2] = {u, v};
    double comp[4] = {0.0, 0.0, 0.0, 0.0};
    if (ctx->n_funcs == 1) {
        bp_func_eval(ctx->funcs[0], uv, 2, comp, n_comp);
    } else {
        for (int c = 0; c < ctx->n_funcs && c < 4; c++) {
            bp_func_eval(ctx->funcs[c], uv, 2, &comp[c], 1);
        }
    }
    float sr, sg, sb;
    sh_comp_to_rgb(ctx, comp, n_comp, &sr, &sg, &sb);
    sh_write_pixel(ctx->surf, py * ctx->surf->w + px, sr, sg, sb, mask_val, fast_opaque, ctx->alpha, ctx->bm);
}

static void render_sh1_scalar_pixel(const sh_type1_ctx *ctx, const sh1_fila *f, int py, int px,
                                    bool clip_y_ok, bool fast_opaque, int n_comp) {
    const uint8_t *cm = ctx->clip_mask;
    if (cm && (!clip_y_ok || px >= ctx->clip_w || cm[py * ctx->clip_w + px] == 0)) return;
    double uv4[2][4];
    sh1_sueltos(ctx, f, px, py, 1, uv4);
    render_sh1_punto(ctx, py, px, cm ? cm[py * ctx->clip_w + px] : 255, uv4[0][0], uv4[1][0], fast_opaque, n_comp);
}

#if defined(KRIPTA_F1)
#include "funciones/kripta_ps_tramos_ejecuta.inc"
#include "funciones/kripta_ps_lotes_enteros.inc"
#endif

static void render_sh1_rows(const sh_type1_ctx *ctx, int y0, int y1) {
#if defined(KRIPTA_F1)
    if (ctx->e1 && render_sh1_rows_e1(ctx, y0, y1)) return;
    if (ctx->f1 && render_sh1_rows_f1(ctx, y0, y1)) return;
#endif
    bp_surface *surf = ctx->surf;
    int w = surf->w;
    const uint8_t *cm = ctx->clip_mask;
    int cw = ctx->clip_w;
    int ch = ctx->clip_h;
    bool fast_opaque = (ctx->alpha == 1.0f && ctx->bm == BP_BM_NORMAL);
    int n_comp = SH_COMPS(ctx->cs_kind);

    for (int py = y0; py < y1; py++) {
        sh1_fila f = sh1_fila_de(ctx, py);
        int row_off = py * w;
        bool clip_y_ok = (!cm || py < ch);
        int px = 0;

        for (; px + 4 <= w; px += 4) {
            uint8_t m4[4] = {255, 255, 255, 255};
            if (cm) {
                if (!clip_y_ok || px + 3 >= cw) {
                    for (int l = 0; l < 4; l++) render_sh1_scalar_pixel(ctx, &f, py, px + l, clip_y_ok, fast_opaque, n_comp);
                    continue;
                }
                const uint8_t *mp = &cm[py * cw + px];
                m4[0] = mp[0]; m4[1] = mp[1]; m4[2] = mp[2]; m4[3] = mp[3];
                if ((m4[0] | m4[1] | m4[2] | m4[3]) == 0) continue;
            }

            double uv4[2][4];
            sh1_cuatro(ctx, &f, px, py, uv4);
            if (!sh1_dentro4(ctx, m4, uv4)) {
                for (int l = 0; l < 4; l++)
                    render_sh1_punto(ctx, py, px + l, m4[l], uv4[0][l], uv4[1][l], fast_opaque, n_comp);
                continue;
            }

            double comp4[4][4] = {{0}};
            if (ctx->n_funcs == 1) {
                bp_func_eval4(ctx->funcs[0], uv4, 2, comp4, n_comp);
            } else {
                for (int c = 0; c < ctx->n_funcs && c < 4; c++) {
                    bp_func_eval4(ctx->funcs[c], uv4, 2, &comp4[c], 1);
                }
            }

            for (int l = 0; l < 4; l++) {
                double lc[4] = {comp4[0][l], comp4[1][l], comp4[2][l], comp4[3][l]};
                float sr, sg, sb;
                sh_comp_to_rgb(ctx, lc, n_comp, &sr, &sg, &sb);
                sh_write_pixel(surf, row_off + px + l, sr, sg, sb, m4[l], fast_opaque, ctx->alpha, ctx->bm);
            }
        }

        for (; px < w; px++) {
            render_sh1_scalar_pixel(ctx, &f, py, px, clip_y_ok, fast_opaque, n_comp);
        }
    }
}

#if !defined(KRIPTA_OF1_SH1P)
typedef struct sh_type1_job {
    sh_type1_ctx *ctx;
} sh_type1_job;

static void *sh1_worker(void *arg) {
    sh_type1_ctx *ctx = ((sh_type1_job *)arg)->ctx;
    int h = ctx->surf->h;
    for (;;) {
        int y0 = __atomic_fetch_add(&ctx->next_y, 2, __ATOMIC_RELAXED);
        if (y0 >= h) break;
        int y1 = y0 + 2;
        if (y1 > h) y1 = h;
        render_sh1_rows(ctx, y0, y1);
    }
    return NULL;
}
#else
/* El trozo k de bp_p_repartir son las filas [2k, 2k+2). */
static void of1_sh1_trozo(void *arg, int k) {
    sh_type1_ctx *ctx = (sh_type1_ctx *)arg;
    int h = ctx->surf->h;
    int y0 = 2 * k;
    int y1 = y0 + 2;
    if (y1 > h) y1 = h;
    render_sh1_rows(ctx, y0, y1);
}
#endif

static sh_cs_kind parse_shading_colorspace(bp_doc *doc, bp_arena *arena, bp_val *cs_val, kripta_cal *cal) {
    cs_val = bp_resolve(doc, arena, cs_val);
    if (!cs_val) return SH_CS_RGB;
    if (cs_val->type == BP_VAL_NAME) {
        if (strcmp(cs_val->u.str.s, "DeviceGray") == 0 || strcmp(cs_val->u.str.s, "CalGray") == 0) {
            return SH_CS_GRAY;
        }
        if (strcmp(cs_val->u.str.s, "DeviceCMYK") == 0) {
            return SH_CS_CMYK;
        }
        return SH_CS_RGB;
    }
    if (cs_val->type == BP_VAL_ARRAY && cs_val->u.arr.len >= 1) {
        bp_val *cs0 = bp_resolve(doc, arena, cs_val->u.arr.items[0]);
        const bool cal_gris = bp_val_is_name(cs0, "CalGray");
        if (cal_gris || bp_val_is_name(cs0, "CalRGB")) {
            kripta_cal_leer(doc, arena, cs_val, cal);
            if (cal->hay) return cal_gris ? SH_CS_CALGRAY : SH_CS_CALRGB;
        }
        if (cal_gris || bp_val_is_name(cs0, "DeviceGray")) return SH_CS_GRAY;
        if (bp_val_is_name(cs0, "DeviceCMYK")) return SH_CS_CMYK;
        if (bp_val_is_name(cs0, "ICCBased") && cs_val->u.arr.len >= 2) {
            bp_val *icc = bp_resolve(doc, arena, cs_val->u.arr.items[1]);
            if (icc && icc->type == BP_VAL_STREAM) {
                int n = (int)bp_val_int(bp_dict_get_resolved(doc, arena, icc->u.stream.dict, "N"), 3);
                const kripta_cal *perfil = kripta_icc_cal(doc, arena, cs_val);
                if (perfil) {
                    *cal = *perfil;
                    return n == 1 ? SH_CS_CALGRAY : SH_CS_CALRGB;
                }
                if (n == 1) return SH_CS_GRAY;
                if (n == 4) {
                    cal->tintas = kripta_icc_tintas(doc, arena, cs_val);
                    return cal->tintas ? SH_CS_TINTAS : SH_CS_CMYK;
                }
            }
        }
    }
    return SH_CS_RGB;
}

#include "funciones/kripta_sombreado_tintas.inc" /* el mismo sombreado en Separation, DeviceN, Indexed o Lab */

int bp_render_shading_type1(bp_doc *doc, bp_arena *arena, const bp_val *sh_dict,
                            bp_mat ctm, const uint8_t *clip_mask, int clip_w, int clip_h,
                            float alpha, bp_blend_mode bm, bp_surface *surf, int num_threads) {
    if (!sh_dict || !surf || !surf->rgba || surf->w <= 0 || surf->h <= 0) return -1;
    sh_dict = bp_resolve(doc, arena, (bp_val *)sh_dict);
    if (!sh_dict) return -1;
    if (sh_dict->type == BP_VAL_STREAM) sh_dict = sh_dict->u.stream.dict;
    if (!sh_dict || sh_dict->type != BP_VAL_DICT) return -1;

    int comps = 0;
    struct bp_cs_info *tintas = bp_cs_especial(doc, arena, bp_dict_get(sh_dict, "ColorSpace"), &comps);
    if (tintas) {
        const int res = sh1_tintas_pintar(doc, arena, sh_dict, tintas, comps, ctm, clip_mask, clip_w, clip_h, alpha, bm, surf,
                                          num_threads);
        bp_cs_especial_liberar(tintas);
        return res;
    }

    sh_type1_ctx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.surf = surf;
    ctx.clip_mask = clip_mask;
    ctx.clip_w = (clip_w > 0) ? clip_w : surf->w;
    ctx.clip_h = (clip_h > 0) ? clip_h : surf->h;
    ctx.alpha = bp_clampf(alpha, 0.0f, 1.0f);
    ctx.bm = bm;

    ctx.cs_kind = parse_shading_colorspace(doc, arena, bp_dict_get(sh_dict, "ColorSpace"), &ctx.cal);

    ctx.dom[0] = 0.0; ctx.dom[1] = 1.0;
    ctx.dom[2] = 0.0; ctx.dom[3] = 1.0;
    int dom_len = 0;
    double *dom_arr = read_num_array(doc, arena, bp_dict_get(sh_dict, "Domain"), &dom_len);
    if (dom_arr && dom_len >= 4) {
        ctx.dom[0] = dom_arr[0]; ctx.dom[1] = dom_arr[1];
        ctx.dom[2] = dom_arr[2]; ctx.dom[3] = dom_arr[3];
    }
    free(dom_arr);
    if (ctx.dom[0] > ctx.dom[1]) { double t = ctx.dom[0]; ctx.dom[0] = ctx.dom[1]; ctx.dom[1] = t; }
    if (ctx.dom[2] > ctx.dom[3]) { double t = ctx.dom[2]; ctx.dom[2] = ctx.dom[3]; ctx.dom[3] = t; }

    ctx.sh_mat = bp_mat_identity();
    bp_val *mat_val = bp_dict_get_resolved(doc, arena, sh_dict, "Matrix");
    if (mat_val) {
        bp_read_matrix(doc, arena, mat_val, &ctx.sh_mat);
    }

    if (!sh1_geometria(&ctx, ctm)) {
        return 0;
    }

    bp_val *bbox_val = bp_dict_get_resolved(doc, arena, sh_dict, "BBox");
    if (bbox_val) {
        int b_len = 0;
        double *bb = read_num_array(doc, arena, bbox_val, &b_len);
        if (bb && b_len >= 4) {
            ctx.has_bbox = true;
            ctx.bbox[0] = bb[0] < bb[2] ? bb[0] : bb[2];
            ctx.bbox[1] = bb[1] < bb[3] ? bb[1] : bb[3];
            ctx.bbox[2] = bb[0] < bb[2] ? bb[2] : bb[0];
            ctx.bbox[3] = bb[1] < bb[3] ? bb[3] : bb[1];
        }
        free(bb);
    }
    sh1_bordes(&ctx);

    bp_val *fn_val = bp_dict_get_resolved(doc, arena, sh_dict, "Function");
    if (!fn_val) return -1;
    if (fn_val->type == BP_VAL_ARRAY) {
        int nf = fn_val->u.arr.len;
        if (nf <= 0 || nf > 4) return -1;
        ctx.n_funcs = nf;
        for (int i = 0; i < nf; i++) {
            ctx.funcs[i] = bp_func_compile(doc, arena, fn_val->u.arr.items[i]);
            if (!ctx.funcs[i]) {
                for (int k = 0; k < i; k++) bp_func_free(ctx.funcs[k]);
                return -1;
            }
        }
    } else {
        ctx.n_funcs = 1;
        ctx.funcs[0] = func_compile_modo(doc, arena, fn_val, num_threads > 1 ? num_threads : 1);
        if (!ctx.funcs[0]) return -1;
    }
    /* Son funciones de dos entradas (8.7.4.5.2); con otras no se pinta. */
    for (int i = 0; i < ctx.n_funcs; i++) {
        if (ctx.funcs[i]->kind == BP_FUNC_IDENTITY || ctx.funcs[i]->n_in == 2) continue;
        for (int k = 0; k < ctx.n_funcs; k++) bp_func_free(ctx.funcs[k]);
        return -1;
    }

#if defined(KRIPTA_F1)
    ctx.f1 = f1_sh1_usable(&ctx);
#endif
    int nt = (num_threads > 0) ? num_threads : 1;
    if (nt > surf->h) nt = surf->h;
    if (nt > 64) nt = 64;
    sh1_columnas(&ctx);

    bool hecho = false;
#if defined(KRIPTA_E1)
    ctx.e1 = e1_sh1_usable(&ctx);
#if defined(KRIPTA_KP2_FIRM) && defined(KRIPTA_OF1_SH1P) && KP2F_OK
    kp3_plan *kp3 = ctx.e1 ? NULL : kp3_nuevo(&ctx);
    if (kp3) {
        kp3_pagina(kp3, nt);
        kp3_liberar(kp3);
        hecho = true;
    }
#endif
    if (!hecho && ctx.funcs[0]->kind == BP_FUNC_TYPE4 && ctx.funcs[0]->u.t4.prog->f1_sin_plano) {
        /* No encaja en KP3_DIRECTO: hace falta el programa entero. Se compila del mismo texto, ya descomprimido. */
        bp_ps_func *fn = ctx.funcs[0];
        bp_ps_prog *corto = fn->u.t4.prog;
        fn->u.t4.prog = e1_ps_compile_bytes(corto->f1_texto, corto->f1_texto_n, fn, 0);
        ps_prog_free(corto);
        if (!fn->u.t4.prog) { bp_func_free(fn); free(ctx.columnas); return -1; }
        ctx.f1 = f1_sh1_usable(&ctx);
        ctx.e1 = e1_sh1_usable(&ctx);
    }
#endif
    if (hecho) {
        /* KP3_DIRECTO la ha pintado entera */
    } else if (nt <= 1 || surf->h < 32) {
        render_sh1_rows(&ctx, 0, surf->h);
    } else {
#ifdef KRIPTA_OF1_SH1P
        if (ctx.e1) kp_sh1_repartir(&ctx, nt); else
        bp_p_repartir(of1_sh1_trozo, &ctx, (surf->h + 1) / 2, nt);
#else
        pthread_t threads[64];
        sh_type1_job job = { &ctx };
        ctx.next_y = 0;
        int spawned = 0;
        for (int t = 0; t < nt - 1; t++) {
            if (bp_hilo_crear(&threads[t], NULL, sh1_worker, &job) == 0) {
                spawned++;
            }
        }
        sh1_worker(&job);
        for (int t = 0; t < spawned; t++) {
            pthread_join(threads[t], NULL);
        }
#endif
    }

    for (int i = 0; i < ctx.n_funcs; i++) {
        bp_func_free(ctx.funcs[i]);
    }
    free(ctx.columnas);
    return 0;
}
