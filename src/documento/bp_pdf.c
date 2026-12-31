/* SPDX-License-Identifier: AGPL-3.0-only */
/* Lectura del PDF: objetos, XRef (tablas y flujos), object streams, apertura del documento, árbol de páginas, esquema
 * y anotaciones. Obra derivada de Kret-PDF-Engine v0.1.0 (5b32cff, no0bie), AGPL-3.0-only, modificada por Kripta
 * Studios en 2026.
 *
 * El fichero puede ser hostil: todo desplazamiento, longitud y recuento que sale de él se comprueba antes de usarlo, y
 * la recursión tiene tope. Los objetos leídos viven en el bp_arena que pasa el llamador. La caché de object streams la
 * protege doc->cache_mu; la construcción del índice de páginas, g_tree_build_mu. */
#include "kripta_profile.h"
#ifdef __APPLE__
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE
#endif
#endif
#ifdef __linux__
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <sched.h>
#ifdef __GLIBC__
#include <malloc.h>
#endif
#endif
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "bp_internal.h"
#include "kripta_fuentes.h"
#include "flujos/bp_par_flate.h"

#ifdef KRIPTA_K7
#include <libdeflate.h>
#endif

#include "flujos/kripta_inflado.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdatomic.h>
#ifndef _WIN32
#include <sys/mman.h>
#endif
#include <sys/stat.h>
#include <unistd.h>

/* Memoria para una superficie que se va a rellenar entera. En Linux con ARM y memoria de sobra (bp_detect_hw_limits), se
 * pide alineada y en páginas de 2 MiB: con las de 4 KiB, cada una que se toca por primera vez entra en el núcleo, y un
 * lienzo son miles. Es solo un aviso: sin páginas grandes todo sigue igual. Una superficie de la que solo se toca una
 * parte va con malloc: aquí ocuparía más. Se suelta con free. */
#define BP_PAG_GRANDE ((size_t)2u << 20)
static atomic_bool bp_hay_grandes;

#ifdef MADV_HUGEPAGE
static void bp_pedir_grandes(void *p, size_t n) { (void)madvise(p, n, MADV_HUGEPAGE); }
static void *bp_alineada_grande(size_t n) {
    void *p = NULL;
    return posix_memalign(&p, BP_PAG_GRANDE, n) == 0 ? p : NULL;
}
#else
static void bp_pedir_grandes(void *p, size_t n) { (void)p; (void)n; }
static void *bp_alineada_grande(size_t n) { (void)n; return NULL; }
#endif

#ifdef __APPLE__
#include <sys/sysctl.h>
/* Prepara una zona grande que van a estrenar varios hilos a la vez. En macOS, cada página que se toca por primera vez entra
 * en el núcleo con el cerrojo de su objeto de memoria, y una reserva es un solo objeto, por grande que sea: los hilos
 * hacen cola, y con doce cada página cuesta unas diez veces más que con uno. El objeto no se crea hasta que se toca la
 * primera página, así que basta con que antes no todos los trozos tengan el mismo aviso para que cada uno tenga el suyo.
 * MADV_RANDOM solo cambia cuánto se lee por adelantado del disco. El contenido no se toca: vale también para memoria de
 * quien llama y para la que ya está en uso, donde no hace nada. */
void bp_memoria_partir(void *p, size_t n) {
    if (!p || n < ((size_t)2u << 20)) return;
    size_t trozo = (size_t)512u << 10;
    while (n / trozo > 512u) trozo *= 2u;
    const uintptr_t fin = (uintptr_t)p + n;
    for (uintptr_t a = ((uintptr_t)p + 2u * trozo - 1u) & ~(uintptr_t)(2u * trozo - 1u); a < fin && fin - a >= trozo; a += 2u * trozo)
        (void)madvise((void *)a, trozo, MADV_RANDOM);
}
/* Mientras un hilo interpreta la página los demás esperan: uno pide ya al sistema las páginas de la imagen, que si no estrenan
 * todos a la vez al pintar. Es solo un aviso, y el contenido no se toca. Por debajo de 8 MB no compensa crear el hilo; por encima de
 * 256 estrenarla se nota menos que pintarla. La idea es de GraimitoPDF (MIT o Apache-2.0). */
#define BP_ESTRENO_MIN ((size_t)8u << 20)
#define BP_ESTRENO_MAX ((size_t)256u << 20)
static void *bp_estreno_hilo(void *arg) {
    const bp_estreno *e = (const bp_estreno *)arg;
    const uintptr_t a = ((uintptr_t)e->p + 16383u) & ~(uintptr_t)16383u, z = ((uintptr_t)e->p + e->n) & ~(uintptr_t)16383u;
    (void)madvise((void *)a, z - a, MADV_WILLNEED);
    return NULL;
}
void bp_estreno_empezar(bp_estreno *e, void *p, size_t n) {
    e->p = p;
    e->n = n;
    e->hay = p && n >= BP_ESTRENO_MIN && n <= BP_ESTRENO_MAX && bp_pthread_create_small(&e->hilo, bp_estreno_hilo, e) == 0;
}
#else
void bp_memoria_partir(void *p, size_t n) { (void)p; (void)n; }
void bp_estreno_empezar(bp_estreno *e, void *p, size_t n) { (void)p; (void)n; e->hay = false; }
#endif
void bp_estreno_acabar(bp_estreno *e) {
    if (e->hay) pthread_join(e->hilo, NULL);
    e->hay = false;
}

/* La imagen de quien llama, que se escribe entera: en Linux con ARM, los trozos de 2 MiB que caben en ella, en páginas grandes.
 * Solo desde el tamaño que glibc casi siempre pide y devuelve al sistema de una vez (M_MMAP_THRESHOLD, en bp_detect_hw_limits):
 * el aviso se queda puesto en la zona, y en una menor lo heredaría lo que se reserve ahí después. Si una mayor sale de lo que
 * queda libre en la cima del montón (M_TOP_PAD), también se queda, hasta que esa cima vuelve al sistema. */
void bp_memoria_entera(void *p, size_t n) {
    const uintptr_t m = BP_PAG_GRANDE - 1u, ini = ((uintptr_t)p + m) & ~m, fin = ((uintptr_t)p + n) & ~m;
    if (p && n > ((size_t)32u << 20) && ini < fin && atomic_load_explicit(&bp_hay_grandes, memory_order_relaxed)) bp_pedir_grandes((void *)ini, fin - ini);
}

void *bp_malloc_paginas(size_t n) {
    if (n >= BP_PAG_GRANDE && n <= SIZE_MAX / 2u && atomic_load_explicit(&bp_hay_grandes, memory_order_relaxed)) {
        size_t r = (n + BP_PAG_GRANDE - 1u) & ~(BP_PAG_GRANDE - 1u);
        if (r - n > n / 16u) r = n; /* la cola se queda en páginas normales */
        void *p = bp_alineada_grande(r);
        if (p) {
            bp_pedir_grandes(p, r & ~(BP_PAG_GRANDE - 1u));
            return p;
        }
    }
    return malloc(n);
}

void *bp_malloc_grande(size_t n) {
    void *p = bp_malloc_paginas(n);
    bp_memoria_partir(p, n);
    return p;
}

void *bp_calloc_grande(size_t n, size_t tam) {
    if (tam == 0 || n > SIZE_MAX / 2u / tam || n * tam < BP_PAG_GRANDE ||
        !atomic_load_explicit(&bp_hay_grandes, memory_order_relaxed)) {
        void *z = calloc(n, tam);
        if (z) bp_memoria_partir(z, n * tam);
        return z;
    }
    void *p = bp_malloc_grande(n * tam);
    if (p) memset(p, 0, n * tam);
    return p;
}

static void *bp_vm_alloc(size_t sz) {
    if (sz == 0) sz = 4096;
#ifdef _WIN32
    void *p = VirtualAlloc(NULL, sz, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!p) {
        errno = ENOMEM; /* como mmap: lo mira resolve_unscanned_tree_node */
        bp_reserva_falto();
    }
    return p;
#else
    void *p = mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) { bp_reserva_falto(); return NULL; }
    return p;
#endif
}

static void bp_vm_free(void *p, size_t sz) {
#ifdef _WIN32
    (void)sz;
    if (p) VirtualFree(p, 0, MEM_RELEASE);
#else
    if (p && sz > 0) munmap(p, sz);
#endif
}

#define BP_CEROS_VM ((size_t)1 << 20)
void *bp_ceros_pedir(size_t n) { return n < BP_CEROS_VM ? calloc(n ? n : 1u, 1) : bp_vm_alloc(n); }
void bp_ceros_soltar(void *p, size_t n) {
    if (n < BP_CEROS_VM) free(p);
    else bp_vm_free(p, n);
}

static void *bp_vm_realloc(void *p, size_t old_sz, size_t new_sz) {
    void *np = bp_vm_alloc(new_sz);
    if (!np) return NULL;
    if (p && old_sz > 0) {
        size_t copy = old_sz < new_sz ? old_sz : new_sz;
        memcpy(np, p, copy);
        bp_vm_free(p, old_sz);
    }
    return np;
}

static bool pread_all(int fd, uint8_t *dst, size_t n, size_t off) {
    int64_t r = bp_pread_fd(fd, dst, n, (uint64_t)off);
    return r >= 0 && (size_t)r == n;
}

/* Character Classification & Helpers */

#define BP_CC_WS     1u
#define BP_CC_DEL    2u
#define BP_CC_SEP    3u
#define BP_CC_DIG    4u
#define BP_CC_UNSAFE 8u

static const uint8_t k_pdf_cls[256] = {
    [0x00] = BP_CC_WS,
    [0x09] = BP_CC_WS,
    [0x0A] = BP_CC_WS,
    [0x0C] = BP_CC_WS,
    [0x0D] = BP_CC_WS,
    [0x20] = BP_CC_WS,
    ['#']  = BP_CC_UNSAFE,
    ['%']  = BP_CC_DEL | BP_CC_UNSAFE,
    ['(']  = BP_CC_DEL | BP_CC_UNSAFE,
    [')']  = BP_CC_DEL | BP_CC_UNSAFE,
    ['/']  = BP_CC_DEL,
    ['0']  = BP_CC_DIG, ['1'] = BP_CC_DIG, ['2'] = BP_CC_DIG, ['3'] = BP_CC_DIG, ['4'] = BP_CC_DIG,
    ['5']  = BP_CC_DIG, ['6'] = BP_CC_DIG, ['7'] = BP_CC_DIG, ['8'] = BP_CC_DIG, ['9'] = BP_CC_DIG,
    ['<']  = BP_CC_DEL | BP_CC_UNSAFE,
    ['>']  = BP_CC_DEL | BP_CC_UNSAFE,
    ['[']  = BP_CC_DEL,
    [']']  = BP_CC_DEL,
    ['{']  = BP_CC_DEL,
    ['}']  = BP_CC_DEL,
};

static inline bool is_pdf_ws(uint8_t c) {
    return (k_pdf_cls[c] & BP_CC_WS) != 0;
}

static inline bool is_pdf_sep(uint8_t c) {
    return (k_pdf_cls[c] & BP_CC_SEP) != 0;
}

