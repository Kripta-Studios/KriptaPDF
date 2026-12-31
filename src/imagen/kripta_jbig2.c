/* SPDX-License-Identifier: AGPL-3.0-only */
/* Filtro JBIG2Decode (Kripta Studios, 2026), escrito a partir de ITU-T T.88 / ISO 14492 y de ISO 32000-1, 7.4.7.
 * Entran los segmentos de la imagen, y antes los de /JBIG2Globals; sale la página a 1 bit por muestra con el convenio
 * del PDF (1 = blanco). Regiones genéricas (plantillas 0 a 3, TPGD, MMR), de refinamiento, de texto y de semitonos;
 * diccionarios de símbolos y de patrones, aritméticos y Huffman, con tablas propias.
 *
 * Los datos no son de fiar. Todo lo que se pide de memoria a la vez (mapas de bits, diccionarios, tablas, contextos) no
 * pasa de una cuota, y lo que se repite (píxeles descodificados o copiados, símbolos, instancias, celdas, bytes pedidos)
 * se descuenta de la cuota de trabajo de quien llama. Un segmento roto se deja donde se rompió y se sigue con el
 * siguiente: se devuelve lo que se haya dibujado. Nada es recursivo y no hay estado global.
 *
 * Implementación propia: las tablas (Huffman del anexo B, estados del MQ) son las de la norma y no hay código copiado ni
 * traducido de otro descodificador. De jbig2dec (Artifex, AGPL-3.0-or-later) se toma el orden en que se numeran los
 * píxeles del contexto en las regiones genéricas y de refinamiento, que la norma deja libre, y con él los valores del
 * contexto de la predicción típica (NOTICE). */
#include "bp_internal.h"
#include "imagen/bp_fax.h"
#include "imagen/kripta_mq.inc"

static size_t j2_mem = (size_t)1 << 30; /* bytes pedidos a la vez, de todo; tests/imagen/jbig2_cuotas.c los baja */
#define J2_MAX_SIMBOLOS (1u << 22) /* símbolos que ve un diccionario o una región de texto */
#define J2_MAX_LADO (1 << 24)

/* ==================== Cuotas y mapas de bits ==================== */

typedef struct j2_ctx {
    size_t mem;       /* lo que queda de cada cuota */
    int64_t trabajo;
    bool falta;       /* el sistema ha negado memoria: lo hecho hasta aquí no es lo que saldría otra vez */
} j2_ctx;

static bool j2_gasta(j2_ctx *c, int64_t n) {
    if (n > c->trabajo) c->trabajo = 0;
    else c->trabajo -= n;
    return c->trabajo > 0;
}

/* Lo que va delante de cada bloque: su tamaño entero. */
typedef union j2_bloque {
    size_t bytes;
    max_align_t alineado;
} j2_bloque;

/* n elementos de tam bytes, a cero, a cuenta de las dos cuotas; NULL si no quedan o no hay memoria. */
static void *j2_pedir(j2_ctx *c, size_t n, size_t tam) {
    if (n > j2_mem / tam) return NULL;
    const size_t bytes = sizeof(j2_bloque) + n * tam;
    if (bytes > c->mem || !j2_gasta(c, 64 + (int64_t)(bytes >> 6))) return NULL;
    j2_bloque *b = (j2_bloque *)calloc(1, bytes);
    if (!b) {
        c->falta = true;
        return NULL;
    }
    c->mem -= bytes;
    b->bytes = bytes;
    return b + 1;
}

static void j2_soltar(j2_ctx *c, void *p) {
    if (!p) return;
    j2_bloque *b = (j2_bloque *)p - 1;
    c->mem += b->bytes;
    free(b);
}

/* Filas de bits, el de la izquierda primero, 1 = negro. Cada fila lleva un byte de más y lo que pasa de w está a cero:
 * se puede leer hasta x = w + 7 sin comprobarlo. */
typedef struct j2_bm {
    int w, h;
    size_t paso;
    uint8_t b[];
} j2_bm;

static j2_bm *j2_bm_nuevo(j2_ctx *c, int64_t w, int64_t h) {
    if (w < 0 || h < 0 || w > J2_MAX_LADO || h > J2_MAX_LADO) return NULL;
    const size_t paso = ((size_t)w + 7u) / 8u + 1u;
    j2_bm *m = (j2_bm *)j2_pedir(c, sizeof(j2_bm) + paso * (size_t)h, 1);
    if (!m) return NULL;
    m->w = (int)w;
    m->h = (int)h;
    m->paso = paso;
    return m;
}

static inline uint32_t j2_px(const j2_bm *m, int64_t x, int64_t y) {
    if (x < 0 || y < 0 || x >= m->w || y >= m->h) return 0;
    return (m->b[(size_t)y * m->paso + (size_t)(x >> 3)] >> (7 - (x & 7))) & 1u;
}

static void j2_llenar(j2_ctx *c, j2_bm *m) {
    const size_t n = (size_t)(m->w >> 3);
    j2_gasta(c, (int64_t)(m->paso * (size_t)m->h >> 3));
    for (int y = 0; y < m->h; y++) {
        uint8_t *f = m->b + (size_t)y * m->paso;
        memset(f, 0xFF, n);
        if (m->w & 7) f[n] = (uint8_t)(0xFF00u >> (m->w & 7));
    }
}

/* Los operadores de combinación externos (7.4.1.5). */
enum { J2_OR, J2_AND, J2_XOR, J2_XNOR, J2_REPLACE };

static inline uint8_t j2_op(int op, uint8_t d, uint8_t s) {
    switch (op) {
        case J2_OR: return d | s;
        case J2_AND: return d & s;
        case J2_XOR: return d ^ s;
        case J2_XNOR: return (uint8_t)~(d ^ s);
        default: return s;
    }
}

/* Los ocho píxeles de la fila fs de s desde sx; los que caen fuera de ella, 0. */
static inline uint8_t j2_ocho(const j2_bm *s, const uint8_t *fs, int64_t sx) {
    const int64_t sb = sx >> 3;
    const uint32_t v = ((sb >= 0 && sb < (int64_t)s->paso ? (uint32_t)fs[sb] : 0u) << 8) |
                       (sb + 1 >= 0 && sb + 1 < (int64_t)s->paso ? (uint32_t)fs[sb + 1] : 0u);
    return (uint8_t)(v >> (8 - (int)(sx & 7)));
}

static inline uint8_t j2_mezcla(int op, uint8_t d, uint8_t s, uint8_t m) {
    return (uint8_t)((d & ~m) | (j2_op(op, d, s) & m));
}

/* Las filas [y0, y1) de d, en los bytes b0 a b1, los dos incluidos: m0 y m1, lo que se toca de cada uno. Los de en medio caen
 * enteros dentro de s. */
static inline void j2_componer_filas(j2_bm *d, const j2_bm *s, int64_t x, int64_t y, int64_t y0, int64_t y1, int64_t b0,
                                     int64_t b1, uint8_t m0, uint8_t m1, int op) {
    const int64_t n = b1 - b0 - 1, sx = (b0 + 1) * 8 - x;
    const int r = (int)(sx & 7);
    for (int64_t fy = y0; fy < y1; fy++) {
        uint8_t *fd = d->b + (size_t)fy * d->paso + b0;
        const uint8_t *fs = s->b + (size_t)(fy - y) * s->paso;
        fd[0] = j2_mezcla(op, fd[0], j2_ocho(s, fs, sx - 8), m0);
        if (n < 0) continue;
        fd[n + 1] = j2_mezcla(op, fd[n + 1], j2_ocho(s, fs, sx + n * 8), m1);
        if (n == 0) continue;
        fs += sx >> 3;
        fd++;
        if (r == 0) {
            for (int64_t i = 0; i < n; i++) fd[i] = j2_op(op, fd[i], fs[i]);
        } else {
            for (int64_t i = 0; i < n; i++) fd[i] = j2_op(op, fd[i], (uint8_t)(fs[i] << r | fs[i + 1] >> (8 - r)));
        }
    }
}

/* Compone s en d con su esquina en (x, y). false si se acaba el trabajo. */
static bool j2_componer(j2_ctx *c, j2_bm *d, const j2_bm *s, int64_t x, int64_t y, int op) {
    int64_t x0 = x < 0 ? 0 : x, x1 = x + s->w < d->w ? x + s->w : d->w;
    int64_t y0 = y < 0 ? 0 : y, y1 = y + s->h < d->h ? y + s->h : d->h;
    if (x0 >= x1 || y0 >= y1) return j2_gasta(c, 1);
    const int64_t b0 = x0 >> 3, b1 = (x1 - 1) >> 3;
    if (!j2_gasta(c, (y1 - y0) * ((b1 - b0) / 4 + 3))) return false;
    uint8_t m0 = (uint8_t)(0xFFu >> (x0 & 7));
    const uint8_t m1 = (uint8_t)(0xFF00u >> (((x1 - 1) & 7) + 1));
    if (b0 == b1) m0 &= m1;
    switch (op) { /* el compilador hace un bucle para cada operador */
        case J2_OR: j2_componer_filas(d, s, x, y, y0, y1, b0, b1, m0, m1, J2_OR); break;
        case J2_AND: j2_componer_filas(d, s, x, y, y0, y1, b0, b1, m0, m1, J2_AND); break;
        case J2_XOR: j2_componer_filas(d, s, x, y, y0, y1, b0, b1, m0, m1, J2_XOR); break;
        case J2_XNOR: j2_componer_filas(d, s, x, y, y0, y1, b0, b1, m0, m1, J2_XNOR); break;
        default: j2_componer_filas(d, s, x, y, y0, y1, b0, b1, m0, m1, J2_REPLACE); break;
    }
    return true;
}

/* La columna de s que empieza en x, de w x s->h (un símbolo de un mapa colectivo). */
static j2_bm *j2_recorte(j2_ctx *c, const j2_bm *s, int64_t x, int64_t w) {
    j2_bm *m = j2_bm_nuevo(c, w, s->h);
    if (m && !j2_componer(c, m, s, -x, 0, J2_REPLACE)) {
        j2_soltar(c, m);
        m = NULL;
    }
    return m;
}

/* ==================== Lectura de bytes y de bits ==================== */

typedef struct j2_bits {
    const uint8_t *p;
    size_t n;
    size_t pos;  /* en bits */
    bool fuera;  /* se ha pedido algo más allá del final */
} j2_bits;

static uint32_t j2_leer(j2_bits *b, int n) {
    uint32_t v = 0;
    while (n-- > 0) {
        const size_t i = b->pos >> 3;
        if (i >= b->n) {
            b->fuera = true;
            return 0;
        }
        v = (v << 1) | ((b->p[i] >> (7 - (b->pos & 7))) & 1u);
        b->pos++;
    }
    return v;
}

static void j2_alinear(j2_bits *b) { b->pos = (b->pos + 7u) & ~(size_t)7u; }
static size_t j2_byte(const j2_bits *b) { return b->pos >> 3 < b->n ? b->pos >> 3 : b->n; }

static void j2_saltar(j2_bits *b, size_t bytes) {
    const size_t i = j2_byte(b);
    if (bytes > b->n - i) b->fuera = true;
    b->pos = (bytes > b->n - i ? b->n : i + bytes) * 8u;
}

/* ==================== Huffman (anexo B) ==================== */

enum { J2_NORMAL, J2_INFERIOR, J2_OOB };

typedef struct j2_linea {
    uint8_t pre, rango, tipo;
    int32_t bajo;
} j2_linea;

typedef struct j2_huff {
    int n;
    j2_linea *lin;        /* las de prefijo no vacío, por orden de código */
    uint64_t primero[33]; /* primer código de cada longitud, cuántos hay y su primera línea */
    uint32_t cuantos[33], indice[33];
} j2_huff;

#define N J2_NORMAL
#define I J2_INFERIOR
#define O J2_OOB
static const j2_linea j2_b1[] = {{1, 4, N, 0}, {2, 8, N, 16}, {3, 16, N, 272}, {3, 32, N, 65808}};
static const j2_linea j2_b2[] = {{1, 0, N, 0}, {2, 0, N, 1}, {3, 0, N, 2}, {4, 3, N, 3}, {5, 6, N, 11}, {6, 32, N, 75},
                                 {6, 0, O, 0}};
static const j2_linea j2_b3[] = {{8, 8, N, -256}, {1, 0, N, 0}, {2, 0, N, 1}, {3, 0, N, 2}, {4, 3, N, 3}, {5, 6, N, 11},
                                 {8, 32, I, -257}, {7, 32, N, 75}, {6, 0, O, 0}};
static const j2_linea j2_b4[] = {{1, 0, N, 1}, {2, 0, N, 2}, {3, 0, N, 3}, {4, 3, N, 4}, {5, 6, N, 12}, {5, 32, N, 76}};
static const j2_linea j2_b5[] = {{7, 8, N, -255}, {1, 0, N, 1}, {2, 0, N, 2}, {3, 0, N, 3}, {4, 3, N, 4}, {5, 6, N, 12},
                                 {7, 32, I, -256}, {6, 32, N, 76}};
static const j2_linea j2_b6[] = {{5, 10, N, -2048}, {4, 9, N, -1024}, {4, 8, N, -512}, {4, 7, N, -256}, {5, 6, N, -128},
                                 {5, 5, N, -64}, {4, 5, N, -32}, {2, 7, N, 0}, {3, 7, N, 128}, {3, 8, N, 256},
                                 {4, 9, N, 512}, {4, 10, N, 1024}, {6, 32, I, -2049}, {6, 32, N, 2048}};
static const j2_linea j2_b7[] = {{4, 9, N, -1024}, {3, 8, N, -512}, {4, 7, N, -256}, {5, 6, N, -128}, {5, 5, N, -64},
                                 {4, 5, N, -32}, {4, 5, N, 0}, {5, 5, N, 32}, {5, 6, N, 64}, {4, 7, N, 128},
                                 {3, 8, N, 256}, {3, 9, N, 512}, {3, 10, N, 1024}, {5, 32, I, -1025}, {5, 32, N, 2048}};
static const j2_linea j2_b8[] = {{8, 3, N, -15}, {9, 1, N, -7}, {8, 1, N, -5}, {9, 0, N, -3}, {7, 0, N, -2},
                                 {4, 0, N, -1}, {2, 1, N, 0}, {5, 0, N, 2}, {6, 0, N, 3}, {3, 4, N, 4}, {6, 1, N, 20},
                                 {4, 4, N, 22}, {4, 5, N, 38}, {5, 6, N, 70}, {5, 7, N, 134}, {6, 7, N, 262},
                                 {7, 8, N, 390}, {6, 10, N, 646}, {9, 32, I, -16}, {9, 32, N, 1670}, {2, 0, O, 0}};
static const j2_linea j2_b9[] = {{8, 4, N, -31}, {9, 2, N, -15}, {8, 2, N, -11}, {9, 1, N, -7}, {7, 1, N, -5},
                                 {4, 1, N, -3}, {3, 1, N, -1}, {3, 1, N, 1}, {5, 1, N, 3}, {6, 1, N, 5}, {3, 5, N, 7},
                                 {6, 2, N, 39}, {4, 5, N, 43}, {4, 6, N, 75}, {5, 7, N, 139}, {5, 8, N, 267},
                                 {6, 8, N, 523}, {7, 9, N, 779}, {6, 11, N, 1291}, {9, 32, I, -32}, {9, 32, N, 3339},
                                 {2, 0, O, 0}};
static const j2_linea j2_b10[] = {{7, 4, N, -21}, {8, 0, N, -5}, {7, 0, N, -4}, {5, 0, N, -3}, {2, 2, N, -2},
                                  {5, 0, N, 2}, {6, 0, N, 3}, {7, 0, N, 4}, {8, 0, N, 5}, {2, 6, N, 6}, {5, 5, N, 70},
                                  {6, 5, N, 102}, {6, 6, N, 134}, {6, 7, N, 198}, {6, 8, N, 326}, {6, 9, N, 582},
                                  {6, 10, N, 1094}, {7, 11, N, 2118}, {8, 32, I, -22}, {8, 32, N, 4166}, {2, 0, O, 0}};
static const j2_linea j2_b11[] = {{1, 0, N, 1}, {2, 1, N, 2}, {4, 0, N, 4}, {4, 1, N, 5}, {5, 1, N, 7}, {5, 2, N, 9},
                                  {6, 2, N, 13}, {7, 2, N, 17}, {7, 3, N, 21}, {7, 4, N, 29}, {7, 5, N, 45},
                                  {7, 6, N, 77}, {7, 32, N, 141}};
static const j2_linea j2_b12[] = {{1, 0, N, 1}, {2, 0, N, 2}, {3, 1, N, 3}, {5, 0, N, 5}, {5, 1, N, 6}, {6, 1, N, 8},
                                  {7, 0, N, 10}, {7, 1, N, 11}, {7, 2, N, 13}, {7, 3, N, 17}, {7, 4, N, 25},
                                  {8, 5, N, 41}, {8, 32, N, 73}};
static const j2_linea j2_b13[] = {{1, 0, N, 1}, {3, 0, N, 2}, {4, 0, N, 3}, {5, 0, N, 4}, {4, 1, N, 5}, {3, 3, N, 7},
                                  {6, 1, N, 15}, {6, 2, N, 17}, {6, 3, N, 21}, {6, 4, N, 29}, {6, 5, N, 45},
                                  {7, 6, N, 77}, {7, 32, N, 141}};
static const j2_linea j2_b14[] = {{3, 0, N, -2}, {3, 0, N, -1}, {1, 0, N, 0}, {3, 0, N, 1}, {3, 0, N, 2}};
static const j2_linea j2_b15[] = {{7, 4, N, -24}, {6, 2, N, -8}, {5, 1, N, -4}, {4, 0, N, -2}, {3, 0, N, -1},
                                  {1, 0, N, 0}, {3, 0, N, 1}, {4, 0, N, 2}, {5, 1, N, 3}, {6, 2, N, 5}, {7, 4, N, 9},
                                  {7, 32, I, -25}, {7, 32, N, 25}};
#undef N
#undef I
#undef O

#define J2_TABLA(t) {t, (int)(sizeof(t) / sizeof((t)[0]))}
static const struct { const j2_linea *lin; int n; } j2_normas[16] = {
    {NULL, 0}, J2_TABLA(j2_b1), J2_TABLA(j2_b2), J2_TABLA(j2_b3), J2_TABLA(j2_b4), J2_TABLA(j2_b5), J2_TABLA(j2_b6),
    J2_TABLA(j2_b7), J2_TABLA(j2_b8), J2_TABLA(j2_b9), J2_TABLA(j2_b10), J2_TABLA(j2_b11), J2_TABLA(j2_b12),
    J2_TABLA(j2_b13), J2_TABLA(j2_b14), J2_TABLA(j2_b15)};

static void j2_huff_libre(j2_ctx *c, j2_huff *h) {
    j2_soltar(c, h->lin);
    memset(h, 0, sizeof(*h));
}

/* Asigna los códigos (B.3): por longitud y, en cada una, por orden de línea. */
static bool j2_huff_hacer(j2_ctx *c, j2_huff *h, const j2_linea *l, int n) {
    memset(h, 0, sizeof(*h));
    for (int i = 0; i < n; i++) {
        if (l[i].pre > 32) return false;
        if (l[i].pre) h->cuantos[l[i].pre]++;
    }
    uint32_t k = 0, sig[33];
    for (int i = 1; i <= 32; i++) {
        h->primero[i] = (h->primero[i - 1] + h->cuantos[i - 1]) * 2u;
        h->indice[i] = sig[i] = k;
        k += h->cuantos[i];
    }
    h->lin = (j2_linea *)j2_pedir(c, k, sizeof(j2_linea));
    if (!h->lin) return false;
    h->n = (int)k;
    for (int i = 0; i < n; i++)
        if (l[i].pre) h->lin[sig[l[i].pre]++] = l[i];
    return true;
}

/* Las líneas de un código cuyas entradas son 0..n-1 con esas longitudes de prefijo (símbolos, códigos de racha). */
static bool j2_huff_longitudes(j2_ctx *c, j2_huff *h, const uint8_t *lon, int n) {
    j2_linea *l = (j2_linea *)j2_pedir(c, (size_t)n, sizeof(j2_linea));
    if (!l || !j2_gasta(c, n)) {
        j2_soltar(c, l);
        return false;
    }
    for (int i = 0; i < n; i++) l[i] = (j2_linea){lon[i], 0, J2_NORMAL, i};
    const bool ok = j2_huff_hacer(c, h, l, n);
    j2_soltar(c, l);
    return ok;
}

static int32_t j2_i32(int64_t v) { return v > INT32_MAX ? INT32_MAX : v < INT32_MIN ? INT32_MIN : (int32_t)v; }

/* Un valor: 1; fuera de banda (OOB): 0; error: -1. */
static int j2_huff_leer(const j2_huff *h, j2_bits *b, int32_t *v) {
    uint64_t cod = 0;
    *v = 0;
    for (int n = 1; n <= 32; n++) {
        cod = (cod << 1) | j2_leer(b, 1);
        if (b->fuera) return -1;
        if (cod >= h->primero[n] && cod - h->primero[n] < h->cuantos[n]) {
            const j2_linea *l = &h->lin[h->indice[n] + (uint32_t)(cod - h->primero[n])];
            if (l->tipo == J2_OOB) return 0;
            const int64_t d = (int64_t)j2_leer(b, l->rango);
            if (b->fuera) return -1;
            *v = j2_i32(l->tipo == J2_INFERIOR ? (int64_t)l->bajo - d : (int64_t)l->bajo + d);
            return 1;
        }
    }
    return -1;
}

/* ==================== Enteros aritméticos (anexo A) ==================== */

typedef struct j2_ent {
    uint8_t cx[512];
} j2_ent;