static inline int hex_val(uint8_t c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void skip_ws_comments(const uint8_t *buf, size_t len, size_t *pos) {
    size_t p = *pos;
    while (p < len) {
        uint8_t c = buf[p];
        if (is_pdf_ws(c)) {
            p++;
        } else if (c == '%') {
            p++;
            while (p < len && buf[p] != '\n' && buf[p] != '\r') p++;
        } else {
            break;
        }
    }
    *pos = p;
}

static void set_err(char *err_buf, size_t err_cap, const char *msg) {
    if (!err_buf || err_cap == 0) return;
    size_t n = strlen(msg);
    if (n >= err_cap) n = err_cap - 1;
    memcpy(err_buf, msg, n);
    err_buf[n] = '\0';
}

/* m / 10^k (k <= 27) con redondeo correcto: 64 bits del cociente de m entre 5^k, uno a uno, y en el último si sobra algo. */
static double bp_dividir_pot10(uint64_t m, int k) {
    uint64_t d = 1, q = 0;
    for (int i = 0; i < k; i++) d *= 5u;
    int e = -63 - k;
    while (!(m >> 63)) { m <<= 1; e--; }
    while (!(d >> 63)) { d <<= 1; e++; }
    bool acarreo = false;
    for (int i = 0; i < 64; i++) {
        q <<= 1;
        if (acarreo || m >= d) { m -= d; q |= 1u; }
        acarreo = (m >> 63) != 0;
        m <<= 1;
    }
    if (m != 0 || acarreo) q |= 1u;
    return ldexp((double)q, e);
}

const uint8_t *bp_leer_numero(const uint8_t *p, const uint8_t *end, double *v, bool *cifras) {
    static const double p10[23] = {1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11,
                                   1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22};
    const bool neg = p < end && *p == '-';
    if (p < end && (*p == '-' || *p == '+')) p++;
    /* m * 10^e con las 19 primeras cifras significativas (caben en 64 bits); las demás se truncan */
    uint64_t m = 0;
    int64_t e = 0;
    int sig = 0;
    bool alguna = false, decimales = false;
    for (; p < end; p++) {
        const unsigned c = (unsigned)*p - '0';
        if (c < 10u) {
            alguna = true;
            if (sig < 19) {
                m = m * 10u + c;
                sig += m != 0;
                e -= decimales;
            } else {
                e += !decimales;
            }
        } else if (*p == '.' && !decimales) {
            decimales = true;
        } else {
            break;
        }
    }
    if (alguna && p < end && (*p == 'e' || *p == 'E')) {
        const uint8_t *q = p + 1;
        const bool eneg = q < end && *q == '-';
        if (q < end && (*q == '-' || *q == '+')) q++;
        if (q < end && (unsigned)*q - '0' < 10u) {
            int x = 0;
            for (; q < end && (unsigned)*q - '0' < 10u; q++)
                if (x < 400) x = x * 10 + (*q - '0');
            e += eneg ? -x : x;
            p = q;
        }
    }
    while (m != 0 && m % 10u == 0) { m /= 10u; e++; } /* así m y e no dependen de cómo se escriba el número */

    double r;
    if (m == 0) r = 0.0;
    else if (m <= (UINT64_C(1) << 53) && e >= -22 && e <= 22) r = e < 0 ? (double)m / p10[-e] : (double)m * p10[e];
    else if (e < 0 && e >= -27) r = bp_dividir_pot10(m, (int)-e);
    else {
        for (; e > 0 && m <= UINT64_MAX / 10u; e--) m *= 10u;
        r = (double)m * pow(10.0, (double)e);
    }
    *v = neg ? -r : r;
    if (cifras) *cifras = alguna;
    return p;
}

const uint8_t *bp_numero_resto(const uint8_t *q, const uint8_t *end) {
    if (q == end || *q != '-') return q;
    while (q < end && (*q == '-' || *q == '.' || (unsigned)*q - '0' < 10u)) q++;
    return q;
}

static double safe_parse_double(const uint8_t *buf, size_t len, size_t *pos) {
    double v;
    *pos = (size_t)(bp_leer_numero(buf + *pos, buf + len, &v, NULL) - buf);
    return v;
}

/* PDF Value Allocation & Parsing */

_Thread_local unsigned bp_faltas;

static bp_val *alloc_val(bp_arena *arena, bp_val_type type) {
    bp_val *v = (bp_val *)bp_arena_alloc(arena, sizeof(bp_val));
    if (!v) return NULL;
    memset(v, 0, sizeof(*v));
    v->type = type;
    return v;
}

static bp_val *parse_obj_depth(bp_doc *doc, bp_arena *arena, const uint8_t *buf,
                               size_t len, size_t *pos, int depth, int cur_obj_num);

static bool parse_uint_token(const uint8_t *buf, size_t len, size_t *pos, int64_t *out) {
    size_t p = *pos;
    if (p >= len || buf[p] < '0' || buf[p] > '9') return false;
    uint64_t v = 0;
    while (p < len && buf[p] >= '0' && buf[p] <= '9') {
        if (v > (uint64_t)INT64_MAX / 10ULL) return false;
        v = v * 10ULL + (uint64_t)(buf[p] - '0');
        p++;
    }
    if (p < len && !is_pdf_sep(buf[p])) return false;
    *pos = p;
    *out = (int64_t)v;
    return true;
}

static bp_val *parse_name(bp_arena *arena, const uint8_t *buf, size_t len, size_t *pos) {
    size_t p = *pos + 1; /* skip '/' */
    size_t start = p;
    bool has_hex = false;
    while (p < len && !is_pdf_sep(buf[p])) {
        if (buf[p] == '#') has_hex = true;
        p++;
    }
    *pos = p;
    size_t raw_len = p - start;
    bp_val *v = alloc_val(arena, BP_VAL_NAME);
    if (!v) return NULL;

    if (!has_hex) {
        v->u.str.s = bp_arena_strdup(arena, (const char *)(buf + start), raw_len);
        v->u.str.len = raw_len;
        return v->u.str.s ? v : NULL; /* quien lee un nombre o una cadena no vuelve a mirar si hay letras */
    }

    char *dst = (char *)bp_arena_alloc(arena, raw_len + 1);
    if (!dst) return NULL;
    size_t out_n = 0;
    for (size_t i = start; i < p; i++) {
        if (buf[i] == '#' && i + 2 < p) {
            int h1 = hex_val(buf[i + 1]);
            int h2 = hex_val(buf[i + 2]);
            if (h1 >= 0 && h2 >= 0) {
                dst[out_n++] = (char)((h1 << 4) | h2);
                i += 2;
                continue;
            }
        }
        dst[out_n++] = (char)buf[i];
    }
    dst[out_n] = '\0';
    v->u.str.s = dst;
    v->u.str.len = out_n;
    return v;
}

static bp_val *parse_literal_string(bp_arena *arena, const uint8_t *buf, size_t len, size_t *pos) {
    size_t p = *pos + 1; /* skip '(' */
    uint8_t stack_buf[512];
    uint8_t *out = stack_buf;
    size_t out_len = 0;
    size_t out_cap = sizeof(stack_buf);
    bool heap_alloc = false;
    int paren_depth = 1;

    while (p < len && paren_depth > 0) {
        uint8_t c = buf[p++];
        uint8_t emit = 0;
        bool do_emit = true;

        if (c == '(') {
            paren_depth++;
            emit = '(';
        } else if (c == ')') {
            paren_depth--;
            if (paren_depth == 0) break;
            emit = ')';
        } else if (c == '\\') {
            if (p >= len) break;
            uint8_t e = buf[p++];
            switch (e) {
                case 'n': emit = '\n'; break;
                case 'r': emit = '\r'; break;
                case 't': emit = '\t'; break;
                case 'b': emit = '\b'; break;
                case 'f': emit = '\f'; break;
                case '(': emit = '('; break;
                case ')': emit = ')'; break;
                case '\\': emit = '\\'; break;
                case '\r':
                    if (p < len && buf[p] == '\n') p++;
                    do_emit = false;
                    break;
                case '\n':
                    do_emit = false;
                    break;
                default:
                    if (e >= '0' && e <= '7') {
                        int oct = e - '0';
                        for (int k = 0; k < 2 && p < len && buf[p] >= '0' && buf[p] <= '7'; k++) {
                            oct = (oct << 3) | (buf[p++] - '0');
                        }
                        emit = (uint8_t)(oct & 0xFF);
                    } else {
                        emit = e;
                    }
                    break;
            }
        } else if (c == '\r') {
            if (p < len && buf[p] == '\n') p++;
            emit = '\n';
        } else {
            emit = c;
        }

        if (do_emit) {
            if (out_len == out_cap) {
                size_t new_cap = out_cap * 2;
                uint8_t *nb = (uint8_t *)bp_o_falta(malloc(new_cap));
                if (!nb) {
                    if (heap_alloc) free(out);
                    return NULL;
                }
                memcpy(nb, out, out_len);
                if (heap_alloc) free(out);
                out = nb;
                out_cap = new_cap;
                heap_alloc = true;
            }
            out[out_len++] = emit;
        }
    }

    *pos = p;
    bp_val *v = alloc_val(arena, BP_VAL_STR);
    if (v) {
        v->u.str.s = bp_arena_strdup(arena, (const char *)out, out_len);
        v->u.str.len = out_len;
        if (!v->u.str.s) v = NULL;
    }
    if (heap_alloc) free(out);
    return v;
}

static bp_val *parse_hex_string(bp_arena *arena, const uint8_t *buf, size_t len, size_t *pos) {
    size_t p = *pos + 1; /* skip '<' */
    uint8_t stack_buf[256];
    uint8_t *out = stack_buf;
    size_t out_len = 0;
    size_t out_cap = sizeof(stack_buf);
    bool heap_alloc = false;
    int hi = -1;

    while (p < len) {
        uint8_t c = buf[p++];
        if (c == '>') break;
        if (is_pdf_ws(c)) continue;
        int d = hex_val(c);
        if (d < 0) continue;
        if (hi < 0) {
            hi = d;
        } else {
            uint8_t byte = (uint8_t)((hi << 4) | d);
            hi = -1;
            if (out_len == out_cap) {
                size_t new_cap = out_cap * 2;
                uint8_t *nb = (uint8_t *)bp_o_falta(malloc(new_cap));
                if (!nb) {
                    if (heap_alloc) free(out);
                    return NULL;
                }
                memcpy(nb, out, out_len);
                if (heap_alloc) free(out);
                out = nb;
                out_cap = new_cap;
                heap_alloc = true;
            }
            out[out_len++] = byte;
        }
    }
    if (hi >= 0) {
        if (out_len == out_cap) {
            uint8_t *nb = (uint8_t *)bp_o_falta(malloc(out_cap + 1));
            if (!nb) {
                if (heap_alloc) free(out);
                return NULL;
            }
            memcpy(nb, out, out_len);
            if (heap_alloc) free(out);
            out = nb;
            heap_alloc = true;
        }
        out[out_len++] = (uint8_t)(hi << 4);
    }

    *pos = p;
    bp_val *v = alloc_val(arena, BP_VAL_STR);
    if (v) {
        v->u.str.s = bp_arena_strdup(arena, (const char *)out, out_len);
        v->u.str.len = out_len;
        if (!v->u.str.s) v = NULL;
    }
    if (heap_alloc) free(out);
    return v;
}

static bp_val *parse_array(bp_doc *doc, bp_arena *arena, const uint8_t *buf,
                           size_t len, size_t *pos, int depth, int cur_obj_num) {
    *pos += 1; /* skip '[' */
    bp_val *stack_items[64];
    bp_val **items = stack_items;
    int count = 0;
    int cap = 64;
    bool heap_alloc = false;

    for (;;) {
        skip_ws_comments(buf, len, pos);
        if (*pos >= len) break;
        if (buf[*pos] == ']') {
            *pos += 1;
            break;
        }
        size_t before = *pos;
        bp_val *elem = parse_obj_depth(doc, arena, buf, len, pos, depth + 1, cur_obj_num);
        if (!elem) {
            if (arena->lleno) break;
            if (*pos == before) *pos += 1;
            continue;
        }
        if (count == cap) {
            int new_cap = cap * 2;
            bp_val **ni = (bp_val **)bp_o_falta(malloc((size_t)new_cap * sizeof(bp_val *)));
            if (!ni) {
                if (heap_alloc) free(items);
                return NULL;
            }
            memcpy(ni, items, (size_t)count * sizeof(bp_val *));
            if (heap_alloc) free(items);
            items = ni;
            cap = new_cap;
            heap_alloc = true;
        }
        items[count++] = elem;
    }

    bp_val *v = alloc_val(arena, BP_VAL_ARRAY);
    if (v) {
        v->u.arr.len = count;
        v->u.arr.cap = count;
        if (count > 0) {
            v->u.arr.items = (bp_val **)bp_arena_alloc(arena, (size_t)count * sizeof(bp_val *));
            if (v->u.arr.items) {
                memcpy(v->u.arr.items, items, (size_t)count * sizeof(bp_val *));
            } else {
                v->u.arr.len = 0;
            }
        }
    }
    if (heap_alloc) free(items);
    return v;
}

static bp_val *cargar_objeto(bp_doc *doc, bp_arena *arena, int obj_num, bool numero);
/* Entre bp_leer_leido y bp_leer_todo; y si ha faltado algo, no vale nada de lo que se esté leyendo. */
static _Thread_local enum { BP_LEE_TODO, BP_LEE_LEIDO, BP_LEE_FALTA } bp_lee;
/* bp_leer_propia: este hilo lee por su cuenta, sin lo que el documento recuerda. */
static _Thread_local bool bp_lee_propia;
/* kripta_cifrado.inc */
static void bp_cifra_largo(const struct bp_cifra *c, size_t data_off, size_t *len);
static void bp_cifra_cadenas(const struct bp_cifra *c, bp_val *v, int num, int gen);
/* kripta_reparar.inc */
static size_t bp_rep_largo(bp_doc *doc, const uint8_t *buf, size_t len, size_t datos, bool dado, size_t n);
static void bp_rep_marcas_liberar(struct bp_rep_marcas *m);
static void bp_rep_vivos_liberar(struct bp_rep_lista *l);
static size_t bp_rep_rescatar(bp_doc *doc, int num);
static bool bp_rep_largo_bien(const uint8_t *buf, size_t len, size_t datos, size_t n);

#include "documento/kripta_dic_ancho.inc"

static bp_val *parse_dict_and_stream(bp_doc *doc, bp_arena *arena, const uint8_t *buf,
                                     size_t len, size_t *pos, int depth, int cur_obj_num) {
    *pos += 2; /* skip "<<" */
    bp_dict_kv stack_kvs[BP_DIC_CORTO];
    bp_dict_kv *kvs = stack_kvs;
    int count = 0;
    int cap = BP_DIC_CORTO;
    bool heap_alloc = false;

    for (;;) {
        skip_ws_comments(buf, len, pos);
        if (*pos + 1 < len && buf[*pos] == '>' && buf[*pos + 1] == '>') {
            *pos += 2;
            break;
        }
        if (*pos >= len) break;

        if (buf[*pos] != '/') {
            /* Recover from unexpected token */
            size_t before = *pos;
            (void)parse_obj_depth(doc, arena, buf, len, pos, depth + 1, cur_obj_num);
            if (arena->lleno) break;
            if (*pos == before) *pos += 1;
            continue;
        }

        bp_val *key_val = parse_name(arena, buf, len, pos);
        if (!key_val) break;

        skip_ws_comments(buf, len, pos);
        if (*pos + 1 < len && buf[*pos] == '>' && buf[*pos + 1] == '>') {
            *pos += 2;
            break;
        }

        size_t before = *pos;
        bp_val *val = parse_obj_depth(doc, arena, buf, len, pos, depth + 1, cur_obj_num);
        if (!val) {
            if (arena->lleno) break;
            if (*pos == before && *pos < len) *pos += 1; /* una clave cortada por el final: pasarse la daría por entera (objstm_leer) */
            continue;
        }
        /* Una entrada con valor null es como si no estuviera (7.3.7): ni se guarda, ni tapa lo que se hereda. */
        if (val->type == BP_VAL_NULL) continue;

        /* Update existing key if duplicated, else append. Los anchos se juntan al cerrarlos. */
        int found = -1;
        for (int i = 0; count <= BP_DIC_CORTO && i < count; i++) {
            if (strcmp(kvs[i].key, key_val->u.str.s) == 0) {
                found = i;
                break;
            }
        }
        if (found >= 0) {
            kvs[found].val = val;
        } else {
            if (count == cap) {
                int new_cap = cap * 2;
                bp_dict_kv *nk = (bp_dict_kv *)bp_o_falta(malloc((size_t)new_cap * sizeof(bp_dict_kv)));
                if (!nk) {
                    if (heap_alloc) free(kvs);
                    return NULL;
                }
                memcpy(nk, kvs, (size_t)count * sizeof(bp_dict_kv));
                if (heap_alloc) free(kvs);
                kvs = nk;
                cap = new_cap;
                heap_alloc = true;
            }
            kvs[count].key = key_val->u.str.s;
            kvs[count].val = val;
            count++;
        }
    }

    int *orden = NULL;
    if (count > BP_DIC_CORTO) {
        count = bp_dict_juntar(arena, kvs, count, &orden);
        if (count < 0) {
            if (heap_alloc) free(kvs);
            return NULL;
        }
    }

    bp_val *dict_val = alloc_val(arena, BP_VAL_DICT);
    if (dict_val) {
        dict_val->u.dict.len = count;
        dict_val->u.dict.cap = count;
        dict_val->u.dict.obj_num = cur_obj_num > 0 ? cur_obj_num : 0;
        if (count > 0) {
            dict_val->u.dict.kvs = (bp_dict_kv *)bp_arena_alloc(arena, (size_t)count * sizeof(bp_dict_kv));
            if (dict_val->u.dict.kvs) {
                memcpy(dict_val->u.dict.kvs, kvs, (size_t)count * sizeof(bp_dict_kv));
                dict_val->u.dict.orden = orden;
            } else {
                dict_val->u.dict.len = 0;
            }
        }
    }
    if (heap_alloc) free(kvs);
    if (!dict_val) return NULL;

    /* Check if followed by "stream" keyword (only valid on direct doc->data objects) */
    if (doc && buf >= doc->data && buf <= doc->data + doc->data_len) {
        size_t sp = *pos;
        skip_ws_comments(buf, len, &sp);
        if (sp + 6 <= len && memcmp(buf + sp, "stream", 6) == 0) {
            size_t eol = sp + 6;
            while (eol < len && (buf[eol] == ' ' || buf[eol] == '\t')) eol++;
            if (eol + 1 < len && buf[eol] == '\r' && buf[eol + 1] == '\n') {
                eol += 2;
            } else if (eol < len && (buf[eol] == '\n' || buf[eol] == '\r')) {
                eol += 1;
            } else {
                return dict_val;
            }

            size_t data_off = (size_t)((buf + eol) - doc->data);
            size_t slen = 0;
            bool have_len = false;
            bp_val *lv = bp_dict_get(dict_val, "Length");
            if (lv) {
                if (lv->type == BP_VAL_INT && lv->u.i >= 0) {
                    slen = (size_t)lv->u.i;
                    have_len = true;
                } else if (lv->type == BP_VAL_REF && depth == 0 && lv->u.ref.num != cur_obj_num) {
                    bp_val *rlv = cargar_objeto(doc, arena, lv->u.ref.num, true);
                    if (rlv && rlv->type == BP_VAL_INT && rlv->u.i >= 0) {
                        slen = (size_t)rlv->u.i;
                        have_len = true;
                    }
                }
            }

            if (bp_lee == BP_LEE_FALTA) return dict_val;
            slen = bp_rep_largo(doc, buf, len, eol, have_len, slen);
            if (data_off + slen > doc->data_len) slen = (data_off < doc->data_len) ? (doc->data_len - data_off) : 0;
            if (doc->cifra) bp_cifra_largo(doc->cifra, data_off, &slen);

            *pos = eol + slen;
            bp_val *stm = alloc_val(arena, BP_VAL_STREAM);
            if (!stm) return NULL;
            stm->u.stream.dict = dict_val;
            stm->u.stream.data_off = data_off;
            stm->u.stream.data_len = slen;
            stm->u.stream.obj_num = cur_obj_num;
            return stm;
        }
    }

    return dict_val;
}

static bp_val *parse_num_or_ref(bp_arena *arena, const uint8_t *buf, size_t len, size_t *pos) {
    size_t start = *pos;
    size_t p = start;
    bool has_sign = false;
    bool has_dot = false;
    bool has_exp = false;

    if (p < len && (buf[p] == '+' || buf[p] == '-')) {
        has_sign = true;
        p++;
    }
    size_t digits_start = p;
    while (p < len && buf[p] >= '0' && buf[p] <= '9') p++;
    if (p < len && buf[p] == '.') {
        has_dot = true;
        p++;
        while (p < len && buf[p] >= '0' && buf[p] <= '9') p++;
    }
    if (p > digits_start && p < len && (buf[p] == 'e' || buf[p] == 'E')) {
        size_t ep = p + 1;
        if (ep < len && (buf[ep] == '+' || buf[ep] == '-')) ep++;
        if (ep < len && buf[ep] >= '0' && buf[ep] <= '9') {
            has_exp = true;
            p = ep;
            while (p < len && buf[p] >= '0' && buf[p] <= '9') p++;
        }
    }

    if (p == start || (has_sign && p == start + 1 && !has_dot)) {
        return NULL;
    }

    if (!has_sign && !has_dot && !has_exp) {
        /* Integer: check for indirect reference N G R */
        uint64_t iv = 0;
        bool overflow = false;
        for (size_t k = start; k < p; k++) {
            uint64_t d = (uint64_t)(buf[k] - '0');
            if (iv > ((uint64_t)INT64_MAX - d) / 10ULL) {
                overflow = true;
                break;
            }
            iv = iv * 10ULL + d;
        }

        if (!overflow && iv <= (uint64_t)INT_MAX) {
            size_t look = p;
            skip_ws_comments(buf, len, &look);
            int64_t gen = 0;
            if (parse_uint_token(buf, len, &look, &gen) && gen >= 0 && gen <= INT_MAX) {
                skip_ws_comments(buf, len, &look);
                if (look < len && buf[look] == 'R' && (look + 1 >= len || is_pdf_sep(buf[look + 1]))) {
                    *pos = look + 1;
                    bp_val *rv = alloc_val(arena, BP_VAL_REF);
                    if (rv) {
                        rv->u.ref.num = (int)iv;
                        rv->u.ref.gen = (int)gen;
                    }
                    return rv;
                }
            }
        }

        *pos = p;
        if (!overflow) {
            bp_val *v = alloc_val(arena, BP_VAL_INT);
            if (v) v->u.i = (int64_t)iv;
            return v;
        }
        size_t tmp_p = start;
        double dv = safe_parse_double(buf, len, &tmp_p);
        bp_val *v = alloc_val(arena, BP_VAL_REAL);
        if (v) v->u.r = dv;
        return v;
    }

    if (!has_dot && !has_exp) {
        /* Signed integer */
        bool neg = (buf[start] == '-');
        uint64_t iv = 0;
        bool overflow = false;
        for (size_t k = start + 1; k < p; k++) {
            uint64_t d = (uint64_t)(buf[k] - '0');
            uint64_t limit = neg ? ((uint64_t)INT64_MAX + 1ULL) : (uint64_t)INT64_MAX;
            if (iv > (limit - d) / 10ULL) {
                overflow = true;
                break;
            }
            iv = iv * 10ULL + d;
        }
        *pos = p;
        if (!overflow) {
            bp_val *v = alloc_val(arena, BP_VAL_INT);
            if (v) {
                if (neg) {
                    v->u.i = (iv == (uint64_t)INT64_MAX + 1ULL) ? INT64_MIN : -(int64_t)iv;
                } else {
                    v->u.i = (int64_t)iv;
                }
            }
            return v;
        }
        size_t tmp_p = start;
        double dv = safe_parse_double(buf, len, &tmp_p);
        bp_val *v = alloc_val(arena, BP_VAL_REAL);
        if (v) v->u.r = dv;
        return v;
    }

    size_t tmp_p = start;
    double dv = safe_parse_double(buf, len, &tmp_p);
    *pos = tmp_p;
    bp_val *v = alloc_val(arena, BP_VAL_REAL);
    if (v) v->u.r = dv;
    return v;
}

static bp_val *parse_obj_depth(bp_doc *doc, bp_arena *arena, const uint8_t *buf,
                               size_t len, size_t *pos, int depth, int cur_obj_num) {
    if (!arena || !buf || !pos || depth > 256) return NULL;
    if (depth > 0 && depth % BP_PILA_CADA == 0 && !bp_pila_para_objetos()) return NULL;
    skip_ws_comments(buf, len, pos);
    size_t p = *pos;
    if (p >= len) return NULL;

    uint8_t c = buf[p];
    if (c == '/') return parse_name(arena, buf, len, pos);
    if (c == '(') return parse_literal_string(arena, buf, len, pos);
    if (c == '<') {
        if (p + 1 < len && buf[p + 1] == '<') {
            return parse_dict_and_stream(doc, arena, buf, len, pos, depth, cur_obj_num);
        }
        return parse_hex_string(arena, buf, len, pos);
    }
    if (c == '[') return parse_array(doc, arena, buf, len, pos, depth, cur_obj_num);
    if ((c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.') {
        return parse_num_or_ref(arena, buf, len, pos);
    }
    if (p + 4 <= len && memcmp(buf + p, "true", 4) == 0 && (p + 4 >= len || is_pdf_sep(buf[p + 4]))) {
        *pos = p + 4;
        bp_val *v = alloc_val(arena, BP_VAL_BOOL);
        if (v) v->u.b = 1;
        return v;
    }
    if (p + 5 <= len && memcmp(buf + p, "false", 5) == 0 && (p + 5 >= len || is_pdf_sep(buf[p + 5]))) {
        *pos = p + 5;
        bp_val *v = alloc_val(arena, BP_VAL_BOOL);
        if (v) v->u.b = 0;
        return v;
    }
    if (p + 4 <= len && memcmp(buf + p, "null", 4) == 0 && (p + 4 >= len || is_pdf_sep(buf[p + 4]))) {
        *pos = p + 4;
        return alloc_val(arena, BP_VAL_NULL);
    }
    return NULL;
}

bp_val *bp_parse_obj_at(bp_doc *doc, bp_arena *arena, const uint8_t *buf, size_t len, size_t *pos) {
    return parse_obj_depth(doc, arena, buf, len, pos, 0, -1);
}

/* ObjStm LRU Cache & Object Loading */

static void free_objstm_slot(bp_objstm_slot *s) {
    free(s->buf);
    free(s->obj_nums);
    free(s->obj_offs);
    memset(s, 0, sizeof(*s));
    s->stm_obj_num = -1;
}

/* La tabla del principio de un object stream: n parejas (número, posición) en los first primeros bytes de buf. */
static bool objstm_tabla(const uint8_t *buf, size_t first, int n, int **nums, size_t **offs) {
    int *obj_nums = (int *)bp_o_falta(malloc((size_t)n * sizeof(int)));
    size_t *obj_offs = (size_t *)bp_o_falta(malloc((size_t)n * sizeof(size_t)));
    bool bien = obj_nums && obj_offs;
    size_t pos = 0;
    for (int i = 0; bien && i < n; i++) {
        int64_t onum = 0, ooff = 0;
        skip_ws_comments(buf, first, &pos);
        bien = parse_uint_token(buf, first, &pos, &onum);
        if (!bien) break;
        skip_ws_comments(buf, first, &pos);
        bien = parse_uint_token(buf, first, &pos, &ooff);
        obj_nums[i] = (int)onum;
        obj_offs[i] = (size_t)ooff;
    }
    if (!bien) {
        free(obj_nums);
        free(obj_offs);
        return false;
    }
    *nums = obj_nums;
    *offs = obj_offs;
    return true;
}

/* Con menos bytes comprimidos, un object stream se infla entero. */
#define BP_OBJSTM_PARTE_MIN 16384u
#define BP_OBJSTM_PARTE_MAS 2048u /* lo que se infla de más, para no volver por un objeto corto */

/* Llena *s con el principio del object stream stm_val, hasta pasado el objeto idx. false, sin nada en *s, si no se puede o
 * si es casi todo el flujo: hay que inflarlo entero. */
static bool objstm_hasta(bp_doc *doc, bp_arena *arena, const bp_val *stm_val, int n, size_t first, int idx, bp_objstm_slot *s) {
    if (idx < 0 || idx >= n || stm_val->u.stream.data_len > SIZE_MAX / 2 || first > stm_val->u.stream.data_len * 2) return false;
    bp_inicio *h = bp_inicio_abrir(doc, arena, stm_val, BP_OBJSTM_PARTE_MIN);
    if (!h) return false;
    size_t len = 0;
    bool bien = bp_inicio_hasta(doc, h, first + BP_OBJSTM_PARTE_MAS) &&
                objstm_tabla(bp_inicio_datos(h, &len), first, n, &s->obj_nums, &s->obj_offs);
    if (bien) {
        size_t fin = SIZE_MAX, ultimo = 0; /* dónde empiezan el objeto que sigue a idx y el último */
        for (int i = 0; i < n; i++) {
            const size_t o = s->obj_offs[i];
            if (o > s->obj_offs[idx] && o < fin) fin = o;
            if (o > ultimo) ultimo = o;
        }
        bien = fin <= ultimo && fin < SIZE_MAX / 4 && fin <= ultimo / 2 &&
               bp_inicio_hasta(doc, h, first + fin + 64u);
    }
    if (!bien) {
        free(s->obj_nums);
        free(s->obj_offs);
        s->obj_nums = NULL;
        s->obj_offs = NULL;
        bp_inicio_cerrar(doc, h, NULL);
        return false;
    }
    s->buf = bp_inicio_cerrar(doc, h, &s->buf_len);
    s->parte = true;
    return true;
}

static bool decode_objstm_cobrado(bp_doc *doc, int stm_num, int hasta, bp_objstm_slot *out_slot) {
    memset(out_slot, 0, sizeof(*out_slot));
    out_slot->stm_obj_num = -1;

    bp_arena tmp_arena;
    bp_arena_init(&tmp_arena, 8192);
    bp_val *stm_val = cargar_objeto(doc, &tmp_arena, stm_num, false);
    if (!stm_val || stm_val->type != BP_VAL_STREAM) {
        bp_arena_free(&tmp_arena);
        return false;
    }

    bp_val *nv = bp_dict_get_resolved(doc, &tmp_arena, stm_val->u.stream.dict, "N");
    bp_val *fv = bp_dict_get_resolved(doc, &tmp_arena, stm_val->u.stream.dict, "First");
    int n_objs = (int)bp_val_int(nv, 0);
    int64_t first_off = bp_val_int(fv, -1);
    if (n_objs <= 0 || first_off < 0) {
        bp_arena_free(&tmp_arena);
        return false;
    }

    if (!objstm_hasta(doc, &tmp_arena, stm_val, n_objs, (size_t)first_off, hasta, out_slot)) {
        out_slot->buf = bp_decode_stream(doc, &tmp_arena, stm_val, &out_slot->buf_len);
        if (!out_slot->buf || (size_t)first_off > out_slot->buf_len ||
            !objstm_tabla(out_slot->buf, (size_t)first_off, n_objs, &out_slot->obj_nums, &out_slot->obj_offs)) {
            bp_arena_free(&tmp_arena);
            free(out_slot->buf);
            out_slot->buf = NULL;
            return false;
        }
    }
    bp_arena_free(&tmp_arena);
    out_slot->stm_obj_num = stm_num;
    out_slot->n_objs = n_objs;
    out_slot->first_off = (size_t)first_off;
    return true;
}

/* Lee el object stream stm_num en *out_slot: con hasta >= 0 basta con que llegue al objeto de ese índice. Lo que infla va en una cuenta
 * aparte, con el mismo tope: el explorador (kripta_objstm_adelantado.inc) infla también los que la página no llega a usar, cuando le toca,
 * y lo que se dibuja no puede depender de eso. */
static bool decode_objstm(bp_doc *doc, int stm_num, int hasta, bp_objstm_slot *out_slot) {
    bp_cuenta *const cuenta = bp_cuenta_de(doc);
    const int64_t antes = __atomic_load_n(&cuenta->dec_objstm, __ATOMIC_RELAXED);
    bp_cuenta aparte = {.dec_pagina = antes, .dec_objstm = antes}, *const fuera = bp_cuenta_abrir(&aparte);
    const unsigned faltas = bp_faltas;
    bool bien = decode_objstm_cobrado(doc, stm_num, hasta, out_slot);
    if (bien && bp_faltas != faltas) { /* se queda guardado, y puede estar a medias */
        free_objstm_slot(out_slot);
        bien = false;
    }
    bp_cuenta_abrir(fuera);
    __atomic_add_fetch(&cuenta->dec_objstm, aparte.dec_pagina - antes + aparte.dec_objstm - antes, __ATOMIC_RELAXED);
    bp_cuenta_pasar(&aparte);
    return bien;
}

/* Mete *nuevo en la caché, en la ranura libre o en la menos usada, o lo suelta si otro hilo ya ha metido ese object
 * stream; si lo que hay es menos que *nuevo, lo cambia. Con poca memoria se usan menos ranuras. Devuelve la ranura; se
 * llama con cache_mu. */
static inline __attribute__((always_inline)) bp_objstm_slot *objstm_guardar(bp_doc *doc, int stm_num,
                                                                            bp_objstm_slot *nuevo) {
    int max_slots = BP_OBJSTM_CACHE_SLOTS;
    if (doc->mem_budget_bytes > 0) {
        if (doc->mem_budget_bytes <= 48u * 1024u * 1024u) max_slots = 2;
        else if (doc->mem_budget_bytes <= 128u * 1024u * 1024u) max_slots = 4;
    }
    bp_objstm_slot *hit = NULL;
    for (int i = 0; i < max_slots; i++) {
        if (doc->objstm_cache[i].stm_obj_num == stm_num) {
            hit = &doc->objstm_cache[i];
            break;
        }
    }
    if (hit && (!hit->parte || (nuevo->parte && nuevo->buf_len <= hit->buf_len))) {
        free_objstm_slot(nuevo);
    } else if (hit) {
        free_objstm_slot(hit);
        *hit = *nuevo;
    } else {
        int evict = 0;
        uint64_t best_tick = UINT64_MAX;
        for (int i = 0; i < max_slots; i++) {
            if (doc->objstm_cache[i].stm_obj_num < 0) {
                evict = i;
                break;
            }
            if (doc->objstm_cache[i].lru_tick < best_tick) {
                best_tick = doc->objstm_cache[i].lru_tick;
                evict = i;
            }
        }
        free_objstm_slot(&doc->objstm_cache[evict]);
        doc->objstm_cache[evict] = *nuevo;
        hit = &doc->objstm_cache[evict];
    }
    hit->lru_tick = ++doc->objstm_tick;
    return hit;
}

/* Los object streams que está leyendo este hilo, uno dentro de otro. Lo que dice cómo leer uno (/N, /First, /Length,
 * /Filter) puede estar en otro, pero no en él mismo; un fichero roto que lo haga daría vueltas sin fin. */
enum { BP_OBJSTM_NIVELES = 4 };
static _Thread_local int objstm_nivel;
static _Thread_local bp_objstm_slot bp_propio_objstm; /* el último object stream que ha inflado una lectura propia; sin buf, ninguno */
static _Thread_local bool bp_propio_falta;   /* y si no ha podido inflar alguno que le hacía falta */
static _Thread_local bool bp_propio_ocupado; /* se está leyendo de bp_propio_objstm: no se puede cambiar por otro */

/* Dónde se recuerda que un objeto no cabe, y cómo. */
static bp_xref_entry *objstm_nulo(bp_doc *doc, int stm_num, uint32_t idx, bp_xref_entry *e) {
    *e = BP_XREF_MAKE(2, (uint64_t)(uint32_t)stm_num, (uint64_t)idx);
    return &doc->objstm_nulos[((uint32_t)stm_num + idx) % BP_OBJSTM_NULOS];
}

static void objstm_olvidar_nulos(bp_doc *doc) {
    for (int i = 0; i < BP_OBJSTM_NULOS; i++) __atomic_store_n(&doc->objstm_nulos[i], 0, __ATOMIC_RELAXED);
}

/* Analiza el objeto idx de s, que empieza en *pos. El que puede no caber va en una arena suya, que empieza vacía: así lo que ocupa
 * no depende de lo que haya en la de quien lo pide. *nulo: no cabe en BP_OBJSTM_VALOR. Si donde no cabe es en el tope de arena,
 * que es menor, queda dicho en ella. */
static bp_val *objstm_analizar(bp_doc *doc, bp_arena *arena, const bp_objstm_slot *s, uint32_t idx, size_t *pos, bool *nulo) {
    if (s->buf_len - *pos <= BP_OBJSTM_TEXTO) return parse_obj_depth(doc, arena, s->buf, s->buf_len, pos, 0, s->obj_nums[idx]);
    const size_t queda = !arena->tope ? SIZE_MAX : arena->total < arena->tope ? arena->tope - arena->total : 1u;
    bp_arena a;
    bp_arena_init(&a, 64 * 1024);
    a.tope = queda < BP_OBJSTM_VALOR ? queda : BP_OBJSTM_VALOR;
    bp_val *v = parse_obj_depth(doc, &a, s->buf, s->buf_len, pos, 0, s->obj_nums[idx]);
    if (a.falta) arena->falta = true;
    if (a.lleno) {
        if (a.tope == BP_OBJSTM_VALOR) *nulo = true;
        else arena->lleno = true;
        bp_arena_free(&a);
        return NULL;
    }
    if (a.head) {
        bp_arena_block *b = a.head;
        while (b->next) b = b->next;
        b->next = arena->head;
        arena->head = a.head;
        arena->total += a.total;
    }
    return v;
}

/* El objeto idx del object stream de s, en *res y *largo (NULL si no está o no vale). false si s es solo una parte y con
 * ella no se sabe: el análisis tiene que acabar, con lo que mira por delante, antes del final de lo inflado. */
static bool objstm_leer(bp_doc *doc, bp_arena *arena, const bp_objstm_slot *s, uint32_t idx, bp_val **res, size_t *largo) {
    *res = NULL;
    if (idx >= (uint32_t)s->n_objs) return true;
    const size_t ini = s->first_off + s->obj_offs[idx];
    size_t pos = ini;
    if (s->parte && pos >= s->buf_len) return false;
    bool nulo = false;
    bp_val *v = pos < s->buf_len ? objstm_analizar(doc, arena, s, idx, &pos, &nulo) : NULL;
    if (nulo) {
        bp_xref_entry e, *const sitio = objstm_nulo(doc, s->stm_obj_num, idx, &e);
        if (!bp_lee_propia) __atomic_store_n(sitio, e, __ATOMIC_RELAXED);
        return true;
    }
    if (arena->lleno) return true;
    if (s->parte) {
        size_t sigue = pos;
        skip_ws_comments(s->buf, s->buf_len, &sigue);
        if (!v || (v->type != BP_VAL_DICT && v->type != BP_VAL_ARRAY) || s->buf_len - sigue < 8u) return false;
    }
    *res = v;
    *largo = pos - ini;
    return true;
}

static bp_val *load_from_objstm(bp_doc *doc, bp_arena *arena, int stm_num, uint32_t idx, size_t *largo) {
    bp_val *res = NULL;
    int hasta = idx <= (uint32_t)INT_MAX ? (int)idx : -1;
    if (bp_lee_propia) { /* ni la caché de todos ni lo que deje el explorador: lo que infle esta lectura, que se queda con el último */
        if (objstm_nivel >= BP_OBJSTM_NIVELES) {
            bp_propio_falta = true;
            return NULL;
        }
        if (bp_propio_ocupado) { /* se está leyendo del que guarda (un objeto suyo ha pedido este): va aparte, y se suelta */
            bp_objstm_slot uno;
            objstm_nivel++;
            const bool leido = decode_objstm(doc, stm_num, -1, &uno);
            objstm_nivel--;
            if (!leido) {
                bp_propio_falta = true;
                return NULL;
            }
            (void)objstm_leer(doc, arena, &uno, idx, &res, largo);
            free_objstm_slot(&uno);
            return res;
        }
        bp_objstm_slot *const m = &bp_propio_objstm;
        bool suyo = m->buf && m->stm_obj_num == stm_num;
        for (int h = hasta;; h = -1) {
            if (!suyo) {
                bp_objstm_slot nuevo;
                objstm_nivel++;
                const bool leido = decode_objstm(doc, stm_num, h, &nuevo);
                objstm_nivel--;
                if (!leido) { /* no cabe en su cuenta, o está roto: en los dos casos, lo que se lea no es lo que hay */
                    bp_propio_falta = true;
                    return NULL;
                }
                if (m->buf) free_objstm_slot(m);
                *m = nuevo;
            }
            bp_propio_ocupado = true;
            const bool sabe = objstm_leer(doc, arena, m, idx, &res, largo);
            bp_propio_ocupado = false;
            if (sabe || (!suyo && h < 0)) return res;
            suyo = false; /* lo guardado era solo el principio: entero */
        }
    }
    bp_xref_entry e;
    if (__atomic_load_n(objstm_nulo(doc, stm_num, idx, &e), __ATOMIC_RELAXED) == e) return NULL;
    pthread_mutex_lock(&doc->cache_mu);
    for (int i = 0; i < BP_OBJSTM_CACHE_SLOTS; i++) {
        bp_objstm_slot *hit = &doc->objstm_cache[i];
        if (hit->stm_obj_num != stm_num) continue;
        if (bp_lee == BP_LEE_TODO) hit->lru_tick = ++doc->objstm_tick;
        if (objstm_leer(doc, arena, hit, idx, &res, largo)) {
            pthread_mutex_unlock(&doc->cache_mu);
            return res;
        }
        hasta = -1;
        break;
    }
    pthread_mutex_unlock(&doc->cache_mu);

    if (bp_lee != BP_LEE_TODO) {
        bp_lee = BP_LEE_FALTA;
        return NULL;
    }
    if (objstm_nivel >= BP_OBJSTM_NIVELES) return NULL;
    for (;; hasta = -1) {
        bp_objstm_slot nuevo;
        objstm_nivel++;
        const bool leido = decode_objstm(doc, stm_num, hasta, &nuevo);
        objstm_nivel--;
        if (!leido) return NULL;
        pthread_mutex_lock(&doc->cache_mu);
        const bool sabe = objstm_leer(doc, arena, objstm_guardar(doc, stm_num, &nuevo), idx, &res, largo);
        pthread_mutex_unlock(&doc->cache_mu);
        if (sabe || hasta < 0) return res;
    }
}

static inline bp_xref_entry bp_xref_get(const bp_doc *doc, int obj_num) {
    if (doc->xref32) {
        uint32_t v = doc->xref32[obj_num];
        if (v == 0u) return 0ULL;
        if ((v & 0x80000000u) == 0u) {
            return BP_XREF_MAKE(1, (uint64_t)v, 0ULL);
        }
        uint32_t slot = (v >> 14) & 0x1FFFFu;
        uint32_t idx = v & 0x3FFFu;
        int32_t stm_num = (slot > 0u && (int)slot <= doc->xref32_n_stms) ? doc->xref32_stms[slot] : 0;
        return BP_XREF_MAKE(2, (uint64_t)(uint32_t)stm_num, (uint64_t)idx);
    }
    return doc->xref[obj_num];
}

#include "documento/kripta_objetos_grandes.inc"
#if defined(BP_TROZOS)
#include "documento/kripta_trozos.inc"
#endif

/* Lee «n g obj» en off, sin pasar de fin; en *pos, lo que sigue. false si no lo hay. */
static bool cabecera_objeto(const bp_doc *doc, size_t off, size_t fin, size_t *pos, int64_t *num, int64_t *gen) {
    if (off >= fin) return false;
    size_t p = off;
    skip_ws_comments(doc->data, fin, &p);
    if (!parse_uint_token(doc->data, fin, &p, num)) return false;
    skip_ws_comments(doc->data, fin, &p);
    if (!parse_uint_token(doc->data, fin, &p, gen)) return false;
    skip_ws_comments(doc->data, fin, &p);
    if (p + 3 > fin || memcmp(doc->data + p, "obj", 3) != 0) return false;
    if (p + 3 < fin && !is_pdf_sep(doc->data[p + 3])) return false;
    *pos = p + 3;
    return true;
}

/* numero: solo hace falta si es un número (el /Length de un stream). Lo demás ni se lee: dos streams que se dieran uno a
 * otro como /Length se llamarían sin fin. *largo: los bytes analizados, sin los datos del stream. */
static bp_val *cargar_objeto_en(bp_doc *doc, bp_arena *arena, int obj_num, bool numero, size_t *largo) {
    if (!doc || !arena || obj_num <= 0 || obj_num >= doc->xref_cap) {
        return NULL;
    }
    bp_xref_entry e = bp_xref_get(doc, obj_num);
    int type = BP_XREF_TYPE(e);
    if (type == 0) return NULL;

    if (type == 1) {
        size_t off = (size_t)BP_XREF_HIGH(e), pos = 0;
        const size_t tope = bp_trozos_objeto(doc, off);
        int64_t onum = 0, ogen = 0;
        const bool hay = cabecera_objeto(doc, off, doc->data_len, &pos, &onum, &ogen);
        if ((!hay || onum != obj_num) && bp_lee != BP_LEE_TODO) {
            bp_lee = BP_LEE_FALTA;
            return NULL;
        }
        if (!hay || onum != obj_num) { /* la entrada no lleva a su objeto */
            const size_t otro = bp_rep_rescatar(doc, obj_num);
            if (otro != SIZE_MAX && cabecera_objeto(doc, otro, doc->data_len, &pos, &onum, &ogen)) off = otro;
            else if (!hay) return NULL;
        }

        skip_ws_comments(doc->data, doc->data_len, &pos);
        if (pos + 6 <= doc->data_len && memcmp(doc->data + pos, "endobj", 6) == 0 &&
            (pos + 6 >= doc->data_len || is_pdf_sep(doc->data[pos + 6]))) {
            return alloc_val(arena, BP_VAL_NULL);
        }
        if (numero && pos < doc->data_len && (doc->data[pos] == '<' || doc->data[pos] == '[')) return NULL;
        bp_trozos_cabe(doc, pos, tope);
        bp_val *v = parse_obj_depth(doc, arena, doc->data, doc->data_len, &pos, 0, obj_num);
        if (doc->cifra) bp_cifra_cadenas(doc->cifra, v, obj_num, (int)ogen);
        *largo = (v && v->type == BP_VAL_STREAM ? v->u.stream.data_off : pos) - off;
        return v;
    }

    if (type == 2) {
        int stm_num = (int)BP_XREF_HIGH(e);
        uint32_t idx = BP_XREF_LOW(e);
        return load_from_objstm(doc, arena, stm_num, idx, largo);
    }

    return NULL;
}

/* Dónde empieza lo que hay en el objeto num si la tabla lleva a él y no está en un object stream; si no, 0. */
static size_t bp_a_mano(bp_doc *doc, int num) {
    pthread_mutex_lock(&doc->cache_mu);
    const bp_xref_entry e = num > 0 && num < doc->xref_cap ? bp_xref_get(doc, num) : (bp_xref_entry){0};
    pthread_mutex_unlock(&doc->cache_mu);
    size_t p = 0;
    int64_t n = 0, gen = 0;
    if (BP_XREF_TYPE(e) == 1) (void)bp_trozos_objeto(doc, (size_t)BP_XREF_HIGH(e));
    if (BP_XREF_TYPE(e) != 1 || !cabecera_objeto(doc, (size_t)BP_XREF_HIGH(e), doc->data_len, &p, &n, &gen) || n != num) return 0;
    skip_ws_comments(doc->data, doc->data_len, &p);
    return p;
}

bool bp_flujo_a_mano(bp_doc *doc, int num, const bp_val *stm) {
    const uint8_t *const b = doc->data;
    size_t p = bp_a_mano(doc, num);
    if (p == 0 || p + 2 > doc->data_len || memcmp(b + p, "<<", 2) != 0) return false; /* una referencia a otro, por ejemplo */
    const bp_val *l = bp_dict_get(stm->u.stream.dict, "Length");
    if (!l || l->type != BP_VAL_REF) return l && l->type == BP_VAL_INT;
    int64_t n;
    p = bp_a_mano(doc, l->u.ref.num);
    if (p == 0 || !parse_uint_token(b, doc->data_len, &p, &n)) return false;
    skip_ws_comments(b, doc->data_len, &p);
    return p + 6 <= doc->data_len && memcmp(b + p, "endobj", 6) == 0;
}

/* Lo que hace parar al repaso de enlace_a_secas_en: 1, fuera de las cadenas; 2, dentro */
static const uint8_t enlace_para[256] = {['/'] = 1, ['<'] = 1, ['>'] = 1, ['%'] = 1, ['#'] = 1, ['('] = 3, [')'] = 3, ['\\'] = 2};

/* ¿Es un enlace sin /AP el diccionario que hay en b[p..len)? Se miran sus nombres, a cualquier nivel: ninguno es AP, y Subtype sale una vez, en
 * el de fuera y con /Link detrás. Con una # fuera de las cadenas, un comentario, algo mal cerrado o más de 4 KB, no se sabe. suelto: no está en
 * un object stream, y detrás va endobj, no un flujo. */
static bool enlace_a_secas_en(const uint8_t *b, size_t len, size_t p, bool suelto) {
    if (p >= len) return false;
    const size_t fin = len - p > 4096u ? p + 4096u : len;
    while (p < fin && is_pdf_ws(b[p])) p++;
    if (p + 2 > fin || memcmp(b + p, "<<", 2) != 0) return false;
    int nivel = 0;
    bool enlace = false;
    while (p < fin) {
        const uint8_t c = b[p++];
        if (!(enlace_para[c] & 1)) continue;
        if (c == '/') {
            if (fin - p > 2 && b[p] == 'A' && b[p + 1] == 'P' && is_pdf_sep(b[p + 2])) return false;
            if (fin - p < 8 || b[p] != 'S' || memcmp(b + p, "Subtype", 7) != 0 || !is_pdf_sep(b[p + 7])) continue;
            p += 7;
            while (p < fin && is_pdf_ws(b[p])) p++;
            if (enlace || nivel != 1 || fin - p < 6 || memcmp(b + p, "/Link", 5) != 0 || !is_pdf_sep(b[p + 5])) return false;
            enlace = true;
            p += 5;
        } else if (c == '(') {
            for (int hondo = 1; hondo > 0; p++) {
                while (p < fin && !(enlace_para[b[p]] & 2)) p++;
                if (p >= fin) return false;
                if (b[p] == '\\') p++;
                else hondo += b[p] == '(' ? 1 : -1;
            }
        } else if (c == '<') {
            if (p < fin && b[p] == '<') {
                p++;
                nivel++;
                continue;
            }
            while (p < fin && b[p] != '>') p++;
            p++;
        } else if (c == '>') {
            if (p >= fin || b[p++] != '>') return false;
            if (--nivel > 0) continue;
            while (p < fin && is_pdf_ws(b[p])) p++;
            return enlace && (!suelto || (p + 6 <= fin && memcmp(b + p, "endobj", 6) == 0));
        } else {
            return false; /* % # ) */
        }
    }
    return false;
}

/* Con cache_mu cogido. *s: dónde estaba el object stream del anterior. */
static bool enlace_a_secas(bp_doc *doc, int num, bp_objstm_slot **s) {
    const bp_xref_entry e = num > 0 && num < doc->xref_cap ? bp_xref_get(doc, num) : (bp_xref_entry){0};
    if (BP_XREF_TYPE(e) == 1) {
        const size_t off = (size_t)BP_XREF_HIGH(e);
        if (off >= doc->data_len) return false;
        (void)bp_trozos_objeto(doc, off);
        const size_t fin = doc->data_len - off > 4096u ? off + 4096u : doc->data_len; /* que no lea medio fichero con el cerrojo cogido */
        size_t p = 0;
        int64_t n = 0, gen = 0;
        return cabecera_objeto(doc, off, fin, &p, &n, &gen) && n == num && enlace_a_secas_en(doc->data, doc->data_len, p, true);
    }
    if (BP_XREF_TYPE(e) != 2) return false;
    const int stm = (int)BP_XREF_HIGH(e);
    if (!(*s)->buf || (*s)->stm_obj_num != stm) { /* solo si ya está inflado: si no, el primero se lee como siempre */
        int i = 0;
        while (i < BP_OBJSTM_CACHE_SLOTS && !(doc->objstm_cache[i].buf && doc->objstm_cache[i].stm_obj_num == stm)) i++;
        if (i == BP_OBJSTM_CACHE_SLOTS) return false;
        *s = &doc->objstm_cache[i];
    }
    const uint32_t idx = BP_XREF_LOW(e);
    if (idx >= (uint32_t)(*s)->n_objs || !enlace_a_secas_en((*s)->buf, (*s)->buf_len, (*s)->first_off + (*s)->obj_offs[idx], false)) return false;
    (*s)->lru_tick = ++doc->objstm_tick;
    return true;
}

int bp_enlaces_a_secas(bp_doc *doc, bp_val *const *v, int i, int n) {
    if (bp_lee != BP_LEE_TODO || bp_lee_propia) return i;
    for (bool sigue = true; sigue && i < n;) {
        pthread_mutex_lock(&doc->cache_mu);
        bp_objstm_slot *s = &doc->objstm_cache[0];
        for (const int tope = n - i > 64 ? i + 64 : n; sigue && i < tope; i += sigue)
            sigue = v[i] && v[i]->type == BP_VAL_REF && enlace_a_secas(doc, v[i]->u.ref.num, &s);
        pthread_mutex_unlock(&doc->cache_mu); /* cada 64, para no tener parados a los demás hilos */
    }
    return i;
}

bp_val *bp_load_obj(bp_doc *doc, bp_arena *arena, int obj_num) {
    return cargar_objeto(doc, arena, obj_num, false);
}

bp_val *bp_resolve(bp_doc *doc, bp_arena *arena, bp_val *v) {
    int hops = 0;
    while (v && v->type == BP_VAL_REF && hops < 16) {
        v = bp_load_obj(doc, arena, v->u.ref.num);
        hops++;
    }
    /* Una referencia a un objeto que es null vale lo mismo que null (7.3.10), y null, lo mismo que no estar (7.3.7). */
    if (v && (v->type == BP_VAL_REF || v->type == BP_VAL_NULL)) return NULL;
    return v;
}

void bp_leer_leido(void) { bp_lee = BP_LEE_LEIDO; }

bool bp_leer_todo(void) {
    const bool vale = bp_lee != BP_LEE_FALTA;
    bp_lee = BP_LEE_TODO;
    return vale;
}

bool bp_leyendo_propia(void) { return bp_lee_propia; }

bool bp_propia_falto(void) { return bp_propio_falta; }

bool bp_leer_propia(bool si) {
    const bool antes = bp_lee_propia;
    bp_lee_propia = si;
    if (si && !antes) bp_propio_falta = false;
    if (!si && bp_propio_objstm.buf) {
        free_objstm_slot(&bp_propio_objstm);
        memset(&bp_propio_objstm, 0, sizeof(bp_propio_objstm));
    }
    return antes;
}

bp_val *bp_dict_get_resolved(bp_doc *doc, bp_arena *arena, const bp_val *d, const char *key) {
    bp_val *v = bp_dict_get(d, key);
    return bp_resolve(doc, arena, v);
}

bool bp_read_rect(bp_doc *doc, bp_arena *arena, bp_val *arr, double out[4]) {
    arr = bp_resolve(doc, arena, arr);
    if (!arr || arr->type != BP_VAL_ARRAY || arr->u.arr.len < 4) return false;
    for (int i = 0; i < 4; i++) {
        bp_val *el = bp_resolve(doc, arena, arr->u.arr.items[i]);
        if (!el || (el->type != BP_VAL_INT && el->type != BP_VAL_REAL)) return false;
        out[i] = bp_val_num(el, 0.0);
    }
    return true;
}

bool bp_read_matrix(bp_doc *doc, bp_arena *arena, bp_val *arr, bp_mat *out) {
    arr = bp_resolve(doc, arena, arr);
    if (!arr || arr->type != BP_VAL_ARRAY || arr->u.arr.len < 6) return false;
    double v[6];
    for (int i = 0; i < 6; i++) {
        bp_val *el = bp_resolve(doc, arena, arr->u.arr.items[i]);
        if (!el || (el->type != BP_VAL_INT && el->type != BP_VAL_REAL)) return false;
        v[i] = bp_val_num(el, 0.0);
    }
    out->a = v[0]; out->b = v[1];
    out->c = v[2]; out->d = v[3];
    out->e = v[4]; out->f = v[5];
    return true;
}

/* XRef Loader (4-Byte Compact + 8-Byte Full) */

typedef struct xref_state {
    uint8_t *seen;
    int seen_cap;
    bool has_entries;
    uint64_t trabajo; /* bytes leídos en todas las secciones */
    /* Open-addressed hash map: stm_obj_num -> slot (1..xref32_n_stms) */
    int32_t *ht_keys;
    uint32_t *ht_vals;
    int ht_cap;
    int32_t last_stm_key;
    uint32_t last_stm_slot;
} xref_state;

static bool bp_xref_promote_to_64(bp_doc *doc) {
    if (!doc->xref32) return true;
    int cap = doc->xref_cap;
    bp_xref_entry *nx = (bp_xref_entry *)malloc((size_t)cap * sizeof(bp_xref_entry));
    if (!nx) return false;
    for (int i = 0; i < cap; i++) {
        nx[i] = bp_xref_get(doc, i);
    }
    free(doc->xref32);
    free(doc->xref32_stms);
    doc->xref32 = NULL;
    doc->xref32_stms = NULL;
    doc->xref32_n_stms = 0;
    doc->xref32_stm_cap = 0;
    doc->xref = nx;
    return true;
}

static uint32_t bp_xref32_intern_stm(bp_doc *doc, xref_state *st, int32_t stm_num) {
    if (stm_num <= 0) return 0;
    if (st->last_stm_key == stm_num && st->last_stm_slot != 0) {
        return st->last_stm_slot;
    }
    if (st->ht_cap == 0) {
        int cap = 4096;
        st->ht_keys = (int32_t *)calloc((size_t)cap, sizeof(int32_t));
        st->ht_vals = (uint32_t *)calloc((size_t)cap, sizeof(uint32_t));
        if (!st->ht_keys || !st->ht_vals) return 0;
        st->ht_cap = cap;
    }
    /* Grow hash table if > 60% full */
    if ((doc->xref32_n_stms + 2) * 5 >= st->ht_cap * 3) {
        int new_cap = st->ht_cap * 2;
        int32_t *nk = (int32_t *)calloc((size_t)new_cap, sizeof(int32_t));
        uint32_t *nv = (uint32_t *)calloc((size_t)new_cap, sizeof(uint32_t));
        if (!nk || !nv) { free(nk); free(nv); return 0; }
        uint32_t mask = (uint32_t)(new_cap - 1);
        for (int i = 0; i < st->ht_cap; i++) {
            int32_t k = st->ht_keys[i];
            if (k != 0) {
                uint32_t h = ((uint32_t)k * 2654435761u) & mask;
                while (nk[h] != 0) h = (h + 1u) & mask;
                nk[h] = k;
                nv[h] = st->ht_vals[i];
            }
        }
        free(st->ht_keys);
        free(st->ht_vals);
        st->ht_keys = nk;
        st->ht_vals = nv;
        st->ht_cap = new_cap;
    }
    uint32_t mask = (uint32_t)(st->ht_cap - 1);
    uint32_t h = ((uint32_t)stm_num * 2654435761u) & mask;
    while (st->ht_keys[h] != 0) {
        if (st->ht_keys[h] == stm_num) {
            st->last_stm_key = stm_num;
            st->last_stm_slot = st->ht_vals[h];
            return st->ht_vals[h];
        }
        h = (h + 1u) & mask;
    }
    if (doc->xref32_n_stms >= 131070) return 0; /* Overflow -> promote to 64-bit */
    if (doc->xref32_n_stms + 1 >= doc->xref32_stm_cap) {
        int ncap = doc->xref32_stm_cap ? doc->xref32_stm_cap * 2 : 256;
        int32_t *ns = (int32_t *)realloc(doc->xref32_stms, (size_t)ncap * sizeof(int32_t));
        if (!ns) return 0;
        doc->xref32_stms = ns;
        doc->xref32_stm_cap = ncap;
        if (doc->xref32_n_stms == 0) doc->xref32_stms[0] = 0;
    }
    uint32_t slot = (uint32_t)(++doc->xref32_n_stms);
    doc->xref32_stms[slot] = stm_num;
    st->ht_keys[h] = stm_num;
    st->ht_vals[h] = slot;
    st->last_stm_key = stm_num;
    st->last_stm_slot = slot;
    return slot;
}

static inline bool bp_xref_set(bp_doc *doc, xref_state *st, int obj_num, uint64_t type, uint64_t f2, uint64_t f3) {
    if (doc->xref32) {
        if (type == 0) {
            doc->xref32[obj_num] = 0u;
            return true;
        } else if (type == 1) {
            if (f2 > 0 && f2 < 0x80000000ULL && f3 == 0) {
                doc->xref32[obj_num] = (uint32_t)f2;
                return true;
            }
            if (f2 == 0) {
                doc->xref32[obj_num] = 0u;
                return true;
            }
        } else if (type == 2) {
            if (f2 > 0 && f2 <= INT_MAX && f3 < 16384ULL) {
                uint32_t slot = bp_xref32_intern_stm(doc, st, (int32_t)f2);
                if (slot != 0u) {
                    doc->xref32[obj_num] = 0x80000000u | (slot << 14) | (uint32_t)f3;
                    return true;
                }
            }
        }
        if (!bp_xref_promote_to_64(doc)) return false;
    }
    doc->xref[obj_num] = (type == 1) ? BP_XREF_MAKE(1, f2, f3)
                       : (type == 2) ? BP_XREF_MAKE(2, f2, f3) : 0ULL;
    return true;
}

/* Entradas que se admiten en la tabla: los objetos de un PDF (ISO 32000-1, anexo C) o, si el fichero es mayor, una por byte.
 * Lo que pida más miente, y se pagaría en memoria: una cuenta o un /Size de diez cifras son 8 GB. */
#define BP_XREF_OBJ_MAX 8388608
static int bp_xref_tope(const bp_doc *doc) {
    if (doc->data_len <= BP_XREF_OBJ_MAX) return BP_XREF_OBJ_MAX;
    return doc->data_len < (size_t)(INT_MAX - 64) ? (int)doc->data_len : INT_MAX - 64;
}

static bool ensure_xref_cap(bp_doc *doc, xref_state *st, int needed, bool need_seen) {
    if (needed > bp_xref_tope(doc)) return false;
    if (needed > doc->xref_cap) {
        int new_cap;
        if (doc->xref_cap == 0) {
            new_cap = needed > 256 ? needed : 256;
            bool try_compact = (doc->data_len < 0x7FFFFFFFULL);
            if (try_compact) {
                uint32_t *nx = (uint32_t *)calloc((size_t)new_cap, sizeof(uint32_t));
                if (!nx) return false;
                doc->xref32 = nx;
            } else {
                bp_xref_entry *nx = (bp_xref_entry *)calloc((size_t)new_cap, sizeof(bp_xref_entry));
                if (!nx) return false;
                doc->xref = nx;
            }
        } else {
            new_cap = doc->xref_cap;
            while (new_cap < needed) {
                if (new_cap > INT_MAX / 2) { new_cap = needed; break; }
                new_cap *= 2;
            }
            if (doc->xref32) {
                uint32_t *nx = (uint32_t *)realloc(doc->xref32, (size_t)new_cap * sizeof(uint32_t));
                if (!nx) return false;
                memset(nx + doc->xref_cap, 0, (size_t)(new_cap - doc->xref_cap) * sizeof(uint32_t));
                doc->xref32 = nx;
            } else {
                bp_xref_entry *nx = (bp_xref_entry *)realloc(doc->xref, (size_t)new_cap * sizeof(bp_xref_entry));
                if (!nx) return false;
                memset(nx + doc->xref_cap, 0, (size_t)(new_cap - doc->xref_cap) * sizeof(bp_xref_entry));
                doc->xref = nx;
            }
        }
        doc->xref_cap = new_cap;
    }

    if (need_seen || st->seen != NULL) {
        int new_bytes = doc->xref_cap / 8 + 1;
        if (new_bytes > st->seen_cap) {
            int old_bytes = st->seen_cap;
            uint8_t *ns = (uint8_t *)realloc(st->seen, (size_t)new_bytes);
            if (!ns) return false;
            memset(ns + old_bytes, 0, (size_t)(new_bytes - old_bytes));
            st->seen = ns;
            st->seen_cap = new_bytes;
        }
    }
    return true;
}

static inline bool xref_is_seen(const xref_state *st, int obj_num) {
    return (st->seen[obj_num >> 3] & (1u << (obj_num & 7))) != 0;
}

static inline void xref_mark_seen(xref_state *st, int obj_num) {
    st->seen[obj_num >> 3] |= (uint8_t)(1u << (obj_num & 7));
}

static inline void xref_unmark_seen(xref_state *st, int obj_num) {
    st->seen[obj_num >> 3] &= (uint8_t)~(1u << (obj_num & 7));
}

/* Guarda una entrada salvo que otra sección más nueva ya la haya dado; con allow_override_free, también encima de una
 * libre. false: sin memoria. */
static inline __attribute__((always_inline)) bool xref_guardar_entrada(bp_doc *doc, xref_state *st, int obj_num,
                                                                       uint64_t type, uint64_t f2, uint64_t f3,
                                                                       bool allow_override_free) {
    if (!xref_is_seen(st, obj_num) || (allow_override_free && bp_xref_get(doc, obj_num) == 0)) {
        xref_mark_seen(st, obj_num);
        if (!bp_xref_set(doc, st, obj_num, type, f2, f3)) return false;
    }
    return true;
}

static void xref_mark_range_seen(xref_state *st, int first, int count) {
    if (!st->seen || count <= 0) return;
    int end = first + count;
    int i = first;
    while (i < end && (i & 7) != 0) {
        xref_mark_seen(st, i);
        i++;
    }
    int byte_start = i >> 3;
    int byte_end = end >> 3;
    if (byte_end > byte_start) {
        memset(st->seen + byte_start, 0xFF, (size_t)(byte_end - byte_start));
        i = byte_end << 3;
    }
    while (i < end) {
        xref_mark_seen(st, i);
        i++;
    }
}

static uint64_t read_be_uint(const uint8_t *p, int w) {
    uint64_t v = 0;
    for (int i = 0; i < w; i++) {
        v = (v << 8) | p[i];
    }
    return v;
}

static void xref_decode_fast_chunk(bp_xref_entry *xref, const uint8_t *ep, size_t take,
                                   int obj_num, int w1, int w2, int w3) {
    if (w1 == 1 && w2 == 6 && w3 == 2) {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__ && (defined(__GNUC__) || defined(__clang__))
        for (size_t i = 0; i < take; i++, ep += 9) {
            uint8_t t = ep[0];
            uint64_t w;
            memcpy(&w, ep + 1, 8);
            w = __builtin_bswap64(w);
            uint64_t f2 = w >> 16;
            uint64_t f3 = w & 0xFFFFULL;
            uint64_t mask = -(uint64_t)((unsigned)(t - 1u) <= 1u);
            xref[obj_num++] = mask & ((((uint64_t)t) << 62) | ((f2 & 0x3FFFFFFFFFFULL) << 20) | f3);
        }
#else
        for (size_t i = 0; i < take; i++, ep += 9) {
            uint8_t t = ep[0];
            uint64_t f2 = ((uint64_t)ep[1] << 40) | ((uint64_t)ep[2] << 32) |
                          ((uint64_t)ep[3] << 24) | ((uint64_t)ep[4] << 16) |
                          ((uint64_t)ep[5] << 8)  | (uint64_t)ep[6];
            uint64_t f3 = ((uint64_t)ep[7] << 8) | (uint64_t)ep[8];
            uint64_t mask = -(uint64_t)((unsigned)(t - 1u) <= 1u);
            xref[obj_num++] = mask & ((((uint64_t)t) << 62) | ((f2 & 0x3FFFFFFFFFFULL) << 20) | f3);
        }
#endif
    } else if (w1 == 1 && w2 == 4 && w3 == 2) {
        for (size_t i = 0; i < take; i++, ep += 7) {
            uint8_t t = ep[0];
            uint64_t f2 = ((uint64_t)ep[1] << 24) | ((uint64_t)ep[2] << 16) |
                          ((uint64_t)ep[3] << 8)  | (uint64_t)ep[4];
            uint64_t f3 = ((uint64_t)ep[5] << 8) | (uint64_t)ep[6];
            uint64_t mask = -(uint64_t)((unsigned)(t - 1u) <= 1u);
            xref[obj_num++] = mask & ((((uint64_t)t) << 62) | ((f2 & 0x3FFFFFFFFFFULL) << 20) | f3);
        }
    } else if (w1 == 1 && w2 == 4 && w3 == 1) {
        for (size_t i = 0; i < take; i++, ep += 6) {
            uint8_t t = ep[0];
            uint64_t f2 = ((uint64_t)ep[1] << 24) | ((uint64_t)ep[2] << 16) |
                          ((uint64_t)ep[3] << 8)  | (uint64_t)ep[4];
            uint64_t f3 = ep[5];
            uint64_t mask = -(uint64_t)((unsigned)(t - 1u) <= 1u);
            xref[obj_num++] = mask & ((((uint64_t)t) << 62) | ((f2 & 0x3FFFFFFFFFFULL) << 20) | f3);
        }
    } else {
        size_t stride = (size_t)(w1 + w2 + w3);
        for (size_t i = 0; i < take; i++, ep += stride) {
            uint64_t type = (w1 == 0) ? 1 : read_be_uint(ep, w1);
            uint64_t f2 = (w2 == 0) ? 0 : read_be_uint(ep + w1, w2);
            uint64_t f3 = (w3 == 0) ? 0 : read_be_uint(ep + w1 + w2, w3);
            uint64_t mask = -(uint64_t)((unsigned)(type - 1u) <= 1u);
            xref[obj_num++] = mask & ((((uint64_t)type) << 62) | ((f2 & 0x3FFFFFFFFFFULL) << 20) | (f3 & 0xFFFFFULL));
        }
    }
}

static bool xref_decode_fast_chunk32(bp_doc *doc, xref_state *st, const uint8_t *ep, size_t take,
                                     int obj_num, int w1, int w2, int w3) {
    if (!doc->xref32) {
        xref_decode_fast_chunk(doc->xref, ep, take, obj_num, w1, w2, w3);
        return true;
    }
    uint32_t *x32 = doc->xref32;
    size_t stride = (size_t)(w1 + w2 + w3);
    int32_t last_stm = st->last_stm_key;
    uint32_t last_slot = st->last_stm_slot;

    for (size_t i = 0; i < take; i++, ep += stride, obj_num++) {
        uint64_t type, f2, f3;
        if (w1 == 1 && w2 == 6 && w3 == 2) {
            type = ep[0];
            f2 = ((uint64_t)ep[1] << 40) | ((uint64_t)ep[2] << 32) |
                 ((uint64_t)ep[3] << 24) | ((uint64_t)ep[4] << 16) |
                 ((uint64_t)ep[5] << 8)  | (uint64_t)ep[6];
            f3 = ((uint64_t)ep[7] << 8) | (uint64_t)ep[8];
        } else if (w1 == 1 && w2 == 4 && w3 == 2) {
            type = ep[0];
            f2 = ((uint64_t)ep[1] << 24) | ((uint64_t)ep[2] << 16) |
                 ((uint64_t)ep[3] << 8)  | (uint64_t)ep[4];
            f3 = ((uint64_t)ep[5] << 8) | (uint64_t)ep[6];
        } else if (w1 == 1 && w2 == 4 && w3 == 1) {
            type = ep[0];
            f2 = ((uint64_t)ep[1] << 24) | ((uint64_t)ep[2] << 16) |
                 ((uint64_t)ep[3] << 8)  | (uint64_t)ep[4];
            f3 = ep[5];
        } else {
            type = (w1 == 0) ? 1 : read_be_uint(ep, w1);
            f2 = (w2 == 0) ? 0 : read_be_uint(ep + w1, w2);
            f3 = (w3 == 0) ? 0 : read_be_uint(ep + w1 + w2, w3);
        }

        if (type == 2) {
            if (f2 > 0 && f2 < 0x7FFFFFFFULL && f3 < 16384u) {
                uint32_t slot;
                if ((int32_t)f2 == last_stm && last_slot != 0u) {
                    slot = last_slot;
                } else {
                    slot = bp_xref32_intern_stm(doc, st, (int32_t)f2);
                    if (slot == 0u) goto promote;
                    last_stm = (int32_t)f2;
                    last_slot = slot;
                }
                x32[obj_num] = 0x80000000u | (slot << 14) | (uint32_t)f3;
                continue;
            }
            goto promote;
        } else if (type == 1) {
            if (f3 == 0 && f2 < 0x80000000ULL) {
                x32[obj_num] = (uint32_t)f2;
                continue;
            }
            goto promote;
        } else {
            x32[obj_num] = 0u;
            continue;
        }

    promote:
        if (!bp_xref_promote_to_64(doc)) return false;
        xref_decode_fast_chunk(doc->xref, ep, take - i, obj_num, w1, w2, w3);
        return true;
    }
    return true;
}

typedef struct bp_xref_par_frag {
    uint64_t entry_idx;
    uint8_t  bytes[24];
    uint8_t  filled;
    bool     active;
} bp_xref_par_frag;

#define BP_XREF_TC_SIZE 4096u
#define BP_XREF_TC_MASK (BP_XREF_TC_SIZE - 1u)

typedef struct bp_xref_par_tc {
    int32_t  stm[BP_XREF_TC_SIZE];
    uint32_t slot[BP_XREF_TC_SIZE];
} bp_xref_par_tc;

typedef struct bp_xref_par_ctx {
    bp_doc *doc;
    xref_state *st;
    int64_t first;
    int64_t cnt;
    uint64_t total_bytes;
    size_t stride;
    int w1, w2, w3;
    pthread_mutex_t mu;
    bool aborted_promote;
    bp_xref_par_tc *tc;
    int n_tc;
    bp_xref_par_frag *frags;
    int n_frags;
    int cap_frags;
} bp_xref_par_ctx;

static bool bp_xref_par_decode_span32(bp_xref_par_ctx *xc, int tid, const uint8_t *ep, size_t take, int obj_num) {
    bp_doc *doc = xc->doc;
    uint32_t *x32 = doc->xref32;
    size_t stride = xc->stride;
    int w1 = xc->w1, w2 = xc->w2, w3 = xc->w3;
    bp_xref_par_tc *tc = (xc->tc && tid >= 0 && tid < xc->n_tc) ? &xc->tc[tid] : NULL;
    int32_t last_stm = -1;
    uint32_t last_slot = 0u;

    for (size_t i = 0; i < take; i++, ep += stride, obj_num++) {
        uint64_t type, f2, f3;
        if (w1 == 1 && w2 == 6 && w3 == 2) {
            type = ep[0];
            f2 = ((uint64_t)ep[1] << 40) | ((uint64_t)ep[2] << 32) |
                 ((uint64_t)ep[3] << 24) | ((uint64_t)ep[4] << 16) |
                 ((uint64_t)ep[5] << 8)  | (uint64_t)ep[6];
            f3 = ((uint64_t)ep[7] << 8) | (uint64_t)ep[8];
        } else if (w1 == 1 && w2 == 4 && w3 == 2) {
            type = ep[0];
            f2 = ((uint64_t)ep[1] << 24) | ((uint64_t)ep[2] << 16) |
                 ((uint64_t)ep[3] << 8)  | (uint64_t)ep[4];
            f3 = ((uint64_t)ep[5] << 8) | (uint64_t)ep[6];
        } else if (w1 == 1 && w2 == 4 && w3 == 1) {
            type = ep[0];
            f2 = ((uint64_t)ep[1] << 24) | ((uint64_t)ep[2] << 16) |
                 ((uint64_t)ep[3] << 8)  | (uint64_t)ep[4];
            f3 = ep[5];
        } else {
            type = (w1 == 0) ? 1 : read_be_uint(ep, w1);
            f2 = (w2 == 0) ? 0 : read_be_uint(ep + w1, w2);
            f3 = (w3 == 0) ? 0 : read_be_uint(ep + w1 + w2, w3);
        }

        if (type == 2) {
            if (f2 > 0 && f2 < 0x7FFFFFFFULL && f3 < 16384u) {
                uint32_t slot;
                int32_t s32 = (int32_t)f2;
                if (s32 == last_stm && last_slot != 0u) {
                    slot = last_slot;
                } else {
                    uint32_t h = ((uint32_t)s32 * 2654435761u) & BP_XREF_TC_MASK;
                    if (tc && tc->stm[h] == s32 && tc->slot[h] != 0u) {
                        slot = tc->slot[h];
                    } else {
                        pthread_mutex_lock(&xc->mu);
                        slot = bp_xref32_intern_stm(doc, xc->st, s32);
                        pthread_mutex_unlock(&xc->mu);
                        if (slot == 0u) {
                            xc->aborted_promote = true;
                            return false;
                        }
                        if (tc) {
                            tc->stm[h] = s32;
                            tc->slot[h] = slot;
                        }
                    }
                    last_stm = s32;
                    last_slot = slot;
                }
                x32[obj_num] = 0x80000000u | (slot << 14) | (uint32_t)f3;
            } else {
                xc->aborted_promote = true;
                return false;
            }
        } else if (type == 1) {
            if (f3 == 0 && f2 < 0x80000000ULL) {
                x32[obj_num] = (uint32_t)f2;
            } else {
                xc->aborted_promote = true;
                return false;
            }
        } else {
            x32[obj_num] = 0u;
        }
    }
    return true;
}

static int bp_xref_par_submit_frag(bp_xref_par_ctx *xc, uint64_t entry_idx, size_t off_in_ent,
                                   const uint8_t *src, size_t flen) {
    uint8_t complete[24];
    bool done = false;

    pthread_mutex_lock(&xc->mu);
    int idx = -1;
    for (int i = 0; i < xc->n_frags; i++) {
        if (xc->frags[i].active && xc->frags[i].entry_idx == entry_idx) { idx = i; break; }
    }
    if (idx < 0) {
        for (int i = 0; i < xc->n_frags; i++) {
            if (!xc->frags[i].active) { idx = i; break; }
        }
        if (idx < 0) {
            if (xc->n_frags >= xc->cap_frags) {
                int nc = xc->cap_frags ? xc->cap_frags * 2 : 32;
                bp_xref_par_frag *nf = (bp_xref_par_frag *)realloc(xc->frags, (size_t)nc * sizeof(bp_xref_par_frag));
                if (!nf) { pthread_mutex_unlock(&xc->mu); return -1; }
                xc->frags = nf;
                xc->cap_frags = nc;
            }
            idx = xc->n_frags++;
        }
        xc->frags[idx].entry_idx = entry_idx;
        xc->frags[idx].filled = 0;
        xc->frags[idx].active = true;
    }
    memcpy(xc->frags[idx].bytes + off_in_ent, src, flen);
    xc->frags[idx].filled = (uint8_t)(xc->frags[idx].filled + flen);
    if ((size_t)xc->frags[idx].filled == xc->stride) {
        memcpy(complete, xc->frags[idx].bytes, xc->stride);
        xc->frags[idx].active = false;
        done = true;
    }
    pthread_mutex_unlock(&xc->mu);

    if (done && entry_idx < (uint64_t)xc->cnt) {
        int obj_num = (int)(xc->first + (int64_t)entry_idx);
        if (xc->doc->xref32) {
            if (!bp_xref_par_decode_span32(xc, -1, complete, 1u, obj_num)) return -1;
        } else {
            xref_decode_fast_chunk(xc->doc->xref, complete, 1u, obj_num, xc->w1, xc->w2, xc->w3);
        }
    }
    return 0;
}

static int bp_xref_par_on_chunk(int tid, uint64_t global_off,
                                const uint8_t *data, size_t len, void *vctx) {
    bp_xref_par_ctx *xc = (bp_xref_par_ctx *)vctx;
    if (global_off >= xc->total_bytes || len == 0) return 0;
    if (global_off + (uint64_t)len > xc->total_bytes) {
        len = (size_t)(xc->total_bytes - global_off);
    }

    size_t stride = xc->stride;
    size_t pos = 0;
    size_t mod = (size_t)(global_off % (uint64_t)stride);
    if (mod != 0) {
        uint64_t ent_idx = global_off / (uint64_t)stride;
        size_t need = stride - mod;
        size_t take = len < need ? len : need;
        if (bp_xref_par_submit_frag(xc, ent_idx, mod, data, take) != 0) return -1;
        pos += take;
        global_off += (uint64_t)take;
    }

    size_t rem = len - pos;
    size_t n_ent = rem / stride;
    if (n_ent > 0) {
        uint64_t ent_idx = global_off / (uint64_t)stride;
        int obj_num = (int)(xc->first + (int64_t)ent_idx);
        if (xc->doc->xref32) {
            if (!bp_xref_par_decode_span32(xc, tid, data + pos, n_ent, obj_num)) return -1;
        } else {
            xref_decode_fast_chunk(xc->doc->xref, data + pos, n_ent, obj_num, xc->w1, xc->w2, xc->w3);
        }
        pos += n_ent * stride;
        global_off += (uint64_t)(n_ent * stride);
    }

    size_t tail = len - pos;
    if (tail > 0) {
        uint64_t ent_idx = global_off / (uint64_t)stride;
        if (bp_xref_par_submit_frag(xc, ent_idx, 0, data + pos, tail) != 0) return -1;
    }
    return 0;
}

#if defined(KRIPTA_I60_XREF)
#include "documento/kripta_xref_tuberia.inc"
#endif

typedef struct xref_pipe_ctx {
    bp_xref_entry *xref;
    int w1, w2, w3;
    uint8_t *buf[2];
    pthread_mutex_t mu;
    pthread_cond_t cv_work;
    pthread_cond_t cv_done;
    bool has_job;
    bool stop;
    int job_buf_idx;
    int job_obj_start;
    size_t job_n_ent;
} xref_pipe_ctx;

static void *xref_pipe_worker(void *arg) {
    xref_pipe_ctx *p = (xref_pipe_ctx *)arg;
    for (;;) {
        pthread_mutex_lock(&p->mu);
        while (!p->has_job && !p->stop) {
            pthread_cond_wait(&p->cv_work, &p->mu);
        }
        if (p->stop && !p->has_job) {
            pthread_mutex_unlock(&p->mu);
            break;
        }
        int bidx = p->job_buf_idx;
        int obj_start = p->job_obj_start;
        size_t n_ent = p->job_n_ent;
        pthread_mutex_unlock(&p->mu);

        xref_decode_fast_chunk(p->xref, p->buf[bidx], n_ent, obj_start, p->w1, p->w2, p->w3);

        pthread_mutex_lock(&p->mu);
        p->has_job = false;
        pthread_cond_signal(&p->cv_done);
        pthread_mutex_unlock(&p->mu);
    }
    return NULL;
}

static bool parse_xref_stream(bp_doc *doc, xref_state *st, size_t off, int64_t *prev_out,
                              bool allow_override_free, char *err_buf, size_t err_cap);

/* ISO 32000-1, 7.5.4. Algunas tablas clásicas cuentan desde 1 pero incluyen la entrada libre del objeto 0.
 * También el 1 puede estar libre con generación 65535: solo se corrige si la entrada siguiente señala de
 * verdad a «1 g obj», con su misma generación. Se acota la lectura de la cabecera en el salto al objeto. */
static bool bp_xref_sigue_el_uno(const uint8_t *buf, size_t len, size_t p) {
    int64_t off, gen, n, g;
    skip_ws_comments(buf, len, &p);
    if (!parse_uint_token(buf, len, &p, &off) || off <= 0 || (uint64_t)off >= len) return false;
    skip_ws_comments(buf, len, &p);
    if (!parse_uint_token(buf, len, &p, &gen) || gen < 0 || gen >= 65535) return false;
    skip_ws_comments(buf, len, &p);
    if (p >= len || buf[p] != 'n') return false;

    p = (size_t)off;
    if (len - p > 64) len = p + 64;
    if (!parse_uint_token(buf, len, &p, &n) || n != 1) return false;
    skip_ws_comments(buf, len, &p);
    if (!parse_uint_token(buf, len, &p, &g) || g != gen) return false;
    skip_ws_comments(buf, len, &p);
    return len - p >= 4 && memcmp(buf + p, "obj", 3) == 0 && is_pdf_sep(buf[p + 3]);
}

static bool parse_classic_xref(bp_doc *doc, xref_state *st, size_t off, int64_t *prev_out, char *err_buf, size_t err_cap) {
    const uint8_t *buf = doc->data;
    size_t len = doc->data_len;
    size_t pos = off + 4; /* past "xref" */
    bp_trozos_hasta(buf + off, "startxref");
    const bool ultima = !st->has_entries;
    int *libres = NULL; /* si no es la última sección, los objetos que libera esta tabla y ninguna más nueva nombra */
    int n_libres = 0, cap_libres = 0;

    for (;;) {
        skip_ws_comments(buf, len, &pos);
        if (pos + 7 <= len && memcmp(buf + pos, "trailer", 7) == 0 &&
            (pos + 7 >= len || is_pdf_sep(buf[pos + 7]))) {
            pos += 7;
            break;
        }
        int64_t start_obj = 0, count = 0;
        if (!parse_uint_token(buf, len, &pos, &start_obj)) {
            set_err(err_buf, err_cap, "Invalid classic xref subsection start");
            goto mal;
        }
        skip_ws_comments(buf, len, &pos);
        if (!parse_uint_token(buf, len, &pos, &count) || count < 0 || start_obj < 0) {
            set_err(err_buf, err_cap, "Invalid classic xref subsection count");
            goto mal;
        }
        if (start_obj > INT_MAX || count > INT_MAX - start_obj) { /* sin sumar: start_obj + count puede desbordar */
            set_err(err_buf, err_cap, "XRef object count overflow");
            goto mal;
        }
        if (!ensure_xref_cap(doc, st, (int)(start_obj + count), true)) {
            set_err(err_buf, err_cap, "Out of memory growing XRef table");
            goto mal;
        }
        for (int64_t i = 0; i < count; i++) {
            skip_ws_comments(buf, len, &pos);
            int64_t eoff = 0, egen = 0;
            if (!parse_uint_token(buf, len, &pos, &eoff)) {
                set_err(err_buf, err_cap, "Malformed classic xref entry offset");
                goto mal;
            }
            skip_ws_comments(buf, len, &pos);
            if (!parse_uint_token(buf, len, &pos, &egen)) {
                set_err(err_buf, err_cap, "Malformed classic xref entry gen");
                goto mal;
            }
            skip_ws_comments(buf, len, &pos);
            if (pos >= len || (buf[pos] != 'n' && buf[pos] != 'f')) {
                set_err(err_buf, err_cap, "Malformed classic xref entry flag");
                goto mal;
            }
            uint8_t flag = buf[pos++];
            if (i == 0 && start_obj == 1 && count > 1 && flag == 'f' && egen == 65535 &&
                bp_xref_sigue_el_uno(buf, len, pos)) start_obj = 0;
            int obj_num = (int)(start_obj + i);
            if (!xref_is_seen(st, obj_num)) {
                xref_mark_seen(st, obj_num);
                if (flag == 'n') {
                    if (!bp_xref_set(doc, st, obj_num, 1, (uint64_t)eoff, (uint64_t)egen)) {
                        set_err(err_buf, err_cap, "Out of memory");
                        goto mal;
                    }
                } else {
                    if (!bp_xref_set(doc, st, obj_num, 0, 0, 0)) {
                        set_err(err_buf, err_cap, "Out of memory");
                        goto mal;
                    }
                    if (!ultima) {
                        if (n_libres == cap_libres) {
                            const int nc = cap_libres ? cap_libres * 2 : 64;
                            int *nl = (int *)realloc(libres, (size_t)nc * sizeof(int));
                            if (!nl) {
                                set_err(err_buf, err_cap, "Out of memory");
                                goto mal;
                            }
                            libres = nl;
                            cap_libres = nc;
                        }
                        libres[n_libres++] = obj_num;
                    }
                }
            }
        }
        st->has_entries = true;
    }

    bp_arena tmp;
    bp_arena_init(&tmp, 4096);
    size_t tr_pos = pos;
    bp_val *trailer = bp_parse_obj_at(doc, &tmp, buf, len, &pos);
    if (!trailer || trailer->type != BP_VAL_DICT) {
        bp_arena_free(&tmp);
        set_err(err_buf, err_cap, "Missing or invalid PDF trailer dictionary");
        goto mal;
    }
    if (!doc->cifra_tr && bp_dict_get(trailer, "Encrypt")) doc->cifra_tr = tr_pos + 1;

    int64_t sz = bp_val_int(bp_dict_get(trailer, "Size"), 0);
    if (sz > 0 && sz <= INT_MAX) {
        if (sz > bp_xref_tope(doc)) sz = bp_xref_tope(doc);
        if (!ensure_xref_cap(doc, st, (int)sz, true)) {
            bp_arena_free(&tmp);
            set_err(err_buf, err_cap, "Out of memory");
            goto mal;
        }
    }

    bp_val *root = bp_dict_get(trailer, "Root");
    if (doc->root_obj_num <= 0 && root && root->type == BP_VAL_REF) {
        doc->root_obj_num = root->u.ref.num;
    }

    bp_val *xstm = bp_dict_get(trailer, "XRefStm");
    if (xstm && xstm->type == BP_VAL_INT && xstm->u.i > 0) {
        /* Archivo híbrido (7.5.8.4): el /XRefStm da los objetos que su tabla esconde como libres. Solo esos: los que
         * liberó una actualización más nueva siguen libres. En la última sección, los libres son todos de su tabla. */
        int64_t dummy_prev = -1;
        for (int i = 0; i < n_libres; i++) xref_unmark_seen(st, libres[i]);
        (void)parse_xref_stream(doc, st, (size_t)xstm->u.i, &dummy_prev, ultima, err_buf, err_cap);
        for (int i = 0; i < n_libres; i++) xref_mark_seen(st, libres[i]);
    }

    bp_val *prev = bp_dict_get(trailer, "Prev");
    *prev_out = (prev && prev->type == BP_VAL_INT) ? prev->u.i : -1;
    bp_arena_free(&tmp);
    free(libres);
    st->trabajo += pos - off;
    return true;
mal:
    free(libres);
    return false;
}

static bool parse_xref_stream(bp_doc *doc, xref_state *st, size_t off, int64_t *prev_out,
                              bool allow_override_free, char *err_buf, size_t err_cap) {
    const uint8_t *buf = doc->data;
    size_t len = doc->data_len;
    size_t pos = off;
    bp_trozos_hasta(buf + off, "endstream");
    skip_ws_comments(buf, len, &pos);

    int64_t onum = 0, ogen = 0;
    if (!parse_uint_token(buf, len, &pos, &onum)) {
        set_err(err_buf, err_cap, "Invalid XRef stream object header");
        return false;
    }
    skip_ws_comments(buf, len, &pos);
    if (!parse_uint_token(buf, len, &pos, &ogen)) {
        set_err(err_buf, err_cap, "Invalid XRef stream gen");
        return false;
    }
    skip_ws_comments(buf, len, &pos);
    if (pos + 3 > len || memcmp(buf + pos, "obj", 3) != 0) {
        set_err(err_buf, err_cap, "Missing obj keyword in XRef stream");
        return false;
    }
    pos += 3;

    bp_arena tmp;
    bp_arena_init(&tmp, 8192);
    size_t tr_pos = pos;
    bp_val *stm = parse_obj_depth(doc, &tmp, buf, len, &pos, 0, (int)onum);
    st->trabajo += pos > off ? pos - off : 0; /* leerlo ya cuesta, valga o no */
    if (!stm || stm->type != BP_VAL_STREAM) {
        bp_arena_free(&tmp);
        set_err(err_buf, err_cap, "Expected stream object for XRef stream");
        return false;
    }

    bp_val *dict = stm->u.stream.dict;
    if (!bp_val_is_name(bp_dict_get(dict, "Type"), "XRef")) {
        bp_arena_free(&tmp);
        set_err(err_buf, err_cap, "Stream is not /Type /XRef");
        return false;
    }

    int64_t sz = bp_val_int(bp_dict_get(dict, "Size"), 0);
    if (sz <= 0 || sz > INT_MAX) {
        bp_arena_free(&tmp);
        set_err(err_buf, err_cap, "Invalid /Size in XRef stream");
        return false;
    }
    if (sz > bp_xref_tope(doc)) sz = bp_xref_tope(doc);

    bp_val *root = bp_dict_get(dict, "Root");
    if (doc->root_obj_num <= 0 && root && root->type == BP_VAL_REF) {
        doc->root_obj_num = root->u.ref.num;
    }
    if (!doc->cifra_tr && bp_dict_get(dict, "Encrypt")) doc->cifra_tr = tr_pos + 1;

    bp_val *prev = bp_dict_get(dict, "Prev");
    *prev_out = (prev && prev->type == BP_VAL_INT) ? prev->u.i : -1;

    bp_val *w_arr = bp_dict_get(dict, "W");
    if (!w_arr || w_arr->type != BP_VAL_ARRAY || w_arr->u.arr.len < 3) {
        bp_arena_free(&tmp);
        set_err(err_buf, err_cap, "Invalid /W array in XRef stream");
        return false;
    }
    int w1 = (int)bp_val_int(w_arr->u.arr.items[0], 0);
    int w2 = (int)bp_val_int(w_arr->u.arr.items[1], 0);
    int w3 = (int)bp_val_int(w_arr->u.arr.items[2], 0);
    if (w1 < 0 || w2 < 0 || w3 < 0 || w1 > 8 || w2 > 8 || w3 > 8 || (w1 + w2 + w3) == 0) {
        bp_arena_free(&tmp);
        set_err(err_buf, err_cap, "Unsupported /W field widths in XRef stream");
        return false;
    }

    bp_val *idx_arr = bp_dict_get(dict, "Index");
    typedef struct xref_pair {
        int64_t first;
        int64_t cnt;
    } xref_pair;
    xref_pair stack_pairs[32];
    xref_pair *pairs = stack_pairs;
    int n_pairs = 1;
    bool pairs_heap = false;
    if (idx_arr && idx_arr->type == BP_VAL_ARRAY && idx_arr->u.arr.len >= 2) {
        n_pairs = idx_arr->u.arr.len / 2;
        if (n_pairs > 32) {
            pairs = (xref_pair *)malloc((size_t)n_pairs * sizeof(xref_pair));
            if (!pairs) {
                bp_arena_free(&tmp);
                set_err(err_buf, err_cap, "Out of memory");
                return false;
            }
            pairs_heap = true;
        }
        for (int p = 0; p < n_pairs; p++) {
            pairs[p].first = bp_val_int(idx_arr->u.arr.items[p * 2], 0);
            pairs[p].cnt = bp_val_int(idx_arr->u.arr.items[p * 2 + 1], 0);
        }
    } else {
        pairs[0].first = 0;
        pairs[0].cnt = sz;
    }

    int max_needed = (int)sz;
    int valid_pairs = 0;
    for (int p = 0; p < n_pairs; p++) {
        if (pairs[p].first < 0 || pairs[p].cnt < 0 || pairs[p].first > INT_MAX ||
            pairs[p].cnt > INT_MAX - pairs[p].first) break; /* sin sumar: first + cnt puede desbordar */
        if ((int)(pairs[p].first + pairs[p].cnt) > max_needed) {
            max_needed = (int)(pairs[p].first + pairs[p].cnt);
        }
        valid_pairs++;
        st->trabajo += (uint64_t)pairs[p].cnt;
    }
    st->trabajo += stm->u.stream.data_len;

    bool fast_unseen = (!st->has_entries && !allow_override_free && valid_pairs == 1);
    bool need_seen = st->has_entries || allow_override_free || (*prev_out >= 0) || (valid_pairs > 1);
    if (!ensure_xref_cap(doc, st, max_needed, need_seen)) {
        if (pairs_heap) free(pairs);
        bp_arena_free(&tmp);
        set_err(err_buf, err_cap, "Out of memory");
        return false;
    }

    size_t stride = (size_t)(w1 + w2 + w3);

    /* Fast streaming path for plain FlateDecode (or uncompressed) XRef streams */
    bp_val *filter_val = bp_dict_get_resolved(doc, &tmp, dict, "Filter");
    bp_val *dp_val = bp_dict_get_resolved(doc, &tmp, dict, "DecodeParms");
    if (!dp_val) dp_val = bp_dict_get_resolved(doc, &tmp, dict, "DP");
    int pred = 1;
    if (dp_val && dp_val->type == BP_VAL_DICT) {
        pred = (int)bp_val_int(bp_dict_get_resolved(doc, &tmp, dp_val, "Predictor"), 1);
    }
    bool is_plain_flate = filter_val && filter_val->type == BP_VAL_NAME &&
        (strcmp(filter_val->u.str.s, "FlateDecode") == 0 || strcmp(filter_val->u.str.s, "Fl") == 0) &&
        (!dp_val || (dp_val->type == BP_VAL_DICT && pred <= 1));
    bool is_uncompressed = (!filter_val);

    size_t stm_off = stm->u.stream.data_off;
    size_t stm_len = stm->u.stream.data_len;

    if ((is_plain_flate || is_uncompressed) && stm_off <= doc->data_len && stm_len <= doc->data_len - stm_off) {
        const size_t IO_CHUNK = 1048576;
        const size_t OUT_CHUNK = 524288;
        bool use_pipe = is_plain_flate && fast_unseen && valid_pairs == 1 &&
                        !doc->xref32 &&
                        pairs[0].cnt >= 262144 && OUT_CHUNK >= stride * 64;
        uint8_t *in_buf = (doc->fd >= 0 && is_plain_flate) ? (uint8_t *)malloc(IO_CHUNK) : NULL;
        uint8_t *out_buf = (uint8_t *)malloc(OUT_CHUNK + 64);
        uint8_t *out_buf2 = use_pipe ? (uint8_t *)malloc(OUT_CHUNK + 64) : NULL;
        if (use_pipe && !out_buf2) use_pipe = false;

        if ((doc->fd >= 0 && is_plain_flate && !in_buf) || !out_buf) {
            free(in_buf);
            free(out_buf);
            free(out_buf2);
            if (pairs_heap) free(pairs);
            bp_arena_free(&tmp);
            set_err(err_buf, err_cap, "Out of memory");
            return false;
        }

        int cur_pair = 0;
        int64_t pair_i = 0;
        int64_t single_pair_decoded = 0;
        bool stream_ok = false;
        bool sin_memoria = false;

        if (is_uncompressed) {
            size_t in_pos = 0;
            size_t carry = 0;
            stream_ok = true;
            while (in_pos < stm_len && cur_pair < valid_pairs) {
                size_t want = stm_len - in_pos;
                if (want > OUT_CHUNK) want = OUT_CHUNK;
                if (doc->fd >= 0) {
                    if (!pread_all(doc->fd, out_buf + carry, want, stm_off + in_pos)) {
                        stream_ok = false;
                        break;
                    }
                } else {
                    memcpy(out_buf + carry, doc->data + stm_off + in_pos, want);
                }
                in_pos += want;
                size_t avail = carry + want;
                size_t n_ent = avail / stride;
                size_t ent_idx = 0;
                while (ent_idx < n_ent && cur_pair < valid_pairs) {
                    int64_t rem = pairs[cur_pair].cnt - pair_i;
                    size_t take = (n_ent - ent_idx < (size_t)rem) ? (n_ent - ent_idx) : (size_t)rem;
                    const uint8_t *ep = out_buf + ent_idx * stride;
                    int obj_num = (int)(pairs[cur_pair].first + pair_i);
                    if (fast_unseen) {
                        if (!xref_decode_fast_chunk32(doc, st, ep, take, obj_num, w1, w2, w3)) {
                            stream_ok = false;
                            break;
                        }
                    } else {
                        for (size_t i = 0; i < take; i++, ep += stride, obj_num++) {
                            uint64_t type = (w1 == 0) ? 1 : read_be_uint(ep, w1);
                            uint64_t f2 = (w2 == 0) ? 0 : read_be_uint(ep + w1, w2);
                            uint64_t f3 = (w3 == 0) ? 0 : read_be_uint(ep + w1 + w2, w3);
                            if (!xref_guardar_entrada(doc, st, obj_num, type, f2, f3, allow_override_free)) {
                                stream_ok = false;
                                break;
                            }
                        }
                    }
                    ent_idx += take;
                    pair_i += (int64_t)take;
                    if (fast_unseen) single_pair_decoded += (int64_t)take;
                    if (pair_i == pairs[cur_pair].cnt) { cur_pair++; pair_i = 0; }
                }
                size_t consumed = n_ent * stride;
                carry = avail - consumed;
                if (carry > 0) memmove(out_buf, out_buf + consumed, carry);
            }
        } else {
            bool par_xref_done = false;
            if (fast_unseen && valid_pairs == 1 &&
                stm_len >= 1024u * 1024u && stride > 0 && stride <= 24u &&
                doc->num_threads >= 4 &&
                (doc->mem_budget_bytes == 0 || doc->mem_budget_bytes >= 256u * 1024u * 1024u)) {
                bp_xref_par_ctx xc;
                memset(&xc, 0, sizeof(xc));
                xc.doc = doc;
                xc.st = st;
                xc.first = pairs[0].first;
                xc.cnt = pairs[0].cnt;
                xc.total_bytes = (uint64_t)pairs[0].cnt * (uint64_t)stride;
                xc.stride = stride;
                xc.w1 = w1; xc.w2 = w2; xc.w3 = w3;
                pthread_mutex_init(&xc.mu, NULL);

                int pnt = doc->num_threads > 16 ? 16 : doc->num_threads;
                xc.tc = (bp_xref_par_tc *)calloc((size_t)pnt, sizeof(bp_xref_par_tc));
                xc.n_tc = xc.tc ? pnt : 0;
                bp_par_flate_opts pfo;
                memset(&pfo, 0, sizeof(pfo));
                if (doc->fd >= 0) {
                    pfo.use_pread = true;
                    pfo.fd = doc->fd;
                    pfo.file_off = stm_off;
                } else {
                    pfo.src = doc->data + stm_off;
                }
                pfo.src_len = stm_len;
                pfo.work_steal = true;
                pfo.num_threads = pnt;
                pfo.chunk_comp_bytes = 512u * 1024u;
                pfo.on_chunk = bp_xref_par_on_chunk;
                pfo.ctx = &xc;

                uint64_t pf_tot = 0;
#if defined(KRIPTA_I60_XREF)
                /* 1: no aplica y no se ha llamado a on_chunk. */
                int prc = bp_i60_xref_flujo(&pfo, &xc, &pf_tot);
                if (prc == 1) prc = bp_par_flate_run(&pfo, &pf_tot);
#else
                int prc = bp_par_flate_run(&pfo, &pf_tot);
#endif
                pthread_mutex_destroy(&xc.mu);
                free(xc.tc);
                free(xc.frags);
                if (prc == 0 && !xc.aborted_promote) {
                    int64_t dec_ent = (int64_t)(pf_tot / (uint64_t)stride);
                    if (dec_ent > pairs[0].cnt) dec_ent = pairs[0].cnt;
                    single_pair_decoded = dec_ent;
                    stream_ok = true;
                    par_xref_done = true;
                }
            }

            if (!par_xref_done) {
            int wbits_try[2] = {0, -15};
            uint8_t *out_bufs[2] = {out_buf, out_buf2};
            for (int attempt = 0; attempt < 2; attempt++) {
                bp_zstream zs;
                memset(&zs, 0, sizeof(zs));
                int rc = (wbits_try[attempt] == 0) ? bp_inflateInit(&zs) : bp_inflateInit2(&zs, wbits_try[attempt]);
                if (rc != Z_OK) break;

                size_t in_pos = 0;
                size_t carry = 0;
                size_t total_out = 0;
                bool retry_raw = false;
                cur_pair = 0;
                pair_i = 0;
                single_pair_decoded = 0;

                int cur_buf = 0;
                bool pipe_started = false;
                pthread_t pipe_th;
                xref_pipe_ctx pctx;

                for (;;) {
                    if (zs.avail_in == 0 && in_pos < stm_len) {
                        size_t chunk = stm_len - in_pos;
                        if (chunk > IO_CHUNK) chunk = IO_CHUNK;
                        if (doc->fd >= 0) {
                            if (!pread_all(doc->fd, in_buf, chunk, stm_off + in_pos)) {
                                stream_ok = false;
                                break;
                            }
                            zs.next_in = (Bytef *)in_buf;
                        } else {
                            zs.next_in = (Bytef *)(uintptr_t)(doc->data + stm_off + in_pos);
                        }
                        zs.avail_in = (uInt)chunk;
                        in_pos += chunk;
                    }

                    uint8_t *active_out = use_pipe ? out_bufs[cur_buf] : out_buf;
                    zs.next_out = (Bytef *)(active_out + carry);
                    zs.avail_out = (uInt)OUT_CHUNK;
                    int iret = bp_inflate(&zs, Z_NO_FLUSH);
                    size_t produced = OUT_CHUNK - (size_t)zs.avail_out;
                    total_out += produced;

                    size_t avail = carry + produced;
                    size_t n_ent = avail / stride;
                    size_t consumed = n_ent * stride;
                    size_t new_carry = avail - consumed;

                    if (use_pipe) {
                        size_t take = 0;
                        int obj_start = 0;
                        if (n_ent > 0 && cur_pair < valid_pairs) {
                            int64_t rem = pairs[0].cnt - pair_i;
                            take = (n_ent < (size_t)rem) ? n_ent : (size_t)rem;
                            obj_start = (int)(pairs[0].first + pair_i);
                        }
                        if (take > 0) {
                            if (!pipe_started) {
                                memset(&pctx, 0, sizeof(pctx));
                                pctx.xref = doc->xref;
                                pctx.w1 = w1; pctx.w2 = w2; pctx.w3 = w3;
                                pctx.buf[0] = out_bufs[0];
                                pctx.buf[1] = out_bufs[1];
                                pthread_mutex_init(&pctx.mu, NULL);
                                pthread_cond_init(&pctx.cv_work, NULL);
                                pthread_cond_init(&pctx.cv_done, NULL);
                                if (bp_hilo_crear(&pipe_th, NULL, xref_pipe_worker, &pctx) == 0) {
                                    pipe_started = true;
                                } else {
                                    pthread_mutex_destroy(&pctx.mu);
                                    pthread_cond_destroy(&pctx.cv_work);
                                    pthread_cond_destroy(&pctx.cv_done);
                                    use_pipe = false;
                                }
                            }
                            if (pipe_started) {
                                pthread_mutex_lock(&pctx.mu);
                                while (pctx.has_job) {
                                    pthread_cond_wait(&pctx.cv_done, &pctx.mu);
                                }
                                if (new_carry > 0) {
                                    memcpy(out_bufs[cur_buf ^ 1], active_out + consumed, new_carry);
                                }
                                pctx.job_buf_idx = cur_buf;
                                pctx.job_obj_start = obj_start;
                                pctx.job_n_ent = take;
                                pctx.has_job = true;
                                pthread_cond_signal(&pctx.cv_work);
                                pthread_mutex_unlock(&pctx.mu);

                                cur_buf ^= 1;
                                pair_i += (int64_t)take;
                                single_pair_decoded += (int64_t)take;
                                if (pair_i == pairs[0].cnt) { cur_pair++; pair_i = 0; }
                            } else {
                                xref_decode_fast_chunk(doc->xref, active_out, take, obj_start, w1, w2, w3);
                                pair_i += (int64_t)take;
                                single_pair_decoded += (int64_t)take;
                                if (pair_i == pairs[0].cnt) { cur_pair++; pair_i = 0; }
                                if (new_carry > 0) memmove(active_out, active_out + consumed, new_carry);
                            }
                        } else {
                            if (new_carry > 0) memmove(active_out, active_out + consumed, new_carry);
                        }
                        carry = new_carry;
                    } else {
                        size_t ent_idx = 0;
                        while (ent_idx < n_ent && cur_pair < valid_pairs) {
                            int64_t rem = pairs[cur_pair].cnt - pair_i;
                            size_t take = (n_ent - ent_idx < (size_t)rem) ? (n_ent - ent_idx) : (size_t)rem;
                            const uint8_t *ep = out_buf + ent_idx * stride;
                            int obj_num = (int)(pairs[cur_pair].first + pair_i);

                            if (fast_unseen) {
                                if (!xref_decode_fast_chunk32(doc, st, ep, take, obj_num, w1, w2, w3)) {
                                    sin_memoria = true;
                                    break;
                                }
                            } else {
                                for (size_t i = 0; i < take; i++, ep += stride, obj_num++) {
                                    uint64_t type = (w1 == 0) ? 1 : read_be_uint(ep, w1);
                                    uint64_t f2 = (w2 == 0) ? 0 : read_be_uint(ep + w1, w2);
                                    uint64_t f3 = (w3 == 0) ? 0 : read_be_uint(ep + w1 + w2, w3);
                                    if (!xref_guardar_entrada(doc, st, obj_num, type, f2, f3, allow_override_free)) {
                                        sin_memoria = true;
                                        break;
                                    }
                                }
                                if (sin_memoria) break;
                            }
                            ent_idx += take;
                            pair_i += (int64_t)take;
                            if (fast_unseen) single_pair_decoded += (int64_t)take;
                            if (pair_i == pairs[cur_pair].cnt) { cur_pair++; pair_i = 0; }
                        }
                        carry = new_carry;
                        if (carry > 0) memmove(out_buf, out_buf + consumed, carry);
                    }

                    if (sin_memoria) {
                        stream_ok = false;
                        break;
                    }
                    if (iret == Z_STREAM_END || cur_pair >= valid_pairs) {
                        stream_ok = true;
                        break;
                    }
                    if (iret == Z_OK || iret == Z_BUF_ERROR) {
                        if (zs.avail_out == 0 || in_pos < stm_len) continue;
                        stream_ok = (total_out > 0 || stm_len == 0);
                        break;
                    }
                    if (iret == Z_DATA_ERROR && attempt == 0 && total_out == 0) {
                        retry_raw = true;
                        break;
                    }
                    stream_ok = (total_out > 0 && iret != Z_MEM_ERROR);
                    break;
                }
                if (pipe_started) {
                    pthread_mutex_lock(&pctx.mu);
                    while (pctx.has_job) {
                        pthread_cond_wait(&pctx.cv_done, &pctx.mu);
                    }
                    pctx.stop = true;
                    pthread_cond_signal(&pctx.cv_work);
                    pthread_mutex_unlock(&pctx.mu);
                    pthread_join(pipe_th, NULL);
                    pthread_mutex_destroy(&pctx.mu);
                    pthread_cond_destroy(&pctx.cv_work);
                    pthread_cond_destroy(&pctx.cv_done);
                }
                bp_inflateEnd(&zs);
                if (!retry_raw) break;
            }
            }
        }

        free(in_buf);
        free(out_buf);
        free(out_buf2);
#ifdef POSIX_FADV_DONTNEED
        if (doc->fd >= 0 && stm_len >= 65536 &&
            doc->mem_budget_bytes > 0 && doc->mem_budget_bytes <= 128u * 1024u * 1024u) {
            (void)posix_fadvise(doc->fd, (off_t)stm_off, (off_t)stm_len, POSIX_FADV_DONTNEED);
        }
#endif

        if (!stream_ok) {
            if (pairs_heap) free(pairs);
            bp_arena_free(&tmp);
            set_err(err_buf, err_cap, "Failed to decompress XRef stream");
            return false;
        }
        if (fast_unseen && need_seen && single_pair_decoded > 0) {
            xref_mark_range_seen(st, (int)pairs[0].first, (int)single_pair_decoded);
        }
        st->has_entries = true;
        if (pairs_heap) free(pairs);
        bp_arena_free(&tmp);
        return true;
    }

    /* General fallback for predictors or non-Flate XRef streams */
    if (!ensure_xref_cap(doc, st, max_needed, true)) {
        if (pairs_heap) free(pairs);
        bp_arena_free(&tmp);
        set_err(err_buf, err_cap, "Out of memory");
        return false;
    }

    size_t dec_len = 0;
    uint8_t *dec = bp_decode_stream(doc, &tmp, stm, &dec_len);
    if (!dec) {
        if (pairs_heap) free(pairs);
        bp_arena_free(&tmp);
        set_err(err_buf, err_cap, "Failed to decompress XRef stream");
        return false;
    }
    st->trabajo += dec_len;

    size_t dpos = 0;
    for (int p = 0; p < valid_pairs; p++) {
        int64_t first = pairs[p].first;
        int64_t cnt = pairs[p].cnt;
        for (int64_t i = 0; i < cnt && dpos + stride <= dec_len; i++) {
            const uint8_t *ep = dec + dpos;
            uint64_t type = (w1 == 0) ? 1 : read_be_uint(ep, w1);
            uint64_t f2 = (w2 == 0) ? 0 : read_be_uint(ep + w1, w2);
            uint64_t f3 = (w3 == 0) ? 0 : read_be_uint(ep + w1 + w2, w3);
            dpos += stride;

            int obj_num = (int)(first + i);
            if (!xref_guardar_entrada(doc, st, obj_num, type, f2, f3, allow_override_free)) {
                free(dec);
                if (pairs_heap) free(pairs);
                bp_arena_free(&tmp);
                set_err(err_buf, err_cap, "Out of memory");
                return false;
            }
        }
    }
    st->has_entries = true;

    free(dec);
    if (pairs_heap) free(pairs);
    bp_arena_free(&tmp);
    return true;
}

/* Lo que cuesta leer una sección aunque esté casi vacía: sus búferes y empezar a descomprimirla. */
#define BP_XREF_SECCION ((uint64_t)32 << 10)

static bool load_xref(bp_doc *doc, char *err_buf, size_t err_cap) {
    const uint8_t *buf = doc->data;
    size_t len = doc->data_len;
    size_t search_start = (len > 16384) ? (len - 16384) : 0;
    bp_trozos_pedir(buf + search_start, len - search_start);

    /* Find LAST occurrence of "startxref" in tail */
    size_t sx_pos = SIZE_MAX;
    for (size_t i = len; i >= search_start + 9; i--) {
        size_t p = i - 9;
        if (memcmp(buf + p, "startxref", 9) == 0 &&
            (p == 0 || is_pdf_sep(buf[p - 1])) &&
            (p + 9 >= len || is_pdf_sep(buf[p + 9]))) {
            sx_pos = p + 9;
            break;
        }
    }
    if (sx_pos == SIZE_MAX) {
        set_err(err_buf, err_cap, "startxref not found near EOF");
        return false;
    }

    skip_ws_comments(buf, len, &sx_pos);
    int64_t cur_off = 0;
    if (!parse_uint_token(buf, len, &sx_pos, &cur_off) || (size_t)cur_off >= len) {
        set_err(err_buf, err_cap, "Invalid startxref offset");
        return false;
    }

    xref_state st = {0};
    bool ok = true;

    /* Una sección por actualización, y puede haber cientos (7.5.6). Los ciclos se ven sin apuntar por dónde se pasó
     * (Brent): se guarda una posición, cada vez al doble de distancia, y se para al volver a ella; releer una sección no
     * cambia nada. Más allá de 128 secciones, el trabajo tiene un tope: las de un archivo hostil pueden compartir bytes, o ser
     * decenas de miles sin nada. Pasado, los objetos se buscan en el fichero, que se recorre una vez (bp_reparar). */
    int64_t marca = -1;
    uint64_t pasos = 0, plazo = 1, secciones = 0;
    while (cur_off >= 0 && (size_t)cur_off < len && cur_off != marca) {
        if (++secciones > 128 && st.trabajo + secciones * BP_XREF_SECCION > ((uint64_t)256 << 20)) {
            set_err(err_buf, err_cap, "Too many cross-reference sections");
            ok = false;
            break;
        }
        if (++pasos == plazo) {
            marca = cur_off;
            plazo *= 2;
            pasos = 0;
        }

        size_t p = (size_t)cur_off;
        bp_trozos_pedir(buf + p, 4096);
        skip_ws_comments(buf, len, &p);
        int64_t prev = -1;
        if (p + 4 <= len && memcmp(buf + p, "xref", 4) == 0 &&
            (p + 4 >= len || is_pdf_sep(buf[p + 4]))) {
            ok = parse_classic_xref(doc, &st, p, &prev, err_buf, err_cap);
        } else {
            ok = parse_xref_stream(doc, &st, p, &prev, false, err_buf, err_cap);
        }
        if (!ok) break;
        cur_off = prev;
    }

    free(st.seen);
    free(st.ht_keys);
    free(st.ht_vals);
    if (ok) bp_trozos_tabla(doc);
    return ok;
}

/* El malloc de glibc (Kripta Studios): se prepara en la primera llamada y no hace esperar a los demás hilos. Si nadie lo ha usado antes (con
 * ASan o con otro gestor de memoria), dos documentos que se abren o se cierran a la vez lo encontraban a medias y el proceso se caía. Por
 * eso la primera la hace un solo hilo. Al abrir, con mallopt(0, 0), que no cambia ningún ajuste ni recorta la memoria de quien nos llama. Al
 * cerrar, también con malloc_trim: ASan se queda con mallopt y no llega a glibc. bp_monton_devolver da al sistema lo que está libre. */
#if defined(__linux__) && defined(__GLIBC__)
static void bp_monton_estrenar(void) { (void)mallopt(0, 0); }
static void bp_monton_recortar(void) { (void)malloc_trim(0); }
static void bp_monton_preparar(void) {
    static pthread_once_t una = PTHREAD_ONCE_INIT;
    pthread_once(&una, bp_monton_estrenar);
}
static void bp_monton_devolver(void) {
    static pthread_once_t una = PTHREAD_ONCE_INIT;
    bp_monton_preparar();
    pthread_once(&una, bp_monton_recortar);
    bp_monton_recortar();
}
#else
static void bp_monton_devolver(void) {}
#endif

#if defined(KRIPTA_FIJO_OBJSTM)
#include "documento/kripta_objstm_adelantado.inc"
#endif

/* Cgroup & Affinity Hardware Detection */

/* v en un size_t: en 32 bits, como mucho lo que cabe */
#define BP_EN_SIZE(v) ((size_t)(sizeof(size_t) > 4u || (v) < SIZE_MAX ? (v) : SIZE_MAX))
static void bp_detect_hw_limits(int *threads_out, size_t *mem_budget_out) {
    int cpus = KRIPTA_WEB; /* 0: por averiguar */
#ifdef __linux__
    cpu_set_t set;
    CPU_ZERO(&set);
    if (sched_getaffinity(0, sizeof(set), &set) == 0) {
        cpus = CPU_COUNT(&set);
    }
#endif
    if (cpus <= 0) {
#ifdef _WIN32
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        long ncpu = (long)si.dwNumberOfProcessors;
#else
        long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
#endif
        cpus = (ncpu >= 1 && ncpu <= 64) ? (int)ncpu : (ncpu > 64 ? 64 : 4);
    }

    size_t mem_limit = 0;
#ifdef _WIN32
    MEMORYSTATUSEX ms;
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms) && ms.ullTotalPhys > 0) {
        mem_limit = (size_t)ms.ullTotalPhys;
    }
#elif defined(__APPLE__)
    uint64_t mem_sz = 0;
    size_t mem_sz_len = sizeof(mem_sz);
    if (sysctlbyname("hw.memsize", &mem_sz, &mem_sz_len, NULL, 0) == 0 && mem_sz > 0) {
        mem_limit = (size_t)mem_sz;
    }
#elif defined(__linux__)
    /* Cgroup v2 cpu.max: "<quota|max> <period>" */
    FILE *f = fopen("/sys/fs/cgroup/cpu.max", "r");
    if (f) {
        char qbuf[64] = {0};
        long long period = 0;
        if (fscanf(f, "%63s %lld", qbuf, &period) == 2 && period > 0 && strcmp(qbuf, "max") != 0) {
            long long quota = strtoll(qbuf, NULL, 10);
            if (quota > 0) {
                int cg_cpus = (int)((quota + period - 1) / period);
                if (cg_cpus < 1) cg_cpus = 1;
                if (cg_cpus < cpus) cpus = cg_cpus;
            }
        }
        fclose(f);
    } else {
        /* Cgroup v1 fallback */
        FILE *fq = fopen("/sys/fs/cgroup/cpu/cpu.cfs_quota_us", "r");
        FILE *fp = fopen("/sys/fs/cgroup/cpu/cpu.cfs_period_us", "r");
        if (fq && fp) {
            long long quota = 0, period = 0;
            if (fscanf(fq, "%lld", &quota) == 1 && fscanf(fp, "%lld", &period) == 1 && quota > 0 && period > 0) {
                int cg_cpus = (int)((quota + period - 1) / period);
                if (cg_cpus < 1) cg_cpus = 1;
                if (cg_cpus < cpus) cpus = cg_cpus;
            }
        }
        if (fq) fclose(fq);
        if (fp) fclose(fp);
    }

    /* Cgroup v2 memory.max */
    f = fopen("/sys/fs/cgroup/memory.max", "r");
    if (f) {
        char mbuf[64] = {0};
        if (fscanf(f, "%63s", mbuf) == 1 && strcmp(mbuf, "max") != 0) {
            unsigned long long v = strtoull(mbuf, NULL, 10);
            if (v > 0 && v < (1ULL << 50)) mem_limit = BP_EN_SIZE(v);
        }
        fclose(f);
    } else {
        f = fopen("/sys/fs/cgroup/memory/memory.limit_in_bytes", "r");
        if (f) {
            unsigned long long v = 0;
            if (fscanf(f, "%llu", &v) == 1 && v > 0 && v < (1ULL << 50)) mem_limit = BP_EN_SIZE(v);
            fclose(f);
        }
    }

    /* Host MemTotal cap from /proc/meminfo */
    f = fopen("/proc/meminfo", "r");
    if (f) {
        char line[128];
        while (fgets(line, sizeof(line), f)) {
            unsigned long long kb = 0;
            if (sscanf(line, "MemTotal: %llu kB", &kb) == 1 && kb > 0) {
                size_t total_b = BP_EN_SIZE(kb * 1024u);
                if (mem_limit == 0 || total_b < mem_limit) mem_limit = total_b;
                break;
            }
        }
        fclose(f);
    }
#endif

    const char *env_mem = getenv("KRET_PDF_MEM_MB");
    if (env_mem && env_mem[0]) {
        long mb = strtol(env_mem, NULL, 10);
        if (mb >= 8) mem_limit = BP_EN_SIZE((unsigned long long)mb * 1024u * 1024u);
    }

#if defined(__linux__) && defined(__GLIBC__)
    bp_monton_preparar();
    if (mem_limit > 0 && mem_limit <= 96u * 1024u * 1024u) {
        (void)mallopt(M_MMAP_THRESHOLD, 128 * 1024);
        (void)mallopt(M_TRIM_THRESHOLD, 64 * 1024);
    }
#if defined(KRIPTA_KX)
    else if (mem_limit >= ((size_t)1 << 30) && bp_sitio_libre() < ((size_t)1 << 30)) {
        /* Con un tope de memoria virtual cerca (ulimit -v), los 64 MiB de abajo no cabrían cuando aún hay sitio, y fallaría hasta una
         * reserva de 1 KB. Muy cerca estorban también los 128 KiB que pide glibc de más: crece lo justo. */
        if (bp_sitio_libre() < ((size_t)64 << 20)) (void)mallopt(M_TOP_PAD, 0);
    } else if (mem_limit >= ((size_t)1 << 30)) {
        /* Con memoria de sobra, glibc no debe devolver al sistema cada búfer de trabajo en cuanto se libera: el
         * motor reserva y suelta bloques de cientos de KiB en cada tarea de cada reparto, y por omisión cada uno
         * es un mmap/munmap (o un brk/mprotect al crecer y recortar la arena) que detiene a todos los hilos del
         * proceso (cerrojo del mapa de memoria, invalidación de TLB) y obliga a volver a paginar la memoria.
         * Los bloques de hasta 32 MiB salen de las arenas y la cima libre se conserva hasta 64 MiB. */
        (void)mallopt(M_MMAP_THRESHOLD, 32 * 1024 * 1024);
        (void)mallopt(M_TOP_PAD, 64 * 1024 * 1024);
#ifdef __aarch64__ /* en x86-64 pierden con muchos hilos (Zen 5, 32: guiones un 23 %, mallas un 16 %) */
        atomic_store_explicit(&bp_hay_grandes, true, memory_order_relaxed);
#endif
    }
#endif
#endif

    /* Cap default threads to avoid wasting stack/scratch RAM on high-core hosts or tiny RAM devices */
    if (cpus > 16) cpus = 16;
    if (mem_limit > 0) {
        if (mem_limit <= 80u * 1024u * 1024u) {
            if (cpus > 1) cpus = 1;
        } else if (mem_limit <= 128u * 1024u * 1024u) {
            if (cpus > 2) cpus = 2;
        } else if (mem_limit <= 256u * 1024u * 1024u) {
            if (cpus > 4) cpus = 4;
        }
    }

    const char *env_th = getenv("KRET_PDF_THREADS");
    if (env_th && env_th[0]) {
        long t = strtol(env_th, NULL, 10);
        if (t >= 1 && t <= 64) cpus = (int)t;
    }
    if (cpus < 1) cpus = 1;

    *threads_out = cpus;
    *mem_budget_out = mem_limit;
}