/* Como j2_huff_leer, sin errores. */
static int j2_ent_leer(mq_dec *m, j2_ent *e, int32_t *v) {
    static const struct { uint8_t bits; int32_t mas; } rama[6] = {{2, 0}, {4, 4}, {6, 20}, {8, 84}, {12, 340}, {32, 4436}};
    uint32_t prev = 1;
#define J2_BIT(d) do { d = mq_bit(m, &e->cx[prev]); \
                       prev = prev < 256u ? (prev << 1) | d : ((((prev << 1) | d) & 511u) | 256u); } while (0)
    uint32_t s, d;
    J2_BIT(s);
    int r = 0;
    for (; r < 5; r++) {
        J2_BIT(d);
        if (!d) break;
    }
    uint32_t x = 0;
    for (int i = 0; i < rama[r].bits; i++) {
        J2_BIT(d);
        x = (x << 1) | d;
    }
#undef J2_BIT
    const int64_t val = (int64_t)x + rama[r].mas;
    *v = j2_i32(s ? -val : val);
    return !(s && val == 0);
}

/* IAID (A.3): cx tiene 2^bits contextos. */
static uint32_t j2_id_leer(mq_dec *m, uint8_t *cx, int bits) {
    uint32_t prev = 1;
    for (int i = 0; i < bits; i++) prev = (prev << 1) | mq_bit(m, &cx[prev]);
    return prev - (1u << bits);
}

/* ==================== Región genérica (6.2) ==================== */

/* Un contexto junta, de izquierda a derecha y de arriba abajo, n2 píxeles de la fila y - 2, n1 de la y - 1 y n0 de la
 * actual; los adaptativos, en su sitio de la norma, van dentro. a2 y a1: hasta qué x + a llegan las de arriba. */
typedef struct j2_plantilla {
    uint8_t n2, a2, n1, a1, n0, nat;
    uint16_t sltp;       /* contexto de la predicción típica */
    uint8_t bit[4];      /* bit del contexto de cada píxel adaptativo */
    int16_t at[8];       /* y su sitio de la norma */
} j2_plantilla;

static const j2_plantilla j2_gen[4] = {
    {5, 2, 7, 3, 4, 4, 0x9B25, {4, 10, 11, 15}, {3, -1, -3, -1, 2, -2, -2, -2}},
    {4, 2, 6, 3, 3, 1, 0x0795, {3}, {3, -1}},
    {3, 1, 5, 2, 2, 1, 0x00E5, {2}, {2, -1}},
    {0, 0, 6, 2, 4, 1, 0x0195, {4}, {2, -1}},
};

/* Los píxeles adaptativos de un segmento: van en un byte cada coordenada, pero el de un diccionario de patrones llega a
 * x - 255 (tabla 27). */
static void j2_leer_at(int16_t *at, const uint8_t *p, size_t n) {
    for (size_t i = 0; i < n; i++) at[i] = (int8_t)p[i];
}

static inline size_t j2_gen_contextos(int t) { return (size_t)1 << (t == 0 ? 16 : t == 1 ? 13 : 10); }

/* Una fila. Con salto (skip), los píxeles que marca valen 0 y no se leen. */
static inline void j2_gen_fila(mq_dec *mq, uint8_t *cx, const j2_plantilla *pl, const j2_bm *m, int y, uint8_t *f,
                               const uint8_t *f1, const uint8_t *f2, const int16_t *at, bool norma, const j2_bm *salto) {
    const int n2 = pl->n2, a2 = pl->a2, n1 = pl->n1, a1 = pl->a1, n0 = pl->n0;
    const uint32_t k2 = (1u << n2) - 1u, k1 = (1u << n1) - 1u, k0 = (1u << n0) - 1u;
    uint32_t r2 = 0, r1 = 0, r0 = 0, quita = 0;
#define J2_EN(fila, x) (((fila)[(x) >> 3] >> (7 - ((x) & 7))) & 1u)
    for (int x = 0; x < a2; x++) r2 = (r2 << 1) | J2_EN(f2, x);
    for (int x = 0; x < a1; x++) r1 = (r1 << 1) | J2_EN(f1, x);
    for (int i = 0; !norma && i < pl->nat; i++) quita |= 1u << pl->bit[i];
    for (int x = 0; x < m->w; x++) {
        if (n2) r2 = ((r2 << 1) | J2_EN(f2, x + a2)) & k2;
        r1 = ((r1 << 1) | J2_EN(f1, x + a1)) & k1;
        uint32_t d = 0;
        if (!salto || !j2_px(salto, x, y)) {
            uint32_t k = (r2 << (n1 + n0)) | (r1 << n0) | r0;
            if (!norma) {
                k &= ~quita;
                for (int i = 0; i < pl->nat; i++) k |= j2_px(m, x + at[2 * i], y + at[2 * i + 1]) << pl->bit[i];
            }
            d = mq_bit(mq, &cx[k]);
            f[x >> 3] |= (uint8_t)(d << (7 - (x & 7)));
        }
        r0 = ((r0 << 1) | d) & k0;
    }
#undef J2_EN
}

/* Lo mismo con los adaptativos en su sitio y sin salto, que es lo corriente. El contexto entero va en k y entra un píxel
 * de cada fila de arriba por vez. Mientras A no baje de 0x8000 y C no caiga en el intervalo del menos probable, sale el
 * más probable y solo cambian A y C, que van aparte. Y con el contexto a cero, blanco lo más probable y blanco también lo
 * que viene por arriba, de cada píxel solo queda restar Qe a los dos: se restan de una vez los que quepan.
 * El píxel entra en k con un salto y no con una cuenta (J2_SALTO: que el compilador no lo vuelva a juntar): casi siempre se
 * acierta, y el siguiente no tiene que esperar a que se lea el contexto de este. */
#define J2_SALTO(x) __asm__ volatile("" : "+r"(x))
static inline void j2_gen_norma(mq_dec *mq, uint8_t *cx, const j2_plantilla *pl, const j2_bm *m, uint8_t *f,
                                const uint8_t *f1, const uint8_t *f2) {
    const int s1 = pl->n0, s2 = pl->n0 + pl->n1, enteros = m->w >> 3;
    const uint32_t entra1 = 1u << s1, entra2 = pl->n2 ? 1u << s2 : 0u;
    const uint32_t queda = ((1u << (s2 + pl->n2)) - 1u) & ~(1u | 1u << s1 | 1u << s2);
    uint32_t a = mq->a, c = mq->c, k = (uint32_t)(f1[0] >> (7 - pl->a1)) << s1;
    if (pl->n2) k |= (uint32_t)(f2[0] >> (7 - pl->a2)) << s2;
    size_t limpio = 0; /* hasta qué byte están a cero las dos filas de arriba, desde el último en que se miró */
    for (int b = 0; b * 8 < m->w; b++) {
        if (k == 0 && b < enteros && !(cx[0] & 1u)) {
            if (limpio <= (size_t)b) {
                uint64_t v1, v2;
                for (limpio = (size_t)b; limpio + 8 <= m->paso; limpio += 8) {
                    memcpy(&v1, f1 + limpio, 8);
                    memcpy(&v2, f2 + limpio, 8);
                    if (v1 | v2) break;
                }
                while (limpio < m->paso && !(f1[limpio] | f2[limpio])) limpio++;
            }
            const uint32_t qe = mq_tabla[cx[0]].qe, ha = a - 0x8000u, hc = c >> 16;
            const int caben = (int)((ha < hc ? ha : hc) / qe >> 3);
            int n = (int)limpio - 1 - b; /* el byte siguiente también a cero: de él ya se ha visto algo */
            if (n > enteros - b) n = enteros - b;
            if (n > caben) n = caben;
            if (n > 0) {
                const uint32_t quita = 8u * (uint32_t)n * qe;
                a -= quita;
                c -= quita << 16;
                b += n;
                if (b * 8 >= m->w) break;
            }
        }
        const int n = m->w - b * 8 < 8 ? m->w - b * 8 : 8;
        const uint32_t v1 = (uint32_t)(f1[b] << 8 | f1[b + 1]) << (9 + pl->a1);
        const uint32_t v2 = (uint32_t)(f2[b] << 8 | f2[b + 1]) << (9 + pl->a2);
        uint32_t o = 0;
        for (int i = 0; i < n; i++) {
            const uint32_t antes = k, e = cx[k], qe = mq_tabla[e].qe;
            k = (k << 1 & queda) | (v1 >> (23 - i - s1) & entra1) | (v2 >> (23 - i - s2) & entra2);
            o <<= 1;
            if (__builtin_expect(c >> 16 >= qe && a - qe >= 0x8000u, 1)) {
                a -= qe;
                c -= qe << 16;
                if (e & 1u) {
                    J2_SALTO(o);
                    o |= 1u;
                    k |= 1u;
                }
            } else {
                mq->a = a;
                mq->c = c;
                const uint32_t d = mq_bit(mq, &cx[antes]);
                a = mq->a;
                c = mq->c;
                o |= d;
                k |= d;
            }
        }
        f[b] = (uint8_t)(o << (8 - n));
    }
    mq->a = a;
    mq->c = c;
}

/* Descodifica en m (a cero). false si se acaba el trabajo: quedan las filas hechas. */
static bool j2_generica(j2_ctx *c, mq_dec *mq, uint8_t *cx, int t, bool tpgd, const int16_t *at, const j2_bm *salto,
                        j2_bm *m) {
    const j2_plantilla *pl = &j2_gen[t];
    const bool norma = memcmp(at, pl->at, 2u * pl->nat * sizeof(*at)) == 0;
    uint8_t *cero = (uint8_t *)j2_pedir(c, m->paso, 1);
    if (!cero) return false;
    uint32_t ltp = 0;
    bool ok = true;
    for (int y = 0; y < m->h; y++) {
        if (!j2_gasta(c, m->w + 8)) {
            ok = false;
            break;
        }
        uint8_t *f = m->b + (size_t)y * m->paso;
        const uint8_t *f1 = y > 0 ? f - m->paso : cero, *f2 = y > 1 ? f - 2 * m->paso : cero;
        if (tpgd) {
            ltp ^= mq_bit(mq, &cx[pl->sltp]);
            if (ltp) {
                memcpy(f, f1, m->paso);
                continue;
            }
        }
        if (norma && !salto) { /* lo corriente: el compilador hace un bucle para cada plantilla */
            switch (t) {
                case 0: j2_gen_norma(mq, cx, &j2_gen[0], m, f, f1, f2); break;
                case 1: j2_gen_norma(mq, cx, &j2_gen[1], m, f, f1, f2); break;
                case 2: j2_gen_norma(mq, cx, &j2_gen[2], m, f, f1, f2); break;
                default: j2_gen_norma(mq, cx, &j2_gen[3], m, f, f1, f2); break;
            }
        } else {
            j2_gen_fila(mq, cx, pl, m, y, f, f1, f2, at, norma, salto);
        }
    }
    j2_soltar(c, cero);
    return ok;
}

/* MMR en m (a cero): devuelve los bytes que ocupaba. */
static size_t j2_mmr(j2_ctx *c, const uint8_t *p, size_t n, j2_bm *m) {
    if (!j2_gasta(c, (int64_t)m->h * ((m->w >> 3) + 8))) return n;
    return bp_fax_t6(p, n, m->w, m->h, m->b, m->paso);
}

/* ==================== Refinamiento (6.3) ==================== */

static inline size_t j2_ref_contextos(int t) { return (size_t)1 << (t == 0 ? 13 : 10); }

/* m (a cero) a partir de ref desplazado (dx, dy). at: el píxel adaptativo de m y el de ref (plantilla 0). */
static bool j2_refinar(j2_ctx *c, mq_dec *mq, uint8_t *cx, int t, bool tpgr, const int8_t *at, const j2_bm *ref,
                       int64_t dx, int64_t dy, j2_bm *m) {
    const bool norma = t == 1 || (at[0] == -1 && at[1] == -1 && at[2] == -1 && at[3] == -1);
    uint32_t ltp = 0;
    for (int y = 0; y < m->h; y++) {
        if (!j2_gasta(c, 2 * (int64_t)m->w + 8)) return false;
        if (tpgr) ltp ^= mq_bit(mq, &cx[t == 0 ? 0x100 : 0x080]);
        const int64_t ry = y - dy;
        uint8_t *f = m->b + (size_t)y * m->paso;
        /* Ventanas de tres píxeles, x - 1 a x + 1: la fila de arriba de m y las tres de ref. */
        uint32_t w1 = j2_px(m, 0, y - 1);
        uint32_t ra = (j2_px(ref, -1 - dx, ry - 1) << 1) | j2_px(ref, -dx, ry - 1);
        uint32_t rb = (j2_px(ref, -1 - dx, ry) << 1) | j2_px(ref, -dx, ry);
        uint32_t rc = (j2_px(ref, -1 - dx, ry + 1) << 1) | j2_px(ref, -dx, ry + 1);
        uint32_t d = 0;
        for (int x = 0; x < m->w; x++) {
            const int64_t rx = x - dx;
            w1 = ((w1 << 1) | j2_px(m, x + 1, y - 1)) & 7u;
            ra = ((ra << 1) | j2_px(ref, rx + 1, ry - 1)) & 7u;
            rb = ((rb << 1) | j2_px(ref, rx + 1, ry)) & 7u;
            rc = ((rc << 1) | j2_px(ref, rx + 1, ry + 1)) & 7u;
            if (ltp && ra == rb && rb == rc && (ra == 0 || ra == 7)) {
                d = ra & 1u;
            } else {
                uint32_t k;
                if (t == 0) {
                    k = d | (w1 << 1) | (rc << 4) | (rb << 7) | (ra << 10);
                    if (!norma) {
                        k = (k & ~0x1008u) | (j2_px(m, x + at[0], y + at[1]) << 3) |
                            (j2_px(ref, rx + at[2], ry + at[3]) << 12);
                    }
                } else {
                    k = d | (w1 << 1) | ((rc & 3u) << 4) | (rb << 6) | (((ra >> 1) & 1u) << 9);
                }
                d = mq_bit(mq, &cx[k]);
            }
            f[x >> 3] |= (uint8_t)(d << (7 - (x & 7)));
        }
    }
    return true;
}

/* ==================== Segmentos ==================== */

typedef struct j2_dic { /* diccionario de símbolos o de patrones */
    j2_bm **sim;        /* los que exporta: propios o de otro diccionario */
    int n;
    j2_bm **propios;
    int n_propios;
    uint8_t *gb, *gr;   /* contextos que conserva para otro diccionario, o NULL */
    int plantilla, plantilla_ref;
    int16_t at[8];
    int8_t rat[4];
} j2_dic;

typedef struct j2_seg {
    uint32_t num;
    int tipo;
    j2_dic *dic;
    j2_bm *region;      /* región intermedia */
    j2_huff *tabla;     /* de Huffman, propia */
} j2_seg;

typedef struct j2_cab { /* cabecera de un segmento */
    uint32_t num;
    int tipo;
    size_t n_ref;
    const uint8_t *ref;
    int ref_bytes;
    uint32_t largo;
} j2_cab;

typedef struct j2 {
    j2_ctx c;
    int w, h;           /* de la imagen del PDF */
    j2_bm *pag;
    j2_seg *seg;
    size_t n_seg, cap_seg;
} j2;

static uint32_t j2_be(const uint8_t *p, int n) {
    uint32_t v = 0;
    while (n-- > 0) v = (v << 8) | *p++;
    return v;
}

static const j2_seg *j2_buscar(j2 *j, const j2_cab *cab, size_t i) {
    const uint32_t num = j2_be(cab->ref + i * (size_t)cab->ref_bytes, cab->ref_bytes);
    if (!j2_gasta(&j->c, 1 + (int64_t)(j->n_seg >> 2))) return NULL;
    for (size_t k = j->n_seg; k-- > 0;)
        if (j->seg[k].num == num) return &j->seg[k];
    return NULL;
}

static void j2_dic_libre(j2_ctx *c, j2_dic *d) {
    if (!d) return;
    for (int i = 0; i < d->n_propios; i++) j2_soltar(c, d->propios[i]);
    j2_soltar(c, d->propios);
    j2_soltar(c, d->sim);
    j2_soltar(c, d->gb);
    j2_soltar(c, d->gr);
    j2_soltar(c, d);
}

static void j2_seg_libre(j2_ctx *c, j2_seg *s) {
    j2_dic_libre(c, s->dic);
    j2_soltar(c, s->region);
    if (s->tabla) j2_huff_libre(c, s->tabla);
    j2_soltar(c, s->tabla);
}

/* Guarda el resultado de un segmento (se queda con lo que lleva dentro). */
static void j2_guardar(j2 *j, const j2_cab *cab, j2_seg s) {
    if (j->n_seg == j->cap_seg) {
        const size_t cap = j->cap_seg ? j->cap_seg * 2 : 16;
        j2_seg *n = (j2_seg *)j2_pedir(&j->c, cap, sizeof(*n));
        if (!n) {
            j2_seg_libre(&j->c, &s);
            return;
        }
        if (j->n_seg > 0) memcpy(n, j->seg, j->n_seg * sizeof(*n));
        j2_soltar(&j->c, j->seg);
        j->seg = n;
        j->cap_seg = cap;
    }
    s.num = cab->num;
    s.tipo = cab->tipo;
    j->seg[j->n_seg++] = s;
}

/* Los símbolos de los diccionarios que cita el segmento, en orden. false si son demasiados o no hay memoria. */
static bool j2_simbolos(j2 *j, const j2_cab *cab, size_t sitio_mas, j2_bm ***sim, uint32_t *n) {
    size_t total = 0;
    *sim = NULL;
    *n = 0;
    for (int vuelta = 0; vuelta < 2; vuelta++) {
        size_t k = 0;
        for (size_t i = 0; i < cab->n_ref; i++) {
            const j2_seg *s = j2_buscar(j, cab, i);
            if (j->c.trabajo <= 0) return false;
            if (!s || s->tipo != 0 || !s->dic) continue;
            if (vuelta && s->dic->n > 0) memcpy(*sim + k, s->dic->sim, (size_t)s->dic->n * sizeof(j2_bm *));
            k += (size_t)s->dic->n;
            if (k > J2_MAX_SIMBOLOS) return false;
        }
        if (!vuelta) {
            total = k;
            if (!j2_gasta(&j->c, (int64_t)((total + sitio_mas) >> 2) + 1)) return false;
            *sim = (j2_bm **)j2_pedir(&j->c, total + sitio_mas, sizeof(j2_bm *));
            if (!*sim) return false;
        }
    }
    *n = (uint32_t)total;
    return true;
}

/* La tabla de un campo: la de la norma, o la siguiente de las que cita el segmento. */
static const j2_huff *j2_tabla(j2 *j, const j2_cab *cab, j2_huff *norma, int cual, size_t *sig) {
    if (cual > 0) {
        if (!norma[cual].lin && !j2_huff_hacer(&j->c, &norma[cual], j2_normas[cual].lin, j2_normas[cual].n)) return NULL;
        return &norma[cual];
    }
    while (*sig < cab->n_ref) {
        const j2_seg *s = j2_buscar(j, cab, (*sig)++);
        if (s && s->tipo == 53) return s->tabla;
        if (j->c.trabajo <= 0) break;
    }
    return NULL;
}

static int j2_log2_techo(uint32_t n) {
    int b = 0;
    while (b < 32 && ((uint64_t)1 << b) < n) b++;
    return b;
}

/* ==================== Texto (6.4) ==================== */

typedef struct j2_texto {
    bool huff, refina, transpuesto, negro;
    int log_tiras, esquina, op, sep;
    int plantilla_ref;
    int8_t rat[4];
    uint32_t instancias;
    j2_bm **sim;
    uint32_t n_sim;
    int bits_id;
    const j2_huff *ids, *fs, *ds, *dt, *rdw, *rdh, *rdx, *rdy, *rsize;
} j2_texto;

typedef struct j2_texto_cx { /* contextos de una región de texto */
    j2_ent dt, fs, ds, it, ri, rdw, rdh, rdx, rdy;
    uint8_t *id;
} j2_texto_cx;

/* Un entero de la región: por Huffman si la hay, o aritmético. */
static int j2_valor(const j2_huff *h, j2_bits *b, mq_dec *mq, j2_ent *e, int32_t *v) {
    return h ? j2_huff_leer(h, b, v) : j2_ent_leer(mq, e, v);
}

/* Refina ref en un mapa de w x h; con Huffman, los datos son los siguientes tam bytes de b. */
static j2_bm *j2_refinado(j2_ctx *c, bool huff, j2_bits *b, size_t tam, mq_dec *mq, uint8_t *gr, int plantilla,
                          const int8_t *rat, const j2_bm *ref, int64_t w, int64_t h, int64_t dx, int64_t dy) {
    j2_bm *m = j2_bm_nuevo(c, w, h);
    if (!m) return NULL;
    mq_dec propio;
    if (huff) {
        const size_t i = j2_byte(b);
        mq_iniciar(&propio, b->p + i, tam < b->n - i ? tam : b->n - i);
        j2_saltar(b, tam);
        mq = &propio;
    }
    j2_refinar(c, mq, gr, plantilla, false, rat, ref, dx, dy, m);
    return m;
}