/* Document Lifecycle */

#if defined(KRIPTA_H1_IDX)
static bool bp_build_page_tree_index(bp_doc *doc);
#endif
static pthread_mutex_t g_tree_build_mu = PTHREAD_MUTEX_INITIALIZER; /* protege la construcción de doc->tree_idx */

#include "documento/kripta_contenido_opcional.inc" /* contenido opcional: OCG apagados y visibilidad de OCG/OCMD */

/* false: el fichero proyectado ha encogido, porque otro programa lo guarda encima o lo vuelve a descargar. Leer lo que ya
 * no está es un SIGBUS, que cierra el proceso: se mira al abrir y antes de cada llamada, que da error. Límite conocido: si
 * encoge mientras se está dibujando, el SIGBUS llega igual. En Windows el sistema no deja acortar un fichero proyectado. */
#ifdef _WIN32
bool bp_fichero_entero(const bp_doc *doc) { (void)doc; return true; }
static void bp_vista_soltar(const void *p, size_t n) { (void)n; UnmapViewOfFile(p); }
#else
bool bp_fichero_entero(const bp_doc *doc) {
    struct stat st;
    const int fd = doc->owns_mmap ? doc->fd : -1; /* de uno cifrado hay una copia entera */
    return fd < 0 || (fstat(fd, &st) == 0 && (uint64_t)st.st_size >= (uint64_t)doc->data_len);
}
static void bp_vista_soltar(const void *p, size_t n) { munmap((void *)p, n); }
#endif