/* Dibuja las instancias en reg. false si los datos se rompen antes de acabar. */
static bool j2_texto_dibujar(j2_ctx *c, const j2_texto *t, j2_bits *b, mq_dec *mq, j2_texto_cx *cx, uint8_t *gr,
                             j2_bm *reg) {
    enum { ABAJO_IZQ, ARRIBA_IZQ, ABAJO_DER, ARRIBA_DER };
    const int e = t->esquina;
    const bool derecha = e == ABAJO_DER || e == ARRIBA_DER, abajo = e == ABAJO_IZQ || e == ABAJO_DER;
    const bool antes = t->transpuesto ? abajo : derecha; /* s avanza el lado del símbolo antes de ponerlo, o después */
    int32_t v;
    if (t->negro) j2_llenar(c, reg);
    if (j2_valor(t->dt, b, mq, &cx->dt, &v) != 1) return false;
    int64_t tira = -((int64_t)v * (1 << t->log_tiras)), s_ini = 0;
    uint32_t hechas = 0;
    while (hechas < t->instancias) {
        if (!j2_gasta(c, 32) || j2_valor(t->dt, b, mq, &cx->dt, &v) != 1) return false;
        tira += (int64_t)v * (1 << t->log_tiras);
        int64_t s = 0;
        for (bool primera = true;; primera = false) {
            if (!j2_gasta(c, 32)) return false;
            if (primera) {
                if (j2_valor(t->fs, b, mq, &cx->fs, &v) != 1) return false;
                s_ini += v;
                s = s_ini;
            } else {
                const int r = j2_valor(t->ds, b, mq, &cx->ds, &v);
                if (r < 0) return false;
                if (r == 0) break;
                s += (int64_t)v + t->sep;
            }
            if (hechas >= t->instancias) break; /* falta el OOB de la última tira */
            if (s > INT32_MAX || s < INT32_MIN || tira > INT32_MAX || tira < INT32_MIN) return false;
            int32_t en_tira = 0;
            if (t->log_tiras > 0) {
                if (t->huff) en_tira = (int32_t)j2_leer(b, t->log_tiras);
                else if (j2_ent_leer(mq, &cx->it, &en_tira) != 1) return false;
            }
            const int64_t ti = tira + en_tira;
            int32_t id;
            if (!t->huff) id = (int32_t)j2_id_leer(mq, cx->id, t->bits_id);
            else if (t->ids) { if (j2_huff_leer(t->ids, b, &id) != 1) return false; }
            else id = (int32_t)j2_leer(b, t->bits_id);
            if (t->huff && b->fuera) return false;
            int32_t ri = 0;
            if (t->refina) {
                if (t->huff) ri = (int32_t)j2_leer(b, 1);
                else if (j2_ent_leer(mq, &cx->ri, &ri) != 1) return false;
            }
            if (id < 0 || (uint32_t)id >= t->n_sim || !t->sim[id]) return false;
            const j2_bm *m = t->sim[id];
            j2_bm *nuevo = NULL;
            if (ri) {
                int32_t rdw, rdh, rdx, rdy, tam = 0;
                if (j2_valor(t->rdw, b, mq, &cx->rdw, &rdw) != 1 || j2_valor(t->rdh, b, mq, &cx->rdh, &rdh) != 1 ||
                    j2_valor(t->rdx, b, mq, &cx->rdx, &rdx) != 1 || j2_valor(t->rdy, b, mq, &cx->rdy, &rdy) != 1)
                    return false;
                if (t->huff) {
                    if (j2_huff_leer(t->rsize, b, &tam) != 1 || tam < 0) return false;
                    j2_alinear(b);
                }
                nuevo = j2_refinado(c, t->huff, b, (size_t)tam, mq, gr, t->plantilla_ref, t->rat, m,
                                    (int64_t)m->w + rdw, (int64_t)m->h + rdh, (int64_t)(rdw >> 1) + rdx,
                                    (int64_t)(rdh >> 1) + rdy);
                if (!nuevo) return false;
                m = nuevo;
            }
            const int64_t lado = (t->transpuesto ? m->h : m->w) - 1;
            if (antes) s += lado;
            const int64_t x = (t->transpuesto ? ti : s) - (derecha ? m->w - 1 : 0);
            const int64_t y = (t->transpuesto ? s : ti) - (abajo ? m->h - 1 : 0);
            const bool ok = j2_componer(c, reg, m, x, y, t->op);
            if (!antes) s += lado;
            j2_soltar(c, nuevo);
            if (!ok) return false;
            hechas++;
        }
    }
    return true;
}

/* ==================== Diccionario de símbolos (6.5 y 7.4.2) ==================== */

static j2_dic *j2_dic_simbolos(j2 *j, const j2_cab *cab, const uint8_t *p, size_t n) {
    j2_ctx *c = &j->c;
    if (n < 2) return NULL;
    const uint32_t fl = j2_be(p, 2);
    size_t i = 2;
    const bool huff = fl & 1u, agrega = fl & 2u;
    j2_dic *d = (j2_dic *)j2_pedir(c, 1, sizeof(*d));
    j2_texto_cx *tcx = (j2_texto_cx *)j2_pedir(c, 1, sizeof(*tcx));
    j2_ent *ent = (j2_ent *)j2_pedir(c, 5, sizeof(*ent)); /* IADH, IADW, IAEX, IAAI y uno libre */
    j2_huff norma[16];
    memset(norma, 0, sizeof(norma));
    j2_bm **sim = NULL;
    int32_t *anchos = NULL;
    uint32_t n_ent = 0, n_nuevos = 0;
    bool ok = false;
    if (!d || !tcx || !ent) goto fin;
    d->plantilla = (int)(fl >> 10) & 3;
    d->plantilla_ref = (int)(fl >> 12) & 1;
    if (!huff) {
        const size_t k = 2u * j2_gen[d->plantilla].nat;
        if (n - i < k) goto fin;
        j2_leer_at(d->at, p + i, k);
        i += k;
    }
    if (agrega && d->plantilla_ref == 0) {
        if (n - i < 4) goto fin;
        memcpy(d->rat, p + i, 4);
        i += 4;
    }
    if (n - i < 8) goto fin;
    n_nuevos = j2_be(p + i + 4, 4);
    const uint32_t n_exp = j2_be(p + i, 4);
    i += 8;
    if (n_nuevos > J2_MAX_SIMBOLOS || n_exp > 2 * J2_MAX_SIMBOLOS) goto fin;

    size_t sig = 0;
    const j2_huff *hdh = NULL, *hdw = NULL, *hbm = NULL, *hag = NULL, *b1 = NULL;
    if (huff) {
        const uint32_t dh = (fl >> 2) & 3u, dw = (fl >> 4) & 3u;
        hdh = j2_tabla(j, cab, norma, dh == 0 ? 4 : dh == 1 ? 5 : 0, &sig);
        hdw = j2_tabla(j, cab, norma, dw == 0 ? 2 : dw == 1 ? 3 : 0, &sig);
        hbm = j2_tabla(j, cab, norma, fl & 0x40u ? 0 : 1, &sig);
        hag = j2_tabla(j, cab, norma, fl & 0x80u ? 0 : 1, &sig);
        b1 = j2_tabla(j, cab, norma, 1, &sig);
        if (!hdh || !hdw || !hbm || !hag || !b1) goto fin;
    }
    if (!j2_simbolos(j, cab, n_nuevos, &sim, &n_ent)) goto fin;
    d->propios = (j2_bm **)j2_pedir(c, n_nuevos, sizeof(j2_bm *));
    anchos = (int32_t *)j2_pedir(c, n_nuevos, sizeof(int32_t));
    d->gb = (uint8_t *)j2_pedir(c, j2_gen_contextos(d->plantilla), 1);
    d->gr = (uint8_t *)j2_pedir(c, j2_ref_contextos(d->plantilla_ref), 1);
    const int bits_id = j2_log2_techo(n_ent + n_nuevos);
    tcx->id = (uint8_t *)j2_pedir(c, (size_t)1 << bits_id, 1);
    if (!d->propios || !anchos || !d->gb || !d->gr || !tcx->id) goto fin;
    if (fl & 0x100u) { /* sigue con los contextos del último diccionario que cita */
        for (size_t k = cab->n_ref; k-- > 0;) {
            const j2_seg *s = j2_buscar(j, cab, k);
            if (c->trabajo <= 0) goto fin;
            if (!s || s->tipo != 0 || !s->dic) continue;
            if (s->dic->gb && s->dic->plantilla == d->plantilla)
                memcpy(d->gb, s->dic->gb, j2_gen_contextos(d->plantilla));
            if (s->dic->gr && s->dic->plantilla_ref == d->plantilla_ref)
                memcpy(d->gr, s->dic->gr, j2_ref_contextos(d->plantilla_ref));
            break;
        }
    }

    j2_bits b = {p + i, n - i, 0, false};
    mq_dec mq;
    mq_iniciar(&mq, b.p, b.n);
    j2_texto t = {.huff = huff, .refina = true, .esquina = 1, .op = J2_OR, .plantilla_ref = d->plantilla_ref,
                  .sim = sim, .bits_id = bits_id};
    memcpy(t.rat, d->rat, 4);
    if (huff && agrega) {
        t.fs = j2_tabla(j, cab, norma, 6, &sig);
        t.ds = j2_tabla(j, cab, norma, 8, &sig);
        t.dt = j2_tabla(j, cab, norma, 11, &sig);
        t.rdw = t.rdh = t.rdx = t.rdy = j2_tabla(j, cab, norma, 15, &sig);
        t.rsize = b1;
        if (!t.fs || !t.ds || !t.dt || !t.rdw) goto fin;
        if (t.bits_id == 0) t.bits_id = 1;
    }

    int64_t alto = 0;
    uint32_t hechos = 0;
    while (hechos < n_nuevos) {
        int32_t v;
        if (!j2_gasta(c, 32) || j2_valor(hdh, &b, &mq, &ent[0], &v) != 1) goto fin;
        alto += v;
        if (alto < 0 || alto > J2_MAX_LADO) goto fin;
        int64_t ancho = 0, total = 0;
        const uint32_t primero = hechos;
        for (;;) {
            if (!j2_gasta(c, 32)) goto fin;
            const int r = j2_valor(hdw, &b, &mq, &ent[1], &v);
            if (r < 0) goto fin;
            if (r == 0) break;
            if (hechos >= n_nuevos) goto fin;
            ancho += v;
            total += ancho;
            if (ancho < 0 || total > J2_MAX_LADO) goto fin;
            j2_bm *m = NULL;
            if (huff && !agrega) {
                anchos[hechos++] = (int32_t)ancho;
                continue;
            }
            if (!agrega) {
                m = j2_bm_nuevo(c, ancho, alto);
                if (!m) goto fin;
                j2_generica(c, &mq, d->gb, d->plantilla, false, d->at, NULL, m);
            } else {
                int32_t veces;
                if (j2_valor(hag, &b, &mq, &ent[3], &veces) != 1 || veces < 0) goto fin;
                t.n_sim = n_ent + hechos;
                if (veces == 1) {
                    int32_t rdx, rdy, tam = 0;
                    const uint32_t id = huff ? j2_leer(&b, t.bits_id) : j2_id_leer(&mq, tcx->id, bits_id);
                    if (j2_valor(t.rdx, &b, &mq, &tcx->rdx, &rdx) != 1 || j2_valor(t.rdy, &b, &mq, &tcx->rdy, &rdy) != 1)
                        goto fin;
                    if (huff) {
                        if (j2_huff_leer(b1, &b, &tam) != 1 || tam < 0) goto fin;
                        j2_alinear(&b);
                    }
                    if (id >= t.n_sim || !sim[id]) goto fin;
                    m = j2_refinado(c, huff, &b, (size_t)tam, &mq, d->gr, d->plantilla_ref, d->rat, sim[id], ancho, alto,
                                    rdx, rdy);
                    if (!m) goto fin;
                } else {
                    m = j2_bm_nuevo(c, ancho, alto);
                    if (!m) goto fin;
                    t.instancias = (uint32_t)veces;
                    if (!j2_texto_dibujar(c, &t, &b, &mq, tcx, d->gr, m)) {
                        j2_soltar(c, m);
                        goto fin;
                    }
                }
            }
            d->propios[d->n_propios++] = sim[n_ent + hechos++] = m;
        }
        if (huff && !agrega) { /* la clase entera en un mapa colectivo */
            int32_t tam;
            if (j2_huff_leer(hbm, &b, &tam) != 1 || tam < 0) goto fin;
            j2_alinear(&b);
            j2_bm *m = j2_bm_nuevo(c, total, alto);
            if (!m) goto fin;
            const uint8_t *q = b.p + j2_byte(&b);
            const size_t queda = b.n - j2_byte(&b);
            if (tam == 0) {
                const size_t fila = ((size_t)total + 7u) / 8u;
                for (int y = 0; y < m->h && (size_t)(y + 1) * fila <= queda; y++) {
                    uint8_t *f = m->b + (size_t)y * m->paso;
                    memcpy(f, q + (size_t)y * fila, fila);
                    if (total & 7) f[fila - 1] &= (uint8_t)(0xFF00u >> (total & 7));
                }
                j2_saltar(&b, fila * (size_t)m->h);
            } else {
                j2_mmr(c, q, (size_t)tam < queda ? (size_t)tam : queda, m);
                j2_saltar(&b, (size_t)tam);
            }
            int64_t x = 0;
            for (uint32_t k = primero; k < hechos; k++) {
                j2_bm *s = j2_recorte(c, m, x, anchos[k]);
                if (!s) break;
                d->propios[d->n_propios++] = sim[n_ent + k] = s;
                x += anchos[k];
            }
            j2_soltar(c, m);
            if (c->trabajo <= 0) goto fin;
        }
    }

    /* Los que exporta (6.5.10): rachas de no y de sí, alternas. */
    d->sim = (j2_bm **)j2_pedir(c, (size_t)n_ent + n_nuevos, sizeof(j2_bm *));
    if (!d->sim) goto fin;
    bool si = false;
    int vacias = 0;
    for (uint32_t k = 0; k < n_ent + n_nuevos; si = !si) {
        int32_t v;
        if (!j2_gasta(c, 8) || j2_valor(b1, &b, &mq, &ent[2], &v) != 1 || v < 0 ||
            (uint32_t)v > n_ent + n_nuevos - k || !j2_gasta(c, v >> 2)) goto fin;
        vacias = v ? 0 : vacias + 1;
        if (vacias > 4) goto fin;
        for (; v > 0; v--, k++)
            if (si) d->sim[d->n++] = sim[k];
    }
    ok = true;
fin:
    if (d && !ok && d->n_propios > 0) { /* roto: vale lo que dio tiempo a leer */
        j2_soltar(c, d->sim);
        d->sim = sim;
        d->n = (int)(n_ent + n_nuevos);
        sim = NULL;
        ok = true;
    }
    for (int k = 0; k < 16; k++) j2_huff_libre(c, &norma[k]);
    if (tcx) j2_soltar(c, tcx->id);
    j2_soltar(c, tcx);
    j2_soltar(c, ent);
    j2_soltar(c, anchos);
    j2_soltar(c, sim);
    if (d && !(fl & 0x200u)) {
        j2_soltar(c, d->gb);
        j2_soltar(c, d->gr);
        d->gb = d->gr = NULL;
    }
    if (!ok) {
        j2_dic_libre(c, d);
        return NULL;
    }
    return d;
}

/* ==================== Regiones ==================== */

typedef struct j2_reg {
    int64_t w, h, x, y;
    int op;
} j2_reg;

static bool j2_reg_leer(const uint8_t *p, size_t n, j2_reg *r) {
    if (n < 17) return false;
    r->w = j2_be(p, 4);
    r->h = j2_be(p + 4, 4);
    r->x = (int32_t)j2_be(p + 8, 4);
    r->y = (int32_t)j2_be(p + 12, 4);
    r->op = p[16] & 7;
    if (r->op > J2_REPLACE) r->op = J2_OR;
    return true;
}

/* Longitudes de los códigos de los símbolos (7.4.3.1.7). */
static bool j2_leer_ids(j2_ctx *c, j2_bits *b, uint32_t n_sim, j2_huff *ids) {
    uint8_t rl[35];
    j2_huff rachas;
    for (int k = 0; k < 35; k++) rl[k] = (uint8_t)j2_leer(b, 4);
    if (b->fuera || !j2_huff_longitudes(c, &rachas, rl, 35)) return false;
    uint8_t *lon = (uint8_t *)j2_pedir(c, n_sim, 1);
    bool ok = lon && j2_gasta(c, n_sim);
    for (uint32_t k = 0; ok && k < n_sim;) {
        int32_t v;
        if (j2_huff_leer(&rachas, b, &v) != 1) {
            ok = false;
        } else if (v < 32) {
            lon[k++] = (uint8_t)v;
        } else {
            const uint8_t que = v == 32 && k > 0 ? lon[k - 1] : 0;
            uint32_t veces = v == 32 ? 3 + j2_leer(b, 2) : v == 33 ? 3 + j2_leer(b, 3) : 11 + j2_leer(b, 7);
            for (; veces > 0 && k < n_sim; veces--) lon[k++] = que;
        }
    }
    j2_alinear(b);
    ok = ok && !b->fuera && j2_huff_longitudes(c, ids, lon, (int)n_sim);
    j2_soltar(c, lon);
    j2_huff_libre(c, &rachas);
    return ok;
}

static j2_bm *j2_region_texto(j2 *j, const j2_cab *cab, const j2_reg *r, const uint8_t *p, size_t n) {
    if (n < 2) return NULL;
    const uint32_t fl = j2_be(p, 2);
    size_t i = 2;
    j2_texto t = {.huff = fl & 1u, .refina = fl & 2u, .log_tiras = (int)(fl >> 2) & 3, .esquina = (int)(fl >> 4) & 3,
                  .transpuesto = fl & 0x40u, .op = (int)(fl >> 7) & 3, .negro = fl & 0x200u,
                  .sep = (int)((fl >> 10) & 31u), .plantilla_ref = (int)(fl >> 15) & 1};
    if (t.sep > 15) t.sep -= 32;
    j2_huff norma[16], ids;
    memset(norma, 0, sizeof(norma));
    memset(&ids, 0, sizeof(ids));
    j2_texto_cx *cx = NULL;
    uint8_t *gr = NULL;
    j2_bm *m = NULL;
    if (t.huff) {
        if (n - i < 2) return NULL;
        const uint32_t h = j2_be(p + i, 2);
        i += 2;
        size_t sig = 0;
        static const uint8_t cual[7][4] = {{6, 7, 0, 0}, {8, 9, 10, 0}, {11, 12, 13, 0},
                                           {14, 15, 0, 0}, {14, 15, 0, 0}, {14, 15, 0, 0}, {14, 15, 0, 0}};
        const j2_huff **campo[7] = {&t.fs, &t.ds, &t.dt, &t.rdw, &t.rdh, &t.rdx, &t.rdy};
        for (int k = 0; k < 7; k++) {
            *campo[k] = j2_tabla(j, cab, norma, cual[k][(h >> (2 * k)) & 3u], &sig);
            if (!*campo[k]) goto fin;
        }
        t.rsize = j2_tabla(j, cab, norma, h & 0x4000u ? 0 : 1, &sig);
        if (!t.rsize) goto fin;
    }
    if (t.refina && t.plantilla_ref == 0) {
        if (n - i < 4) goto fin;
        memcpy(t.rat, p + i, 4);
        i += 4;
    }
    if (n - i < 4) goto fin;
    t.instancias = j2_be(p + i, 4);
    i += 4;
    if (!j2_simbolos(j, cab, 0, &t.sim, &t.n_sim)) goto fin;
    t.bits_id = j2_log2_techo(t.n_sim);
    cx = (j2_texto_cx *)j2_pedir(&j->c, 1, sizeof(*cx));
    gr = (uint8_t *)j2_pedir(&j->c, j2_ref_contextos(t.plantilla_ref), 1);
    if (cx) cx->id = (uint8_t *)j2_pedir(&j->c, (size_t)1 << t.bits_id, 1);
    if (!cx || !gr || !cx->id) goto fin;
    j2_bits b = {p + i, n - i, 0, false};
    mq_dec mq;
    if (t.huff) {
        if (!j2_leer_ids(&j->c, &b, t.n_sim, &ids)) goto fin;
        t.ids = &ids;
    }
    mq_iniciar(&mq, b.p, b.n);
    m = j2_bm_nuevo(&j->c, r->w, r->h);
    if (m) j2_texto_dibujar(&j->c, &t, &b, &mq, cx, gr, m);
fin:
    for (int k = 0; k < 16; k++) j2_huff_libre(&j->c, &norma[k]);
    j2_huff_libre(&j->c, &ids);
    if (cx) j2_soltar(&j->c, cx->id);
    j2_soltar(&j->c, cx);
    j2_soltar(&j->c, gr);
    j2_soltar(&j->c, t.sim);
    return m;
}

static j2_bm *j2_region_generica(j2 *j, const j2_reg *r, const uint8_t *p, size_t n) {
    if (n < 1) return NULL;
    const int fl = p[0], t = (fl >> 1) & 3;
    int16_t at[8] = {0};
    size_t i = 1;
    if (!(fl & 1)) {
        const size_t k = 2u * j2_gen[t].nat;
        if (n - i < k) return NULL;
        j2_leer_at(at, p + i, k);
        i += k;
    }
    j2_bm *m = j2_bm_nuevo(&j->c, r->w, r->h);
    if (!m) return NULL;
    if (fl & 1) {
        j2_mmr(&j->c, p + i, n - i, m);
        return m;
    }
    uint8_t *cx = (uint8_t *)j2_pedir(&j->c, j2_gen_contextos(t), 1);
    if (cx) {
        mq_dec mq;
        mq_iniciar(&mq, p + i, n - i);
        j2_generica(&j->c, &mq, cx, t, fl & 8, at, NULL, m);
        j2_soltar(&j->c, cx);
    }
    return m;
}