/* Deja de usar el fichero abierto por bp_open_file (proyección y descriptor); doc->data queda colgando. */
static void bp_soltar_fichero(bp_doc *doc) {
    if (doc->owns_mmap && doc->data) bp_vista_soltar(doc->data, doc->data_len);
    doc->owns_mmap = false;
    if (doc->fd >= 0) {
        close(doc->fd);
    }
    doc->fd = -1;
}

#include "sistema/kripta_hilos_trozos.h"
#include "documento/kripta_cifrado.inc" /* manejador de seguridad estándar */
#include "documento/kripta_reparar.inc" /* abrir un fichero con la tabla de referencias rota */

/* Del catálogo a las páginas, con la tabla de referencias ya leída. */
static bool bp_abrir_raiz(bp_doc *doc, char *err_buf, size_t err_cap) {
    if (doc->root_obj_num <= 0) {
        set_err(err_buf, err_cap, "Missing /Root catalog reference");
        return false;
    }

    bp_val *catalog = bp_load_obj(doc, &doc->meta_arena, doc->root_obj_num);
    if (!catalog || catalog->type != BP_VAL_DICT) {
        set_err(err_buf, err_cap, "Invalid /Root catalog object");
        return false;
    }

    bp_val *pages_ref = bp_dict_get(catalog, "Pages");
    if (!pages_ref || pages_ref->type != BP_VAL_REF) {
        set_err(err_buf, err_cap, "Missing /Pages reference in catalog");
        return false;
    }
    doc->pages_root_obj_num = pages_ref->u.ref.num;

    const unsigned faltas = bp_faltas;
    bp_oc_cargar(doc, catalog);
    if (bp_faltas != faltas) { /* se vería lo que el documento oculta */
        set_err(err_buf, err_cap, "Out of memory");
        return false;
    }

    bp_val *outlines_ref = bp_dict_get(catalog, "Outlines");
    if (outlines_ref && outlines_ref->type == BP_VAL_REF) {
        doc->outlines_obj_num = outlines_ref->u.ref.num;
    }

    /* Read /Count from /Pages root ONLY - O(1), no page tree traversal! */
    bp_val *pages_root = bp_load_obj(doc, &doc->meta_arena, doc->pages_root_obj_num);
    if (!pages_root || pages_root->type != BP_VAL_DICT) {
        set_err(err_buf, err_cap, "Invalid /Pages root object");
        return false;
    }

    int64_t cnt = bp_val_int(bp_dict_get_resolved(doc, &doc->meta_arena, pages_root, "Count"), -1);
    if (cnt < 0 || cnt > INT_MAX) {
        /* Fallback if root is a single /Page */
        if (bp_val_is_name(bp_dict_get(pages_root, "Type"), "Page")) {
            cnt = 1;
        } else {
            set_err(err_buf, err_cap, "Invalid /Count on /Pages root");
            return false;
        }
    }
    doc->page_count = (int)cnt;
#if defined(KRIPTA_H1_IDX)
    /* Con más de 4096 páginas, el índice se construye al abrir, y el documento queda listo para ir a cualquier
     * página. Es la misma función que llama bp_resolve_page ante un árbol degenerado; si falla, queda ese camino. */
    if (doc->page_count > 4096) {
        pthread_mutex_lock(&g_tree_build_mu);
        (void)bp_build_page_tree_index(doc);
        pthread_mutex_unlock(&g_tree_build_mu);
    }
#endif
    return true;
}