static j2_bm *j2_region_refina(j2 *j, const j2_cab *cab, const j2_reg *r, const uint8_t *p, size_t n) {
    if (n < 1) return NULL;
    const int fl = p[0], t = fl & 1;
    int8_t at[4] = {0};
    size_t i = 1;
    if (t == 0) {
        if (n - i < 4) return NULL;
        memcpy(at, p + i, 4);
        i += 4;
    }
    const j2_bm *ref = NULL;
    int64_t dx = 0, dy = 0;
    for (size_t k = 0; k < cab->n_ref && !ref; k++) {
        const j2_seg *s = j2_buscar(j, cab, k);
        if (s) ref = s->region;
    }
    if (!ref) { /* la propia página, en el sitio de la región */
        ref = j->pag;
        dx = -r->x;
        dy = -r->y;
    }
    if (!ref) return NULL;
    j2_bm *m = j2_bm_nuevo(&j->c, r->w, r->h);
    uint8_t *cx = (uint8_t *)j2_pedir(&j->c, j2_ref_contextos(t), 1);
    if (m && cx) {
        mq_dec mq;
        mq_iniciar(&mq, p + i, n - i);
        j2_refinar(&j->c, &mq, cx, t, fl & 2, at, ref, dx, dy, m);
    }
    j2_soltar(&j->c, cx);
    return m;
}

/* Diccionario de patrones (6.7 y 7.4.4). */
static j2_dic *j2_dic_patrones(j2 *j, const uint8_t *p, size_t n) {
    if (n < 7) return NULL;
    j2_ctx *c = &j->c;
    const int t = (p[0] >> 1) & 3, pw = p[1], ph = p[2];
    const uint32_t gris = j2_be(p + 3, 4);
    if (!pw || !ph || gris >= J2_MAX_SIMBOLOS) return NULL;
    j2_bm *m = j2_bm_nuevo(c, (int64_t)(gris + 1) * pw, ph);
    if (!m) return NULL;
    j2_dic *d = NULL;
    if (p[0] & 1) {
        j2_mmr(c, p + 7, n - 7, m);
    } else {
        const int16_t at[8] = {(int16_t)-pw, 0, -3, -1, 2, -2, -2, -2};
        uint8_t *cx = (uint8_t *)j2_pedir(c, j2_gen_contextos(t), 1);
        if (!cx) goto fin;
        mq_dec mq;
        mq_iniciar(&mq, p + 7, n - 7);
        j2_generica(c, &mq, cx, t, false, at, NULL, m);
        j2_soltar(c, cx);
    }
    d = (j2_dic *)j2_pedir(c, 1, sizeof(*d));
    if (!d) goto fin;
    d->propios = (j2_bm **)j2_pedir(c, (size_t)gris + 1, sizeof(j2_bm *));
    d->sim = (j2_bm **)j2_pedir(c, (size_t)gris + 1, sizeof(j2_bm *));
    for (uint32_t k = 0; d->propios && d->sim && k <= gris; k++) {
        j2_bm *s = j2_recorte(c, m, (int64_t)k * pw, pw);
        if (!s) break;
        d->propios[d->n_propios++] = d->sim[d->n++] = s;
    }
    if (d->n == 0) {
        j2_dic_libre(c, d);
        d = NULL;
    }
fin:
    j2_soltar(c, m);
    return d;
}

/* Región de semitonos (6.6 y 7.4.5; la imagen de grises, anexo C). */
static j2_bm *j2_region_semitono(j2 *j, const j2_cab *cab, const j2_reg *r, const uint8_t *p, size_t n) {
    if (n < 21) return NULL;
    j2_ctx *c = &j->c;
    const int fl = p[0], t = (fl >> 1) & 3, op = (fl >> 4) & 7;
    const int64_t gw = j2_be(p + 1, 4), gh = j2_be(p + 5, 4);
    const int64_t gx = (int32_t)j2_be(p + 9, 4), gy = (int32_t)j2_be(p + 13, 4);
    const int64_t rx = j2_be(p + 17, 2), ry = j2_be(p + 19, 2);
    const j2_dic *d = NULL;
    for (size_t k = 0; k < cab->n_ref && !d; k++) {
        const j2_seg *s = j2_buscar(j, cab, k);
        if (s && s->tipo == 16) d = s->dic;
    }
    if (!d || gw > J2_MAX_LADO || gh > J2_MAX_LADO) return NULL;
    const int pw = d->sim[0]->w, ph = d->sim[0]->h, bpp = j2_log2_techo((uint32_t)d->n);
    j2_bm *m = j2_bm_nuevo(c, r->w, r->h);
    if (!m) return NULL;
    if (fl & 0x80) j2_llenar(c, m);
    j2_bm *salto = NULL, *plano[32] = {0};
    uint8_t *cx = (uint8_t *)j2_pedir(c, j2_gen_contextos(t), 1);
    if (!cx) goto fin;
#define J2_CELDA(x, y) const int64_t x = (gx + mg * ry + ng * rx) >> 8, y = (gy + mg * rx - ng * ry) >> 8
    if (fl & 8) {
        salto = j2_bm_nuevo(c, gw, gh);
        if (!salto || !j2_gasta(c, gw * gh)) goto fin;
        for (int64_t mg = 0; mg < gh; mg++)
            for (int64_t ng = 0; ng < gw; ng++) {
                J2_CELDA(x, y);
                if (x + pw <= 0 || x >= m->w || y + ph <= 0 || y >= m->h)
                    salto->b[(size_t)mg * salto->paso + (size_t)(ng >> 3)] |= (uint8_t)(0x80u >> (ng & 7));
            }
    }
    mq_dec mq;
    const uint8_t *q = p + 21;
    size_t queda = n - 21;
    mq_iniciar(&mq, q, queda);
    const int16_t at[8] = {t <= 1 ? 3 : 2, -1, -3, -1, 2, -2, -2, -2};
    for (int k = bpp; k-- > 0;) { /* del plano más alto al más bajo, en código Gray */
        plano[k] = j2_bm_nuevo(c, gw, gh);
        if (!plano[k]) goto fin;
        if (fl & 1) {
            const size_t u = j2_mmr(c, q, queda, plano[k]);
            q += u;
            queda -= u;
        } else {
            j2_generica(c, &mq, cx, t, false, at, salto, plano[k]);
        }
        if (k + 1 < bpp)
            for (size_t z = 0; z < plano[k]->paso * (size_t)gh; z++) plano[k]->b[z] ^= plano[k + 1]->b[z];
    }
    for (int64_t mg = 0; mg < gh; mg++)
        for (int64_t ng = 0; ng < gw; ng++) {
            J2_CELDA(x, y);
            uint32_t v = 0;
            for (int k = bpp; k-- > 0;) v = (v << 1) | j2_px(plano[k], ng, mg);
            if (v >= (uint32_t)d->n) v = (uint32_t)d->n - 1;
            if (!j2_componer(c, m, d->sim[v], x, y, op) || !j2_gasta(c, 4)) goto fin;
        }
#undef J2_CELDA
fin:
    j2_soltar(c, cx);
    j2_soltar(c, salto);
    for (int k = 0; k < 32; k++) j2_soltar(c, plano[k]);
    return m;
}

/* Tabla de Huffman propia (anexo B.2). */
static bool j2_leer_tabla(j2_ctx *c, const uint8_t *p, size_t n, j2_huff *h) {
    if (n < 9) return false;
    const int ps = ((p[0] >> 1) & 7) + 1, rs = ((p[0] >> 4) & 7) + 1;
    const int64_t bajo = (int32_t)j2_be(p + 1, 4), alto = (int32_t)j2_be(p + 5, 4);
    j2_bits b = {p + 9, n - 9, 0, false};
    const size_t cap = b.n * 8u / (size_t)(ps + rs) + 4u;
    if (cap > ((size_t)1 << 24) || !j2_gasta(c, (int64_t)cap)) return false;
    j2_linea *l = (j2_linea *)j2_pedir(c, cap, sizeof(*l));
    if (!l) return false;
    int k = 0;
    bool ok = true;
    int64_t x = bajo;
    while (ok && x < alto) {
        const uint32_t pre = j2_leer(&b, ps), ran = j2_leer(&b, rs);
        ok = !b.fuera && ran <= 32 && pre <= 32;
        if (!ok) break;
        l[k++] = (j2_linea){(uint8_t)pre, (uint8_t)ran, J2_NORMAL, (int32_t)x};
        x += (int64_t)1 << ran;
    }
    if (ok) {
        l[k++] = (j2_linea){(uint8_t)j2_leer(&b, ps), 32, J2_INFERIOR, j2_i32(bajo - 1)};
        l[k++] = (j2_linea){(uint8_t)j2_leer(&b, ps), 32, J2_NORMAL, j2_i32(x)};
        if (p[0] & 1) l[k++] = (j2_linea){(uint8_t)j2_leer(&b, ps), 0, J2_OOB, 0};
        ok = !b.fuera && j2_huff_hacer(c, h, l, k);
    }
    j2_soltar(c, l);
    return ok;
}

/* ==================== El flujo ==================== */

/* La página, a lo sumo como la imagen del PDF: lo de fuera no se ve. */
static bool j2_pagina(j2 *j, int64_t w, int64_t h, bool negra) {
    j->pag = j2_bm_nuevo(&j->c, w < j->w ? w : j->w, h < j->h ? h : j->h);
    if (j->pag && negra) j2_llenar(&j->c, j->pag);
    return j->pag != NULL;
}

static void j2_segmento(j2 *j, const j2_cab *cab, const uint8_t *p, size_t n) {
    j2_seg s;
    memset(&s, 0, sizeof(s));
    switch (cab->tipo) {
        case 0:
            s.dic = j2_dic_simbolos(j, cab, p, n);
            if (s.dic) j2_guardar(j, cab, s);
            return;
        case 16:
            s.dic = j2_dic_patrones(j, p, n);
            if (s.dic) j2_guardar(j, cab, s);
            return;
        case 53:
            s.tabla = (j2_huff *)j2_pedir(&j->c, 1, sizeof(*s.tabla));
            if (s.tabla && j2_leer_tabla(&j->c, p, n, s.tabla)) j2_guardar(j, cab, s);
            else j2_soltar(&j->c, s.tabla);
            return;
        case 48:
            if (n >= 17 && !j->pag) j2_pagina(j, j2_be(p, 4), j2_be(p + 4, 4), p[16] & 4);
            return;
        default: break;
    }
    /* Regiones: 4, 6, 7 de texto; 20, 22, 23 de semitonos; 36, 38, 39 genéricas; 40, 42, 43 de refinamiento. */
    j2_reg r;
    const int clase = cab->tipo & ~3, modo = cab->tipo & 3;
    if ((clase != 4 && clase != 20 && clase != 36 && clase != 40) || modo == 1 || !j2_reg_leer(p, n, &r)) return;
    if (!j->pag && !j2_pagina(j, j->w, j->h, false)) return;
    p += 17;
    n -= 17;
    j2_bm *m = clase == 4    ? j2_region_texto(j, cab, &r, p, n)
               : clase == 20 ? j2_region_semitono(j, cab, &r, p, n)
               : clase == 36 ? j2_region_generica(j, &r, p, n)
                             : j2_region_refina(j, cab, &r, p, n);
    if (!m) return;
    if (modo == 0) {
        s.region = m;
        j2_guardar(j, cab, s);
        return;
    }
    /* Lo descodificado se pone aunque el trabajo se acabe aquí; luego se descuenta. */
    const int64_t queda = j->c.trabajo;
    j->c.trabajo = INT64_MAX;
    j2_componer(&j->c, j->pag, m, r.x, r.y, r.op);
    const int64_t hecho = INT64_MAX - j->c.trabajo;
    j->c.trabajo = queda;
    j2_gasta(&j->c, hecho);
    j2_soltar(&j->c, m);
}

/* La cabecera de un segmento (7.2); devuelve los bytes que ocupa, o 0 si no cabe. */
static size_t j2_cabecera(const uint8_t *p, size_t n, j2_cab *c) {
    if (n < 11) return 0;
    c->num = j2_be(p, 4);
    c->tipo = p[4] & 63;
    const int pag = p[4] & 64 ? 4 : 1;
    size_t i = 5;
    c->n_ref = p[i] >> 5;
    if (c->n_ref == 7) {
        c->n_ref = j2_be(p + i, 4) & 0x1FFFFFFFu;
        i += 4 + (c->n_ref + 8) / 8;
    } else {
        i++;
    }
    c->ref_bytes = c->num <= 256 ? 1 : c->num <= 65536 ? 2 : 4;
    if (i > n || c->n_ref > (n - i) / (size_t)c->ref_bytes) return 0;
    c->ref = p + i;
    i += c->n_ref * (size_t)c->ref_bytes;
    if (n - i < (size_t)pag + 4u) return 0;
    c->largo = j2_be(p + i + pag, 4);
    return i + (size_t)pag + 4u;
}

/* Lo que ocupa una región genérica inmediata de largo desconocido (7.2.7): hasta su marca de fin y la cuenta de filas,
 * que sustituye a la altura de la región. La marca se busca en los datos codificados, detrás de los píxeles adaptativos
 * (7.4.6.3), que pueden valer lo mismo: FF AC es (-1, -84). */
static size_t j2_largo_desconocido(const uint8_t *p, size_t n, uint32_t *filas) {
    if (n < 18) return n;
    const uint8_t a = p[17] & 1 ? 0x00 : 0xFF, b = p[17] & 1 ? 0x00 : 0xAC;
    for (size_t i = p[17] & 1 ? 18 : 18 + 2u * j2_gen[(p[17] >> 1) & 3].nat; i + 6 <= n; i++)
        if (p[i] == a && p[i + 1] == b) {
            *filas = j2_be(p + i + 2, 4);
            return i + 6;
        }
    return n;
}

/* Un segmento con sus datos: p los tiene delante. Devuelve lo que ocupaban. */
static size_t j2_datos(j2 *j, const j2_cab *cab, const uint8_t *p, size_t n) {
    size_t largo = cab->largo < n ? cab->largo : n;
    if (cab->largo == 0xFFFFFFFFu && (cab->tipo == 38 || cab->tipo == 39)) {
        uint32_t filas = UINT32_MAX;
        largo = j2_largo_desconocido(p, n, &filas);
        if (filas != UINT32_MAX) { /* con la altura de verdad en la región */
            uint8_t *q = (uint8_t *)malloc(largo);
            if (!q) {
                j->c.falta = true;
                return largo;
            }
            memcpy(q, p, largo);
            if (filas < j2_be(q + 4, 4)) memcpy(q + 4, p + largo - 4, 4);
            j2_segmento(j, cab, q, largo - 4);
            free(q);
            return largo;
        }
    }
    j2_segmento(j, cab, p, largo);
    return largo;
}

static void j2_flujo(j2 *j, const uint8_t *p, size_t n) {
    static const uint8_t firma[8] = {0x97, 'J', 'B', '2', 0x0D, 0x0A, 0x1A, 0x0A};
    j2_cab c;
    if (n >= 9 && memcmp(p, firma, 8) == 0) { /* un fichero JBIG2 entero (anexo D), que en un PDF no debería venir */
        const size_t cab = p[8] & 2 ? 9 : 13;
        if (cab > n) return;
        const bool seguido = p[8] & 1;
        p += cab;
        n -= cab;
        if (!seguido) { /* acceso directo: todas las cabeceras y luego todos los datos */
            size_t fin = 0;
            for (;;) {
                const size_t k = j2_cabecera(p + fin, n - fin, &c);
                if (!k) break;
                fin += k;
                if (c.tipo == 51) break;
            }
            size_t i = 0, d = fin;
            while (i < fin && j->c.trabajo > 0) {
                const size_t k = j2_cabecera(p + i, n - i, &c);
                if (!k || c.tipo == 49 || c.tipo == 51) return;
                i += k;
                d += j2_datos(j, &c, p + d, n - d);
            }
            return;
        }
    }
    while (n > 0 && j->c.trabajo > 0) {
        const size_t k = j2_cabecera(p, n, &c);
        if (!k || c.tipo == 49 || c.tipo == 51) return; /* fin de la página o del fichero */
        j2_gasta(&j->c, 16);
        const size_t d = j2_datos(j, &c, p + k, n - k);
        p += k + d;
        n -= k + d;
    }
}

/* Los segmentos de /JBIG2Globals ya descodificados: lo que queda guardado tras leerlos, para no repetirlo en cada
 * página del mismo documento. Un libro escaneado suele llevar un solo diccionario con todos los símbolos, y descodificarlo
 * cuesta mucho más que la página. Lo guardado no se toca: quien lo cita copia sus contextos (j2_dic_simbolos) y solo lee sus
 * mapas. Vale para otra imagen si con su trabajo no se habría cortado a medias (kripta_jbig2_glob_vale): entonces el estado
 * del descodificador al empezar los datos es el mismo, cuotas incluidas. No se guardan si se cortaron por trabajo ni si el
 * sistema negó memoria a medias (j2_ctx.falta): eso no se repite igual, y lo que saliera incompleto se quedaría para todo el
 * documento. Quedarse sin la cuota j2_mem sí se repite igual, y se guarda. */
struct kripta_jbig2_glob {
    j2_seg *seg;       /* suyos, en un bloque de malloc */
    size_t n_seg, cap_seg;
    size_t mem, cuota; /* lo que ocupaban de la cuota de memoria, lista de segmentos incluida, y la cuota */
    size_t bytes;      /* lo que ocupa lo guardado */
    int64_t trabajo;   /* lo que costó descodificarlos */
};

size_t kripta_jbig2_glob_bytes(const struct kripta_jbig2_glob *g) { return g->bytes; }

bool kripta_jbig2_glob_vale(const struct kripta_jbig2_glob *g, int64_t trabajo) {
    return g->cuota == j2_mem && trabajo > g->trabajo;
}

void kripta_jbig2_glob_soltar(struct kripta_jbig2_glob *g) {
    if (!g) return;
    j2_ctx c = {0, 0, false};
    for (size_t k = 0; k < g->n_seg; k++) j2_seg_libre(&c, &g->seg[k]);
    free(g->seg);
    free(g);
}

/* kripta_jbig2 con los globales guardados. usar: en vez de descodificar globales (que entonces no se miran); quien llama ha
 * comprobado kripta_jbig2_glob_vale con *trabajo. guardar: si los globales se descodifican enteros, deja ahí lo guardado,
 * que es de quien llama. */
uint8_t *kripta_jbig2_g(const uint8_t *datos, size_t n, const uint8_t *globales, size_t n_glob, int w, int h, int64_t *trabajo,
                        const struct kripta_jbig2_glob *usar, struct kripta_jbig2_glob **guardar) {
    if (!datos || w <= 0 || h <= 0 || w > J2_MAX_LADO || h > J2_MAX_LADO) return NULL;
    const size_t fila = ((size_t)w + 7u) / 8u;
    if ((size_t)h > j2_mem / fila) return NULL;
    j2 j;
    memset(&j, 0, sizeof(j));
    j.c.mem = j2_mem;
    j.c.trabajo = *trabajo;
    j.w = w;
    j.h = h;
    size_t ajenos = 0; /* los primeros segmentos de j.seg son de lo guardado: no se sueltan aquí */
    if (usar) {
        /* la lista de segmentos, como quedó: del mismo tamaño y ya contada en usar->mem */
        const size_t bytes = sizeof(j2_bloque) + usar->cap_seg * sizeof(j2_seg);
        j2_bloque *b = (j2_bloque *)calloc(1, bytes);
        if (!b) return NULL;
        b->bytes = bytes;
        j.seg = (j2_seg *)(b + 1);
        memcpy(j.seg, usar->seg, usar->n_seg * sizeof(j2_seg));
        j.n_seg = ajenos = usar->n_seg;
        j.cap_seg = usar->cap_seg;
        j.c.mem = j2_mem - usar->mem;
        j.c.trabajo -= usar->trabajo;
    } else if (globales) {
        j2_flujo(&j, globales, n_glob);
        if (guardar && j.c.trabajo > 0 && !j.c.falta && !j.pag && j.n_seg > 0) {
            struct kripta_jbig2_glob *g = (struct kripta_jbig2_glob *)malloc(sizeof(*g));
            j2_seg *copia = g ? (j2_seg *)malloc(j.n_seg * sizeof(j2_seg)) : NULL;
            if (copia) {
                memcpy(copia, j.seg, j.n_seg * sizeof(j2_seg));
                const size_t mem = j2_mem - j.c.mem, lista = sizeof(j2_bloque) + j.cap_seg * sizeof(j2_seg);
                *g = (struct kripta_jbig2_glob){copia, j.n_seg, j.cap_seg, mem, j2_mem, mem - lista + j.n_seg * sizeof(j2_seg) + sizeof(*g),
                                                *trabajo - j.c.trabajo};
                *guardar = g;
                ajenos = j.n_seg;
            } else {
                free(g);
            }
        }
    }
    j2_flujo(&j, datos, n);
    uint8_t *out = j.pag ? (uint8_t *)malloc(fila * (size_t)h) : NULL;
    if (out) {
        memset(out, 0xFF, fila * (size_t)h);
        const size_t k = j.pag->paso - 1u;
        for (int y = 0; y < j.pag->h; y++) {
            const uint8_t *f = j.pag->b + (size_t)y * j.pag->paso;
            for (size_t x = 0; x < k; x++) out[(size_t)y * fila + x] = (uint8_t)~f[x];
        }
    }
    j2_soltar(&j.c, j.pag);
    for (size_t k = ajenos; k < j.n_seg; k++) j2_seg_libre(&j.c, &j.seg[k]);
    j2_soltar(&j.c, j.seg);
    *trabajo = j.c.trabajo;
    return out;
}

uint8_t *kripta_jbig2(const uint8_t *datos, size_t n, const uint8_t *globales, size_t n_glob, int w, int h,
                      int64_t *trabajo) {
    return kripta_jbig2_g(datos, n, globales, n_glob, w, h, trabajo, NULL, NULL);
}