static bp_doc *bp_abrir(bp_doc *doc, char *err_buf, size_t err_cap) {
    /* Verify %PDF- header within first 1024 bytes */
    size_t hdr_limit = doc->data_len < 1024 ? doc->data_len : 1024;
    bool has_hdr = false;
    bp_trozos_pedir(doc->data, hdr_limit);
    for (size_t i = 0; i + 5 <= hdr_limit; i++) {
        if (memcmp(doc->data + i, "%PDF-", 5) == 0) {
            has_hdr = true;
            break;
        }
    }
    if (!has_hdr) {
        set_err(err_buf, err_cap, "Missing %PDF- header");
        bp_close(doc);
        return NULL;
    }

    bp_detect_hw_limits(&doc->num_threads, &doc->mem_budget_bytes);

    bp_arena_init(&doc->meta_arena, 64 * 1024);
    pthread_mutex_init(&doc->cache_mu, NULL);
    pthread_mutex_init(&doc->og_mu, NULL);
    pthread_mutex_init(&doc->ig_mu, NULL);
    pthread_cond_init(&doc->adl_cv, NULL);
    pthread_mutex_init(&doc->icc_mu, NULL);
    for (int i = 0; i < BP_OBJSTM_CACHE_SLOTS; i++) {
        doc->objstm_cache[i].stm_obj_num = -1;
    }

    bool abierto = load_xref(doc, err_buf, err_cap);
    if (abierto) {
        bp_cifra_abrir(doc);
        abierto = bp_abrir_raiz(doc, err_buf, err_cap);
    }
    if (!abierto && !bp_reparar(doc)) {
        bp_close(doc);
        return NULL; /* con el error de la primera lectura */
    }
    doc->abierto = true;
    return doc;
}

typedef struct { bp_doc *doc; char *err; size_t cap; bool corto; } bp_abrir_pedido;
static void *bp_abrir_hacer(void *arg) {
    bp_abrir_pedido *a = arg;
    (void)bp_pila_falto();
    a->doc = bp_abrir(a->doc, a->err, a->cap);
    a->corto = bp_pila_falto();
    return NULL;
}
static bp_doc *open_common(bp_doc *doc, char *err_buf, size_t err_cap) {
    bp_abrir_pedido a = {doc, err_buf, err_cap, false};
    if (!bp_con_pila(BP_PILA_OBJETOS, bp_abrir_hacer, &a) || a.corto) {
        set_err(err_buf, err_cap, "Out of memory");
        bp_close(a.doc); /* NULL si bp_abrir ya lo ha cerrado */
        return NULL;
    }
    return a.doc;
}

const char *bp_version(void) {
    return KRET_PDF_ENGINE_VERSION;
}

bp_doc *bp_open_file(const char *path, char *err_buf, size_t err_cap) {
    if (!path) {
        set_err(err_buf, err_cap, "NULL file path");
        return NULL;
    }
#ifdef _WIN32
    HANDLE abierto = bp_abrir_lectura(path);
    int fd = abierto == INVALID_HANDLE_VALUE ? -1 : _open_osfhandle((intptr_t)abierto, _O_RDONLY | _O_BINARY);
    if (fd < 0) {
        const DWORD e = GetLastError();
        if (abierto != INVALID_HANDLE_VALUE) CloseHandle(abierto);
        set_err(err_buf, err_cap, abierto != INVALID_HANDLE_VALUE ? "Too many open files" :
                e == ERROR_ACCESS_DENIED || e == ERROR_SHARING_VIOLATION ? "Permission denied" : "No such file or directory");
        return NULL;
    }
    struct _stat64 st;
    if (_fstat64(fd, &st) != 0 || st.st_size < 8) {
        close(fd);
        set_err(err_buf, err_cap, "Invalid or too-small file");
        return NULL;
    }
    size_t len = (size_t)st.st_size;
    HANDLE fh = (HANDLE)_get_osfhandle(fd);
    HANDLE hmap = CreateFileMappingA(fh, NULL, PAGE_READONLY, 0, 0, NULL);
    if (!hmap) {
        close(fd);
        set_err(err_buf, err_cap, "CreateFileMapping failed");
        return NULL;
    }
    void *mapped = MapViewOfFile(hmap, FILE_MAP_READ, 0, 0, 0);
    CloseHandle(hmap);
    if (!mapped) {
        close(fd);
        set_err(err_buf, err_cap, "MapViewOfFile failed");
        return NULL;
    }
#else
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        set_err(err_buf, err_cap, strerror(errno));
        return NULL;
    }
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size < 8) {
        close(fd);
        set_err(err_buf, err_cap, "Invalid or too-small file");
        return NULL;
    }
    size_t len = (size_t)st.st_size;
    void *mapped = mmap(NULL, len, PROT_READ, MAP_PRIVATE, fd, 0);
    if (mapped == MAP_FAILED) {
        close(fd);
        set_err(err_buf, err_cap, strerror(errno));
        return NULL;
    }
    posix_madvise(mapped, len, POSIX_MADV_RANDOM);
#endif

    bp_doc *doc = (bp_doc *)calloc(1, sizeof(bp_doc));
    if (!doc) {
#ifdef _WIN32
        UnmapViewOfFile(mapped);
#else
        munmap(mapped, len);
#endif
        close(fd);
        set_err(err_buf, err_cap, "Out of memory");
        return NULL;
    }
    doc->data = (const uint8_t *)mapped;
    doc->data_len = len;
    doc->owns_mmap = true;
    doc->fd = fd;
    if (!bp_fichero_entero(doc)) {
        bp_soltar_fichero(doc);
        free(doc);
        set_err(err_buf, err_cap, "Invalid or too-small file");
        return NULL;
    }
    return open_common(doc, err_buf, err_cap);
}

bp_doc *bp_open_memory(const uint8_t *data, size_t len, char *err_buf, size_t err_cap) {
    if (!data || len < 8) {
        set_err(err_buf, err_cap, "Invalid memory buffer");
        return NULL;
    }
    bp_doc *doc = (bp_doc *)calloc(1, sizeof(bp_doc));
    if (!doc) {
        set_err(err_buf, err_cap, "Out of memory");
        return NULL;
    }
    doc->data = data;
    doc->data_len = len;
    doc->owns_mmap = false;
    doc->fd = -1;
    return open_common(doc, err_buf, err_cap);
}

/* Lo que se guarda de una página a otra no pasa de 1/16 de la memoria disponible (16 bytes por píxel). */
static bool bp_lienzo_guardable(const bp_doc *doc, size_t npx) {
    return doc->mem_budget_bytes == 0 || npx <= doc->mem_budget_bytes / 16u / (4u * sizeof(float));
}

/* La superficie float de la página queda en el documento para la siguiente: pedir y soltar cientos de MB en cada
 * página cuesta volver a fallar todas sus páginas de memoria. Quien la toma la tiene en exclusiva (otra página
 * dibujada a la vez pide la suya) y no puede dar por hecho nada de su contenido. Si se va a guardar, se pide para
 * el cuadrado del lado mayor (como mucho, el doble de lo necesario): así sirve aunque la página siguiente cambie
 * de formato u orientación, y lo que sobra no se toca ni ocupa memoria. */
bool bp_lienzo_tomar(bp_doc *doc, int w, int h, bp_lienzo *l) {
    size_t npx = (size_t)w * (size_t)h;
    pthread_mutex_lock(&doc->cache_mu);
    *l = doc->lienzo;
    doc->lienzo = (bp_lienzo){NULL, 0, false};
    pthread_mutex_unlock(&doc->cache_mu);
    if (l->px && l->cap >= npx) return true;
    free(l->px);
    l->entero = true;
    size_t lado = (size_t)(w > h ? w : h);
    size_t holgado = lado * lado < npx * 2u ? lado * lado : npx * 2u;
    if (bp_lienzo_guardable(doc, holgado)) {
        l->cap = holgado;
        l->px = (float *)bp_malloc_paginas(holgado * 4u * sizeof(float));
        if (l->px) return true;
    }
    l->cap = npx;
    l->px = (float *)bp_malloc_paginas(npx * 4u * sizeof(float));
    return l->px != NULL;
}

void bp_lienzo_dejar(bp_doc *doc, const bp_lienzo *l) {
    float *p = l->px;
    if (bp_lienzo_guardable(doc, l->cap)) {
        pthread_mutex_lock(&doc->cache_mu);
        if (!doc->lienzo.px) {
            doc->lienzo = *l;
            p = NULL;
        }
        pthread_mutex_unlock(&doc->cache_mu);
    }
    free(p);
}

void bp_hide_field_values(bp_doc *doc, int hide) {
    if (doc) __atomic_store_n(&doc->sin_valores, hide != 0, __ATOMIC_RELAXED);
}

void bp_trim_caches(bp_doc *doc) {
    if (!doc) return;
    bp_img_vaciar(doc);
    bp_jb2_vaciar(doc);
    bp_releido_vaciar(doc);
    bp_arboles_vaciar(doc);
    pthread_mutex_lock(&doc->cache_mu);
    for (int i = 0; i < BP_OBJSTM_CACHE_SLOTS; i++) {
        free_objstm_slot(&doc->objstm_cache[i]);
    }
    int formularios = 0; /* el que se está pintando en otra página, se queda; las mallas, igual */
    doc->form_cache_bytes = 0;
    doc->form_cache_amplia = false;
    for (int i = 0; i < doc->form_cache_len; i++) {
        bp_form_cache_entry *e = &doc->form_cache[i];
        if (e->usos > 0) {
            if (e->rgba) doc->form_cache_bytes += bp_form_bytes(e);
            doc->form_cache[formularios++] = *e;
        } else {
            free(e->rgba);
            e->rgba = NULL;
            bp_her_lista_soltar(e->lista);
            e->lista = NULL;
            if (e->memo.id != 0 && e->rt_gasto == 0) { /* la ficha: una página a medias la puede necesitar (bp_form_hacer_sitio) */
                doc->form_cache[formularios++] = *e;
                continue;
            }
            free(e->directos);
            free(e->clave);
            free(e->memo.lista);
        }
    }
    doc->form_cache_len = formularios;
    doc->form_huecos = 0; /* no tienen ficha */
    bp_form_indice_rehacer(doc);
    int mallas = 0;
    for (int i = 0; i < doc->sh_cache_len; i++) {
        if (doc->sh_cache[i].usos > 0) doc->sh_cache[mallas++] = doc->sh_cache[i];
        else free(doc->sh_cache[i].rgba);
    }
    doc->sh_cache_len = mallas;
    free(doc->lienzo.px);
    doc->lienzo = (bp_lienzo){NULL, 0, false};
    bp_t3_cache_liberar(doc->t3);
    doc->t3 = NULL;
    pthread_mutex_unlock(&doc->cache_mu);
    /* Fuera de cache_mu: cargar una fuente toma el cerrojo de la caché de fuentes y, dentro, cache_mu (al resolver
     * su diccionario o leer su programa); el orden es siempre ese. */
    bp_kf_cache_recortar(__atomic_load_n(&doc->kf, __ATOMIC_ACQUIRE));
    bp_monton_devolver();
}

static void bp_indice_liberar(bp_page_tree_index *t) {
    free(t->page_objs);
    free(t->mb_pages);
    free(t->mb_rects);
    free(t->rot_pages);
    free(t->rot_vals);
    free(t->res_pages);
    free(t->res_objs);
    free(t->res_node_objs);
    free(t->crop_pages);
    free(t->crop_ind);
    free(t->crop_rects);
}

void bp_close(bp_doc *doc) {
    if (!doc) return;
    bp_adelanto_esperar(doc);
    bp_jb2_vaciar(doc);
    bp_releido_vaciar(doc);
    bp_arboles_vaciar(doc);

    for (int i = 0; i < BP_OBJSTM_CACHE_SLOTS; i++) {
        free_objstm_slot(&doc->objstm_cache[i]);
    }
    pthread_mutex_destroy(&doc->cache_mu);
    bp_img_vaciar(doc);
    pthread_mutex_destroy(&doc->ig_mu);
    pthread_cond_destroy(&doc->adl_cv);

    bp_indice_liberar(&doc->tree_idx);

    for (int i = 0; i < doc->form_cache_len; i++) {
        free(doc->form_cache[i].rgba);
        free(doc->form_cache[i].directos);
        bp_her_lista_soltar(doc->form_cache[i].lista);
        free(doc->form_cache[i].clave);
        free(doc->form_cache[i].memo.lista);
    }
    free(doc->form_cache);
    free(doc->form_indice);

    for (int i = 0; i < doc->sh_cache_len; i++) {
        free(doc->sh_cache[i].rgba);
    }
    free(doc->sh_cache);
    free(doc->lienzo.px);

    free(doc->font_dir);
    free(doc->grupo_memo);
    free(doc->ko_memo);
    free(doc->rescate);
    bp_rep_marcas_liberar(doc->marcas);
    bp_rep_vivos_liberar(doc->vivos);
    free(doc->grupo_hojas);
    free(doc->form_hojas);
    bp_t3_cache_liberar(doc->t3);
    for (int i = 0; i < 1024; i++) {
        for (void *f = doc->fj_fichas[i], *otra; f; f = otra) {
            memcpy(&otra, f, sizeof(otra)); /* bp_fj_ficha empieza por la siguiente */
            free(f);
        }
    }
    for (int i = 0; doc->grupo_gs && i < doc->grupo_gs_n; i++) free(((char **)doc->grupo_gs)[i]);
    free(doc->grupo_gs);
    kripta_icc_liberar(doc->icc);
    pthread_mutex_destroy(&doc->icc_mu);
    bp_kf_cache_liberar(doc->kf);

    bp_og_liberar(doc);
    bp_arena_free(&doc->meta_arena);
    free(doc->xref);
    free(doc->xref32);
    free(doc->xref32_stms);

    bp_soltar_fichero(doc);
    bp_cifra_liberar(doc->cifra);
    free(doc);
    bp_monton_devolver();
}

int bp_page_count(const bp_doc *doc) {
    return doc ? doc->page_count : 0;
}

/* Lightweight Parallel Page-Tree Scanner */

typedef struct mb_rec {
    int32_t obj_num;
    double rect[4];
} mb_rec;

typedef struct rot_rec {
    int32_t obj_num;
    int32_t rot;
} rot_rec;

typedef struct res_rec {
    int32_t obj_num;
    int32_t res_obj; /* >0 if indirect ref, -1 if inline dict */
} res_rec;

typedef struct pt_worker_out {
    int32_t *kids_pool;
    int32_t kids_len;
    int32_t kids_cap;

    mb_rec *mbs;
    int mb_len, mb_cap;

    rot_rec *rots;
    int rot_len, rot_cap;

    res_rec *ress;
    int res_len, res_cap;

    int32_t *crops; /* nodos /Pages con /CropBox */
    int crop_len, crop_cap;
    bool sin_mem; /* falta algo de lo de arriba: no vale el índice */
#ifdef KRIPTA_K3
    bool k3_reject;
    int k3_starts;
#endif
} pt_worker_out;

/* Sitio para uno más en v, con n de *cap ocupados. Sin memoria, false y v y *cap como estaban. */
static bool pt_crecer(void *v, int n, int *cap, size_t tam) {
    if (n < *cap) return true;
    if (*cap > INT_MAX / 2) return false;
    const int nc = *cap ? *cap * 2 : 64;
    void *p;
    memcpy(&p, v, sizeof(p));
    if (!(p = realloc(p, (size_t)nc * tam))) return false;
    memcpy(v, &p, sizeof(p));
    *cap = nc;
    return true;
}

static void pt_apuntar_crop(pt_worker_out *w, int32_t obj) {
    if (pt_crecer(&w->crops, w->crop_len, &w->crop_cap, sizeof(*w->crops))) w->crops[w->crop_len++] = obj;
    else w->sin_mem = true;
}

#define PT_F_INLINE2 (1ULL << 63)
#define PT_F_POOL    (1ULL << 62)
#define PT_ATTR_MB   1u
#define PT_ATTR_ROT  2u
#define PT_ATTR_RES  4u

typedef struct pt_scan_ctx {
    bp_doc *doc;
    const int *stm_list;
    int n_stm;
    atomic_int next_stm;

    uint64_t *nodes;

    pt_worker_out *workers;
    int num_workers;
#ifdef KRIPTA_K3
    _Atomic uint32_t *k3_rank;
#endif
} pt_scan_ctx;

static inline uint8_t pt_node_kind(uint64_t v) {
    if (v >> 62) return 1;
    return (uint8_t)((v >> 57) & 3u);
}

static inline uint8_t pt_node_attr(uint64_t v) {
    if (v & PT_F_INLINE2) return (uint8_t)((v >> 60) & 7u);
    if (v & PT_F_POOL)    return (uint8_t)((v >> 59) & 7u);
    return (uint8_t)((v >> 53) & 7u);
}

static inline bool pt_node_od_checked(uint64_t v) {
    return ((v >> 62) == 0) && (((v >> 56) & 1u) != 0);
}

static inline int32_t pt_node_klen(uint64_t v) {
    if (v & PT_F_INLINE2) return 2;
    if (v & PT_F_POOL)    return (int32_t)((v >> 28) & 0x1FFFFFFu);
    return (int32_t)((v >> 52) & 1u);
}

static inline int32_t pt_node_kid(const pt_scan_ctx *ctx, uint64_t v, int32_t idx) {
    if (v & PT_F_INLINE2) {
        return (idx == 0) ? (int32_t)(v & 0x3FFFFFFFu) : (int32_t)((v >> 30) & 0x3FFFFFFFu);
    }
    if (v & PT_F_POOL) {
        return ctx->workers[(v >> 53) & 63u].kids_pool[(size_t)(v & 0xFFFFFFFu) + (size_t)idx];
    }
    return (int32_t)(v & 0x3FFFFFFFu);
}

static inline uint64_t pt_make_leaf_page(bool od) {
    return (2ULL << 57) | (od ? (1ULL << 56) : 0ULL);
}

static inline uint64_t pt_make_pages_01(int32_t klen, int32_t kid0, uint8_t attr, bool od) {
    return (1ULL << 57) | (od ? (1ULL << 56) : 0ULL) |
           ((uint64_t)(attr & 7u) << 53) |
           (klen ? ((1ULL << 52) | (uint64_t)(kid0 & 0x3FFFFFFF)) : 0ULL);
}

static inline uint64_t pt_make_pages_2(int32_t kid0, int32_t kid1, uint8_t attr) {
    return PT_F_INLINE2 | ((uint64_t)(attr & 7u) << 60) |
           ((uint64_t)(kid1 & 0x3FFFFFFF) << 30) | (uint64_t)(kid0 & 0x3FFFFFFF);
}

static inline uint64_t pt_make_pages_pool(int tid, int32_t klen, int32_t kids_off, uint8_t attr) {
    return PT_F_POOL | ((uint64_t)(attr & 7u) << 59) |
           ((uint64_t)(tid & 63) << 53) |
           ((uint64_t)(klen & 0x1FFFFFF) << 28) | (uint64_t)(kids_off & 0xFFFFFFF);
}

/* Fast allocation-free value skipper for scanning non-target PDF dict values */
static void scan_skip_val(const uint8_t *buf, size_t len, size_t *pos) {
    size_t p = *pos;
    while (p < len && (k_pdf_cls[buf[p]] & BP_CC_WS)) p++;
    if (p < len && buf[p] == '%') skip_ws_comments(buf, len, &p);
    if (p >= len) { *pos = p; return; }

    int nest = 0;
    for (;;) {
        if (nest == 0) {
            while (p < len && (k_pdf_cls[buf[p]] & BP_CC_WS)) p++;
            if (p < len && buf[p] == '%') skip_ws_comments(buf, len, &p);
        }
        if (p >= len) break;

        uint8_t c = buf[p];
        if (c == '/') {
            p++;
            while (p < len && !(k_pdf_cls[buf[p]] & BP_CC_SEP)) p++;
            if (nest == 0) break;
        } else if (!(k_pdf_cls[c] & BP_CC_DEL) && !(k_pdf_cls[c] & BP_CC_WS)) {
            /* Number, boolean, null, or N G R */
            uint8_t first_c = c;
            p++;
            while (p < len && !(k_pdf_cls[buf[p]] & BP_CC_SEP)) p++;
            if (nest == 0) {
                if (k_pdf_cls[first_c] & BP_CC_DIG) {
                    size_t look = p;
                    while (look < len && (k_pdf_cls[buf[look]] & BP_CC_WS)) look++;
                    if (look < len && buf[look] == '%') skip_ws_comments(buf, len, &look);
                    if (look < len && (k_pdf_cls[buf[look]] & BP_CC_DIG)) {
                        while (look < len && (k_pdf_cls[buf[look]] & BP_CC_DIG)) look++;
                        if (look >= len || (k_pdf_cls[buf[look]] & BP_CC_SEP)) {
                            while (look < len && (k_pdf_cls[buf[look]] & BP_CC_WS)) look++;
                            if (look < len && buf[look] == '%') skip_ws_comments(buf, len, &look);
                            if (look < len && buf[look] == 'R' &&
                                (look + 1 >= len || (k_pdf_cls[buf[look + 1]] & BP_CC_SEP))) {
                                p = look + 1;
                            }
                        }
                    }
                }
                break;
            }
        } else if (c == '[') {
            p++;
            nest++;
        } else if (c == ']') {
            if (nest == 0) break;
            p++;
            nest--;
            if (nest == 0) break;
        } else if (c == '<') {
            if (p + 1 < len && buf[p + 1] == '<') {
                p += 2;
                nest++;
            } else {
                p++;
                while (p < len && buf[p] != '>') p++;
                if (p < len) p++;
                if (nest == 0) break;
            }
        } else if (c == '>') {
            if (p + 1 < len && buf[p + 1] == '>') {
                if (nest == 0) break;
                p += 2;
                nest--;
                if (nest == 0) break;
            } else {
                p++;
                if (nest == 0) break;
            }
        } else if (c == '(') {
            p++;
            int pdepth = 1;
            while (p < len && pdepth > 0) {
                uint8_t sc = buf[p++];
                if (sc == '\\') {
                    if (p < len) p++;
                } else if (sc == '(') {
                    pdepth++;
                } else if (sc == ')') {
                    pdepth--;
                }
            }
            if (nest == 0) break;
        } else if (c == '%') {
            p++;
            while (p < len && buf[p] != '\n' && buf[p] != '\r') p++;
        } else {
            p++;
        }
    }
    *pos = p;
}

static size_t scan_read_name(const uint8_t *buf, size_t len, size_t *pos, char *out, size_t out_cap) {
    size_t p = *pos + 1; /* skip '/' */
    size_t n = 0;
    while (p < len && !is_pdf_sep(buf[p])) {
        char ch;
        if (buf[p] == '#' && p + 2 < len) {
            int h1 = hex_val(buf[p + 1]);
            int h2 = hex_val(buf[p + 2]);
            if (h1 >= 0 && h2 >= 0) {
                ch = (char)((h1 << 4) | h2);
                p += 3;
                if (n + 1 < out_cap) out[n++] = ch;
                continue;
            }
        }
        ch = (char)buf[p++];
        if (n + 1 < out_cap) out[n++] = ch;
    }
    out[n] = '\0';
    *pos = p;
    return n;
}

static bool worker_push_kid(int32_t **local_kids, int *lk_len, int *lk_cap, int32_t kid) {
    if (*lk_len == *lk_cap) {
        int nc = (*lk_cap) * 2;
        int32_t *nk = (int32_t *)malloc((size_t)nc * sizeof(int32_t));
        if (!nk) return false;
        memcpy(nk, *local_kids, (size_t)(*lk_len) * sizeof(int32_t));
        if (*lk_cap > 64) free(*local_kids);
        *local_kids = nk;
        *lk_cap = nc;
    }
    (*local_kids)[(*lk_len)++] = kid;
    return true;
}

static bool worker_grow_kids_pool(pt_worker_out *w, int32_t needed_extra) {
    if (w->kids_len + needed_extra <= w->kids_cap) return true;
    int32_t nc = w->kids_cap ? w->kids_cap : 65536;
    while (nc < w->kids_len + needed_extra) nc *= 2;
    int32_t *np = (int32_t *)bp_vm_realloc(w->kids_pool,
                                            (size_t)w->kids_cap * sizeof(int32_t),
                                            (size_t)nc * sizeof(int32_t));
    if (!np) return false;
    w->kids_pool = np;
    w->kids_cap = nc;
    return true;
}

#ifdef KRIPTA_K3
/* K3: parallel validation of page ranks on trees with a single trailing
 * subtree. The scanner has already checked each object's live XRef entry.
 * /Count is a hint only. The proof uses the root, actual children and the
 * transition to the next subtree. A failed trial never changes ctx->nodes.
 */
#define K3_ATTR (UINT32_C(1) << 31)
#define K3_ID   (K3_ATTR - 1u)

static int k3_direct_count(const uint8_t *p, const uint8_t *end) {
    if (p < end && *p == '+') ++p;
    if (p == end) return 0;
    int v = 0;
    for (; p < end; ++p) {
        int d = (int)*p - '0';
        if (d < 0 || d > 9 || v > (INT_MAX - d) / 10) return 0;
        v = 10 * v + d;
    }
    return v;
}

static void k3_propose(pt_scan_ctx *ctx, pt_worker_out *w, int obj, int count,
                       uint8_t attr) {
    if (!ctx->k3_rank || w->k3_reject) return;
    if (count < 1 || count > ctx->doc->page_count || obj <= 0 ||
        obj >= ctx->doc->xref_cap) {
        w->k3_reject = true;
        return;
    }
    uint32_t expected = 0;
    const uint32_t proposed = (uint32_t)obj | (attr ? K3_ATTR : 0u);
    int start = ctx->doc->page_count - count;
    if (!atomic_compare_exchange_strong_explicit(&ctx->k3_rank[start], &expected,
            proposed, memory_order_relaxed, memory_order_relaxed)) {
        w->k3_reject = true;
    } else {
        ++w->k3_starts;
    }
}

static inline uint32_t k3_get(const pt_scan_ctx *ctx, int i) {
    return atomic_load_explicit(&ctx->k3_rank[i], memory_order_relaxed);
}
#endif

static void scan_page_or_pages_dict(pt_scan_ctx *ctx, int tid, pt_worker_out *w,
                                    int obj_num, const uint8_t *buf, size_t len, size_t pos) {
    while (pos < len && (k_pdf_cls[buf[pos]] & BP_CC_WS)) pos++;
    if (pos < len && buf[pos] == '%') skip_ws_comments(buf, len, &pos);
    if (pos + 1 >= len || buf[pos] != '<' || buf[pos + 1] != '<') return;
    pos += 2;

    int kind = 0; /* 1 = Pages, 2 = Page */
    int32_t kids_stack[64];
    int32_t *local_kids = kids_stack;
    int lk_len = 0;
    int lk_cap = 64;
    int xref_cap = ctx->doc->xref_cap;

#ifdef KRIPTA_K3
    int k3_count = -1;
#endif
    size_t mb_pos = 0, rot_pos = 0, res_pos = 0;
    bool con_crop = false, kids_raro = false;
    char key_buf[64];
    char val_buf[64];

    for (;;) {
        while (pos < len && (k_pdf_cls[buf[pos]] & BP_CC_WS)) pos++;
        if (pos < len && buf[pos] == '%') skip_ws_comments(buf, len, &pos);
        if (pos + 1 < len && buf[pos] == '>' && buf[pos + 1] == '>') {
            pos += 2;
            break;
        }
        if (pos >= len) break;
        if (buf[pos] != '/') {
            size_t before = pos;
            scan_skip_val(buf, len, &pos);
            if (pos == before) pos++;
            continue;
        }

        const char *kptr = NULL;
        size_t klen = 0;
        {
            size_t ks = pos + 1;
            size_t kp = ks;
            bool has_hex = false;
            while (kp < len && !(k_pdf_cls[buf[kp]] & BP_CC_SEP)) {
                if (buf[kp] == '#') has_hex = true;
                kp++;
            }
            if (!has_hex) {
                kptr = (const char *)(buf + ks);
                klen = kp - ks;
                pos = kp;
            } else {
                klen = scan_read_name(buf, len, &pos, key_buf, sizeof(key_buf));
                kptr = key_buf;
            }
        }

        while (pos < len && (k_pdf_cls[buf[pos]] & BP_CC_WS)) pos++;
        if (pos < len && buf[pos] == '%') skip_ws_comments(buf, len, &pos);

        if (klen == 4 && memcmp(kptr, "Type", 4) == 0) {
            if (pos < len && buf[pos] == '/') {
                const char *vptr = NULL;
                size_t vlen = 0;
                size_t vs = pos + 1;
                size_t vp = vs;
                bool has_hex = false;
                while (vp < len && !(k_pdf_cls[buf[vp]] & BP_CC_SEP)) {
                    if (buf[vp] == '#') has_hex = true;
                    vp++;
                }
                if (!has_hex) {
                    vptr = (const char *)(buf + vs);
                    vlen = vp - vs;
                    pos = vp;
                } else {
                    vlen = scan_read_name(buf, len, &pos, val_buf, sizeof(val_buf));
                    vptr = val_buf;
                }
                if (vlen == 5 && memcmp(vptr, "Pages", 5) == 0) {
                    kind = 1;
                } else if (vlen == 4 && memcmp(vptr, "Page", 4) == 0) {
                    /* Leaf page found: record immediately and exit without scanning rest! */
                    ctx->nodes[obj_num] = pt_make_leaf_page(false);
                    if (lk_cap > 64) free(local_kids);
                    return;
                } else {
                    /* Not /Pages or /Page -> skip entire object immediately */
                    if (lk_cap > 64) free(local_kids);
                    return;
                }
            } else {
                scan_skip_val(buf, len, &pos);
            }
        } else if (klen == 4 && memcmp(kptr, "Kids", 4) == 0) {
            if (pos < len && buf[pos] == '[') {
                pos++;
                for (;;) {
                    while (pos < len && (k_pdf_cls[buf[pos]] & BP_CC_WS)) pos++;
                    if (pos < len && buf[pos] == '%') skip_ws_comments(buf, len, &pos);
                    if (pos >= len) break;
                    if (buf[pos] == ']') { pos++; break; }

                    /* Fast inline parse for "<obj> <gen> R" */
                    size_t p2 = pos;
                    if (k_pdf_cls[buf[p2]] & BP_CC_DIG) {
                        uint64_t rn = 0;
                        while (p2 < len && (k_pdf_cls[buf[p2]] & BP_CC_DIG)) {
                            rn = rn * 10u + (uint64_t)(buf[p2++] - '0');
                        }
                        if (p2 - pos <= 9 && p2 < len && (k_pdf_cls[buf[p2]] & BP_CC_WS)) {
                            while (p2 < len && (k_pdf_cls[buf[p2]] & BP_CC_WS)) p2++;
                            if (p2 < len && (k_pdf_cls[buf[p2]] & BP_CC_DIG)) {
                                while (p2 < len && (k_pdf_cls[buf[p2]] & BP_CC_DIG)) p2++;
                                if (p2 < len && (k_pdf_cls[buf[p2]] & BP_CC_WS)) {
                                    while (p2 < len && (k_pdf_cls[buf[p2]] & BP_CC_WS)) p2++;
                                    if (p2 < len && buf[p2] == 'R' &&
                                        (p2 + 1 >= len || (k_pdf_cls[buf[p2 + 1]] & BP_CC_SEP))) {
                                        pos = p2 + 1;
                                        if (rn > 0 && rn < (uint64_t)xref_cap) {
                                            if (!worker_push_kid(&local_kids, &lk_len, &lk_cap, (int32_t)rn)) w->sin_mem = true;
                                        }
                                        continue;
                                    }
                                }
                            }
                        }
                    }

                    int64_t ref_n = 0, ref_g = 0;
                    size_t save = pos;
                    if (parse_uint_token(buf, len, &pos, &ref_n)) {
                        while (pos < len && (k_pdf_cls[buf[pos]] & BP_CC_WS)) pos++;
                        if (pos < len && buf[pos] == '%') skip_ws_comments(buf, len, &pos);
                        if (parse_uint_token(buf, len, &pos, &ref_g)) {
                            while (pos < len && (k_pdf_cls[buf[pos]] & BP_CC_WS)) pos++;
                            if (pos < len && buf[pos] == '%') skip_ws_comments(buf, len, &pos);
                            if (pos < len && buf[pos] == 'R' && (pos + 1 >= len || (k_pdf_cls[buf[pos + 1]] & BP_CC_SEP))) {
                                pos++;
                                if (ref_n > 0 && ref_n < (int64_t)xref_cap) {
                                    if (!worker_push_kid(&local_kids, &lk_len, &lk_cap, (int32_t)ref_n)) w->sin_mem = true;
                                }
                                continue;
                            }
                        }
                    }
                    pos = save;
                    size_t before = pos;
                    scan_skip_val(buf, len, &pos);
                    if (pos == before) pos++;
                }
            } else {
                kids_raro = true;
                scan_skip_val(buf, len, &pos);
            }
#ifdef KRIPTA_K3
        } else if (klen == 5 && memcmp(kptr, "Count", 5) == 0) {
            size_t before = pos;
            scan_skip_val(buf, len, &pos);
            if (ctx->k3_rank)
                k3_count = k3_count == -1 ? k3_direct_count(buf + before, buf + pos) : 0;
            if (pos == before) pos++;
#endif
        } else if (klen == 8 && memcmp(kptr, "MediaBox", 8) == 0) {
            mb_pos = pos;
            size_t before = pos;
            scan_skip_val(buf, len, &pos);
            if (pos == before) pos++;
        } else if (klen == 7 && memcmp(kptr, "CropBox", 7) == 0) {
            con_crop = true;
            size_t before = pos;
            scan_skip_val(buf, len, &pos);
            if (pos == before) pos++;
        } else if (klen == 6 && memcmp(kptr, "Rotate", 6) == 0) {
            rot_pos = pos;
            size_t before = pos;
            scan_skip_val(buf, len, &pos);
            if (pos == before) pos++;
        } else if (klen == 9 && memcmp(kptr, "Resources", 9) == 0) {
            res_pos = pos;
            size_t before = pos;
            scan_skip_val(buf, len, &pos);
            if (pos == before) pos++;
        } else {
            size_t before = pos;
            scan_skip_val(buf, len, &pos);
            if (pos == before) pos++;
        }
    }

    if (kind == 0 && obj_num == ctx->doc->pages_root_obj_num && lk_len > 0) {
        kind = 1;
    }

    /* Aquí solo se leen valores directos. Si lo que se hereda o /Kids es una referencia, o null, el nodo se deja sin leer:
     * lo resolverá resolve_unscanned_tree_node al llegar a él. */
    if (kind == 1 && (kids_raro || (res_pos > 0 && res_pos < len && buf[res_pos] == 'n'))) kind = 0;

    if (kind == 1) {
        bool has_mb = false;
        double mb[4] = {0, 0, 0, 0};
        if (mb_pos > 0 && mb_pos < len && buf[mb_pos] == '[') {
            size_t mp = mb_pos + 1;
            bool ok = true;
            for (int i = 0; i < 4; i++) {
                skip_ws_comments(buf, len, &mp);
                size_t before = mp;
                mb[i] = safe_parse_double(buf, len, &mp);
                if (mp == before) { ok = false; break; }
            }
            skip_ws_comments(buf, len, &mp);
            if (ok && mp < len && buf[mp] == ']') {
                has_mb = true;
            }
        }

        bool has_rot = false;
        int32_t rot = 0;
        if (rot_pos > 0 && rot_pos < len) {
            size_t rp = rot_pos;
            int64_t rn = 0, rg = 0;
            bool is_ref = false;
            if (parse_uint_token(buf, len, &rp, &rn)) {
                skip_ws_comments(buf, len, &rp);
                if (parse_uint_token(buf, len, &rp, &rg)) {
                    skip_ws_comments(buf, len, &rp);
                    if (rp < len && buf[rp] == 'R' && (rp + 1 >= len || is_pdf_sep(buf[rp + 1]))) {
                        is_ref = true;
                    }
                }
            }
            if (!is_ref) {
                rp = rot_pos;
                double rv = safe_parse_double(buf, len, &rp);
                if (rp > rot_pos) {
                    rot = (int32_t)rv;
                    has_rot = true;
                }
            }
        }

        bool has_res = false;
        int32_t res_obj = -1;
        if (res_pos > 0 && res_pos < len) {
            size_t sp2 = res_pos;
            int64_t ref_n = 0, ref_g = 0;
            bool is_ref = false;
            if (parse_uint_token(buf, len, &sp2, &ref_n)) {
                skip_ws_comments(buf, len, &sp2);
                if (parse_uint_token(buf, len, &sp2, &ref_g)) {
                    skip_ws_comments(buf, len, &sp2);
                    if (sp2 < len && buf[sp2] == 'R' && (sp2 + 1 >= len || is_pdf_sep(buf[sp2 + 1]))) {
                        is_ref = true;
                    }
                }
            }
            has_res = true;
            if (is_ref) res_obj = (int32_t)ref_n;
        }

        if ((mb_pos > 0 && !has_mb) || (rot_pos > 0 && !has_rot)) {
            if (lk_cap > 64) free(local_kids);
            return;
        }
        if (con_crop) pt_apuntar_crop(w, obj_num);

        uint8_t attr = 0;
        if (has_mb)  attr |= PT_ATTR_MB;
        if (has_rot) attr |= PT_ATTR_ROT;
        if (has_res) attr |= PT_ATTR_RES;

#ifdef KRIPTA_K3
        k3_propose(ctx, w, obj_num, k3_count, attr);
#endif
        if (lk_len <= 1) {
            ctx->nodes[obj_num] = pt_make_pages_01(lk_len, lk_len ? local_kids[0] : 0, attr, false);
        } else if (lk_len == 2) {
            ctx->nodes[obj_num] = pt_make_pages_2(local_kids[0], local_kids[1], attr);
        } else if (lk_len <= 0x01FFFFFF) {
            if (worker_grow_kids_pool(w, lk_len) && w->kids_len <= 0x0FFFFFFF) {
                ctx->nodes[obj_num] = pt_make_pages_pool(tid, lk_len, w->kids_len, attr);
                memcpy(w->kids_pool + w->kids_len, local_kids, (size_t)lk_len * sizeof(int32_t));
                w->kids_len += lk_len;
            }
        }

        if (has_mb) {
            if (!pt_crecer(&w->mbs, w->mb_len, &w->mb_cap, sizeof(*w->mbs))) {
                w->sin_mem = true;
            } else {
                w->mbs[w->mb_len].obj_num = obj_num;
                memcpy(w->mbs[w->mb_len].rect, mb, sizeof(mb));
                w->mb_len++;
            }
        }
        if (has_rot) {
            if (!pt_crecer(&w->rots, w->rot_len, &w->rot_cap, sizeof(*w->rots))) {
                w->sin_mem = true;
            } else {
                w->rots[w->rot_len].obj_num = obj_num;
                w->rots[w->rot_len].rot = rot;
                w->rot_len++;
            }
        }
        if (has_res) {
            if (!pt_crecer(&w->ress, w->res_len, &w->res_cap, sizeof(*w->ress))) {
                w->sin_mem = true;
            } else {
                w->ress[w->res_len].obj_num = obj_num;
                w->ress[w->res_len].res_obj = res_obj;
                w->res_len++;
            }
        }
    }

    if (lk_cap > 64) free(local_kids);
}

typedef struct worker_arg {
    pt_scan_ctx *ctx;
    int tid;
} worker_arg;

typedef struct pt_cand {
    int onum;
    uint32_t idx;
    uint32_t start;
    uint32_t end;
} pt_cand;

typedef struct pt_worker_scratch {
    uint8_t *io_buf;
    size_t io_cap;
    uint8_t *dec_buf;
    size_t dec_cap;
    int *obj_nums;
    size_t obj_nums_cap;
    size_t *obj_offs;
    size_t obj_offs_cap;
    pt_cand *cands;
    size_t cands_cap;
    bp_zstream zs;
    bool zs_init;
#ifdef KRIPTA_K7
    struct libdeflate_decompressor *k7_decoder;
#endif
#ifdef KRIPTA_K20
    size_t k20_hint;            /* learned first-read size, 0 = not yet */
#endif
} pt_worker_scratch;

static void pt_worker_scratch_free(pt_worker_scratch *sc) {
#ifdef KRIPTA_K7
    if (sc->k7_decoder) libdeflate_free_decompressor(sc->k7_decoder);
#endif
    if (sc->zs_init) bp_inflateEnd(&sc->zs);
    bp_vm_free(sc->io_buf, sc->io_cap);
    bp_vm_free(sc->dec_buf, sc->dec_cap);
    bp_vm_free(sc->obj_nums, sc->obj_nums_cap * sizeof(int));
    bp_vm_free(sc->obj_offs, sc->obj_offs_cap * sizeof(size_t));
    bp_vm_free(sc->cands, sc->cands_cap * sizeof(pt_cand));
}

static inline bool is_confirmed_flat_page(const uint8_t *p, const uint8_t *pos) {
    const uint8_t *s = p;
    const uint8_t *slash_page = pos - 3;
    while (s < slash_page && (k_pdf_cls[*s] & BP_CC_WS)) s++;
    if (s + 2 > slash_page || s[0] != '<' || s[1] != '<') return false;
    const uint8_t *dict_body = s + 2;

    const uint8_t *t = slash_page;
    while (t > dict_body && (k_pdf_cls[t[-1]] & BP_CC_WS)) t--;
    if (t < dict_body + 5 || memcmp(t - 5, "/Type", 5) != 0) return false;
    const uint8_t *before_type = t - 5;

    const uint8_t *bt = before_type;
    while (bt > dict_body && (k_pdf_cls[bt[-1]] & BP_CC_WS)) bt--;
    if (bt > dict_body) {
        if (bt[-1] == ']') {
            /* array value ended before /Type */
        } else if (bt[-1] == 'R' && bt - 1 > dict_body && (k_pdf_cls[bt[-2]] & BP_CC_WS)) {
            const uint8_t *d = bt - 2;
            while (d > dict_body && (k_pdf_cls[d[-1]] & BP_CC_WS)) d--;
            if (d == dict_body || !(k_pdf_cls[d[-1]] & BP_CC_DIG)) return false;
        } else {
            return false;
        }
    }

    for (const uint8_t *q = dict_body; q < before_type; q++) {
        if (k_pdf_cls[*q] & BP_CC_UNSAFE) return false;
    }
    return true;
}

/* Si ninguno de los 16 bytes de p es 'g' ni '#'. GCC repite en cada vuelta las constantes del bucle de 8 en 8, y con
 * vectores se salta el doble. El Mac sigue con el de 8.
 * PT_CERCA: localidad de los prefetch de lo que se usa enseguida. Con 1, Neoverse y x86 lo dejan en la L3 o en la L2; los
 * núcleos de Apple no hacen distinción.
 * PT_RANGOS: desde cuántos hilos se hace el índice por rangos (K3). Con uno solo, en los de Apple son más instrucciones y
 * no se gana nada. */
#if defined(__x86_64__) && defined(__GNUC__)
#include <emmintrin.h>
#define PT_CERCA 3
#define PT_RANGOS 1
static inline bool pt_nada_en_16(const uint8_t *p) {
    const __m128i v = _mm_loadu_si128((const __m128i *)(const void *)p);
    return _mm_movemask_epi8(_mm_or_si128(_mm_cmpeq_epi8(v, _mm_set1_epi8('g')), _mm_cmpeq_epi8(v, _mm_set1_epi8('#')))) == 0;
}
#elif defined(__aarch64__) && defined(__GNUC__) && !defined(__APPLE__)
#include <arm_neon.h>
#define PT_CERCA 3
#define PT_RANGOS 1
static inline bool pt_nada_en_16(const uint8_t *p) {
    const uint8x16_t v = vld1q_u8(p);
    const uint8x16_t s = vorrq_u8(vceqq_u8(v, vdupq_n_u8('g')), vceqq_u8(v, vdupq_n_u8('#')));
    return vget_lane_u64(vreinterpret_u64_u8(vshrn_n_u16(vreinterpretq_u16_u8(s), 4)), 0) == 0;
}
#else
#define PT_CERCA 1
#define PT_RANGOS 2
#define pt_nada_en_16(p) false
#endif

/* El número que empieza en b[i], en *v (0 si no lo hay). Devuelve por dónde acaba. */
static inline size_t pt_cifras(const uint8_t *b, size_t i, size_t fin, uint64_t *v) {
    uint64_t x = 0;
    unsigned c;
    for (; i < fin && (c = (unsigned)b[i] - '0') <= 9u; i++) x = x * 10u + c;
    *v = x;
    return i;
}

/* Returns 0=not page/pages, 1=confirmed top-level /Type /Page leaf, 2=general candidate */
static inline int slice_maybe_page_ex(const uint8_t *p, size_t n) {
    if (n < 5) return 0;
    const uint8_t *end = p + n;
    const uint8_t *cur = p;
    const uint64_t maskG = 0x6767676767676767ULL; /* 'g' */
    const uint64_t maskH = 0x2323232323232323ULL; /* '#' */
    const uint64_t lo = 0x0101010101010101ULL;
    const uint64_t hi = 0x8080808080808080ULL;
    while (cur + 8 <= end) {
        while (end - cur >= 16 && pt_nada_en_16(cur)) cur += 16;
        if (cur + 8 > end) break;
        uint64_t w;
        memcpy(&w, cur, 8);
        uint64_t xG = w ^ maskG;
        uint64_t xH = w ^ maskH;
        uint64_t hit = (((xG - lo) & ~xG) | ((xH - lo) & ~xH)) & hi;
        if (hit) {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__ && (defined(__GNUC__) || defined(__clang__))
            do {
                int b = __builtin_ctzll(hit) >> 3;
                hit &= hit - 1;
                const uint8_t *pos = cur + b;
                if (*pos == '#') return 2;
                if (pos >= p + 3 && pos[-3] == '/' && pos[-2] == 'P' && pos[-1] == 'a' &&
                    pos + 1 < end && pos[1] == 'e') {
                    if (pos + 2 == end || (k_pdf_cls[pos[2]] & BP_CC_SEP)) {
                        return is_confirmed_flat_page(p, pos) ? 1 : 2;
                    }
                    if (pos[2] == 's' && (pos + 3 == end || (k_pdf_cls[pos[3]] & BP_CC_SEP))) {
                        return 2;
                    }
                }
            } while (hit);
#else
            for (int b = 0; b < 8; b++) {
                const uint8_t *pos = cur + b;
                if (*pos == '#') return 2;
                if (pos >= p + 3 && pos[-3] == '/' && pos[-2] == 'P' && pos[-1] == 'a' &&
                    pos + 1 < end && pos[1] == 'e') {
                    if (pos + 2 == end || (k_pdf_cls[pos[2]] & BP_CC_SEP)) {
                        return is_confirmed_flat_page(p, pos) ? 1 : 2;
                    }
                    if (pos[2] == 's' && (pos + 3 == end || (k_pdf_cls[pos[3]] & BP_CC_SEP))) {
                        return 2;
                    }
                }
            }
#endif
        }
        cur += 8;
    }
    while (cur < end) {
        if (*cur == '#') return 2;
        if (cur >= p + 3 && cur[-3] == '/' && cur[-2] == 'P' && cur[-1] == 'a' &&
            cur + 1 < end && cur[1] == 'e') {
            if (cur + 2 == end || (k_pdf_cls[cur[2]] & BP_CC_SEP)) {
                return is_confirmed_flat_page(p, cur) ? 1 : 2;
            }
            if (cur[2] == 's' && (cur + 3 == end || (k_pdf_cls[cur[3]] & BP_CC_SEP))) {
                return 2;
            }
        }
        cur++;
    }
    return 0;
}

static inline bool slice_maybe_page(const uint8_t *p, size_t n) {
    return slice_maybe_page_ex(p, n) != 0;
}

static bool parse_direct_uint_not_ref(const uint8_t *buf, size_t len, size_t *pos, int64_t *out) {
    size_t save = *pos;
    int64_t v = 0, g = 0;
    if (!parse_uint_token(buf, len, pos, &v)) {
        *pos = save;
        return false;
    }
    size_t after_v = *pos;
    skip_ws_comments(buf, len, pos);
    if (parse_uint_token(buf, len, pos, &g)) {
        skip_ws_comments(buf, len, pos);
        if (*pos < len && buf[*pos] == 'R' && (*pos + 1 >= len || is_pdf_sep(buf[*pos + 1]))) {
            *pos = save;
            return false; /* indirect reference */
        }
    }
    *pos = after_v;
    *out = v;
    return true;
}

/* K7: libdeflate decoder for the ObjStm pread path, once its dictionary is
 * validated. false means zlib has to decode the stream. */
#ifdef KRIPTA_K7
static pthread_once_t ld_una = PTHREAD_ONCE_INIT;
static bool ld_lista;
static void ld_elegir(void) {
    static const uint8_t vacio[2] = {3, 0}; /* un bloque sin nada */
    uint8_t nada[1];
    size_t n = 0;
    (void)libdeflate_adler32(1, vacio, 0);
    struct libdeflate_decompressor *d = libdeflate_alloc_decompressor();
    ld_lista = d && libdeflate_deflate_decompress(d, vacio, sizeof(vacio), nada, sizeof(nada), &n) == LIBDEFLATE_SUCCESS;
    libdeflate_free_decompressor(d);
}
bool bp_libdeflate_lista(void) {
    pthread_once(&ld_una, ld_elegir);
    return ld_lista;
}

static bool kripta_k7_try(pt_worker_scratch *sc, size_t budget,
                          const uint8_t *input, size_t len,
                          uint64_t first, uint64_t count, size_t *written) {
    /* Only the common zlib wrapper with 32 KiB windows and no dictionary.
     * Keep all other cases, including small document budgets and larger
     * dimensions than this path supports, on zlib. */
    if ((budget && budget < 256u * 1024u * 1024u) ||
        len < 8 || len > UINT_MAX || sc->dec_cap > UINT_MAX ||
        !sc->dec_buf || first >= sc->dec_cap || !count || count > first / 3 ||
        input[0] != 0x78 || (input[1] & 0x20u) ||
        (((unsigned)input[0] << 8) | input[1]) % 31u != 0) {
        return false;
    }
    if (!sc->k7_decoder) {
        sc->k7_decoder = bp_libdeflate_lista() ? libdeflate_alloc_decompressor() : NULL;
        if (!sc->k7_decoder) {
            return false;
        }
    }
    /* The wrapper verifies Adler-32. No allocation, no growth, no partial
     * output accepted. On any failure, zlib starts again from byte zero. */
    size_t consumed = 0, produced = 0;
    enum libdeflate_result rc = libdeflate_zlib_decompress_ex(
        sc->k7_decoder, input, len, sc->dec_buf, sc->dec_cap, &consumed, &produced);
    if (rc != LIBDEFLATE_SUCCESS || consumed != len ||
        produced <= first || produced > sc->dec_cap) {
        return false;
    }
    *written = produced;
    return true;
}
#endif

/* K20: right-sized first ObjStm read. K20_HDR_FAIL() is a header that does not
 * parse: with K20 it may retry with the full prefix; otherwise, return false. */
#ifdef KRIPTA_K20
#include "documento/kripta_objstm_lectura.inc"
#else
#define K20_HDR_FAIL() return false
#endif

static bool worker_scan_objstm_pread(pt_scan_ctx *ctx, int tid, pt_worker_out *w,
                                     pt_worker_scratch *sc, int stm_num) {
    bp_doc *doc = ctx->doc;
    if (doc->fd < 0 || stm_num <= 0 || stm_num >= doc->xref_cap) return false;
    bp_xref_entry se = bp_xref_get(doc, stm_num);
    if (BP_XREF_TYPE(se) != 1) return false;

    size_t file_off = (size_t)BP_XREF_HIGH(se);
    if (file_off >= doc->data_len) return false;

    size_t target_init = (doc->mem_budget_bytes == 0 || doc->mem_budget_bytes >= 256u * 1024u * 1024u)
                         ? 262144u : 65536u;
    size_t init_read = doc->data_len - file_off;
    if (init_read > target_init) init_read = target_init;
    if (sc->io_cap < target_init) {
        size_t nc = target_init;
        uint8_t *nb = (uint8_t *)bp_vm_realloc(sc->io_buf, sc->io_cap, nc);
        if (!nb) return false;
        sc->io_buf = nb;
        sc->io_cap = nc;
    }
#ifdef KRIPTA_K20
    /* K20: learned short prefix; any header doubt rereads the
     * full prefix (k20_read) before decoding or publishing anything. */
    const size_t k20_full_read = init_read;
    init_read = kripta_k20_first_read(sc, k20_full_read);
    bool k20_small = init_read < k20_full_read;
k20_read:
#endif
    if (!pread_all(doc->fd, sc->io_buf, init_read, file_off)) K20_HDR_FAIL();

    const uint8_t *hdr = sc->io_buf;
    size_t pos = 0;
    skip_ws_comments(hdr, init_read, &pos);
    int64_t onum_h = 0, ogen_h = 0;
    if (!parse_uint_token(hdr, init_read, &pos, &onum_h)) K20_HDR_FAIL();
    skip_ws_comments(hdr, init_read, &pos);
    if (!parse_uint_token(hdr, init_read, &pos, &ogen_h)) K20_HDR_FAIL();
    skip_ws_comments(hdr, init_read, &pos);
    if (pos + 3 > init_read || memcmp(hdr + pos, "obj", 3) != 0) K20_HDR_FAIL();
    if (pos + 3 < init_read && !is_pdf_sep(hdr[pos + 3])) K20_HDR_FAIL();
    pos += 3;

    skip_ws_comments(hdr, init_read, &pos);
    if (pos + 1 >= init_read || hdr[pos] != '<' || hdr[pos + 1] != '<') K20_HDR_FAIL();
    pos += 2;

    int64_t n_objs = -1, first_off = -1, slen = -1;
    bool has_filter = false, is_flate = false;
    char key[64], val_name[64];

    for (;;) {
        skip_ws_comments(hdr, init_read, &pos);
        if (pos + 1 < init_read && hdr[pos] == '>' && hdr[pos + 1] == '>') {
            pos += 2;
            break;
        }
        if (pos >= init_read) K20_HDR_FAIL();
        if (hdr[pos] != '/') K20_HDR_FAIL();

        scan_read_name(hdr, init_read, &pos, key, sizeof(key));
        skip_ws_comments(hdr, init_read, &pos);

        if (strcmp(key, "N") == 0) {
            if (!parse_direct_uint_not_ref(hdr, init_read, &pos, &n_objs)) K20_HDR_FAIL();
        } else if (strcmp(key, "First") == 0) {
            if (!parse_direct_uint_not_ref(hdr, init_read, &pos, &first_off)) K20_HDR_FAIL();
        } else if (strcmp(key, "Length") == 0) {
            if (!parse_direct_uint_not_ref(hdr, init_read, &pos, &slen)) K20_HDR_FAIL();
        } else if (strcmp(key, "Filter") == 0) {
            has_filter = true;
            if (pos >= init_read || hdr[pos] != '/') K20_HDR_FAIL();
            scan_read_name(hdr, init_read, &pos, val_name, sizeof(val_name));
            if (strcmp(val_name, "FlateDecode") == 0 || strcmp(val_name, "Fl") == 0) {
                is_flate = true;
            } else {
                K20_HDR_FAIL();
            }
        } else if (strcmp(key, "DecodeParms") == 0 || strcmp(key, "DP") == 0) {
            K20_HDR_FAIL();
        } else {
            size_t before = pos;
            scan_skip_val(hdr, init_read, &pos);
            if (pos >= init_read || pos == before) K20_HDR_FAIL();
        }
    }

    if (n_objs <= 0 || first_off < 0 || slen < 0) K20_HDR_FAIL();
    if (has_filter && !is_flate) K20_HDR_FAIL();

    skip_ws_comments(hdr, init_read, &pos);
    if (pos + 6 > init_read || memcmp(hdr + pos, "stream", 6) != 0) K20_HDR_FAIL();
    size_t eol = pos + 6;
    while (eol < init_read && (hdr[eol] == ' ' || hdr[eol] == '\t')) eol++;
    if (eol + 1 < init_read && hdr[eol] == '\r' && hdr[eol + 1] == '\n') {
        eol += 2;
    } else if (eol < init_read && (hdr[eol] == '\n' || hdr[eol] == '\r')) {
        eol += 1;
    } else {
        K20_HDR_FAIL();
    }
#ifdef KRIPTA_K20
    /* The only bound-dependent success is the CR/CRLF lookahead: a short
     * prefix is accepted only if the data offset lies strictly inside it. */
    if (k20_small && eol >= init_read) K20_HDR_FAIL();
#endif

    size_t data_off = file_off + eol;
    if (data_off > doc->data_len || (size_t)slen > doc->data_len - data_off) return false;

    size_t need_io = (size_t)slen;
    size_t avail = (init_read > eol) ? (init_read - eol) : 0;
    if (avail > need_io) avail = need_io;
    size_t total_need = eol + need_io;
    if (total_need > sc->io_cap) {
        size_t nc = sc->io_cap;
        while (nc < total_need) nc *= 2;
        uint8_t *nb = (uint8_t *)bp_vm_realloc(sc->io_buf, sc->io_cap, nc);
        if (!nb) return false;
        sc->io_buf = nb;
        sc->io_cap = nc;
    }
    if (avail < need_io) {
        if (!pread_all(doc->fd, sc->io_buf + eol + avail, need_io - avail, data_off + avail)) {
            return false;
        }
    }
#ifdef KRIPTA_K20
    /* Size hint only (never changes parsed bytes). */
    kripta_k20_learn(sc, total_need, target_init);
#endif

    const uint8_t *stm_bytes = sc->io_buf + eol;
    const uint8_t *dec_buf = NULL;
    size_t dec_len = 0;

    if (!has_filter) {
        dec_buf = stm_bytes;
        dec_len = need_io;
    } else {
        if (!sc->zs_init) {
            if (bp_inflateInit(&sc->zs) != Z_OK) return false;
            sc->zs_init = true;
        } else {
            if (bp_inflateReset(&sc->zs) != Z_OK) return false;
        }

        size_t est = need_io * 4;
        if (est < 262144) est = 262144;
        if (est > 4194304) est = 4194304;
        if ((size_t)first_off + 4096 > est) est = (size_t)first_off + 4096;
        if (sc->dec_cap < est) {
            uint8_t *nd = (uint8_t *)bp_vm_realloc(sc->dec_buf, sc->dec_cap, est);
            if (!nd) return false;
            sc->dec_buf = nd;
            sc->dec_cap = est;
        }

#ifdef KRIPTA_K7
        if (kripta_k7_try(sc, doc->mem_budget_bytes, stm_bytes, need_io,
                          (uint64_t)first_off, (uint64_t)n_objs, &dec_len)) {
            dec_buf = sc->dec_buf;
            goto kripta_k7_ready;
        }
#endif
        sc->zs.next_in = (Bytef *)(uintptr_t)stm_bytes;
        sc->zs.avail_in = (uInt)need_io;
        size_t out_pos = 0;
        bool ok = false;
        /* Un flujo de objetos no se infla más allá de 32 veces lo que ocupa (y al menos 256 MiB): una bomba Flate
         * no llena la memoria al recorrer el documento. */
        size_t tope = need_io > ((size_t)256 << 20) / 32u ? need_io * 32u : ((size_t)256 << 20);

        for (;;) {
            if (out_pos == sc->dec_cap) {
                if (sc->dec_cap >= tope) break;
                size_t nc = sc->dec_cap * 2;
                uint8_t *nd = (uint8_t *)bp_vm_realloc(sc->dec_buf, sc->dec_cap, nc);
                if (!nd) break;
                sc->dec_buf = nd;
                sc->dec_cap = nc;
            }
            sc->zs.next_out = (Bytef *)(sc->dec_buf + out_pos);
            sc->zs.avail_out = (uInt)(sc->dec_cap - out_pos);
            int iret = bp_inflate(&sc->zs, Z_NO_FLUSH);
            out_pos = sc->dec_cap - (size_t)sc->zs.avail_out;
            if (iret == Z_STREAM_END) { ok = true; break; }
            if (iret == Z_OK || iret == Z_BUF_ERROR) {
                if (sc->zs.avail_out == 0) continue;
                ok = (out_pos > 0);
                break;
            }
            if (iret == Z_DATA_ERROR && out_pos == 0) {
                return false; /* fallback handles raw deflate */
            }
            ok = (out_pos > 0);
            break;
        }
        if (!ok) return false;
        dec_buf = sc->dec_buf;
        dec_len = out_pos;
    }

#ifdef KRIPTA_K7
kripta_k7_ready:
#endif
    if ((size_t)first_off > dec_len) return false;
    /* Cada objeto ocupa al menos 3 bytes de la cabecera («1 0»). Sin este tope, un /N enorme desborda los tamaños de
     * abajo y los búferes, que pasan de un flujo a otro, quedan con más capacidad apuntada que memoria. */
    if (n_objs > first_off / 3) return false;

    if ((size_t)n_objs > sc->obj_nums_cap) {
        size_t nc = (size_t)n_objs < 2048 ? 2048 : (size_t)n_objs;
        int *nn = (int *)bp_vm_realloc(sc->obj_nums, sc->obj_nums_cap * sizeof(int), nc * sizeof(int));
        if (!nn) return false;
        sc->obj_nums = nn;
        sc->obj_nums_cap = nc;
        size_t *no = (size_t *)bp_vm_realloc(sc->obj_offs, sc->obj_offs_cap * sizeof(size_t), nc * sizeof(size_t));
        if (!no) return false;
        sc->obj_offs = no;
        sc->obj_offs_cap = nc;
    }

    size_t hpos = 0;
    size_t hdr_limit = (size_t)first_off;
    bool sorted = true;
    size_t prev_ooff = 0;
    for (int i = 0; i < (int)n_objs; i++) {
        /* Lo corriente, sin tocar hpos, que pasa por la memoria: skip_ws_comments y parse_uint_token toman su dirección. */
        uint64_t num, off;
        size_t h = hpos, desde;
        while (h < hdr_limit && is_pdf_ws(dec_buf[h])) h++;
        desde = h;
        h = pt_cifras(dec_buf, h, hdr_limit, &num);
        if (h > desde) {
            while (h < hdr_limit && is_pdf_ws(dec_buf[h])) h++;
            desde = h;
            h = pt_cifras(dec_buf, h, hdr_limit, &off);
            if (h > desde) {
                hpos = h;
                sc->obj_nums[i] = (int)num;
                sc->obj_offs[i] = (size_t)off;
                if (i > 0 && (size_t)off < prev_ooff) sorted = false;
                prev_ooff = (size_t)off;
                continue;
            }
        }
        hpos = h;
        /* General fallback for comments or unusual whitespace */
        skip_ws_comments(dec_buf, hdr_limit, &hpos);
        int64_t onum = 0, ooff = 0;
        if (!parse_uint_token(dec_buf, hdr_limit, &hpos, &onum)) return false;
        skip_ws_comments(dec_buf, hdr_limit, &hpos);
        if (!parse_uint_token(dec_buf, hdr_limit, &hpos, &ooff)) return false;
        sc->obj_nums[i] = (int)onum;
        sc->obj_offs[i] = (size_t)ooff;
        if (i > 0 && (size_t)ooff < prev_ooff) sorted = false;
        prev_ooff = (size_t)ooff;
    }

    if ((size_t)n_objs > sc->cands_cap) {
        size_t nc = (size_t)n_objs < 2048 ? 2048 : (size_t)n_objs;
        pt_cand *nc_buf = (pt_cand *)bp_vm_realloc(sc->cands, sc->cands_cap * sizeof(pt_cand), nc * sizeof(pt_cand));
        if (!nc_buf) return false;
        sc->cands = nc_buf;
        sc->cands_cap = nc;
    }

    int n_cands = 0;
    int pages_root = doc->pages_root_obj_num;
    for (int i = 0; i < (int)n_objs; i++) {
        int onum = sc->obj_nums[i];
        if (onum <= 0 || onum >= doc->xref_cap) continue;
        size_t start = (size_t)first_off + sc->obj_offs[i];
        size_t end = (sorted && i + 1 < (int)n_objs)
            ? ((size_t)first_off + sc->obj_offs[i + 1])
            : dec_len;
        if (end > dec_len) end = dec_len;
        if (start >= end) continue;
        if (onum != pages_root) {
            int kind_hint = slice_maybe_page_ex(dec_buf + start, end - start);
            if (kind_hint == 0) continue;
            sc->cands[n_cands++] = (pt_cand){onum, (uint32_t)i, (uint32_t)start, (kind_hint == 1) ? 0u : (uint32_t)end};
        } else {
            sc->cands[n_cands++] = (pt_cand){onum, (uint32_t)i, (uint32_t)start, (uint32_t)end};
        }
    }

    for (int k = 0; k < n_cands; k++) {
#if defined(__GNUC__) || defined(__clang__)
        if (k + 16 < n_cands) {
            int p_onum = sc->cands[k + 16].onum;
            if (doc->xref32) __builtin_prefetch(&doc->xref32[p_onum], 0, PT_CERCA);
            else __builtin_prefetch(&doc->xref[p_onum], 0, PT_CERCA);
            __builtin_prefetch(&ctx->nodes[p_onum], 1, PT_CERCA);
        }
#endif
        pt_cand c = sc->cands[k];
        bp_xref_entry xe = bp_xref_get(doc, c.onum);
        if (BP_XREF_TYPE(xe) != 2 || (int)BP_XREF_HIGH(xe) != stm_num || BP_XREF_LOW(xe) != c.idx) {
            continue;
        }
        if (c.end == 0) {
            ctx->nodes[c.onum] = pt_make_leaf_page(false);
        } else {
            scan_page_or_pages_dict(ctx, tid, w, c.onum, dec_buf, c.end, c.start);
        }
    }
    return true;
}

static void *pt_scan_worker(void *arg) {
    worker_arg *wa = (worker_arg *)arg;
    pt_scan_ctx *ctx = wa->ctx;
    int tid = wa->tid;
    pt_worker_out *w = &ctx->workers[tid];
    bp_doc *doc = ctx->doc;
    pt_worker_scratch sc;
    memset(&sc, 0, sizeof(sc));

    /* Grab and scan ObjStm objects (type-1 nodes are resolved lazily during DFS) */
    for (;;) {
        int idx = atomic_fetch_add(&ctx->next_stm, 1);
        if (idx >= ctx->n_stm) break;
        int stm_num = ctx->stm_list[idx];

        if (worker_scan_objstm_pread(ctx, tid, w, &sc, stm_num)) {
            continue;
        }

        bp_objstm_slot slot;
        if (!decode_objstm(doc, stm_num, -1, &slot)) continue;

        for (int i = 0; i < slot.n_objs; i++) {
            int onum = slot.obj_nums[i];
            if (onum <= 0 || onum >= doc->xref_cap) continue;
            /* Ensure this ObjStm is still the authoritative XRef entry for onum */
            bp_xref_entry xe = bp_xref_get(doc, onum);
            if (BP_XREF_TYPE(xe) != 2 || (int)BP_XREF_HIGH(xe) != stm_num || BP_XREF_LOW(xe) != (uint32_t)i) {
                continue;
            }
            size_t start = slot.first_off + slot.obj_offs[i];
            if (start < slot.buf_len) {
                if (onum != doc->pages_root_obj_num &&
                    !slice_maybe_page(slot.buf + start, slot.buf_len - start)) {
                    continue;
                }
                scan_page_or_pages_dict(ctx, tid, w, onum, slot.buf, slot.buf_len, start);
            }
        }
        free_objstm_slot(&slot);
    }

    pt_worker_scratch_free(&sc);
    return NULL;
}

static int cmp_mb_rec(const void *a, const void *b) {
    int32_t oa = ((const mb_rec *)a)->obj_num;
    int32_t ob = ((const mb_rec *)b)->obj_num;
    return (oa > ob) - (oa < ob);
}

static int cmp_rot_rec(const void *a, const void *b) {
    int32_t oa = ((const rot_rec *)a)->obj_num;
    int32_t ob = ((const rot_rec *)b)->obj_num;
    return (oa > ob) - (oa < ob);
}

static int cmp_res_rec(const void *a, const void *b) {
    int32_t oa = ((const res_rec *)a)->obj_num;
    int32_t ob = ((const res_rec *)b)->obj_num;
    return (oa > ob) - (oa < ob);
}

static const mb_rec *find_mb_rec(const mb_rec *arr, int n, int32_t obj_num) {
    int lo = 0, hi = n - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        if (arr[mid].obj_num == obj_num) return &arr[mid];
        if (arr[mid].obj_num < obj_num) lo = mid + 1;
        else hi = mid - 1;
    }
    return NULL;
}

static const rot_rec *find_rot_rec(const rot_rec *arr, int n, int32_t obj_num) {
    int lo = 0, hi = n - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        if (arr[mid].obj_num == obj_num) return &arr[mid];
        if (arr[mid].obj_num < obj_num) lo = mid + 1;
        else hi = mid - 1;
    }
    return NULL;
}

static const res_rec *find_res_rec(const res_rec *arr, int n, int32_t obj_num) {
    int lo = 0, hi = n - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        if (arr[mid].obj_num == obj_num) return &arr[mid];
        if (arr[mid].obj_num < obj_num) lo = mid + 1;
        else hi = mid - 1;
    }
    return NULL;
}

typedef struct dfs_frame {
    int32_t node_obj;
    int32_t kid_idx;
    uint8_t pushed_flags;
} dfs_frame;

enum { BP_INDICE_INTENTOS = 8 };

typedef struct res_stack_entry {
    int res_obj;
    int node_obj;
} res_stack_entry;

typedef struct crop_marco {
    int32_t nodo, hijo;
    int ind; /* el /CropBox que heredan los hijos, o -1 */
} crop_marco;

/* Índice de los /CropBox heredados, con los nodos /Pages que apuntaron los lectores. Son raros: si no hay ninguno, no
 * cuesta nada; si los hay, recorre el árbol ya leído, en el mismo orden en que se numeraron las páginas. */
static void pt_indice_crop(pt_scan_ctx *ctx, bp_page_tree_index *idx, bool *nodo_sin_mem) {
    bp_doc *doc = ctx->doc;
    int n = 0, cap = 0;
    for (int t = 0; t < ctx->num_workers; t++) cap += ctx->workers[t].crop_len;
    if (cap == 0) return;
    mb_rec *crops = (mb_rec *)malloc((size_t)cap * sizeof(*crops));
    int marcos_cap = 256, sp = 0, cambios_cap = 0, pag = 0, visitas = 0;
    crop_marco *pila = (crop_marco *)malloc((size_t)marcos_cap * sizeof(*pila));
    idx->sin_mem = idx->sin_mem || !crops || !pila;
    if (!crops || !pila) goto fin;
    errno = 0;
    for (int t = 0; t < ctx->num_workers; t++) {
        for (int i = 0; i < ctx->workers[t].crop_len; i++) {
            bp_arena tmp;
            bp_arena_init(&tmp, 4096);
            const int32_t obj = ctx->workers[t].crops[i];
            bp_val *d = bp_load_obj(doc, &tmp, obj);
            if (d && d->type == BP_VAL_DICT && bp_read_rect(doc, &tmp, bp_dict_get(d, "CropBox"), crops[n].rect))
                crops[n++].obj_num = obj;
            bp_arena_free(&tmp);
        }
    }
    if (errno == ENOMEM) *nodo_sin_mem = true;
    if (n == 0) goto fin;
    qsort(crops, (size_t)n, sizeof(*crops), cmp_mb_rec);
    idx->crop_rects = (double (*)[4])malloc((size_t)n * sizeof(*idx->crop_rects));
    if (!idx->crop_rects) {
        idx->sin_mem = true;
        goto fin;
    }
    for (int i = 0; i < n; i++) memcpy(idx->crop_rects[i], crops[i].rect, sizeof(crops[i].rect));

    const mb_rec *raiz = find_mb_rec(crops, n, doc->pages_root_obj_num);
    pila[sp++] = (crop_marco){doc->pages_root_obj_num, 0, raiz ? (int)(raiz - crops) : -1};
    int ultimo = -1;
    while (sp > 0 && pag < idx->count) {
        crop_marco *f = &pila[sp - 1];
        const uint64_t nodo = ctx->nodes[f->nodo];
        if (f->hijo >= pt_node_klen(nodo)) { sp--; continue; }
        const int32_t h = pt_node_kid(ctx, nodo, f->hijo++);
        if (h <= 0 || h >= doc->xref_cap) continue;
        const uint8_t tipo = pt_node_kind(ctx->nodes[h]);
        const int ind = f->ind;
        if (tipo == 2) {
            if (ind != ultimo) {
                int otra = cambios_cap;
                if (!pt_crecer(&idx->crop_pages, idx->crop_count, &otra, sizeof(int)) ||
                    !pt_crecer(&idx->crop_ind, idx->crop_count, &cambios_cap, sizeof(int))) {
                    idx->sin_mem = true;
                    goto fin;
                }
                idx->crop_pages[idx->crop_count] = pag;
                idx->crop_ind[idx->crop_count++] = ind;
                ultimo = ind;
            }
            pag++;
        } else if (tipo == 1) {
            if (++visitas > doc->xref_cap) break;
            const mb_rec *c = find_mb_rec(crops, n, h);
            if (f->hijo >= pt_node_klen(nodo)) sp--; /* el último hijo no necesita volver: las cadenas no apilan */
            if (!pt_crecer(&pila, sp, &marcos_cap, sizeof(*pila))) {
                idx->sin_mem = true;
                goto fin;
            }
            pila[sp++] = (crop_marco){h, 0, c ? (int)(c - crops) : ind};
        }
    }
fin:
    free(crops);
    free(pila);
}

static void record_mb_override(bp_page_tree_index *idx, int *cap, int page_idx, const double r[4]) {
    if (idx->mb_count > 0 && idx->mb_pages[idx->mb_count - 1] == page_idx) {
        memcpy(idx->mb_rects[idx->mb_count - 1], r, 4 * sizeof(double));
        return;
    }
    int otra = *cap;
    if (!pt_crecer(&idx->mb_pages, idx->mb_count, &otra, sizeof(int)) ||
        !pt_crecer(&idx->mb_rects, idx->mb_count, cap, sizeof(*idx->mb_rects))) {
        idx->sin_mem = true;
        return;
    }
    idx->mb_pages[idx->mb_count] = page_idx;
    memcpy(idx->mb_rects[idx->mb_count], r, 4 * sizeof(double));
    idx->mb_count++;
}

static void record_rot_override(bp_page_tree_index *idx, int *cap, int page_idx, int rot) {
    if (idx->rot_count > 0 && idx->rot_pages[idx->rot_count - 1] == page_idx) {
        idx->rot_vals[idx->rot_count - 1] = rot;
        return;
    }
    int otra = *cap;
    if (!pt_crecer(&idx->rot_pages, idx->rot_count, &otra, sizeof(int)) ||
        !pt_crecer(&idx->rot_vals, idx->rot_count, cap, sizeof(int))) {
        idx->sin_mem = true;
        return;
    }
    idx->rot_pages[idx->rot_count] = page_idx;
    idx->rot_vals[idx->rot_count] = rot;
    idx->rot_count++;
}

static void record_res_override(bp_page_tree_index *idx, int *cap, int page_idx, int res_obj, int node_obj) {
    if (idx->res_count > 0 && idx->res_pages[idx->res_count - 1] == page_idx) {
        idx->res_objs[idx->res_count - 1] = res_obj;
        idx->res_node_objs[idx->res_count - 1] = node_obj;
        return;
    }
    int otra = *cap, y_otra = *cap;
    if (!pt_crecer(&idx->res_pages, idx->res_count, &otra, sizeof(int)) ||
        !pt_crecer(&idx->res_objs, idx->res_count, &y_otra, sizeof(int)) ||
        !pt_crecer(&idx->res_node_objs, idx->res_count, cap, sizeof(int))) {
        idx->sin_mem = true;
        return;
    }
    idx->res_pages[idx->res_count] = page_idx;
    idx->res_objs[idx->res_count] = res_obj;
    idx->res_node_objs[idx->res_count] = node_obj;
    idx->res_count++;
}

static int upper_bound_le(const int *arr, int n, int key) {
    int lo = 0, hi = n - 1, ans = -1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        if (arr[mid] <= key) {
            ans = mid;
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    return ans;
}

typedef struct od_node_info {
    uint8_t kind;
    bool has_mb;
    double mb[4];
    bool has_rot;
    int32_t rot;
    bool has_res;
    int32_t res_obj;
} od_node_info;

static bool leer_nodo_suelto(bp_doc *doc, pt_scan_ctx *ctx, int node, od_node_info *info) {
    memset(info, 0, sizeof(*info));
    if (node <= 0 || node >= doc->xref_cap) return false;
    if (pt_node_od_checked(ctx->nodes[node])) return false;
    ctx->nodes[node] |= (1ULL << 56);

    bp_arena tmp;
    bp_arena_init(&tmp, 4096);
    bp_val *nd = NULL;

    bp_xref_entry e = bp_xref_get(doc, node);
    if (BP_XREF_TYPE(e) == 1 && doc->fd >= 0) {
        size_t off = (size_t)BP_XREF_HIGH(e);
        if (off < doc->data_len) {
            uint8_t sbuf[4096];
            size_t want = doc->data_len - off;
            if (want > sizeof(sbuf)) want = sizeof(sbuf);
            if (pread_all(doc->fd, sbuf, want, off)) {
                size_t pos = 0;
                skip_ws_comments(sbuf, want, &pos);
                int64_t hn = 0, hg = 0;
                if (parse_uint_token(sbuf, want, &pos, &hn)) {
                    skip_ws_comments(sbuf, want, &pos);
                    if (parse_uint_token(sbuf, want, &pos, &hg)) {
                        skip_ws_comments(sbuf, want, &pos);
                        if (pos + 3 <= want && memcmp(sbuf + pos, "obj", 3) == 0 &&
                            (pos + 3 == want || is_pdf_sep(sbuf[pos + 3]))) {
                            pos += 3;
                            bp_val *parsed = bp_parse_obj_at(doc, &tmp, sbuf, want, &pos);
                            if (parsed && parsed->type == BP_VAL_DICT && (want < sizeof(sbuf) || pos < want)) {
                                nd = parsed;
                            }
                        }
                    }
                }
            }
        }
    }

    if (!nd) {
        nd = bp_load_obj(doc, &tmp, node);
    }
    if (!nd || nd->type != BP_VAL_DICT) {
        bp_arena_free(&tmp);
        return false;
    }

    bp_val *tv = bp_dict_get(nd, "Type");
    if (bp_val_is_name(tv, "Page")) {
        ctx->nodes[node] = pt_make_leaf_page(true);
        info->kind = 2;
        bp_arena_free(&tmp);
        return true;
    }

    bp_val *kv = bp_dict_get_resolved(doc, &tmp, nd, "Kids");
    if (!bp_val_is_name(tv, "Pages") && (!kv || kv->type != BP_VAL_ARRAY)) {
        bp_arena_free(&tmp);
        return false;
    }

    info->kind = 1;
    uint8_t attr = 0;

    if (bp_read_rect(doc, &tmp, bp_dict_get(nd, "MediaBox"), info->mb)) {
        info->has_mb = true;
        attr |= PT_ATTR_MB;
    }
    bp_val *rv = bp_dict_get_resolved(doc, &tmp, nd, "Rotate");
    if (rv && (rv->type == BP_VAL_INT || rv->type == BP_VAL_REAL)) {
        info->rot = (int32_t)bp_val_int(rv, 0);
        info->has_rot = true;
        attr |= PT_ATTR_ROT;
    }
    bp_val *resv = bp_dict_get(nd, "Resources");
    if (resv) {
        info->has_res = true;
        info->res_obj = (resv->type == BP_VAL_REF) ? resv->u.ref.num : -1;
        attr |= PT_ATTR_RES;
    }
    if (bp_dict_get(nd, "CropBox")) pt_apuntar_crop(&ctx->workers[0], node);

    int32_t kcnt = 0;
    int32_t first2[2] = {0, 0};
    if (kv && kv->type == BP_VAL_ARRAY && kv->u.arr.len > 0) {
        for (int i = 0; i < kv->u.arr.len; i++) {
            bp_val *el = kv->u.arr.items[i];
            if (el && el->type == BP_VAL_REF && el->u.ref.num > 0 && el->u.ref.num < doc->xref_cap) {
                if (kcnt < 2) first2[kcnt] = el->u.ref.num;
                kcnt++;
            }
        }
    }

    if (kcnt <= 1) {
        ctx->nodes[node] = pt_make_pages_01(kcnt, first2[0], attr, true);
    } else if (kcnt == 2) {
        ctx->nodes[node] = pt_make_pages_2(first2[0], first2[1], attr);
    } else if (kcnt <= 0x01FFFFFF) {
        pt_worker_out *w0 = &ctx->workers[0];
        if (worker_grow_kids_pool(w0, kcnt) && w0->kids_len <= 0x0FFFFFFF) {
            int32_t off = w0->kids_len;
            for (int i = 0; i < kv->u.arr.len; i++) {
                bp_val *el = kv->u.arr.items[i];
                if (el && el->type == BP_VAL_REF && el->u.ref.num > 0 && el->u.ref.num < doc->xref_cap) {
                    w0->kids_pool[w0->kids_len++] = el->u.ref.num;
                }
            }
            ctx->nodes[node] = pt_make_pages_pool(0, kcnt, off, attr);
        } else {
            ctx->nodes[node] = pt_make_pages_01(0, 0, attr, true);
        }
    } else {
        ctx->nodes[node] = pt_make_pages_01(0, 0, attr, true);
    }

    bp_arena_free(&tmp);
    return true;
}

/* En *sin_mem, si por el camino ha fallado una reserva: un nodo que no se puede leer no es lo mismo que uno que no lo es. */
static bool resolve_unscanned_tree_node(bp_doc *doc, pt_scan_ctx *ctx, int node, od_node_info *info, bool *sin_mem) {
    errno = 0;
    const bool es = leer_nodo_suelto(doc, ctx, node, info);
    if (errno == ENOMEM) *sin_mem = true;
    return es;
}

#ifdef KRIPTA_K3
typedef struct {
    const pt_scan_ctx *ctx;
    int *pages;
    int begin, end;
    bool ok;
} k3_range;

static void *k3_check(void *arg) {
    k3_range *r = (k3_range *)arg;
    const pt_scan_ctx *ctx = r->ctx;
    const int cap = ctx->doc->xref_cap, n = ctx->doc->page_count;
    for (int i = r->begin; i < r->end; i++) {
        const int node = (int)(k3_get(ctx, i) & K3_ID);
        if (i + 32 < r->end) {
            const int luego = (int)(k3_get(ctx, i + 32) & K3_ID);
            if (luego < cap) __builtin_prefetch(&ctx->nodes[luego], 0, PT_CERCA);
        }
        if (!node) continue;
        if (node >= cap) return NULL;
        const uint64_t v = ctx->nodes[node];
        if (pt_node_kind(v) != 1) return NULL;
        const int kids = pt_node_klen(v);
        if (kids < 1 || kids > n - i) return NULL;
        /* Either all children are leaves and finish the document, or the
         * final child must be exactly the proposed next Pages object. */
        const int tail = pt_node_kid(ctx, v, kids - 1);
        if (tail < 1 || tail >= cap) return NULL;
        const int last_kind = pt_node_kind(ctx->nodes[tail]);
        const int leaves = kids - (last_kind == 1);
        if (leaves < 1) return NULL;
        if (last_kind == 1) {
            if ((int)(k3_get(ctx, i + leaves) & K3_ID) != tail) return NULL;
        } else if (last_kind != 2 || i + leaves != n) {
            return NULL;
        }
        /* The nonzero rank at i owns only consecutive empty slots after
         * itself. Checking before every write also excludes races when two
         * malicious counts claim overlapping intervals. */
        for (int k = 0; k < leaves; k++) {
            if (k && k3_get(ctx, i + k)) return NULL;
            const int child = pt_node_kid(ctx, v, k);
            if (child < 1 || child >= cap || pt_node_kind(ctx->nodes[child]) != 2)
                return NULL;
            r->pages[i+k] = child;
        }
    }
    r->ok = true;
    return NULL;
}

static bool k3_index(pt_scan_ctx *ctx, int *pages, bp_page_tree_index *idx,
                     const mb_rec *mb, int nm, const rot_rec *rot, int nr,
                     const res_rec *res, int ns) {
    if (!ctx->k3_rank || !pages) return false;
    const int n = ctx->doc->page_count, nt = ctx->num_workers;
    if (nt < 1 || nt > 64 || n < 1 || nm < 0 || nr < 0 || ns < 0 ||
        nm > n || nr > n || ns > n || (nm && !mb) || (nr && !rot) || (ns && !res))
        return false;
    if ((int)(k3_get(ctx, 0) & K3_ID) != ctx->doc->pages_root_obj_num) return false;
    int starts = 0;
    for (int t = 0; t < nt; t++) {
        if (ctx->workers[t].k3_reject) return false;
        starts += ctx->workers[t].k3_starts;
    }
    if (starts < nt) return false;
    pthread_t threads[64];
    bool launched[64] = {false};
    k3_range ranges[64];
    for (int t = 0; t < nt; t++) {
        ranges[t] = (k3_range){ctx, pages, (int)((int64_t)n * t / nt),
                              (int)((int64_t)n * (t + 1) / nt), false};
        if (t > 0) launched[t] = bp_pthread_create_small(&threads[t], k3_check, &ranges[t]) == 0;
    }
    for (int t = 0; t < nt; t++) if (!launched[t]) k3_check(&ranges[t]);
    for (int t = 1; t < nt; t++) if (launched[t]) pthread_join(threads[t], NULL);
    for (int t = 0; t < nt; t++) if (!ranges[t].ok) return false;

    /* With no siblings after a subtree, inherited attributes live to the
     * end of the document. The end-of-document sentinels are kept too. */
    bp_page_tree_index out;
    memset(&out, 0, sizeof(out));
    int cm = nm + 1, cr = nr + 1, cs = ns + 1;
    if (nm) {
        out.mb_pages = malloc((size_t)cm * sizeof(*out.mb_pages));
        out.mb_rects = malloc((size_t)cm * sizeof(*out.mb_rects));
        if (!out.mb_pages || !out.mb_rects) goto reject;
    }
    if (nr) {
        out.rot_pages = malloc((size_t)cr * sizeof(*out.rot_pages));
        out.rot_vals = malloc((size_t)cr * sizeof(*out.rot_vals));
        if (!out.rot_pages || !out.rot_vals) goto reject;
    }
    if (ns) {
        out.res_pages = malloc((size_t)cs * sizeof(*out.res_pages));
        out.res_objs = malloc((size_t)cs * sizeof(*out.res_objs));
        out.res_node_objs = malloc((size_t)cs * sizeof(*out.res_node_objs));
        if (!out.res_pages || !out.res_objs || !out.res_node_objs) goto reject;
    }
    for (int i = 0; i < n; i++) {
        uint32_t slot = k3_get(ctx, i);
        if (!(slot & K3_ATTR)) continue;
        int obj = (int)(slot & K3_ID);
        const uint8_t attr = pt_node_attr(ctx->nodes[obj]);
        if (attr & PT_ATTR_MB) {
            const mb_rec *m = find_mb_rec(mb, nm, obj);
            if (!m || out.mb_count >= nm) goto reject;
            record_mb_override(&out, &cm, i, m->rect);
        }
        if (attr & PT_ATTR_ROT) {
            const rot_rec *r = find_rot_rec(rot, nr, obj);
            if (!r || out.rot_count >= nr) goto reject;
            record_rot_override(&out, &cr, i, r->rot);
        }
        if (attr & PT_ATTR_RES) {
            const res_rec *s = find_res_rec(res, ns, obj);
            if (!s || out.res_count >= ns) goto reject;
            record_res_override(&out, &cs, i, s->res_obj, obj);
        }
    }
    if (out.mb_count != nm || out.rot_count != nr || out.res_count != ns) goto reject;
    if (nm > 1) record_mb_override(&out, &cm, n, out.mb_rects[0]);
    if (nr > 1) record_rot_override(&out, &cr, n, out.rot_vals[0]);
    if (ns > 1) record_res_override(&out, &cs, n, out.res_objs[0], out.res_node_objs[0]);
    *idx = out;
    return true;
reject:
    free(out.mb_pages); free(out.mb_rects);
    free(out.rot_pages); free(out.rot_vals);
    free(out.res_pages); free(out.res_objs); free(out.res_node_objs);
    return false;
}
#endif

/* Otra página puede estar construyéndolo: se mira así antes de leer nada más de él. */
static inline bool bp_indice_hecho(const bp_doc *doc) { return __atomic_load_n(&doc->tree_idx.built, __ATOMIC_ACQUIRE); }

static bool bp_build_page_tree_index(bp_doc *doc) {
    if (bp_indice_hecho(doc)) return true;
    int cap = doc->xref_cap;
    if (cap <= 0 || cap >= (1 << 30) || doc->pages_root_obj_num <= 0) return false;

    int *stm_list = NULL;
    int n_stm = 0;
    if (doc->xref32) {
        int max_s = doc->xref32_n_stms;
        stm_list = (int *)malloc((size_t)(max_s > 0 ? max_s : 1) * sizeof(int));
        if (!stm_list) return false;
        for (int s = 1; s <= max_s; s++) {
            int snum = doc->xref32_stms[s];
            if (snum > 0 && snum < cap) stm_list[n_stm++] = snum;
        }
    } else {
        uint8_t *stm_seen = (uint8_t *)calloc((size_t)(cap + 7) / 8, 1);
        stm_list = (int *)malloc((size_t)(cap > 64 ? 4096 : cap) * sizeof(int));
        int stm_cap = cap > 64 ? 4096 : cap;

        if (!stm_seen || !stm_list) {
            free(stm_seen);
            free(stm_list);
            return false;
        }

        stm_seen[0] = 1; /* obj 0 is never a valid ObjStm; allows branchless filtering */
        for (int i = 1; i < cap; i++) {
            bp_xref_entry e = doc->xref[i];
            uint64_t raw_snum = BP_XREF_HIGH(e);
            uint32_t valid = (uint32_t)((BP_XREF_TYPE(e) == 2) & (raw_snum > 0) & (raw_snum < (uint64_t)cap));
            int snum = valid ? (int)raw_snum : 0;
            uint8_t bit = (uint8_t)(1u << (snum & 7));
            if (__builtin_expect(!(stm_seen[snum >> 3] & bit), 0)) {
                stm_seen[snum >> 3] |= bit;
                if (n_stm == stm_cap) {
                    stm_cap *= 2;
                    int *ns = (int *)realloc(stm_list, (size_t)stm_cap * sizeof(int));
                    if (!ns) break;
                    stm_list = ns;
                }
                stm_list[n_stm++] = snum;
            }
        }
        free(stm_seen);
    }

    int num_workers = doc->num_threads > 0 ? doc->num_threads : 4;
    if (num_workers > 64) num_workers = 64;
    if (n_stm < num_workers) {
        num_workers = n_stm > 0 ? n_stm : 1;
    }

    pt_scan_ctx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.doc = doc;
    ctx.stm_list = stm_list;
    ctx.n_stm = n_stm;
    atomic_init(&ctx.next_stm, 0);

    ctx.nodes = (uint64_t *)bp_vm_alloc((size_t)cap * sizeof(uint64_t));
#ifdef MADV_HUGEPAGE
    if (ctx.nodes && (size_t)cap * sizeof(uint64_t) >= (2u << 20) &&
        (doc->mem_budget_bytes == 0 || doc->mem_budget_bytes > 192u * 1024u * 1024u)) {
        madvise(ctx.nodes, (size_t)cap * sizeof(uint64_t), MADV_HUGEPAGE);
    }
#endif
    ctx.workers = (pt_worker_out *)calloc((size_t)num_workers, sizeof(pt_worker_out));
    ctx.num_workers = num_workers;

    if (!ctx.nodes || !ctx.workers) {
        free(stm_list);
        bp_vm_free(ctx.nodes, (size_t)cap * sizeof(uint64_t));
        free(ctx.workers);
        return false;
    }

#ifdef KRIPTA_K3
    /* Bounded scratch before speculating. Con un solo hilo también compensa en Linux: el recorrido en profundidad
     * espera a la memoria en cada nodo para saber cuál es el siguiente, y por rangos las esperas se solapan. */
    if (num_workers >= PT_RANGOS && n_stm > 0 && doc->page_count >= 128 * num_workers &&
        doc->page_count < cap && (size_t)doc->page_count <= SIZE_MAX / sizeof(*ctx.k3_rank)) {
        const size_t bytes = (size_t)doc->page_count * sizeof(*ctx.k3_rank);
        if (!doc->mem_budget_bytes || bytes <= doc->mem_budget_bytes / 16) {
            ctx.k3_rank = malloc(bytes);
            if (ctx.k3_rank)
                for (int i = 0; i < doc->page_count; i++) atomic_init(&ctx.k3_rank[i], 0);
        }
    }
#endif
    if (n_stm > 0) {
        pthread_t threads[64];
        bool thread_ok[64] = {0};
        worker_arg wargs[64];
        for (int t = 0; t < num_workers; t++) {
            wargs[t].ctx = &ctx;
            wargs[t].tid = t;
        }
        for (int t = 1; t < num_workers; t++) {
            if (bp_pthread_create_small(&threads[t], pt_scan_worker, &wargs[t]) == 0) {
                thread_ok[t] = true;
            }
        }
        pt_scan_worker(&wargs[0]);
        for (int t = 1; t < num_workers; t++) {
            if (thread_ok[t]) pthread_join(threads[t], NULL);
        }
    }

    free(stm_list);

    /* Merge sparse attribute records from all workers and sort by obj_num */
    int total_mb = 0, total_rot = 0, total_res = 0;
    for (int t = 0; t < num_workers; t++) {
        total_mb += ctx.workers[t].mb_len;
        total_rot += ctx.workers[t].rot_len;
        total_res += ctx.workers[t].res_len;
    }

    mb_rec *all_mb = total_mb ? (mb_rec *)malloc((size_t)total_mb * sizeof(mb_rec)) : NULL;
    rot_rec *all_rot = total_rot ? (rot_rec *)malloc((size_t)total_rot * sizeof(rot_rec)) : NULL;
    res_rec *all_res = total_res ? (res_rec *)malloc((size_t)total_res * sizeof(res_rec)) : NULL;

    bool sin_mem = (total_mb && !all_mb) || (total_rot && !all_rot) || (total_res && !all_res);
    int mb_pos = 0, rot_pos = 0, res_pos = 0;
    for (int t = 0; t < num_workers; t++) {
        sin_mem = sin_mem || ctx.workers[t].sin_mem;
        if (ctx.workers[t].mb_len && all_mb) {
            memcpy(all_mb + mb_pos, ctx.workers[t].mbs, (size_t)ctx.workers[t].mb_len * sizeof(mb_rec));
            mb_pos += ctx.workers[t].mb_len;
        }
        if (ctx.workers[t].rot_len && all_rot) {
            memcpy(all_rot + rot_pos, ctx.workers[t].rots, (size_t)ctx.workers[t].rot_len * sizeof(rot_rec));
            rot_pos += ctx.workers[t].rot_len;
        }
        if (ctx.workers[t].res_len && all_res) {
            memcpy(all_res + res_pos, ctx.workers[t].ress, (size_t)ctx.workers[t].res_len * sizeof(res_rec));
            res_pos += ctx.workers[t].res_len;
        }
        free(ctx.workers[t].mbs);
        free(ctx.workers[t].rots);
        free(ctx.workers[t].ress);
    }

    if (total_mb > 1 && all_mb) qsort(all_mb, (size_t)total_mb, sizeof(mb_rec), cmp_mb_rec);
    if (total_rot > 1 && all_rot) qsort(all_rot, (size_t)total_rot, sizeof(rot_rec), cmp_rot_rec);
    if (total_res > 1 && all_res) qsort(all_res, (size_t)total_res, sizeof(res_rec), cmp_res_rec);

    /* Iterative DFS from pages_root_obj_num */
    int out_cap = doc->page_count > 0 ? doc->page_count : 64;
    int *page_objs = (int *)malloc((size_t)out_cap * sizeof(int));
    int out_count = 0;

    int stack_cap = 1024;
    dfs_frame *stack = (dfs_frame *)malloc((size_t)stack_cap * sizeof(dfs_frame));
    int sp = 0;

    double (*mb_stack)[4] = (double (*)[4])malloc(256 * sizeof(*mb_stack));
    int mb_sp = 0, mb_scap = 256;
    int *rot_stack = (int *)malloc(256 * sizeof(int));
    int rot_sp = 0, rot_scap = 256;
    res_stack_entry *res_stack = (res_stack_entry *)malloc(256 * sizeof(res_stack_entry));
    int res_sp = 0, res_scap = 256;

    bp_page_tree_index tidx;
    memset(&tidx, 0, sizeof(tidx));
    int tidx_mb_cap = 0, tidx_rot_cap = 0, tidx_res_cap = 0;
    tidx.sin_mem = sin_mem || !page_objs || !stack || !mb_stack || !rot_stack || !res_stack;
    bool nodo_sin_mem = false;

#ifdef KRIPTA_K3
    const bool ranked = !tidx.sin_mem && k3_index(&ctx, page_objs, &tidx,
                                                   all_mb, total_mb, all_rot, total_rot, all_res, total_res);
    free(ctx.k3_rank);
    ctx.k3_rank = NULL;
    if (ranked) {
        out_count = doc->page_count;
        goto k3_complete;
    }
#endif
    int root_obj = doc->pages_root_obj_num;
    if (root_obj > 0 && root_obj < cap && !tidx.sin_mem) {
        od_node_info od;
        bool is_od = false;
        uint64_t rnr = ctx.nodes[root_obj];
        uint8_t rk = pt_node_kind(rnr);
        if (rk == 0) {
            is_od = resolve_unscanned_tree_node(doc, &ctx, root_obj, &od, &nodo_sin_mem);
            rnr = ctx.nodes[root_obj];
            rk = pt_node_kind(rnr);
        }
        if (rk == 2) {
            page_objs[out_count++] = root_obj;
        } else if (rk == 1) {
            uint8_t attr = pt_node_attr(rnr);
            uint8_t pflags = 0;
            if (attr & PT_ATTR_MB) {
                const double *rptr = NULL;
                if (is_od) {
                    rptr = od.has_mb ? od.mb : NULL;
                } else if (all_mb) {
                    const mb_rec *mr = find_mb_rec(all_mb, total_mb, root_obj);
                    rptr = mr ? mr->rect : NULL;
                }
                if (rptr) {
                    memcpy(mb_stack[mb_sp++], rptr, 4 * sizeof(double));
                    pflags |= 1;
                    record_mb_override(&tidx, &tidx_mb_cap, 0, rptr);
                }
            }
            if (attr & PT_ATTR_ROT) {
                bool have = false;
                int32_t rv = 0;
                if (is_od) { have = od.has_rot; rv = od.rot; }
                else if (all_rot) {
                    const rot_rec *rr = find_rot_rec(all_rot, total_rot, root_obj);
                    if (rr) { have = true; rv = rr->rot; }
                }
                if (have) {
                    rot_stack[rot_sp++] = rv;
                    pflags |= 2;
                    record_rot_override(&tidx, &tidx_rot_cap, 0, rv);
                }
            }
            if (attr & PT_ATTR_RES) {
                bool have = false;
                int32_t ro = -1;
                if (is_od) { have = od.has_res; ro = od.res_obj; }
                else if (all_res) {
                    const res_rec *sr = find_res_rec(all_res, total_res, root_obj);
                    if (sr) { have = true; ro = sr->res_obj; }
                }
                if (have) {
                    res_stack[res_sp++] = (res_stack_entry){ro, root_obj};
                    pflags |= 4;
                    record_res_override(&tidx, &tidx_res_cap, 0, ro, root_obj);
                }
            }
            stack[sp++] = (dfs_frame){root_obj, 0, pflags};
        }
    }

    size_t visits = 0;
    while (sp > 0) {
        dfs_frame *f = &stack[sp - 1];
        int32_t node = f->node_obj;
        uint64_t nr = ctx.nodes[node];
        int32_t klen = pt_node_klen(nr);

        if (f->kid_idx < klen) {
            if ((nr & PT_F_INLINE2) && f->kid_idx == 0) {
                int32_t pk0 = (int32_t)(nr & 0x3FFFFFFFu);
                int32_t pk1 = (int32_t)((nr >> 30) & 0x3FFFFFFFu);
                if (pk0 > 0 && pk0 < cap && pk1 > 0 && pk1 < cap) {
#if defined(__GNUC__) || defined(__clang__)
                    __builtin_prefetch(&ctx.nodes[pk0], 0, 1);
                    __builtin_prefetch(&ctx.nodes[pk1], 0, 1);
#endif
                    if (f->pushed_flags == 0) {
                        uint64_t c0 = ctx.nodes[pk0];
                        uint64_t c1 = ctx.nodes[pk1];
                        if (__builtin_expect(pt_node_kind(c0) == 2 && pt_node_kind(c1) == 1 && pt_node_attr(c1) == 0, 1)) {
                            if (__builtin_expect(out_count == out_cap, 0)) {
                                if (!pt_crecer(&page_objs, out_count, &out_cap, sizeof(int))) {
                                    tidx.sin_mem = true;
                                    break;
                                }
                            }
                            page_objs[out_count++] = pk0;
                            if (__builtin_expect(++visits > (size_t)cap, 0)) break;
                            f->node_obj = pk1;
                            continue;
                        }
                    }
                }
            }
            int32_t child = pt_node_kid(&ctx, nr, f->kid_idx);
            f->kid_idx++;
            bool last_kid = (f->kid_idx == klen);

            if (child <= 0 || child >= cap) {
                if (last_kid && f->pushed_flags == 0) sp--;
                continue;
            }
            od_node_info od;
            bool is_od = false;
            uint64_t cnr = ctx.nodes[child];
            uint8_t ck = pt_node_kind(cnr);
            if (__builtin_expect(ck == 0, 0)) {
                is_od = resolve_unscanned_tree_node(doc, &ctx, child, &od, &nodo_sin_mem);
                cnr = ctx.nodes[child];
                ck = pt_node_kind(cnr);
            }

            if (ck == 2) {
                if (__builtin_expect(out_count == out_cap, 0)) {
                    if (!pt_crecer(&page_objs, out_count, &out_cap, sizeof(int))) {
                        tidx.sin_mem = true;
                        break;
                    }
                }
                page_objs[out_count++] = child;
                if (last_kid && f->pushed_flags == 0) sp--;
            } else if (ck == 1) {
                if (__builtin_expect(++visits > (size_t)cap, 0)) break;

                uint8_t attr = pt_node_attr(cnr);
                uint8_t pflags = 0;
                if (__builtin_expect(attr != 0, 0)) {
                    if (attr & PT_ATTR_MB) {
                        const double *rptr = NULL;
                        if (is_od) {
                            rptr = od.has_mb ? od.mb : NULL;
                        } else if (all_mb) {
                            const mb_rec *mr = find_mb_rec(all_mb, total_mb, child);
                            if (mr) rptr = mr->rect;
                        }
                        if (rptr) {
                            if (!pt_crecer(&mb_stack, mb_sp, &mb_scap, sizeof(*mb_stack))) {
                                tidx.sin_mem = true;
                            } else {
                                memcpy(mb_stack[mb_sp++], rptr, 4 * sizeof(double));
                                pflags |= 1;
                                record_mb_override(&tidx, &tidx_mb_cap, out_count, rptr);
                            }
                        }
                    }
                    if (attr & PT_ATTR_ROT) {
                        bool have = false;
                        int32_t rv = 0;
                        if (is_od) { have = od.has_rot; rv = od.rot; }
                        else if (all_rot) {
                            const rot_rec *rr = find_rot_rec(all_rot, total_rot, child);
                            if (rr) { have = true; rv = rr->rot; }
                        }
                        if (have) {
                            if (!pt_crecer(&rot_stack, rot_sp, &rot_scap, sizeof(*rot_stack))) {
                                tidx.sin_mem = true;
                            } else {
                                rot_stack[rot_sp++] = rv;
                                pflags |= 2;
                                record_rot_override(&tidx, &tidx_rot_cap, out_count, rv);
                            }
                        }
                    }
                    if (attr & PT_ATTR_RES) {
                        bool have = false;
                        int32_t ro = -1;
                        if (is_od) { have = od.has_res; ro = od.res_obj; }
                        else if (all_res) {
                            const res_rec *sr = find_res_rec(all_res, total_res, child);
                            if (sr) { have = true; ro = sr->res_obj; }
                        }
                        if (have) {
                            if (!pt_crecer(&res_stack, res_sp, &res_scap, sizeof(*res_stack))) {
                                tidx.sin_mem = true;
                            } else {
                                res_stack[res_sp++] = (res_stack_entry){ro, child};
                                pflags |= 4;
                                record_res_override(&tidx, &tidx_res_cap, out_count, ro, child);
                            }
                        }
                    }
                }

                if (last_kid && f->pushed_flags == 0) {
                    /* Tail-call replace in-place: avoids stack growth & pop pass on deep chains */
                    f->node_obj = child;
                    f->kid_idx = 0;
                    f->pushed_flags = pflags;
                } else {
                    if (__builtin_expect(sp == stack_cap, 0)) {
                        if (!pt_crecer(&stack, sp, &stack_cap, sizeof(*stack))) {
                            tidx.sin_mem = true;
                            break;
                        }
                    }
                    stack[sp++] = (dfs_frame){child, 0, pflags};
                }
            } else {
                if (last_kid && f->pushed_flags == 0) sp--;
            }
        } else {
            uint8_t pf = f->pushed_flags;
            if (pf) {
                if ((pf & 1) && mb_sp > 0) {
                    mb_sp--;
                    if (mb_sp > 0) {
                        record_mb_override(&tidx, &tidx_mb_cap, out_count, mb_stack[mb_sp - 1]);
                    }
                }
                if ((pf & 2) && rot_sp > 0) {
                    rot_sp--;
                    if (rot_sp > 0) {
                        record_rot_override(&tidx, &tidx_rot_cap, out_count, rot_stack[rot_sp - 1]);
                    }
                }
                if ((pf & 4) && res_sp > 0) {
                    res_sp--;
                    if (res_sp > 0) {
                        record_res_override(&tidx, &tidx_res_cap, out_count,
                                            res_stack[res_sp - 1].res_obj, res_stack[res_sp - 1].node_obj);
                    }
                }
            }
            sp--;
        }
    }

#ifdef KRIPTA_K3
k3_complete:
#endif
    tidx.count = out_count;
    if (!tidx.sin_mem) pt_indice_crop(&ctx, &tidx, &nodo_sin_mem);
    /* Un nodo que no cabe nunca no puede dejar al documento sin índice: tras unos intentos vale lo que haya. */
    if (nodo_sin_mem && doc->indice_faltas < BP_INDICE_INTENTOS) {
        doc->indice_faltas++;
        tidx.sin_mem = true;
    }
    for (int t = 0; t < num_workers; t++) {
        free(ctx.workers[t].crops);
        bp_vm_free(ctx.workers[t].kids_pool, (size_t)ctx.workers[t].kids_cap * sizeof(int32_t));
    }
    free(ctx.workers);
    bp_vm_free(ctx.nodes, (size_t)cap * sizeof(uint64_t));
    free(all_mb);
    free(all_rot);
    free(all_res);
    free(stack);
    free(mb_stack);
    free(rot_stack);
    free(res_stack);

    tidx.page_objs = page_objs;
    tidx.built = out_count > 0 && !tidx.sin_mem;
    if (!tidx.built) { /* un árbol sin páginas o sin memoria: se volverá a intentar con la siguiente que se pida */
        bp_indice_liberar(&tidx);
        memset(&tidx, 0, sizeof(tidx));
    }
    const bool hecho = tidx.built;
    tidx.built = false; /* se dice al final, con todo lo demás ya en su sitio */
    memcpy(&doc->tree_idx.count, &tidx.count, sizeof(tidx) - offsetof(bp_page_tree_index, count));
    __atomic_store_n(&doc->tree_idx.built, hecho, __ATOMIC_RELEASE);
    return hecho;
}

/* Page Resolution */

static int resolve_page_from_index(bp_doc *doc, bp_arena *arena, int page_idx, bp_page_resolved *out) {
    if (page_idx < 0 || page_idx >= doc->tree_idx.count) return -1;
    int page_obj = doc->tree_idx.page_objs[page_idx];
    bp_val *pdict = bp_load_obj(doc, arena, page_obj);
    if (!pdict || pdict->type != BP_VAL_DICT) return -1;

    out->page_obj_num = page_obj;
    out->page_dict = pdict;
    out->user_unit = bp_val_num(bp_dict_get_resolved(doc, arena, pdict, "UserUnit"), 1.0);

    /* MediaBox: page dict or inherited binary search */
    if (!bp_read_rect(doc, arena, bp_dict_get(pdict, "MediaBox"), out->media_box)) {
        int k = upper_bound_le(doc->tree_idx.mb_pages, doc->tree_idx.mb_count, page_idx);
        if (k >= 0) {
            memcpy(out->media_box, doc->tree_idx.mb_rects[k], 4 * sizeof(double));
        } else {
            out->media_box[0] = 0.0; out->media_box[1] = 0.0;
            out->media_box[2] = 612.0; out->media_box[3] = 792.0;
        }
    }

    /* CropBox */
    if (bp_read_rect(doc, arena, bp_dict_get(pdict, "CropBox"), out->crop_box)) {
        out->has_crop_box = true;
    } else {
        int k = upper_bound_le(doc->tree_idx.crop_pages, doc->tree_idx.crop_count, page_idx);
        out->has_crop_box = k >= 0 && doc->tree_idx.crop_ind[k] >= 0;
        if (out->has_crop_box)
            memcpy(out->crop_box, doc->tree_idx.crop_rects[doc->tree_idx.crop_ind[k]], sizeof(out->crop_box));
    }

    /* Rotate */
    bp_val *rv = bp_dict_get_resolved(doc, arena, pdict, "Rotate");
    int rot = 0;
    if (rv) {
        rot = (int)bp_val_int(rv, 0);
    } else {
        int k = upper_bound_le(doc->tree_idx.rot_pages, doc->tree_idx.rot_count, page_idx);
        if (k >= 0) rot = doc->tree_idx.rot_vals[k];
    }
    out->rotate = ((rot % 360) + 360) % 360;

    /* Resources */
    bp_val *res = bp_dict_get_resolved(doc, arena, pdict, "Resources");
    if (!res) {
        int k = upper_bound_le(doc->tree_idx.res_pages, doc->tree_idx.res_count, page_idx);
        if (k >= 0) {
            if (doc->tree_idx.res_objs[k] > 0) {
                res = bp_load_obj(doc, arena, doc->tree_idx.res_objs[k]);
            } else if (doc->tree_idx.res_node_objs[k] > 0) {
                bp_val *nd = bp_load_obj(doc, arena, doc->tree_idx.res_node_objs[k]);
                res = bp_dict_get_resolved(doc, arena, nd, "Resources");
            }
        }
    }
    out->resources = res;
    return 0;
}

/* Los hijos que se leen, como mucho, en los nodos que llevan a una página. En un árbol bien hecho cada uno es un objeto distinto; de más,
 * es que las ramas se repiten, y unas dentro de otras un fichero de 300 KB pide gigas. Una sola lista se lee entera. */
static inline int64_t bp_hijos_tope(const bp_doc *doc) { return (int64_t)doc->xref_cap + (1 << 20); }

static int bp_resolver_pagina(bp_doc *doc, bp_arena *arena, int page_idx, bp_page_resolved *out) {
    if (!doc || !arena || !out || page_idx < 0 || page_idx >= doc->page_count) return -1;
    memset(out, 0, sizeof(*out));

    if (bp_indice_hecho(doc)) {
        return resolve_page_from_index(doc, arena, page_idx, out);
    }

    double inh_mb[4] = {0.0, 0.0, 612.0, 792.0};
    bool has_inh_mb = false;
    double inh_crop[4] = {0.0, 0.0, 0.0, 0.0};
    bool has_inh_crop = false;
    int inh_rot = 0;
    bp_val *inh_res = NULL;

    int cur_obj = doc->pages_root_obj_num;
    int target = page_idx;
    int depth = 0;
    int64_t cur_kc = doc->page_count, hijos = 0;

    while (cur_obj > 0) {
        if (depth > 16 || (depth >= 3 && doc->page_count > 4096 && cur_kc > (int64_t)doc->page_count - 128)) {
            /* Deep/degenerate page tree detected: build parallel index once */
            pthread_mutex_lock(&g_tree_build_mu);
            bool ok = bp_build_page_tree_index(doc);
            pthread_mutex_unlock(&g_tree_build_mu);
            if (!ok) return -1;
            return resolve_page_from_index(doc, arena, page_idx, out);
        }

        bp_val *node = bp_load_obj(doc, arena, cur_obj);
        if (!node || node->type != BP_VAL_DICT) return -1;

        double tmp_mb[4];
        if (bp_read_rect(doc, arena, bp_dict_get(node, "MediaBox"), tmp_mb)) {
            memcpy(inh_mb, tmp_mb, sizeof(inh_mb));
            has_inh_mb = true;
        }
        if (bp_read_rect(doc, arena, bp_dict_get(node, "CropBox"), tmp_mb)) {
            memcpy(inh_crop, tmp_mb, sizeof(inh_crop));
            has_inh_crop = true;
        }
        bp_val *rv = bp_dict_get_resolved(doc, arena, node, "Rotate");
        if (rv) inh_rot = (int)bp_val_int(rv, 0);
        bp_val *resv = bp_dict_get_resolved(doc, arena, node, "Resources");
        if (resv) inh_res = resv;

        bp_val *kids = bp_dict_get_resolved(doc, arena, node, "Kids");
        if (!kids || kids->type != BP_VAL_ARRAY) {
            /* Leaf /Page node */
            if (target != 0) return -1;
            out->page_obj_num = cur_obj;
            out->page_dict = node;
            out->resources = inh_res;
            if (has_inh_mb) {
                memcpy(out->media_box, inh_mb, sizeof(inh_mb));
            } else {
                out->media_box[0] = 0.0; out->media_box[1] = 0.0;
                out->media_box[2] = 612.0; out->media_box[3] = 792.0;
            }
            memcpy(out->crop_box, inh_crop, sizeof(inh_crop));
            out->has_crop_box = has_inh_crop;
            out->user_unit = bp_val_num(bp_dict_get_resolved(doc, arena, node, "UserUnit"), 1.0);
            out->rotate = ((inh_rot % 360) + 360) % 360;
            return 0;
        }
        hijos += kids->u.arr.len;
        if (depth > 0 && hijos > bp_hijos_tope(doc)) return -1;

        int next_obj = -1;
        int64_t next_kc = 0;
        const int salto = bp_trozos_salto(doc, arena, node, kids, target);
        target -= salto;
        for (int i = salto; i < kids->u.arr.len; i++) {
            bp_val *kref = kids->u.arr.items[i];
            if (!kref || kref->type != BP_VAL_REF) continue;
            int kobj = kref->u.ref.num;
            bp_val *kdict = bp_load_obj(doc, arena, kobj);
            if (!kdict || kdict->type != BP_VAL_DICT) continue;

            bp_val *ktype = bp_dict_get(kdict, "Type");
            if (bp_val_is_name(ktype, "Pages") || bp_dict_get(kdict, "Kids") != NULL) {
                int64_t kc = bp_val_int(bp_dict_get_resolved(doc, arena, kdict, "Count"), 0);
                if (target < kc) {
                    next_obj = kobj;
                    next_kc = kc;
                    break;
                }
                target -= (int)kc;
            } else {
                if (target == 0) {
                    /* Found leaf /Page */
                    out->page_obj_num = kobj;
                    out->page_dict = kdict;

                    if (!bp_read_rect(doc, arena, bp_dict_get(kdict, "MediaBox"), out->media_box)) {
                        memcpy(out->media_box, inh_mb, sizeof(inh_mb));
                    }
                    out->has_crop_box = bp_read_rect(doc, arena, bp_dict_get(kdict, "CropBox"), out->crop_box);
                    if (!out->has_crop_box) {
                        memcpy(out->crop_box, inh_crop, sizeof(inh_crop));
                        out->has_crop_box = has_inh_crop;
                    }
                    out->user_unit = bp_val_num(bp_dict_get_resolved(doc, arena, kdict, "UserUnit"), 1.0);
                    bp_val *prv = bp_dict_get_resolved(doc, arena, kdict, "Rotate");
                    int rot = prv ? (int)bp_val_int(prv, 0) : inh_rot;
                    out->rotate = ((rot % 360) + 360) % 360;
                    bp_val *pres = bp_dict_get_resolved(doc, arena, kdict, "Resources");
                    out->resources = pres ? pres : inh_res;
                    return 0;
                }
                target -= 1;
            }
        }
        if (next_obj < 0) return -1;
        cur_obj = next_obj;
        cur_kc = next_kc;
        depth++;
    }

    return -1;
}

/* Una caja de página es un rectángulo (7.9.5): con un lado nulo, o con un número que no es finito, no tiene área. */
static bool bp_caja_sin_area(const double c[4]) {
    return !(isfinite(c[0]) && isfinite(c[1]) && isfinite(c[2]) && isfinite(c[3])) || !(fabs(c[2] - c[0]) > 1e-9) ||
           !(fabs(c[3] - c[1]) > 1e-9);
}

int bp_resolve_page(bp_doc *doc, bp_arena *arena, int page_idx, bp_page_resolved *out) {
    if (doc && !bp_fichero_entero(doc)) return -1;
    const int r = bp_resolver_pagina(doc, arena, page_idx, out);
    if (r != 0) return r;
    bp_oc_revisar(doc, arena, out->resources);
    /* /MediaBox es obligatoria (7.7.3.3). Una sin área no dice ni el tamaño ni el origen del papel: como cuando falta,
     * una carta desde el origen. Una /CropBox sin área no recorta nada: queda su valor por defecto, la /MediaBox. */
    if (bp_caja_sin_area(out->media_box)) {
        out->media_box[0] = 0.0;
        out->media_box[1] = 0.0;
        out->media_box[2] = 612.0;
        out->media_box[3] = 792.0;
    }
    if (out->has_crop_box && bp_caja_sin_area(out->crop_box)) out->has_crop_box = false;
    if (!out->has_crop_box) return r;
    /* Una /CropBox que se sale de la /MediaBox se queda en lo que tienen en común (14.11.2.1), si es algo. */
    const double *m = out->media_box;
    double *c = out->crop_box;
    const double x0 = fmax(fmin(m[0], m[2]), fmin(c[0], c[2])), y0 = fmax(fmin(m[1], m[3]), fmin(c[1], c[3]));
    const double x1 = fmin(fmax(m[0], m[2]), fmax(c[0], c[2])), y1 = fmin(fmax(m[1], m[3]), fmax(c[1], c[3]));
    if (x1 - x0 > 1.0 && y1 - y0 > 1.0) {
        c[0] = x0;
        c[1] = y0;
        c[2] = x1;
        c[3] = y1;
    }
    return r;
}

static int bp_pagina_caja(bp_doc *doc, int page_idx, bp_page_box *out) {
    if (!doc || !out || page_idx < 0 || page_idx >= doc->page_count) return -1;
    bp_arena arena;
    bp_arena_init(&arena, 8192);
    bp_page_resolved pr;
    int rc = bp_resolve_page(doc, &arena, page_idx, &pr);
    if (rc == 0) {
        const double *box = pr.has_crop_box ? pr.crop_box : pr.media_box;
        out->x0 = box[0];
        out->y0 = box[1];
        out->x1 = box[2];
        out->y1 = box[3];
        out->user_unit = pr.user_unit;
        out->rotate = pr.rotate;
    }
    bp_arena_free(&arena);
    return rc;
}

/* PDF String -> UTF-8 Helper */

static void append_utf8(char **buf, size_t *len, size_t *cap, uint32_t cp) {
    if (*len + 5 > *cap) {
        size_t nc = (*cap) ? (*cap) * 2 : 64;
        while (*len + 5 > nc) nc *= 2;
        char *nb = (char *)realloc(*buf, nc);
        if (!nb) return;
        *buf = nb;
        *cap = nc;
    }
    char *p = *buf + *len;
    if (cp < 0x80) {
        *p++ = (char)cp;
        *len += 1;
    } else if (cp < 0x800) {
        *p++ = (char)(0xC0 | (cp >> 6));
        *p++ = (char)(0x80 | (cp & 0x3F));
        *len += 2;
    } else if (cp < 0x10000) {
        *p++ = (char)(0xE0 | (cp >> 12));
        *p++ = (char)(0x80 | ((cp >> 6) & 0x3F));
        *p++ = (char)(0x80 | (cp & 0x3F));
        *len += 3;
    } else {
        *p++ = (char)(0xF0 | (cp >> 18));
        *p++ = (char)(0x80 | ((cp >> 12) & 0x3F));
        *p++ = (char)(0x80 | ((cp >> 6) & 0x3F));
        *p++ = (char)(0x80 | (cp & 0x3F));
        *len += 4;
    }
}

static char *pdf_string_to_utf8(const bp_val *v) {
    if (!v || v->type != BP_VAL_STR) return NULL;
    const uint8_t *s = (const uint8_t *)v->u.str.s;
    size_t slen = v->u.str.len;
    char *out = (char *)malloc(slen * 3 + 16);
    if (!out) return NULL;
    size_t olen = 0, ocap = slen * 3 + 16;

    if (slen >= 2 && s[0] == 0xFE && s[1] == 0xFF) {
        for (size_t i = 2; i + 1 < slen; i += 2) {
            uint32_t u = ((uint32_t)s[i] << 8) | s[i + 1];
            if (u >= 0xD800 && u <= 0xDBFF && i + 3 < slen) {
                uint32_t u2 = ((uint32_t)s[i + 2] << 8) | s[i + 3];
                if (u2 >= 0xDC00 && u2 <= 0xDFFF) {
                    u = 0x10000 + (((u - 0xD800) << 10) | (u2 - 0xDC00));
                    i += 2;
                }
            }
            append_utf8(&out, &olen, &ocap, u);
        }
    } else if (slen >= 3 && s[0] == 0xEF && s[1] == 0xBB && s[2] == 0xBF) {
        size_t clen = slen - 3;
        memcpy(out, s + 3, clen);
        olen = clen;
    } else {
        static const uint16_t pdfdoc_80_9f[32] = {
            0x2022, 0x2020, 0x2021, 0x2026, 0x2014, 0x2013, 0x0192, 0x2044,
            0x2039, 0x203A, 0x2212, 0x2030, 0x201E, 0x201C, 0x201D, 0x2018,
            0x2019, 0x201A, 0x2122, 0xFB01, 0xFB02, 0x0141, 0x0152, 0x0160,
            0x0178, 0x017D, 0x0131, 0x0142, 0x0153, 0x0161, 0x017E, 0xFFFD
        };
        for (size_t i = 0; i < slen; i++) {
            uint8_t c = s[i];
            uint32_t cp = (c >= 0x80 && c <= 0x9F) ? pdfdoc_80_9f[c - 0x80] : c;
            append_utf8(&out, &olen, &ocap, cp);
        }
    }
    out[olen] = '\0';
    return out;
}

/* Outlines & Annotations */

typedef struct outline_stack_item {
    int obj_num;
    int level;
} outline_stack_item;

static int find_page_idx_by_obj(bp_doc *doc, int page_obj_num) {
    if (page_obj_num <= 0) return -1;
    if (bp_indice_hecho(doc)) {
        for (int i = 0; i < doc->tree_idx.count; i++) {
            if (doc->tree_idx.page_objs[i] == page_obj_num) return i;
        }
        return -1;
    }
    /* Walk up /Parent chain to compute page index quickly without full scan */
    bp_arena tmp;
    bp_arena_init(&tmp, 4096);
    int cur = page_obj_num;
    int idx = 0;
    int64_t hijos = 0;
    for (int depth = 0; depth < 64; depth++) {
        bp_val *d = bp_load_obj(doc, &tmp, cur);
        if (!d || d->type != BP_VAL_DICT) { idx = -1; break; }
        bp_val *par_ref = bp_dict_get(d, "Parent");
        if (!par_ref || par_ref->type != BP_VAL_REF) break;
        int par_obj = par_ref->u.ref.num;
        bp_val *par = bp_load_obj(doc, &tmp, par_obj);
        bp_val *kids = bp_dict_get_resolved(doc, &tmp, par, "Kids");
        if (!kids || kids->type != BP_VAL_ARRAY) { idx = -1; break; }
        hijos += kids->u.arr.len;
        if (depth > 0 && hijos > bp_hijos_tope(doc)) { idx = -1; break; }
        bool found = false;
        for (int i = 0; i < kids->u.arr.len; i++) {
            bp_val *kr = kids->u.arr.items[i];
            if (!kr || kr->type != BP_VAL_REF) continue;
            if (kr->u.ref.num == cur) { found = true; break; }
            bp_val *kd = bp_load_obj(doc, &tmp, kr->u.ref.num);
            if (kd && kd->type == BP_VAL_DICT && bp_dict_get(kd, "Kids") != NULL) {
                idx += (int)bp_val_int(bp_dict_get_resolved(doc, &tmp, kd, "Count"), 0);
            } else {
                idx += 1;
            }
        }
        if (!found) { idx = -1; break; }
        cur = par_obj;
    }
    bp_arena_free(&tmp);
    return idx;
}

static int bp_pagina_marcadores(bp_doc *doc, bp_outline_item **out_items, int *out_count, int max_items) {
    if (!doc || !out_items || !out_count) return -1;
    *out_items = NULL;
    *out_count = 0;
    if (doc->outlines_obj_num <= 0 || max_items <= 0) return 0;

    bp_arena tmp;
    bp_arena_init(&tmp, 16 * 1024);
    bp_val *root = bp_load_obj(doc, &tmp, doc->outlines_obj_num);
    if (!root || root->type != BP_VAL_DICT) {
        bp_arena_free(&tmp);
        return 0;
    }
    bp_val *first_ref = bp_dict_get(root, "First");
    if (!first_ref || first_ref->type != BP_VAL_REF) {
        bp_arena_free(&tmp);
        return 0;
    }

    int stack_cap = 256;
    outline_stack_item *stack = (outline_stack_item *)malloc((size_t)stack_cap * sizeof(outline_stack_item));
    int sp = 0;
    int res_cap = max_items < 256 ? max_items : 256;
    bp_outline_item *items = (bp_outline_item *)calloc((size_t)res_cap, sizeof(bp_outline_item));
    if (!stack || !items) {
        free(stack);
        free(items);
        bp_arena_free(&tmp);
        return -1;
    }
    stack[sp++] = (outline_stack_item){first_ref->u.ref.num, 0};
    int count = 0;
    int ops = 0;

    while (sp > 0 && count < max_items && ops < max_items * 4 + 1024) {
        ops++;
        outline_stack_item cur = stack[--sp];
        if ((ops & 255) == 0) {
            bp_arena_free(&tmp);
            bp_arena_init(&tmp, 16 * 1024);
        }

        bp_val *item = bp_load_obj(doc, &tmp, cur.obj_num);
        if (!item || item->type != BP_VAL_DICT) continue;

        bp_val *title_v = bp_dict_get_resolved(doc, &tmp, item, "Title");
        char *title = pdf_string_to_utf8(title_v);
        if (!title) {
            title = (char *)malloc(1);
            if (title) title[0] = '\0';
        }

        int page_idx = -1;
        bp_val *dest = bp_dict_get_resolved(doc, &tmp, item, "Dest");
        if (!dest) {
            bp_val *act = bp_dict_get_resolved(doc, &tmp, item, "A");
            if (act && act->type == BP_VAL_DICT && bp_val_is_name(bp_dict_get(act, "S"), "GoTo")) {
                dest = bp_dict_get_resolved(doc, &tmp, act, "D");
            }
        }
        if (dest && dest->type == BP_VAL_ARRAY && dest->u.arr.len > 0 &&
            dest->u.arr.items[0] && dest->u.arr.items[0]->type == BP_VAL_REF) {
            page_idx = find_page_idx_by_obj(doc, dest->u.arr.items[0]->u.ref.num);
        }

        if (count == res_cap) {
            int nc = res_cap * 2;
            if (nc > max_items) nc = max_items;
            bp_outline_item *ni = (bp_outline_item *)realloc(items, (size_t)nc * sizeof(bp_outline_item));
            if (!ni) { free(title); break; }
            items = ni;
            res_cap = nc;
        }
        items[count].title = title;
        items[count].page_idx = page_idx;
        items[count].level = cur.level;
        count++;

        bp_val *next_ref = bp_dict_get(item, "Next");
        bp_val *child_ref = bp_dict_get(item, "First");
        if (next_ref && next_ref->type == BP_VAL_REF && next_ref->u.ref.num != cur.obj_num) {
            if (sp == stack_cap) {
                int nc = stack_cap * 2;
                outline_stack_item *ns = (outline_stack_item *)realloc(stack, (size_t)nc * sizeof(outline_stack_item));
                if (ns) {
                    stack = ns;
                    stack_cap = nc;
                }
            }
            if (sp < stack_cap) stack[sp++] = (outline_stack_item){next_ref->u.ref.num, cur.level};
        }
        if (child_ref && child_ref->type == BP_VAL_REF && child_ref->u.ref.num != cur.obj_num) {
            if (sp == stack_cap) {
                int nc = stack_cap * 2;
                outline_stack_item *ns = (outline_stack_item *)realloc(stack, (size_t)nc * sizeof(outline_stack_item));
                if (ns) {
                    stack = ns;
                    stack_cap = nc;
                }
            }
            if (sp < stack_cap) stack[sp++] = (outline_stack_item){child_ref->u.ref.num, cur.level + 1};
        }
    }

    free(stack);
    bp_arena_free(&tmp);
    *out_items = items;
    *out_count = count;
    return 0;
}

void bp_free_outlines(bp_outline_item *items, int count) {
    if (!items) return;
    for (int i = 0; i < count; i++) {
        free(items[i].title);
    }
    free(items);
}

static void normalize_annot_rect(const double box[4], int rotate, const double r[4],
                                 double *ox0, double *oy0, double *ox1, double *oy1) {
    double bw = box[2] - box[0];
    double bh = box[3] - box[1];
    if (fabs(bw) < 1e-9) bw = 1.0;
    if (fabs(bh) < 1e-9) bh = 1.0;

    double xs[2] = {(r[0] - box[0]) / bw, (r[2] - box[0]) / bw};
    double ys[2] = {(box[3] - r[1]) / bh, (box[3] - r[3]) / bh};
    double tx[2], ty[2];

    for (int i = 0; i < 2; i++) {
        switch (rotate) {
            case 90:
                tx[i] = 1.0 - ys[i];
                ty[i] = xs[i];
                break;
            case 180:
                tx[i] = 1.0 - xs[i];
                ty[i] = 1.0 - ys[i];
                break;
            case 270:
                tx[i] = ys[i];
                ty[i] = 1.0 - xs[i];
                break;
            default:
                tx[i] = xs[i];
                ty[i] = ys[i];
                break;
        }
    }
    *ox0 = bp_clampd(tx[0] < tx[1] ? tx[0] : tx[1], 0.0, 1.0);
    *ox1 = bp_clampd(tx[0] > tx[1] ? tx[0] : tx[1], 0.0, 1.0);
    *oy0 = bp_clampd(ty[0] < ty[1] ? ty[0] : ty[1], 0.0, 1.0);
    *oy1 = bp_clampd(ty[0] > ty[1] ? ty[0] : ty[1], 0.0, 1.0);
}

static int bp_pagina_anotaciones(bp_doc *doc, int page_idx, bp_annot **out_annots, int *out_count) {
    if (!doc || !out_annots || !out_count || page_idx < 0 || page_idx >= doc->page_count) return -1;
    *out_annots = NULL;
    *out_count = 0;

    bp_arena arena;
    bp_arena_init(&arena, 16 * 1024);
    bp_page_resolved pr;
    if (bp_resolve_page(doc, &arena, page_idx, &pr) != 0) {
        bp_arena_free(&arena);
        return -1;
    }

    bp_val *annots_arr = bp_dict_get_resolved(doc, &arena, pr.page_dict, "Annots");
    if (!annots_arr || annots_arr->type != BP_VAL_ARRAY || annots_arr->u.arr.len <= 0) {
        bp_arena_free(&arena);
        return 0;
    }

    const double *box = pr.has_crop_box ? pr.crop_box : pr.media_box;
    int n = annots_arr->u.arr.len;
    bp_annot *res = (bp_annot *)calloc((size_t)n, sizeof(bp_annot));
    if (!res) {
        bp_arena_free(&arena);
        return -1;
    }

    int count = 0;
    for (int i = 0; i < n; i++) {
        bp_val *ad = bp_resolve(doc, &arena, annots_arr->u.arr.items[i]);
        if (!ad || ad->type != BP_VAL_DICT) continue;

        bp_val *sub = bp_dict_get_resolved(doc, &arena, ad, "Subtype");
        if (sub && sub->type == BP_VAL_NAME) {
            res[count].subtype = (char *)malloc(sub->u.str.len + 1);
            if (res[count].subtype) memcpy(res[count].subtype, sub->u.str.s, sub->u.str.len + 1);
        }
        res[count].author = pdf_string_to_utf8(bp_dict_get_resolved(doc, &arena, ad, "T"));
        res[count].contents = pdf_string_to_utf8(bp_dict_get_resolved(doc, &arena, ad, "Contents"));

        double rect[4] = {0, 0, 0, 0};
        if (bp_read_rect(doc, &arena, bp_dict_get(ad, "Rect"), rect)) {
            normalize_annot_rect(box, pr.rotate, rect,
                                 &res[count].x0, &res[count].y0,
                                 &res[count].x1, &res[count].y1);
        }

        res[count].color[0] = 1.0f;
        res[count].color[1] = 1.0f;
        res[count].color[2] = 0.0f;
        bp_val *col = bp_dict_get_resolved(doc, &arena, ad, "C");
        if (col && col->type == BP_VAL_ARRAY) {
            if (col->u.arr.len == 3) {
                for (int k = 0; k < 3; k++) {
                    res[count].color[k] = (float)bp_clampd(bp_val_num(bp_resolve(doc, &arena, col->u.arr.items[k]), 0.0), 0.0, 1.0);
                }
            } else if (col->u.arr.len == 1) {
                float g = (float)bp_clampd(bp_val_num(bp_resolve(doc, &arena, col->u.arr.items[0]), 0.0), 0.0, 1.0);
                res[count].color[0] = res[count].color[1] = res[count].color[2] = g;
            } else if (col->u.arr.len == 4) {
                float tintas[4];
                for (int k = 0; k < 4; k++) tintas[k] = (float)bp_val_num(bp_resolve(doc, &arena, col->u.arr.items[k]), 0.0);
                kripta_cmyk_rgb(tintas, res[count].color);
            }
        }
        count++;
    }

    bp_arena_free(&arena);
    *out_annots = res;
    *out_count = count;
    return 0;
}

void bp_free_annotations(bp_annot *annots, int count) {
    if (!annots) return;
    for (int i = 0; i < count; i++) {
        free(annots[i].subtype);
        free(annots[i].author);
        free(annots[i].contents);
    }
    free(annots);
}

/* Lo que se pregunta de un documento */

/* Cada llamada lleva su cuenta, como cada página: con la del documento, que nadie repone, dejarían de contestar. */
typedef struct { enum { BP_CAJA, BP_MARCADORES, BP_ANOTACIONES } que; bp_doc *doc; int num; void *salida; int *n, r; } bp_consulta;
static void *bp_consultar(void *arg) {
    bp_consulta *c = arg;
    bp_cuenta cuenta = {0}, *const fuera = bp_cuenta_abrir(&cuenta);
    const bp_reserva reserva = bp_reserva_pagina(); /* lo que se recuerde en el documento mira si le ha faltado memoria */
    if (c->doc && !bp_fichero_entero(c->doc)) c->r = -1;
    else if (c->que == BP_CAJA) c->r = bp_pagina_caja(c->doc, c->num, c->salida);
    else if (c->que == BP_MARCADORES) c->r = bp_pagina_marcadores(c->doc, c->salida, c->n, c->num);
    else c->r = bp_pagina_anotaciones(c->doc, c->num, c->salida, c->n);
    bp_reserva_hilo = reserva;
    bp_cuenta_abrir(fuera);
    if (cuenta.sin_pila && c->r == 0) { /* a medias, no */
        if (c->que == BP_MARCADORES) bp_free_outlines(*(bp_outline_item **)c->salida, *c->n);
        else if (c->que == BP_ANOTACIONES) bp_free_annotations(*(bp_annot **)c->salida, *c->n);
        if (c->n) {
            *(void **)c->salida = NULL;
            *c->n = 0;
        }
        c->r = -1;
    }
    return NULL;
}

int bp_page_info(bp_doc *doc, int page_idx, bp_page_box *out) {
    bp_consulta c = {BP_CAJA, doc, page_idx, out, NULL, -1};
    (void)bp_con_pila(BP_PILA_OBJETOS, bp_consultar, &c); /* sin memoria, c.r queda en -1 */
    return c.r;
}

int bp_get_outlines(bp_doc *doc, bp_outline_item **out_items, int *out_count, int max_items) {
    bp_consulta c = {BP_MARCADORES, doc, max_items, out_items, out_count, -1};
    (void)bp_con_pila(BP_PILA_OBJETOS, bp_consultar, &c); /* sin memoria, c.r queda en -1 */
    return c.r;
}

int bp_get_annotations(bp_doc *doc, int page_idx, bp_annot **out_annots, int *out_count) {
    bp_consulta c = {BP_ANOTACIONES, doc, page_idx, out_annots, out_count, -1};
    (void)bp_con_pila(BP_PILA_OBJETOS, bp_consultar, &c); /* sin memoria, c.r queda en -1 */
    return c.r;
}
