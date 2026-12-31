/* SPDX-License-Identifier: AGPL-3.0-only */
/* Filtro JPXDecode (Kripta Studios, 2026), escrito a partir de ITU-T T.800 / ISO 15444-1 y de ISO 32000-1, 7.4.9.
 * Entra un fichero JP2 o un codestream suelto y salen muestras de 8 bits intercaladas, con su opacidad aparte. Hace
 * las dos transformadas (5/3 y 9/7), las de componentes, capas, las cinco progresiones y sus cambios (POC), precintos,
 * cabeceras de paquete aparte (PPM, PPT), región de interés, todos los estilos de bloque de la parte 1, submuestreo,
 * paleta y definición de canales. No hace HTJ2K (parte 15).
 *
 * La 9/7 va en coma fija: el dibujo es el mismo en todas las máquinas y con cualquier número de hilos. Si la imagen se
 * va a pintar mucho más pequeña, no se descodifican los niveles de resolución que sobran; y si solo hace falta una parte,
 * tampoco los bloques de código que no llegan a ella.
 *
 * Los datos no son de fiar. Cada longitud se compara con lo que queda; la memoria tiene una cuota; y el trabajo
 * (coeficientes por pasada, paquetes, muestras) se descuenta del que da quien llama. Un flujo cortado o roto se dibuja
 * con los paquetes leídos hasta ahí. Nada es recursivo y no hay estado global.
 *
 * Implementación propia: las tablas y constantes son las de la norma y no hay código copiado ni traducido de otro
 * descodificador. Dos ideas son de OpenJPEG (BSD de 2 cláusulas; NOTICE): llevar las magnitudes por dos, con la media
 * unidad de la reconstrucción en el bit bajo, y guardar con los coeficientes qué vecinos son significativos. */
#include "bp_internal.h"
#include "sistema/kripta_hilos_trozos.h"
#include "imagen/kripta_mq.inc"

#define KJ_MAX_COMP 64
#define KJ_MAX_PREC 24                /* bits por muestra: por encima no hay imágenes de verdad */
#define KJ_FIJO 13                    /* bits de fracción de la 9/7 con muestras de hasta KJ_FIJO bits */
#define KJ_HILOS_MIN ((int64_t)1 << 15) /* coeficientes por pasada a partir de los que compensa repartir: algo menos de 1 ms */
#define KJ_MUESTRAS_HILOS ((int64_t)1 << 16) /* lo mismo, en muestras: por muestra salen unas ocho pasadas */
#define KJ_HILOS_MAX 32
#define KJ_FILAS_MIN 96 /* por trozo, al sintetizar una tesela entre hilos */

/* fn(ctx, k) para k = 0..m-1, entre los hilos del motor. */
static void kj_a_la_vez(void (*fn)(void *, int), void *ctx, int m) {
    if (m > 1) bp_p_repartir(fn, ctx, m, m);
    else if (m == 1) fn(ctx, 0);
}

/* ==================== Memoria ==================== */

typedef struct kj_trozo_mem {
    struct kj_trozo_mem *sig;
    size_t usado, cap;
    _Alignas(sizeof(size_t) > 4u ? 16 : 8) uint8_t b[]; /* lo que da calloc */
} kj_trozo_mem;

typedef struct kj_mem {
    kj_trozo_mem *t;
    size_t queda; /* de la cuota */
    bool corta;   /* algo no cupo */
} kj_mem;

/* n objetos de tam bytes, a cero; NULL si no hay memoria o cuota. */
static void *kj_pedir(kj_mem *m, size_t n, size_t tam) {
    if (n > m->queda / tam) goto no;
    size_t k = (n * tam + 15u) & ~(size_t)15u;
    if (!m->t || k > m->t->cap - m->t->usado) {
        const size_t cap = k > 65536u ? k : 65536u;
        if (cap > m->queda) goto no;
        kj_trozo_mem *t = (kj_trozo_mem *)calloc(1, sizeof(*t) + cap);
        if (!t) goto no;
        m->queda -= cap;
        t->cap = cap;
        t->sig = m->t;
        m->t = t;
    }
    void *p = m->t->b + m->t->usado;
    m->t->usado += k;
    return p;
no:
    m->corta = true;
    return NULL;
}

static void kj_soltar(kj_mem *m) {
    while (m->t) {
        kj_trozo_mem *s = m->t->sig;
        m->queda += m->t->cap;
        free(m->t);
        m->t = s;
    }
}

/* ==================== Parámetros del codestream (anexo A) ==================== */

typedef struct kj_cod { /* COD/COC de una componente */
    uint8_t niveles, xcb, ycb, estilo;
    bool rev;           /* 5/3 */
    uint8_t prec[33];   /* PPx | PPy << 4 de cada resolución */
} kj_cod;

typedef struct kj_cua { /* QCD/QCC de una componente */
    uint8_t estilo, guarda;
    int n;
    uint16_t paso[97];  /* exponente << 11 | mantisa */
} kj_cua;

typedef struct kj_poc {
    uint32_t c0, c1, capas;
    uint8_t r0, r1, prog;
} kj_poc;

#define KJ_MAX_POC 256

typedef struct kj_param {
    uint8_t prog;
    bool sop, eph, mct;
    uint32_t capas;
    bool hay_cod, hay_cua;
    kj_cod cod[KJ_MAX_COMP];
    kj_cua cua[KJ_MAX_COMP];
    bool coc[KJ_MAX_COMP], qcc[KJ_MAX_COMP]; /* puesto por su COC/QCC: el COD/QCD del mismo nivel no lo cambia */
    uint8_t roi[KJ_MAX_COMP];
    int n_poc;
    kj_poc poc[KJ_MAX_POC];
} kj_param;

typedef struct kj_buf { /* bytes que crecen */
    uint8_t *p;
    size_t n, cap;
} kj_buf;

static bool kj_buf_mas(kj_buf *b, const uint8_t *p, size_t n) {
    if (n > b->cap - b->n) {
        const size_t cap = (b->n + n) * 2 + 256;
        uint8_t *q = (uint8_t *)realloc(b->p, cap);
        if (!q) return false;
        b->p = q;
        b->cap = cap;
    }
    if (n) memcpy(b->p + b->n, p, n);
    b->n += n;
    return true;
}

typedef struct kj_parte { /* una parte de tesela (SOT) */
    uint32_t tesela, orden;
    const uint8_t *cab, *cab_fin; /* sus marcadores */
    const uint8_t *p, *fin;       /* sus paquetes */
    size_t ppm, ppm_n;            /* sus cabeceras de paquete en PPM */
} kj_parte;

typedef struct kj_dec {
    uint32_t x0, y0, x1, y1;      /* Osiz y siz */
    uint32_t tw, th, tx0, ty0;    /* teselas */
    uint32_t n_tx, n_ty;
    int nc;
    struct { uint8_t prec, dx, dy; bool sg, util; } c[KJ_MAX_COMP];
    kj_param par;
    kj_buf ppm;
    kj_parte *parte;
    size_t n_parte;
    int red;                      /* niveles de resolución que se descartan */
    /* Las componentes útiles, reducidas, y la caja que hace falta de cada una, en las mismas coordenadas que x0 e y0. */
    struct { uint32_t x0, y0, w, h; uint16_t *v; int64_t rx0, ry0, rx1, ry1; } plano[KJ_MAX_COMP];
    kj_mem mem;
    int64_t trabajo;
    int hilos;
    bool lote; /* copia de un hilo que hace teselas enteras (kj_lote) */
    uint64_t *hechas; /* sin llenar antes: las muestras escritas de cada tesela y componente (o canal, con px); si no, NULL */
    /* Con todos los canales de 8 bits y de la medida de la imagen no hacen falta planos: los octetos, y la componente de cada uno. */
    uint8_t *px;
    int nk, canal[4];
} kj_dec;

static bool kj_gasta(kj_dec *d, int64_t n) {
    if (n > d->trabajo) d->trabajo = 0;
    else d->trabajo -= n;
    return d->trabajo > 0;
}

static uint32_t kj_be(const uint8_t *p, int n) {
    uint32_t v = 0;
    while (n-- > 0) v = (v << 8) | *p++;
    return v;
}

static inline uint32_t kj_techo_div(uint64_t a, uint32_t b) { return (uint32_t)((a + b - 1u) / b); }
static inline uint32_t kj_techo2(uint64_t a, int n) { return (uint32_t)((a + (((uint64_t)1 << n) - 1u)) >> n); }

static bool kj_leer_siz(kj_dec *d, const uint8_t *p, size_t n) {
    if (n < 36) return false;
    d->x1 = kj_be(p + 2, 4); d->y1 = kj_be(p + 6, 4);
    d->x0 = kj_be(p + 10, 4); d->y0 = kj_be(p + 14, 4);
    d->tw = kj_be(p + 18, 4); d->th = kj_be(p + 22, 4);
    d->tx0 = kj_be(p + 26, 4); d->ty0 = kj_be(p + 30, 4);
    d->nc = (int)kj_be(p + 34, 2);
    if (d->nc < 1 || d->nc > KJ_MAX_COMP || n < 36u + 3u * (size_t)d->nc) return false;
    if (d->x0 >= d->x1 || d->y0 >= d->y1 || !d->tw || !d->th || d->tx0 > d->x0 || d->ty0 > d->y0 ||
        (uint64_t)d->tx0 + d->tw <= d->x0 || (uint64_t)d->ty0 + d->th <= d->y0 || d->x1 > INT32_MAX || d->y1 > INT32_MAX)
        return false;
    d->n_tx = kj_techo_div(d->x1 - d->tx0, d->tw);
    d->n_ty = kj_techo_div(d->y1 - d->ty0, d->th);
    if ((uint64_t)d->n_tx * d->n_ty > 65535u) return false;
    for (int c = 0; c < d->nc; c++) {
        const uint8_t *q = p + 36 + 3 * c;
        d->c[c].prec = (uint8_t)((q[0] & 127) + 1);
        d->c[c].sg = q[0] >> 7;
        d->c[c].dx = q[1];
        d->c[c].dy = q[2];
        if (d->c[c].prec > KJ_MAX_PREC || !q[1] || !q[2]) return false;
    }
    return true;
}

/* La parte de un COD o un COC que va por componente (tabla A.15). */
static bool kj_leer_cod(kj_cod *c, const uint8_t *p, size_t n, bool precintos) {
    if (n < 5 || p[0] > 32 || p[1] > 8 || p[2] > 8 || p[1] + p[2] > 8 || (p[3] & 0x40)) return false;
    c->niveles = p[0];
    c->xcb = (uint8_t)(p[1] + 2);
    c->ycb = (uint8_t)(p[2] + 2);
    c->estilo = p[3];
    c->rev = p[4] == 1;
    if (precintos && n < 6u + p[0]) return false;
    for (int r = 0; r <= p[0]; r++) {
        c->prec[r] = precintos ? p[5 + r] : 0xFF;
        if (r > 0 && ((c->prec[r] & 15) == 0 || c->prec[r] >> 4 == 0)) return false;
    }
    return true;
}

static bool kj_leer_cua(kj_cua *q, const uint8_t *p, size_t n) {
    if (n < 2) return false;
    q->estilo = p[0] & 31;
    q->guarda = p[0] >> 5;
    if (q->estilo > 2) return false;
    q->n = 0;
    for (size_t i = 1; q->n < 97 && i + (q->estilo ? 2u : 1u) <= n; i += q->estilo ? 2 : 1)
        q->paso[q->n++] = q->estilo ? (uint16_t)kj_be(p + i, 2) : (uint16_t)((p[i] >> 3) << 11);
    return q->n > 0;
}

/* Un segmento de marcador de la cabecera principal o de una parte de tesela; p, tras su longitud. */
static bool kj_marcador(kj_dec *d, kj_param *a, int m, const uint8_t *p, size_t n) {
    const int k = d->nc > 256 ? 2 : 1; /* bytes de un índice de componente */
    switch (m) {
        case 0x52: { /* COD */
            kj_cod c;
            if (n < 10 || !kj_leer_cod(&c, p + 5, n - 5, p[0] & 1)) return false;
            a->sop = p[0] & 2;
            a->eph = p[0] & 4;
            a->prog = p[1];
            a->capas = kj_be(p + 2, 2);
            a->mct = p[4] & 1;
            for (int i = 0; i < d->nc; i++)
                if (!a->coc[i]) a->cod[i] = c;
            a->hay_cod = true;
            return a->capas > 0;
        }
        case 0x53: { /* COC */
            if (n < (size_t)k + 1) return false;
            const uint32_t i = kj_be(p, k);
            if (i >= (uint32_t)d->nc) return true;
            a->coc[i] = true;
            return kj_leer_cod(&a->cod[i], p + k + 1, n - (size_t)k - 1, p[k] & 1);
        }
        case 0x5C: { /* QCD */
            kj_cua q;
            memset(&q, 0, sizeof(q));
            if (!kj_leer_cua(&q, p, n)) return false;
            for (int i = 0; i < d->nc; i++)
                if (!a->qcc[i]) a->cua[i] = q;
            a->hay_cua = true;
            return true;
        }
        case 0x5D: { /* QCC */
            if (n < (size_t)k) return false;
            const uint32_t i = kj_be(p, k);
            if (i >= (uint32_t)d->nc) return true;
            a->qcc[i] = true;
            return kj_leer_cua(&a->cua[i], p + k, n - (size_t)k);
        }
        case 0x5E: { /* RGN */
            if (n < (size_t)k + 2) return true;
            const uint32_t i = kj_be(p, k);
            if (i < (uint32_t)d->nc && p[k] == 0) a->roi[i] = p[k + 1];
            return true;
        }
        case 0x5F: /* POC */
            for (; n >= 5u + 2u * (size_t)k && a->n_poc < KJ_MAX_POC; p += 5 + 2 * k, n -= 5u + 2u * (size_t)k) {
                kj_poc *o = &a->poc[a->n_poc++];
                o->r0 = p[0];
                o->c0 = kj_be(p + 1, k);
                o->capas = kj_be(p + 1 + k, 2);
                o->r1 = p[3 + k];
                o->c1 = kj_be(p + 4 + k, k);
                if (o->c1 == 0) o->c1 = 256;
                o->prog = p[4 + 2 * k];
            }
            return true;
        default: return true; /* TLM, PLM, PLT, CRG, COM... */
    }
}

/* La cabecera principal y el índice de las partes de tesela. */
static bool kj_leer_principal(kj_dec *d, const uint8_t *p, size_t n) {
    if (n < 4 || p[0] != 0xFF || p[1] != 0x4F) return false;
    size_t i = 2;
    bool siz = false;
    size_t cap = 0;
    while (n - i >= 4) {
        const int m = p[i + 1];
        const size_t largo = kj_be(p + i + 2, 2);
        if (p[i] != 0xFF || m == 0x90 || largo < 2 || largo > n - i - 2) break;
        const uint8_t *q = p + i + 4;
        if (m == 0x51) {
            if (siz || !kj_leer_siz(d, q, largo - 2)) return false;
            siz = true;
        } else if (m == 0x60) { /* PPM; se suponen en orden */
            if (largo > 3 && !kj_buf_mas(&d->ppm, q + 1, largo - 3)) return false;
        } else if (!siz || !kj_marcador(d, &d->par, m, q, largo - 2)) {
            return false;
        }
        i += 2 + largo;
    }
    if (!siz || !d->par.hay_cod || !d->par.hay_cua) return false;

    size_t ppm = 0;
    while (n - i >= 12) {
        if (p[i] != 0xFF || p[i + 1] != 0x90) { /* fin, o un Psot equivocado: la siguiente parte que se encuentre */
            if (p[i] == 0xFF && p[i + 1] == 0xD9) break;
            while (n - i >= 12 && !(p[i] == 0xFF && p[i + 1] == 0x90 && p[i + 2] == 0 && p[i + 3] == 10)) i++;
            if (n - i < 12) break;
        }
        const uint32_t tes = kj_be(p + i + 4, 2);
        size_t psot = kj_be(p + i + 6, 4);
        if (psot < 14 || psot > n - i) psot = n - i;
        size_t j = i + 12;
        const size_t fin = i + psot, cab = j;
        while (fin - j >= 4 && p[j] == 0xFF && p[j + 1] != 0x93) {
            const size_t l = kj_be(p + j + 2, 2);
            if (l < 2 || l > fin - j - 2) break;
            j += 2 + l;
        }
        size_t ppm_n = 0;
        if (d->ppm.n - ppm >= 4) {
            ppm_n = kj_be(d->ppm.p + ppm, 4);
            ppm += 4;
            if (ppm_n > d->ppm.n - ppm) ppm_n = d->ppm.n - ppm;
        }
        if (fin - j >= 2 && p[j] == 0xFF && p[j + 1] == 0x93 && tes < d->n_tx * d->n_ty) {
            if (d->n_parte == cap) {
                cap = cap ? cap * 2 : 16;
                kj_parte *q = (kj_parte *)realloc(d->parte, cap * sizeof(*q));
                if (!q) return false;
                d->parte = q;
            }
            d->parte[d->n_parte] = (kj_parte){tes, (uint32_t)d->n_parte, p + cab, p + j, p + j + 2, p + fin, ppm, ppm_n};
            d->n_parte++;
        }
        ppm += ppm_n;
        i = fin;
    }
    return d->n_parte > 0;
}

/* ==================== Una tesela: su estructura (anexo B) ==================== */

typedef struct kj_dato { /* lo que un paquete trae para un bloque, de un solo segmento de código */
    struct kj_dato *sig;
    const uint8_t *p;
    uint32_t n;
    uint8_t pasadas;
    bool nuevo;          /* empieza segmento */
} kj_dato;

/* Los bloques de una banda, en su rejilla. Los coeficientes de cada uno van seguidos, por filas de su ancho: antes, los de los bloques
 * de encima y los de su izquierda, que son tantos como en la banda entera por filas. Así, de lo que no trae el flujo ni se toca la
 * memoria. */
typedef struct kj_rejilla {
    uint32_t x0, y0, x1, y1; /* la banda */
    size_t desde;            /* en coef de su componente */
    uint8_t *hay;            /* por bloque, si trae algo; NULL: puede que todos */
    uint8_t xcb, ycb;
} kj_rejilla;

typedef struct kj_banda {
    uint8_t orient;      /* 0 LL, 1 HL, 2 LH, 3 HH */
    uint8_t roi, estilo;
    bool rev;
    int planos;          /* Mb, con la región de interés */
    int32_t mant;        /* el paso de cuantización: mant * 2^desp */
    int desp;
    int64_t rx0, ry0, rx1, ry1; /* los coeficientes que hacen falta */
    int32_t *coef;       /* los suyos, o NULL */
    kj_rejilla *g;
} kj_banda;
_Static_assert(sizeof(void *) != 8 || sizeof(kj_banda) == 64, "kj_banda cuenta en la cuota: si crece, algunas imágenes dejan de caber");

typedef struct kj_bloque {
    const kj_banda *banda;
    kj_dato *primero, *ultimo, *pend;
    uint32_t x, y;       /* en la banda */
    uint16_t w, h;
    uint32_t pasadas;    /* las que llegan enteras */
    uint8_t planos;      /* los que trae; 0 si no puede ser */
    uint8_t lblock, seg, seg_max;
    bool incluido;
} kj_bloque;

typedef struct kj_nodo { /* árbol de etiquetas (B.10.2) */
    uint16_t v, bajo;
} kj_nodo;

typedef struct kj_prec {
    uint64_t x, y;       /* dónde le toca en las progresiones por posición */
    uint32_t k, capa;    /* número en su resolución; la siguiente capa */
    uint8_t c, r, n;
    bool util;
    struct { uint32_t cw, ch; kj_bloque *b; kj_nodo *inc, *cero; } s[3];
} kj_prec;

typedef struct kj_caja { uint32_t x0, y0, x1, y1; } kj_caja;

/* La caja [x0, x1) x [y0, y1) que hace falta a la resolución que se dibuja, n niveles más abajo y con margen: cada muestra
 * de una síntesis sale de las que tiene a cuatro o menos, y de las de una banda a la mitad. */
enum { KJ_MARGEN = 10 };
static inline int64_t kj_desde(int64_t v, int n) { return (v >> n) - KJ_MARGEN; }
static inline int64_t kj_hasta(int64_t v, int n) { return (v >> n) + KJ_MARGEN + 1; }

typedef struct kj_tcomp { /* componente de una tesela, a la resolución que se dibuja */
    uint32_t x0, y0, w, h;
    int32_t *coef;
    int niveles;         /* los que se sintetizan */
    int faltan;          /* los que habría que haber descartado y no tiene */
    int fijo;            /* bits de fracción */
    kj_rejilla *g;       /* tres por nivel: HL, LH y HH; en el 0, LL */
    uint8_t *hay;        /* las de sus rejillas, seguidas */
    kj_caja r[33];
    kj_banda *banda[33]; /* las de cada resolución, seguidas */
} kj_tcomp;

typedef struct kj_tesela {
    kj_dec *d;
    kj_param *a;
    kj_mem mem;
    kj_tcomp c[KJ_MAX_COMP];
    kj_prec **orden;     /* todos los precintos */
    size_t n_orden, cap_orden;
    uint32_t x0, y0;     /* su esquina */
    uint32_t cual;       /* su número */
    int prog;            /* la progresión en que están ordenados, o -1 */
    kj_bloque **bloque;  /* los que hay que descodificar */
    size_t n_bloque, cap_bloque;
    const uint8_t *p, *fin;   /* datos de paquetes */
    const uint8_t *hp, *hfin; /* cabeceras aparte, o NULL */
    uint32_t bb;         /* lector de cabeceras: el último byte y los bits que le quedan */
    int bn;
    const uint8_t *bp, *bfin;
    bool mal;
} kj_tesela;

static size_t kj_nodos(uint32_t w, uint32_t h) {
    size_t n = 0;
    for (;;) {
        n += (size_t)w * h;
        if (w <= 1 && h <= 1) return n;
        w = (w + 1) / 2;
        h = (h + 1) / 2;
    }
}

static kj_nodo *kj_arbol(kj_mem *m, uint32_t w, uint32_t h) {
    const size_t n = kj_nodos(w, h);
    kj_nodo *a = (kj_nodo *)kj_pedir(m, n, sizeof(*a));
    for (size_t i = 0; a && i < n; i++) a[i].v = 0xFFFF;
    return a;
}

/* La banda o (0 LL, 1 HL, 2 LH, 3 HH) de ese nivel, en una componente que ocupa c (B-15). */
static kj_caja kj_caja_banda(const kj_caja *c, int o, int nivel) {
    const uint64_t mx = (o & 1) ? (uint64_t)1 << (nivel - 1) : 0, my = (o & 2) ? (uint64_t)1 << (nivel - 1) : 0;
#define KJ_B(v, m) ((v) > (m) ? kj_techo2((v) - (m), nivel) : 0u)
    return (kj_caja){KJ_B(c->x0, mx), KJ_B(c->y0, my), KJ_B(c->x1, mx), KJ_B(c->y1, my)};
#undef KJ_B
}

/* Lo que ocupa de una banda el precinto (px, py), que en ella mide 2^sx x 2^sy. */
static kj_caja kj_caja_precinto(const kj_caja *banda, uint32_t px, uint32_t py, int sx, int sy) {
    const uint64_t x0 = (uint64_t)px << sx, y0 = (uint64_t)py << sy, x1 = x0 + ((uint64_t)1 << sx), y1 = y0 + ((uint64_t)1 << sy);
    return (kj_caja){x0 > banda->x0 ? (uint32_t)x0 : banda->x0, y0 > banda->y0 ? (uint32_t)y0 : banda->y0,
                     x1 < banda->x1 ? (uint32_t)x1 : banda->x1, y1 < banda->y1 ? (uint32_t)y1 : banda->y1};
}

/* Los bloques y los árboles del precinto p, al leer su primer paquete con algo: en cien bytes se declaran millones, y los que no
 * traen nada no hacen falta. false si no caben. */
static bool kj_bloques(kj_tesela *t, kj_prec *p) {
    const kj_cod *cod = &t->a->cod[p->c];
    const kj_tcomp *tc = &t->c[p->c];
    const int r = p->r, ppx = cod->prec[r] & 15, ppy = cod->prec[r] >> 4, sx = ppx - (r > 0), sy = ppy - (r > 0);
    const int xcb = cod->xcb < sx ? cod->xcb : sx, ycb = cod->ycb < sy ? cod->ycb : sy;
    const uint32_t px0 = tc->r[r].x0 >> ppx, n = kj_techo2(tc->r[r].x1, ppx) - px0;
    const uint32_t px = px0 + p->k % n, py = (tc->r[r].y0 >> ppy) + p->k / n;
    for (int b = 0; b < p->n; b++) {
        const uint32_t cw = p->s[b].cw, ch = p->s[b].ch;
        if (p->s[b].b || !cw || !ch) continue;
        kj_banda *const z = &tc->banda[r][b];
        const kj_caja bc = kj_caja_banda(&tc->r[cod->niveles], z->orient, r ? cod->niveles - r + 1 : cod->niveles);
        const kj_caja s = kj_caja_precinto(&bc, px, py, sx, sy);
        const uint32_t cx0 = s.x0 >> xcb, cy0 = s.y0 >> ycb;
        kj_bloque *q = (kj_bloque *)kj_pedir(&t->mem, (size_t)cw * ch, sizeof(*q));
        p->s[b].inc = kj_arbol(&t->mem, cw, ch);
        p->s[b].cero = kj_arbol(&t->mem, cw, ch);
        if (!q || !p->s[b].inc || !p->s[b].cero) return false;
        p->s[b].b = q;
        for (uint32_t j = 0; j < ch; j++)
            for (uint32_t i = 0; i < cw; i++, q++) {
                const uint32_t bx0 = i ? (cx0 + i) << xcb : s.x0, by0 = j ? (cy0 + j) << ycb : s.y0;
                const uint32_t bx1 = i + 1 < cw ? (cx0 + i + 1) << xcb : s.x1;
                const uint32_t by1 = j + 1 < ch ? (cy0 + j + 1) << ycb : s.y1;
                q->banda = z;
                q->x = bx0 - bc.x0;
                q->y = by0 - bc.y0;
                q->w = (uint16_t)(bx1 - bx0);
                q->h = (uint16_t)(by1 - by0);
            }
    }
    return true;
}

/* Los precintos de la resolución r (de esquinas res) de la componente c, sin sus bloques. Sus nb bandas ocupan bc. */
static bool kj_resolucion(kj_tesela *t, int c, int r, const kj_caja *res, int nb, const kj_banda *banda,
                          const kj_caja *bc) {
    kj_dec *d = t->d;
    const kj_cod *cod = &t->a->cod[c];
    const int ppx = cod->prec[r] & 15, ppy = cod->prec[r] >> 4, nl = cod->niveles - r;
    if (res->x0 >= res->x1 || res->y0 >= res->y1) return true;
    const uint32_t px0 = res->x0 >> ppx, px1 = kj_techo2(res->x1, ppx), py0 = res->y0 >> ppy, py1 = kj_techo2(res->y1, ppy);
    const int sx = r > 0 ? ppx - 1 : ppx, sy = r > 0 ? ppy - 1 : ppy; /* precinto en la banda */
    const int xcb = cod->xcb < sx ? cod->xcb : sx, ycb = cod->ycb < sy ? cod->ycb : sy;
    const bool util = d->c[c].util && nl >= d->red - t->c[c].faltan;
    for (int b = 0; b < nb && banda[b].g; b++) {
        banda[b].g->xcb = (uint8_t)xcb;
        banda[b].g->ycb = (uint8_t)ycb;
    }
    const uint64_t np = (uint64_t)(px1 - px0) * (py1 - py0);
    if (np > t->mem.queda / sizeof(kj_prec)) {
        t->mem.corta = true;
        return false;
    }
    if (!kj_gasta(d, (int64_t)np * 16)) return false;
    kj_prec *p = (kj_prec *)kj_pedir(&t->mem, (size_t)np, sizeof(*p));
    if (!p) return false;
    if (np > t->cap_orden - t->n_orden) {
        const size_t cap = (t->n_orden + (size_t)np) * 2;
        kj_prec **o = (kj_prec **)realloc(t->orden, cap * sizeof(*o));
        if (!o) return false;
        t->orden = o;
        t->cap_orden = cap;
    }
    uint32_t k = 0;
    for (uint32_t py = py0; py < py1; py++)
        for (uint32_t px = px0; px < px1; px++, p++, k++) {
            t->orden[t->n_orden++] = p;
            p->c = (uint8_t)c;
            p->r = (uint8_t)r;
            p->k = k;
            p->util = util;
            p->x = px == px0 && (res->x0 & ((1u << ppx) - 1u)) ? t->x0 : (((uint64_t)px << ppx) << nl) * d->c[c].dx;
            p->y = py == py0 && (res->y0 & ((1u << ppy) - 1u)) ? t->y0 : (((uint64_t)py << ppy) << nl) * d->c[c].dy;
            for (int b = 0; b < nb; b++) {
                const kj_caja s = kj_caja_precinto(&bc[b], px, py, sx, sy);
                p->n = (uint8_t)(b + 1);
                if (s.x0 >= s.x1 || s.y0 >= s.y1) continue;
                const uint32_t cw = kj_techo2(s.x1, xcb) - (s.x0 >> xcb), ch = kj_techo2(s.y1, ycb) - (s.y0 >> ycb);
                if (!kj_gasta(d, 4 * (int64_t)cw * ch)) return false;
                p->s[b].cw = cw;
                p->s[b].ch = ch;
            }
        }
    return true;
}

/* Las resoluciones, bandas y precintos de la componente c de la tesela [x0, x1) x [y0, y1). */
static bool kj_componente(kj_tesela *t, int c, uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1) {
    kj_dec *d = t->d;
    const kj_cod *cod = &t->a->cod[c];
    const kj_cua *cua = &t->a->cua[c];
    kj_tcomp *tc = &t->c[c];
    const int nl = cod->niveles, prec = d->c[c].prec;
    const uint32_t cx0 = kj_techo_div(x0, d->c[c].dx), cx1 = kj_techo_div(x1, d->c[c].dx);
    const uint32_t cy0 = kj_techo_div(y0, d->c[c].dy), cy1 = kj_techo_div(y1, d->c[c].dy);
    tc->niveles = nl > d->red ? nl - d->red : 0;
    tc->faltan = d->red > nl ? d->red - nl : 0;
    const int descarta = nl - tc->niveles;
    tc->fijo = cod->rev ? 0 : prec <= KJ_FIJO ? KJ_FIJO : 2 * KJ_FIJO - prec;
    if (tc->fijo < 0) tc->fijo = 0;
    tc->x0 = kj_techo2(cx0, descarta);
    tc->y0 = kj_techo2(cy0, descarta);
    tc->w = kj_techo2(cx1, descarta) - tc->x0;
    tc->h = kj_techo2(cy1, descarta) - tc->y0;
    if (d->c[c].util && tc->w && tc->h) {
        if (!kj_gasta(d, (int64_t)tc->w * tc->h)) return false;
        tc->coef = (int32_t *)kj_pedir(&t->mem, (size_t)tc->w * tc->h, sizeof(int32_t));
        tc->g = tc->coef ? (kj_rejilla *)calloc((size_t)tc->niveles + 1, 3 * sizeof(kj_rejilla)) : NULL;
        if (!tc->g) return false;
    }
    size_t desde = 0;
    for (int r = 0; r <= nl; r++) {
        const int n = nl - r;
        const kj_caja res = {kj_techo2(cx0, n), kj_techo2(cy0, n), kj_techo2(cx1, n), kj_techo2(cy1, n)};
        kj_caja bc[3];
        const int nb = r ? 3 : 1;
        kj_banda *const banda = tc->banda[r] = (kj_banda *)kj_pedir(&t->mem, (size_t)nb, sizeof(*banda));
        if (!banda) return false;
        for (int b = 0; b < nb; b++) {
            const int o = r ? b + 1 : 0, nivel = r ? n + 1 : nl;
            bc[b] = kj_caja_banda(&(kj_caja){cx0, cy0, cx1, cy1}, o, nivel);
            const int i = r ? 3 * (r - 1) + o : 0;
            const uint16_t q = cua->estilo == 1 ? cua->paso[0] : i < cua->n ? cua->paso[i] : 0;
            int eps = q >> 11;
            if (cua->estilo == 1 && r > 1) eps = eps > r - 1 ? eps - (r - 1) : 0;
            kj_banda *const z = &banda[b];
            z->orient = (uint8_t)o;
            z->rev = cod->rev;
            z->estilo = cod->estilo;
            z->roi = t->a->roi[c];
            z->planos = cua->guarda + eps - 1 + z->roi;
            /* Paso: 2^(R - eps) (1 + mant / 2^11), con R = bits + ganancia de la banda (E.1.1). Los coeficientes salen
             * de los bloques por dos: de ahí el - 1. */
            z->mant = 2048 + (q & 2047);
            z->desp = prec + (o == 0 ? 0 : o == 3 ? 2 : 1) - eps - 11 + tc->fijo - 1;
            if (tc->g && r <= tc->niveles) {
                z->g = &tc->g[3 * r + b];
                *z->g = (kj_rejilla){.x0 = bc[b].x0, .y0 = bc[b].y0, .x1 = bc[b].x1, .y1 = bc[b].y1, .desde = desde};
                z->coef = tc->coef + desde;
                desde += (size_t)(bc[b].x1 - bc[b].x0) * (bc[b].y1 - bc[b].y0);
            }
            const int baja = nivel - descarta;
            if (tc->faltan || baja < 0) {
                z->rx1 = z->ry1 = INT64_MAX;
            } else {
                const int64_t ox = -(int64_t)bc[b].x0, oy = -(int64_t)bc[b].y0;
                z->rx0 = kj_desde(d->plano[c].rx0, baja) + ox;
                z->ry0 = kj_desde(d->plano[c].ry0, baja) + oy;
                z->rx1 = kj_hasta(d->plano[c].rx1, baja) + ox;
                z->ry1 = kj_hasta(d->plano[c].ry1, baja) + oy;
            }
        }
        tc->r[r] = res;
        if (!kj_resolucion(t, c, r, &res, nb, banda, bc)) return false;
    }
    return true;
}

/* ==================== Paquetes (B.9 y B.10) ==================== */

static uint32_t kj_bit(kj_tesela *t) {
    if (t->bn == 0) {
        if (t->bp >= t->bfin) {
            t->mal = true;
            return 0;
        }
        t->bn = t->bb == 0xFF ? 7 : 8; /* tras un FF hay un bit de relleno */
        t->bb = *t->bp++;
    }
    t->bn--;
    return (t->bb >> t->bn) & 1u;
}

static uint32_t kj_leer_bits(kj_tesela *t, int n) {
    uint32_t v = 0;
    while (n-- > 0) v = (v << 1) | kj_bit(t);
    return v;
}

/* ¿Vale menos que tope la hoja (x, y) del árbol? */
static bool kj_etiqueta(kj_tesela *t, kj_nodo *a, uint32_t w, uint32_t h, uint32_t x, uint32_t y, uint32_t tope) {
    kj_nodo *camino[34];
    int n = 0;
    for (;;) {
        camino[n++] = a + (size_t)y * w + x;
        if ((w <= 1 && h <= 1) || n == 34) break;
        a += (size_t)w * h;
        w = (w + 1) / 2;
        h = (h + 1) / 2;
        x /= 2;
        y /= 2;
    }
    uint32_t bajo = 0;
    while (n-- > 0) {
        kj_nodo *q = camino[n];
        if (bajo < q->bajo) bajo = q->bajo;
        while (bajo < tope && bajo < q->v) {
            if (kj_bit(t)) q->v = (uint16_t)bajo;
            else if (t->mal) return false;
            else bajo++;
        }
        q->bajo = (uint16_t)bajo;
    }
    return camino[0]->v < tope;
}

static int kj_log2(uint32_t v) {
    int n = 0;
    while (v >>= 1) n++;
    return n;
}

/* Cuántas pasadas caben en el segmento que empieza tras uno de ant (0: el primero). D.4 y D.6. */
static uint8_t kj_seg_max(uint8_t estilo, uint8_t ant) {
    if (estilo & 4) return 1;                                        /* se termina en cada pasada */
    if (estilo & 1) return ant == 0 ? 10 : ant == 2 ? 1 : 2;         /* con las crudas aparte */
    return 255;
}

/* La cabecera de un paquete con lo que trae para el bloque (x, y) de la banda b. Suma en total los bytes. */
static bool kj_cab_bloque(kj_tesela *t, kj_prec *p, int b, uint32_t x, uint32_t y, uint32_t capa, uint64_t *total) {
    const uint32_t cw = p->s[b].cw, ch = p->s[b].ch;
    kj_bloque *q = &p->s[b].b[(size_t)y * cw + x];
    if (q->incluido ? !kj_bit(t) : !kj_etiqueta(t, p->s[b].inc, cw, ch, x, y, capa + 1)) return !t->mal;
    if (!q->incluido) {
        uint32_t z = 1;
        while (!kj_etiqueta(t, p->s[b].cero, cw, ch, x, y, z))
            if (t->mal || ++z > 80) return false;
        const int planos = q->banda->planos - (int)(z - 1);
        q->planos = planos < 1 || planos > 30 ? 0 : (uint8_t)planos;
        q->incluido = true;
        q->lblock = 3;
    }
    uint32_t n = 1;
    if (kj_bit(t)) {
        n = 2;
        if (kj_bit(t)) {
            n = 3 + kj_leer_bits(t, 2);
            if (n == 6) {
                n = 6 + kj_leer_bits(t, 5);
                if (n == 37) n = 37 + kj_leer_bits(t, 7);
            }
        }
    }
    while (kj_bit(t))
        if (++q->lblock > 32) return false;
    while (n > 0 && !t->mal) {
        const bool nuevo = q->seg == q->seg_max;
        if (nuevo) {
            q->seg_max = kj_seg_max(q->banda->estilo, q->seg_max);
            q->seg = 0;
        }
        uint32_t k = (uint32_t)(q->seg_max - q->seg);
        if (q->seg_max == 255) k = n; /* sin límite */
        if (k > n) k = n;
        const int bits = q->lblock + kj_log2(k);
        if (bits > 32) return false;
        const uint32_t largo = kj_leer_bits(t, bits);
        if (t->mal) return false;
        *total += largo;
        if (p->util) {
            kj_dato *z = (kj_dato *)kj_pedir(&t->mem, 1, sizeof(*z));
            if (!z) return false;
            z->n = largo;
            z->pasadas = (uint8_t)k;
            z->nuevo = nuevo;
            if (q->ultimo) q->ultimo->sig = z;
            else q->primero = z;
            q->ultimo = z;
            if (!q->pend) q->pend = z;
        }
        /* El último segmento sin límite se queda siempre a medias. */
        q->seg = q->seg_max == 255 ? 1 : (uint8_t)(q->seg + k);
        n -= k;
    }
    return !t->mal;
}

/* El paquete de una capa de un precinto. false: no se puede seguir leyendo la tesela. */
static bool kj_paquete(kj_tesela *t, kj_prec *p, uint32_t capa) {
    if (t->a->sop && t->fin - t->p >= 6 && t->p[0] == 0xFF && t->p[1] == 0x91) t->p += 6;
    const bool aparte = t->hp != NULL;
    t->bp = aparte ? t->hp : t->p;
    t->bfin = aparte ? t->hfin : t->fin;
    t->bb = 0;
    t->bn = 0;
    uint64_t total = 0;
    bool ok = true;
    if (kj_bit(t)) {
        ok = kj_bloques(t, p);
        for (int b = 0; ok && b < p->n; b++)
            for (uint32_t y = 0; ok && y < p->s[b].ch; y++)
                for (uint32_t x = 0; ok && x < p->s[b].cw; x++) ok = kj_cab_bloque(t, p, b, x, y, capa, &total);
        if (!kj_gasta(t->d, 1 + (int64_t)p->s[0].cw * p->s[0].ch)) ok = false;
    }
    if (t->mal) ok = false;
    if (t->bb == 0xFF && t->bp < t->bfin) t->bp++; /* el byte de relleno tras un FF final */
    if (t->a->eph && t->bfin - t->bp >= 2 && t->bp[0] == 0xFF && t->bp[1] == 0x92) t->bp += 2;
    if (aparte) t->hp = t->bp;
    else t->p = t->bp;
    if (ok && !p->util) {
        if (total > (uint64_t)(t->fin - t->p)) return false;
        t->p += total;
        return true;
    }
    for (int b = 0; b < p->n; b++)
        for (size_t i = 0; p->s[b].b && i < (size_t)p->s[b].cw * p->s[b].ch; i++) {
            kj_bloque *q = &p->s[b].b[i];
            for (kj_dato *z = q->pend; z; z = z->sig) {
                if (!ok || z->n > (uint64_t)(t->fin - t->p)) { /* cortado: el bloque se queda con lo anterior */
                    ok = false;
                    break;
                }
                z->p = t->p;
                t->p += z->n;
                q->pasadas += z->pasadas;
            }
            q->pend = NULL;
        }
    return ok;
}

#define KJ_CMP(a, b) if ((a) != (b)) return (a) < (b) ? -1 : 1
/* LRCP y RLCP: resolución, componente, posición. */
static int kj_cmp_rc(const void *u, const void *v) {
    const kj_prec *a = *(kj_prec *const *)u, *b = *(kj_prec *const *)v;
    KJ_CMP(a->r, b->r); KJ_CMP(a->c, b->c); KJ_CMP(a->k, b->k);
    return 0;
}
static int kj_cmp_rpcl(const void *u, const void *v) {
    const kj_prec *a = *(kj_prec *const *)u, *b = *(kj_prec *const *)v;
    KJ_CMP(a->r, b->r); KJ_CMP(a->y, b->y); KJ_CMP(a->x, b->x); KJ_CMP(a->c, b->c); KJ_CMP(a->k, b->k);
    return 0;
}
static int kj_cmp_pcrl(const void *u, const void *v) {
    const kj_prec *a = *(kj_prec *const *)u, *b = *(kj_prec *const *)v;
    KJ_CMP(a->y, b->y); KJ_CMP(a->x, b->x); KJ_CMP(a->c, b->c); KJ_CMP(a->r, b->r); KJ_CMP(a->k, b->k);
    return 0;
}
static int kj_cmp_cprl(const void *u, const void *v) {
    const kj_prec *a = *(kj_prec *const *)u, *b = *(kj_prec *const *)v;
    KJ_CMP(a->c, b->c); KJ_CMP(a->y, b->y); KJ_CMP(a->x, b->x); KJ_CMP(a->r, b->r); KJ_CMP(a->k, b->k);
    return 0;
}
#undef KJ_CMP

/* Los paquetes de un volumen de progresión (B.12). false: no se puede seguir. */
static bool kj_progresion(kj_tesela *t, const kj_poc *o) {
    static int (*const cmp[5])(const void *, const void *) = {kj_cmp_rc, kj_cmp_rc, kj_cmp_rpcl, kj_cmp_pcrl, kj_cmp_cprl};
    if (o->prog > 4) return false;
    if (t->prog != o->prog) {
        if (!kj_gasta(t->d, 8 * (int64_t)t->n_orden)) return false;
        qsort(t->orden, t->n_orden, sizeof(*t->orden), cmp[o->prog]);
        t->prog = o->prog;
    }
    const uint32_t capas = o->capas < t->a->capas ? o->capas : t->a->capas;
    /* Se recorren tramos del orden: por cada uno, todas las capas. El tramo es todo (LRCP), una resolución (RLCP) o un
     * precinto (las demás). */
    for (size_t i = 0, j; i < t->n_orden; i = j) {
        if (o->prog == 0) {
            j = t->n_orden;
        } else {
            for (j = i + 1; o->prog == 1 && j < t->n_orden && t->orden[j]->r == t->orden[i]->r;) j++;
        }
        for (uint32_t l = 0; l < capas; l++) {
            if (!kj_gasta(t->d, 1 + (int64_t)((j - i) >> 2))) return false;
            for (size_t k = i; k < j; k++) {
                kj_prec *p = t->orden[k];
                if (p->capa != l || p->r < o->r0 || p->r >= o->r1 || p->c < o->c0 || p->c >= o->c1) continue;
                if (!kj_paquete(t, p, l)) return false;
                p->capa++;
            }
        }
    }
    return true;
}

/* ==================== Bloques de código: EBCOT (anexo D) ==================== */

/* La ventana de una columna de cuatro coeficientes: tres columnas por las seis filas de la de arriba a la de debajo, tres
 * bits por fila. Al coeficiente i le tocan los nueve bits que empiezan en 3 i: NO, N, NE, O, él, E, SO, S, SE. Encima van
 * lo visto en el plano y lo ya refinado, también cada tres bits. Los signos van aparte: solo se miran al leer otro. */
enum {
    KJ_EL = 1 << 4, KJ_VEC = 0x1EF, KJ_VENTANA = (1 << 18) - 1,
    KJ_VISTO = KJ_EL << 14, KJ_REFINADO = KJ_EL << 15,
    KJ_LOS4 = 0x249 /* por uno de los de arriba: los cuatro coeficientes */
};

enum { KJ_CX_SIGNO = 9, KJ_CX_REF = 14, KJ_CX_RACHA = 17, KJ_CX_UNI = 18, KJ_CX_N = 19 };

/* El contexto lleva puesto lo que pide el camino corto: Qe en los 16 bits altos y el byte de kripta_mq.inc en los bajos. */
typedef uint32_t kj_cx;

typedef struct kj_tablas {
    uint8_t cero[4][512]; /* contexto de significación por orientación y ventana */
    uint8_t signo[256];   /* contexto del signo | inversión << 7; en los bits impares si N, O, E y S lo son, y sus signos
                           * en los pares de debajo */
    kj_cx cx[94], sig[188]; /* los contextos, y el siguiente de cada uno si sale el más probable o el menos */
} kj_tablas;

static void kj_hacer_tablas(kj_tablas *t) {
    for (int v = 0; v < 512; v++) {
        const int h = (v >> 3 & 1) + (v >> 5 & 1), ve = (v >> 1 & 1) + (v >> 7 & 1);
        const int d = (v & 1) + (v >> 2 & 1) + (v >> 6 & 1) + (v >> 8 & 1);
        for (int o = 0; o < 4; o++) { /* tabla D.1 */
            const int a = o == 1 ? ve : h, b = o == 1 ? h : ve, s = h + ve;
            int c;
            if (o < 3) c = a == 2 ? 8 : a == 1 ? (b ? 7 : d ? 6 : 5) : b ? 2 + b : d > 1 ? 2 : d;
            else c = d > 2 ? 8 : d == 2 ? (s ? 7 : 6) : d == 1 ? 3 + (s > 1 ? 2 : s) : s > 1 ? 2 : s;
            t->cero[o][v] = (uint8_t)c;
        }
    }
    for (int v = 0; v < 256; v++) {
#define KJ_APORTA(i) ((v >> (i) & 1) ? ((v >> ((i) - 1)) & 1 ? -1 : 1) : 0)
        int x = KJ_APORTA(3) + KJ_APORTA(5), y = KJ_APORTA(1) + KJ_APORTA(7);
#undef KJ_APORTA
        x = x > 0 ? 1 : x < 0 ? -1 : 0;
        y = y > 0 ? 1 : y < 0 ? -1 : 0;
        const bool inv = x < 0 || (x == 0 && y < 0); /* tablas D.2 y D.3 */
        if (inv) { x = -x; y = -y; }
        t->signo[v] = (uint8_t)((x ? 12 + y : 9 + y) | (inv ? 128 : 0));
    }
    for (uint32_t i = 0; i < 94; i++) t->cx[i] = (uint32_t)mq_tabla[i].qe << 16 | i;
    for (uint32_t i = 0; i < 94; i++) {
        t->sig[2 * i] = t->cx[mq_tabla[i].mps];
        t->sig[2 * i + 1] = t->cx[mq_tabla[i].lps];
    }
}

/* El MQ de kripta_mq.inc, con los mismos bits (también con datos rotos) y sin saltos: con símbolos casi al azar, el
 * procesador no acierta cuál toca. A y C van en los 16 bits altos de 64 y, debajo de C, los bits ya leídos que esperan. */
typedef struct kj_mq {
    const uint8_t *p, *fin; /* p: el último byte metido en C */
    uint64_t a, c;
    int hay;                /* bits que esperan */
} kj_mq;

#define KJ_DENTRO static inline __attribute__((always_inline))

/* Mete en C los bytes que quepan. Tras un FF va un byte de siete bits; si trae acarreo hay que esperar a que no quede
 * ninguno por delante (hay == 0), que es cuando lo suma la norma. */
KJ_DENTRO void kj_mq_leer(kj_mq *q) {
    if (q->hay <= 16 && q->fin - q->p > 4) {
        uint32_t v, w;
        memcpy(&v, q->p, 4);
        if (!((~v - 0x01010101u) & v & 0x80808080u)) { /* ninguno de los cuatro es FF */
            memcpy(&w, q->p + 1, 4);
            q->c += (uint64_t)__builtin_bswap32(w) << (16 - q->hay);
            q->p += 4;
            q->hay += 32;
            return;
        }
    }
    while (q->hay <= 40) {
        const size_t n = (size_t)(q->fin - q->p);
        const uint32_t b0 = n > 0 ? q->p[0] : 0xFFu, b1 = n > 1 ? q->p[1] : 0xFFu;
        if (b0 != 0xFFu) {
            q->c += (uint64_t)b1 << (40 - q->hay);
            q->p++;
            q->hay += 8;
        } else if (b1 > 0x8Fu) { /* un marcador, o el final: unos sin avanzar */
            q->c += (uint64_t)0xFFu << (40 - q->hay);
            q->hay += 8;
        } else {
            if (b1 >= 0x80u && q->hay > 0) return;
            q->c += (uint64_t)b1 << (41 - q->hay);
            q->p++;
            q->hay += 7;
        }
    }
}

static void kj_mq_iniciar(kj_mq *q, const uint8_t *p, size_t n) {
    q->p = p;
    q->fin = p + n;
    q->hay = 0;
    q->a = (uint64_t)1 << 63;
    q->c = (uint64_t)(n ? p[0] : 0xFFu) << 48;
    kj_mq_leer(q);
    q->hay -= 7;
    q->c <<= 7;
}

KJ_DENTRO uint32_t kj_mq_bit(kj_mq *q, const kj_tablas *tab, kj_cx *cx) {
    const uint32_t e = *cx;
    const uint64_t qe = (uint64_t)(e & 0xFFFF0000u) << 32, a = q->a - qe;
    const bool abajo = q->c < qe;
    const uint32_t menos = (uint32_t)(abajo ^ (a < qe)); /* sale el menos probable */
    const uint32_t sig = tab->sig[(e & 127u) * 2u + menos];
    q->a = abajo ? qe : a;
    q->c -= abajo ? 0 : qe;
    int s = __builtin_clzll(q->a);
    *cx = s ? sig : e;
    if (__builtin_expect(s > q->hay, 0)) {
        kj_mq_leer(q);
        while (s > q->hay) {
            q->a <<= q->hay;
            q->c <<= q->hay;
            s -= q->hay;
            q->hay = 0;
            kj_mq_leer(q);
        }
    }
    q->a <<= s;
    q->c <<= s;
    q->hay -= s;
    return (e & 1u) ^ menos;
}

typedef struct kj_crudo { /* bits sin codificar (D.6) */
    const uint8_t *p, *fin;
    uint32_t b;
    int n;
} kj_crudo;

static uint32_t kj_crudo_bit(kj_crudo *r) {
    if (r->n == 0) {
        r->n = r->b == 0xFF ? 7 : 8;
        r->b = r->p < r->fin ? *r->p++ : 0xFFu;
    }
    r->n--;
    return (r->b >> r->n) & 1u;
}

typedef struct kj_t1 {
    const kj_tablas *tab;
    uint32_t f[(1024 + 2) * (1 + 2)]; /* ventanas: una fila por franja, con una columna y una franja de más a cada lado */
    uint8_t g[(1024 + 2) * (1 + 2)];  /* los signos de la columna, de la fila de arriba (bit 0) a la de debajo (bit 5) */
    uint32_t v[4096];                 /* magnitudes por dos, de cuatro en cuatro, con el signo en el bit 31; el bit bajo es
                                       * la mitad del último plano leído */
    int w, h;
    bool causal;
    kj_cx cx[KJ_CX_N];
    kj_mq mq;
    kj_crudo crudo;
    kj_buf buf;
} kj_t1;

/* Lo que usa una pasada, en variables suyas para que el compilador lo tenga en registros. */
typedef struct kj_pas {
    const kj_tablas *tab;
    const uint8_t *cero;
    kj_mq mq;
    kj_cx cx[KJ_CX_N];
    ptrdiff_t w;
    bool causal;
} kj_pas;

/* El coeficiente i de la columna de ventana f y signos g pasa a ser significativo. La ventana de la propia columna, s, la
 * tiene quien llama. */
KJ_DENTRO uint32_t kj_significa(const kj_pas *p, uint32_t *f, uint8_t *g, uint32_t s, int i, uint32_t neg) {
    const ptrdiff_t paso = p->w + 2;
    f[-1] |= (uint32_t)(KJ_EL << 1) << 3 * i;
    f[1] |= (uint32_t)(KJ_EL >> 1) << 3 * i;
    g[0] |= (uint8_t)(neg << (i + 1));
    if (i == 0 && !p->causal) { /* si es causal, la franja de arriba no ve esta */
        f[-paso - 1] |= 4u << 15;
        f[-paso] |= 2u << 15;
        f[-paso + 1] |= 1u << 15;
        g[-paso] |= (uint8_t)(neg << 5);
    } else if (i == 3) {
        f[paso - 1] |= 4u;
        f[paso] |= 2u;
        f[paso + 1] |= 1u;
        g[paso] |= (uint8_t)neg;
    }
    return s | (uint32_t)KJ_EL << 3 * i;
}

KJ_DENTRO uint32_t kj_leer_signo(kj_pas *p, const uint8_t *g, uint32_t s, int i) {
    const uint32_t k = (s >> 3 * i & 0xAAu) | (g[0] >> i & 1u) | (g[-1] >> (i + 1) & 1u) << 2 |
                       (g[1] >> (i + 1) & 1u) << 4 | (g[0] >> (i + 2) & 1u) << 6;
    const uint8_t c = p->tab->signo[k];
    return kj_mq_bit(&p->mq, p->tab, &p->cx[c & 127]) ^ (uint32_t)(c >> 7);
}

/* Las tres pasadas sobre una franja de n filas. Con n y crudo constantes salen desenrolladas. */
KJ_DENTRO void kj_franja_significa(kj_pas *p, kj_crudo *r, uint32_t *f, uint8_t *g, uint32_t *v, uint32_t val, int n) {
    const uint32_t filas = KJ_LOS4 & ((1u << 3 * n) - 1u);
    for (ptrdiff_t x = 0; x < p->w; x++, f++, g++, v += 4) {
        uint32_t s = *f;
        if (!(s & KJ_VENTANA)) continue;
        /* Van los que tienen algún vecino significativo y no lo son. */
        uint32_t h = s | s >> 1 | s >> 2;
        h |= h >> 3 | h >> 6;
        uint32_t van = h & ~(s >> 4) & filas;
        while (van) {
            const int tres = __builtin_ctz(van), i = tres * 11 >> 5; /* tres / 3 */
            const uint32_t k = s >> tres;
            van &= van - 1u;
            s |= (uint32_t)KJ_VISTO << tres;
            if (r ? kj_crudo_bit(r) : kj_mq_bit(&p->mq, p->tab, &p->cx[p->cero[k & 511]])) {
                const uint32_t neg = r ? kj_crudo_bit(r) : kj_leer_signo(p, g, s, i);
                s = kj_significa(p, f, g, s, i, neg);
                v[i] = val | neg << 31;
                van |= 8u << tres & ~(s >> 4) & filas; /* el de debajo ya tiene uno */
            }
        }
        *f = s;
    }
}

KJ_DENTRO void kj_franja_refina(kj_pas *p, kj_crudo *r, uint32_t *f, uint32_t *v, uint32_t medio) {
    for (ptrdiff_t x = 0; x < p->w; x++, f++, v += 4) {
        const uint32_t s = *f, van = s & ~(s >> 14) & KJ_EL * KJ_LOS4;
        if (!van) continue;
        for (int i = 0; i < 4; i++) {
            if (!(van >> 3 * i & KJ_EL)) continue;
            const uint32_t k = s >> 3 * i;
            const int c = KJ_CX_REF + ((k & KJ_REFINADO) ? 2 : (k & KJ_VEC) ? 1 : 0);
            const uint32_t uno = r ? kj_crudo_bit(r) : kj_mq_bit(&p->mq, p->tab, &p->cx[c]);
            v[i] += ((0u - uno) & 2u * medio) - medio;
        }
        *f = s | van << 15;
    }
}

KJ_DENTRO void kj_franja_limpia(kj_pas *p, uint32_t *f, uint8_t *g, uint32_t *v, uint32_t val, int n) {
    for (ptrdiff_t x = 0; x < p->w; x++, f++, g++, v += 4) {
        uint32_t s = *f;
        int i = 0;
        bool ya = false; /* la racha dice que el coeficiente i es significativo */
        if (s == 0 && n == 4) {
            if (!kj_mq_bit(&p->mq, p->tab, &p->cx[KJ_CX_RACHA])) continue;
            i = (int)(kj_mq_bit(&p->mq, p->tab, &p->cx[KJ_CX_UNI]) << 1);
            i += (int)kj_mq_bit(&p->mq, p->tab, &p->cx[KJ_CX_UNI]);
            ya = true;
        } else if (((s | s >> 14) & KJ_EL * KJ_LOS4) == KJ_EL * KJ_LOS4) {
            *f = s & ~(uint32_t)(KJ_VISTO * KJ_LOS4);
            continue;
        }
        for (; i < n; i++) {
            const uint32_t k = s >> 3 * i;
            if (!(k & (KJ_EL | KJ_VISTO)) && (ya || kj_mq_bit(&p->mq, p->tab, &p->cx[p->cero[k & 511]]))) {
                const uint32_t neg = kj_leer_signo(p, g, s, i);
                s = kj_significa(p, f, g, s, i, neg);
                v[i] = val | neg << 31;
            }
            ya = false;
        }
        *f = s & ~(uint32_t)(KJ_VISTO * KJ_LOS4);
    }
}

/* Una pasada del bloque (0 significación, 1 refinado, 2 limpieza) del plano dado. */
static void kj_pasada(kj_t1 *t, const uint8_t *cero, int tipo, int plano, bool crudo) {
    const uint32_t medio = 1u << (plano - 1);
    const size_t paso = (size_t)t->w + 2u;
    kj_pas p = {.tab = t->tab, .cero = cero, .mq = t->mq, .w = t->w, .causal = t->causal};
    memcpy(p.cx, t->cx, sizeof(p.cx));
    uint32_t *f = t->f + paso + 1, *v = t->v;
    uint8_t *g = t->g + paso + 1;
    for (int y = 0; y < t->h; y += 4, f += paso, g += paso, v += 4 * (size_t)t->w) {
        const int n = t->h - y;
        if (tipo == 1) {
            if (crudo) kj_franja_refina(&p, &t->crudo, f, v, medio);
            else kj_franja_refina(&p, NULL, f, v, medio);
        } else if (tipo == 2) {
            if (n >= 4) kj_franja_limpia(&p, f, g, v, 3 * medio, 4);
            else kj_franja_limpia(&p, f, g, v, 3 * medio, n);
        } else {
            if (crudo) kj_franja_significa(&p, &t->crudo, f, g, v, 3 * medio, n < 4 ? n : 4);
            else kj_franja_significa(&p, NULL, f, g, v, 3 * medio, n < 4 ? n : 4);
        }
    }
    t->mq = p.mq;
    memcpy(t->cx, p.cx, sizeof(p.cx));
}

static void kj_cx_iniciar(kj_t1 *t) { /* tabla D.7 */
    for (int i = 0; i < KJ_CX_N; i++) t->cx[i] = t->tab->cx[i == 0 ? 4 << 1 : i == KJ_CX_RACHA ? 3 << 1 : i == KJ_CX_UNI ? 46 << 1 : 0];
}

/* Deja los coeficientes del bloque, descuantizados, en su banda. */
static void kj_bloque_descodificar(kj_t1 *t, const kj_bloque *q) {
    const kj_banda *z = q->banda;
    const uint8_t *cero = t->tab->cero[z->orient];
    t->w = q->w;
    t->h = q->h;
    t->causal = z->estilo & 8;
    const size_t franjas = ((size_t)q->h + 3u) / 4u;
    memset(t->f, 0, ((size_t)q->w + 2u) * (franjas + 2u) * sizeof(t->f[0]));
    memset(t->g, 0, ((size_t)q->w + 2u) * (franjas + 2u));
    memset(t->v, 0, (size_t)q->w * franjas * 4u * sizeof(t->v[0]));
    kj_cx_iniciar(t);
    int plano = q->planos, tipo = 2; /* el plano 1 es el de las unidades: las magnitudes van por dos */
    uint32_t pasada = 0;
    for (const kj_dato *a = q->primero; a && pasada < q->pasadas && plano > 0;) {
        /* Un segmento: sus datos, seguidos, y sus pasadas. */
        const kj_dato *b = a->sig;
        const uint8_t *p = a->p;
        size_t n = a->n;
        uint32_t k = a->pasadas, vistas = pasada + a->pasadas;
        if (b && !b->nuevo && vistas < q->pasadas) {
            t->buf.n = 0;
            if (!kj_buf_mas(&t->buf, p, n)) break;
            for (; b && !b->nuevo && vistas < q->pasadas; b = b->sig) {
                if (!kj_buf_mas(&t->buf, b->p, b->n)) break;
                k += b->pasadas;
                vistas += b->pasadas;
            }
            p = t->buf.p;
            n = t->buf.n;
        }
        a = b;
        const bool crudo = (z->estilo & 1) && pasada >= 10 && tipo < 2;
        if (crudo) t->crudo = (kj_crudo){p, p + n, 0, 0};
        else kj_mq_iniciar(&t->mq, p, n);
        for (; k > 0 && plano > 0; k--, pasada++) {
            kj_pasada(t, cero, tipo, plano, crudo);
            if (tipo == 2) {
                if (z->estilo & 32) /* símbolos de control: cuatro bits que no dicen nada del dibujo */
                    for (int i = 0; i < 4; i++) kj_mq_bit(&t->mq, t->tab, &t->cx[KJ_CX_UNI]);
                plano--;
            }
            tipo = tipo == 2 ? 0 : tipo + 1;
            if (z->estilo & 2) kj_cx_iniciar(t);
        }
    }
    const bool roi = z->roi && z->roi < 31;
    const uint32_t *f = t->f + t->w + 3, *v = t->v;
    for (int y = 0; y < t->h; y += 4, f += 2) {
        int32_t *o = z->coef + (size_t)q->y * (z->g->x1 - z->g->x0) + (size_t)q->x * q->h + (size_t)y * q->w;
        for (int x = 0; x < t->w; x++, f++, v += 4, o++) {
            for (uint32_t van = *f >> 4 & KJ_LOS4; van; van &= van - 1u) {
                const int i = __builtin_ctz(van) * 11 >> 5;
                uint32_t m = v[i] & 0x7FFFFFFFu;
                if (roi && m >> (z->roi + 1)) m = m >> z->roi | 1u; /* con su media unidad */
                int64_t r = m >> 1;
                if (!z->rev) {
                    r = (int64_t)m * z->mant;
                    if (z->desp >= 0) r = z->desp > 18 ? INT32_MAX : r << z->desp;
                    else r = z->desp < -62 ? 0 : (r + ((int64_t)1 << (-z->desp - 1))) >> -z->desp;
                    if (r > (1 << 28)) r = 1 << 28;
                }
                o[(size_t)i * q->w] = (int32_t)(v[i] >> 31 ? -r : r);
            }
        }
    }
}

typedef struct kj_faena { /* tareas que se reparten los hilos */
    void (*hacer)(struct kj_faena *f, size_t i, kj_t1 *t);
    size_t n, sig;
    kj_tesela *t;
    int trozos;        /* de kj_tarea_acabar */
    kj_bloque **cola;  /* de kj_fase_bloque */
    kj_tablas tab;
} kj_faena;

static void kj_obrero(void *arg, int sin_uso) {
    (void)sin_uso;
    kj_faena *f = (kj_faena *)arg;
    kj_t1 *t = (kj_t1 *)malloc(sizeof(*t));
    if (!t) return;
    memset(&t->buf, 0, sizeof(t->buf));
    t->tab = &f->tab;
    for (;;) {
        const size_t i = __atomic_fetch_add(&f->sig, 1, __ATOMIC_RELAXED);
        if (i >= f->n) break;
        f->hacer(f, i, t);
    }
    free(t->buf.p);
    free(t);
}

/* Hace las n tareas, con hilos si el trabajo lo merece; cada una escribe en su sitio. */
static void kj_repartir(kj_faena *f, int hilos, int64_t trabajo) {
    f->sig = 0;
    if (hilos > KJ_HILOS_MAX) hilos = KJ_HILOS_MAX;
    if ((size_t)hilos > f->n) hilos = (int)f->n;
    if (trabajo < KJ_HILOS_MIN || hilos < 1) hilos = 1;
    kj_a_la_vez(kj_obrero, f, hilos);
}

static void kj_tarea_bloque(kj_faena *f, size_t i, kj_t1 *t) { kj_bloque_descodificar(t, f->t->bloque[i]); }

/* ==================== Transformada inversa (anexo F) ==================== */

#include "imagen/kripta_jpx_nucleos.inc"

static inline uint32_t kj_rejilla_ancho(const kj_rejilla *g) { return g->x1 > g->x0 ? kj_techo2(g->x1, g->xcb) - (g->x0 >> g->xcb) : 0; }
static inline uint32_t kj_rejilla_alto(const kj_rejilla *g) { return g->y1 > g->y0 ? kj_techo2(g->y1, g->ycb) - (g->y0 >> g->ycb) : 0; }

/* La fila y de una banda, que no está vacía, en o. Si no le llega ningún bloque, false, y no toca o. */
static bool kj_banda_fila(const kj_rejilla *g, const int32_t *coef, uint32_t y, int32_t *restrict o) {
    const uint32_t j = (g->y0 + y) >> g->ycb, nx = kj_rejilla_ancho(g);
    const uint8_t *hay = g->hay ? g->hay + (size_t)(j - (g->y0 >> g->ycb)) * nx : NULL;
    if (hay && !memchr(hay, 1, nx)) return false;
    const uint64_t a = (uint64_t)j << g->ycb, b = a + ((uint64_t)1 << g->ycb);
    const uint32_t y0 = a > g->y0 ? (uint32_t)a - g->y0 : 0, y1 = (b < g->y1 ? (uint32_t)b : g->y1) - g->y0, w = g->x1 - g->x0;
    const int32_t *de = coef + g->desde + (size_t)y0 * w;
    for (uint32_t i = 0, x = 0; x < w; i++) {
        const uint64_t fin = (((uint64_t)(g->x0 >> g->xcb) + i + 1) << g->xcb) - g->x0;
        const uint32_t n = (fin < w ? (uint32_t)fin : w) - x;
        if (!hay || hay[i]) memcpy(o + x, de + (size_t)(y - y0) * n, n * sizeof(int32_t));
        else memset(o + x, 0, n * sizeof(int32_t));
        de += (size_t)n * (y1 - y0);
        x += n;
    }
    return true;
}

/* Da en orden las filas de un nivel de una componente: a cada una de las bajas, le pide la suya al nivel de abajo. No escribe en coef,
 * así que cada hilo puede hacer las que le tocan, y de ningún nivel hay más que unas filas. */
typedef struct kj_lector {
    kj_ventana v; /* en el nivel 0, solo y */
    const kj_tcomp *c;
    int r, w, lw, lh, px, py;
    int32_t *b, *a;
} kj_lector;

/* La fila siguiente, como kj_ventana_dar. */
static int32_t *kj_lector_dar(kj_lector *l) {
    if (l->r > 0) return kj_ventana_dar(&l->v);
    if (!kj_banda_fila(l->c->g, l->c->coef, (uint32_t)l->v.y++, l->b)) memset(l->b, 0, (size_t)l->w * sizeof(int32_t));
    return l->b;
}

/* La fila k del nivel, sintetizada a lo ancho. */
static bool kj_lector_traer(void *de, int k, int32_t *o) {
    kj_lector *l = (kj_lector *)de;
    const kj_tcomp *c = l->c;
    const kj_rejilla *g = c->g + 3 * l->r;
    const bool alta = (k & 1) != l->py;
    const int j = (k - (alta ? 1 - l->py : l->py)) / 2, nb = l->lw, na = l->w - l->lw;
    int32_t *b = l->b;
    const bool hay_a = na && kj_banda_fila(&g[alta ? 2 : 0], c->coef, (uint32_t)j, l->a);
    if (!alta) {
        if (nb) b = kj_lector_dar(l - 1);
    } else if (!nb || !kj_banda_fila(&g[1], c->coef, (uint32_t)j, b)) {
        if (!hay_a) return false;
        memset(b, 0, (size_t)nb * sizeof(int32_t));
    }
    if (!hay_a) memset(l->a, 0, (size_t)na * sizeof(int32_t));
    kj_sintesis_fila(o, b, nb, l->a, na, l->px, l->v.rev);
    return true;
}

static inline size_t kj_redondo(size_t n) { return (n + KJ_BORDE - 1) / KJ_BORDE * KJ_BORDE; }

/* Los lectores de todos los niveles de la componente ic, uno detrás de otro, para dar las filas del último desde la y. Devuelve el
 * último, o NULL sin memoria; luego, kj_lector_soltar. */
static kj_lector *kj_lector_abrir(const kj_tesela *t, size_t ic, int y) {
    const kj_tcomp *c = &t->c[ic];
    size_t suma = 0;
    for (int r = 0; r <= c->niveles; r++) suma += (r ? 10u : 1u) * kj_redondo(c->r[r].x1 - c->r[r].x0);
    kj_lector *uno = (kj_lector *)calloc(1, ((size_t)c->niveles + 1) * sizeof(*uno) + suma * sizeof(int32_t));
    if (!uno) return NULL;
    int32_t *sitio = (int32_t *)(uno + c->niveles + 1);
    for (int r = c->niveles; r >= 0; r--) {
        kj_lector *l = uno + r;
        const kj_caja *z = &c->r[r], *b = &c->r[r > 0 ? r - 1 : 0];
        const int n = (int)(z->y1 - z->y0), p = z->y0 & 1;
        const size_t w = kj_redondo(z->x1 - z->x0);
        *l = (kj_lector){.c = c, .r = r, .w = (int)(z->x1 - z->x0), .lw = (int)(b->x1 - b->x0), .lh = (int)(b->y1 - b->y0), .px = z->x0 & 1, .py = p};
        l->b = sitio;
        l->v.y = y;
        sitio += w;
        if (r == 0) break;
        l->a = sitio;
        kj_ventana_abrir(&l->v, n, p, t->a->cod[ic].rev, (int)w, sitio + w, y);
        l->v.traer = kj_lector_traer;
        l->v.de = l;
        sitio += 9u * w;
        const int k = n > 1 && l->v.i > 1 ? l->v.i - 1 : 0; /* la primera que va a traer; y de ahí, la primera de las bajas */
        y = (k + ((k & 1) != p) - p) / 2;
    }
    return uno + c->niveles;
}

static void kj_lector_soltar(kj_lector *l) {
    if (l) free(l - l->r);
}

/* ==================== De los coeficientes a las muestras ==================== */

/* Dónde va en hechas la componente o el canal i de la tesela t. */
static inline size_t kj_cuenta(const kj_dec *d, size_t t, int i) { return t * (size_t)(d->nc > 4 ? d->nc : 4) + (size_t)i; }

static void kj_hecho(const kj_tesela *t, int i, uint64_t n) {
    if (t->d->hechas) __atomic_add_fetch(&t->d->hechas[kj_cuenta(t->d, t->cual, i)], n, __ATOMIC_RELAXED);
}

/* ¿Se cambian las tres primeras componentes (anexo G)? */
static bool kj_con_mct(const kj_tesela *t) {
    const kj_tcomp *c = t->c;
    if (!t->a->mct || t->d->nc < 3 || !c[0].coef) return false;
    for (int i = 1; i < 3; i++)
        if (!c[i].coef || c[i].w != c[0].w || c[i].h != c[0].h || c[i].fijo != c[0].fijo) return false;
    return true;
}

/* ¿Salen los canales de la imagen de las nk primeras componentes de la tesela, por su orden y todas con la misma caja? */
static bool kj_juntas(const kj_tesela *t) {
    const kj_dec *d = t->d;
    if (!d->px || (d->nk == 1 && kj_con_mct(t))) return false;
    const kj_tcomp *a = &t->c[0];
    if (a->x0 < d->plano[0].x0 || a->y0 < d->plano[0].y0 || a->x0 - d->plano[0].x0 + a->w > d->plano[0].w ||
        a->y0 - d->plano[0].y0 + a->h > d->plano[0].h) return false;
    for (int i = 0; i < d->nk; i++) {
        const kj_tcomp *b = &t->c[i];
        if (d->canal[i] != i || !b->coef || b->faltan || b->x0 != a->x0 || b->y0 != a->y0 || b->w != a->w || b->h != a->h) return false;
    }
    return true;
}

/* La fila y de la componente c de la tesela, en su plano o en los octetos de su canal. Devuelve cuántas muestras ha puesto. */
static uint64_t kj_poner_fila(const kj_tesela *t, int c, int y, const int32_t *a) {
    const kj_dec *d = t->d;
    const kj_tcomp *tc = &t->c[c];
    const uint32_t px = d->plano[c].x0, pw = d->plano[c].w, ay = tc->y0 + (uint32_t)y, resto = (1u << tc->faltan) - 1u;
    if (ay & resto) return 0; /* más resolución de la pedida: se toma una de cada 2^falta */
    const uint32_t oy = (ay >> tc->faltan) - d->plano[c].y0;
    if (oy >= d->plano[c].h) return 0;
    uint16_t *o = d->px ? NULL : d->plano[c].v + (size_t)oy * pw;
    if (o && !tc->faltan && tc->x0 >= px && tc->x0 - px + tc->w <= pw) {
        kj_muestras(o + (tc->x0 - px), a, tc->w, tc->fijo, d->c[c].prec);
        return tc->w;
    }
    uint64_t puestas = 0;
    for (uint32_t x = 0; x < tc->w; x++) {
        const uint32_t ax = tc->x0 + x, ox = (ax >> tc->faltan) - px;
        uint16_t v;
        if ((ax & resto) || ox >= pw) continue;
        kj_muestras(&v, a + x, 1, tc->fijo, d->c[c].prec);
        if (o) o[ox] = v;
        for (int i = 0; !o && i < d->nk; i++)
            if (d->canal[i] == c) d->px[((size_t)oy * pw + ox) * (size_t)d->nk + (size_t)i] = (uint8_t)v;
        puestas++;
    }
    return puestas;
}

/* Las filas de la componente c de la tesela que hacen falta, de y0 a y1. */
static bool kj_filas_que(const kj_tesela *t, int c, int *y0, int *y1) {
    const kj_tcomp *tc = &t->c[c];
    if (!tc->coef) return false;
    const int64_t h = tc->h, a = t->d->plano[c].ry0 - tc->y0 - 2, b = t->d->plano[c].ry1 - tc->y0 + 3; /* dos de más por cada lado */
    *y0 = tc->faltan || a < 0 ? 0 : (int)(a < h ? a : h);
    *y1 = tc->faltan || b > h ? (int)h : (int)(b < 0 ? 0 : b);
    return *y1 > *y0;
}

/* El trozo k de m de las filas de las n componentes desde la c, todas de la misma medida: las sintetiza, cambia las tres primeras si mct,
 * redondea y las deja en la imagen. juntas: lo que dice kj_juntas. */
static void kj_acabar_filas(const kj_tesela *t, int c, int n, bool mct, bool juntas, int k, int m) {
    enum { LOTE = 256 };
    const kj_dec *d = t->d;
    const int w = (int)t->c[c].w;
    int a = 0, b = 0, y0, y1;
    if (!kj_filas_que(t, c, &a, &b)) return;
    bp_p_banda(a, b - a, m, k, &y0, &y1);
    kj_lector *l[4] = {NULL, NULL, NULL, NULL};
    bool hay = y1 > y0;
    for (int i = 0; hay && i < n; i++) hay = (l[i] = kj_lector_abrir(t, (size_t)(c + i), y0)) != NULL;
    uint64_t puestas[4] = {0};
    for (int y = y0; hay && y < y1; y++) {
        int32_t *v[4];
        for (int i = 0; i < n; i++) v[i] = kj_lector_dar(l[i]);
        uint8_t *o = juntas ? d->px + ((size_t)(t->c[0].y0 - d->plano[0].y0 + (uint32_t)y) * d->plano[0].w + (t->c[0].x0 - d->plano[0].x0)) * (size_t)n : NULL;
        for (int x = 0; x < w && (mct || juntas); x += LOTE) {
            uint16_t u[4][LOTE];
            const uint16_t *const fila[4] = {u[0], u[1], u[2], u[3]};
            const size_t son = (size_t)(w - x < LOTE ? w - x : LOTE);
            if (mct) (t->a->cod[0].rev ? kj_rct : kj_ict)(v[0] + x, v[1] + x, v[2] + x, son);
            for (int i = 0; juntas && i < n; i++) kj_muestras(u[i], v[i] + x, son, t->c[i].fijo, 8);
            if (juntas) kj_octetos(o + (size_t)x * (size_t)n, fila, n, son);
        }
        for (int i = 0; i < n; i++) puestas[i] += juntas ? (uint64_t)w : kj_poner_fila(t, c + i, y, v[i]);
    }
    for (int i = 0; i < n; i++) {
        kj_lector_soltar(l[i]);
        if (!d->px || juntas) kj_hecho(t, c + i, puestas[i]);
        for (int j = 0; d->px && !juntas && j < d->nk; j++)
            if (d->canal[j] == c + i) kj_hecho(t, j, puestas[i]);
    }
}

/* El trozo k de m de la tesela. */
static void kj_acabar(const kj_tesela *t, int k, int m) {
    const bool mct = kj_con_mct(t);
    if (kj_juntas(t)) {
        kj_acabar_filas(t, 0, t->d->nk, mct, true, k, m);
        return;
    }
    if (mct) kj_acabar_filas(t, 0, 3, true, false, k, m);
    for (int c = mct ? 3 : 0; c < t->d->nc; c++)
        if (t->c[c].coef) kj_acabar_filas(t, c, 1, false, false, k, m);
}

static void kj_tarea_acabar(kj_faena *f, size_t i, kj_t1 *sin_uso) {
    (void)sin_uso;
    kj_acabar(f->t, (int)i, f->trozos);
}

/* De los coeficientes de la tesela a la imagen, por trozos de filas. Cada uno empieza unas filas antes: con pocas, no compensa. */
static void kj_sintetizar(kj_tesela *t, kj_faena *f, int hilos) {
    int64_t suma = 0;
    int filas = 0;
    for (int c = 0; c < t->d->nc; c++) {
        int y0, y1;
        if (!kj_filas_que(t, c, &y0, &y1)) continue;
        suma += (int64_t)t->c[c].w * (y1 - y0);
        if (y1 - y0 > filas) filas = y1 - y0;
    }
    f->hacer = kj_tarea_acabar;
    f->trozos = hilos > 1 && suma >= KJ_HILOS_MIN ? 3 * hilos : 1;
    if (f->trozos > filas / KJ_FILAS_MIN) f->trozos = filas / KJ_FILAS_MIN + 1;
    f->n = (size_t)f->trozos;
    kj_repartir(f, hilos, suma);
}

/* Los bloques con algo que descodificar y que hacen falta, mientras quede trabajo. Devuelve cuánto suman. */
static int64_t kj_elegir_bloques(kj_tesela *t) {
    int64_t suma = 0;
    size_t n = 0;
    for (int vuelta = 0; vuelta < 2; vuelta++) {
        n = 0;
        for (size_t i = 0; i < t->n_orden; i++) {
            const kj_prec *p = t->orden[i];
            for (int b = 0; p->util && b < p->n; b++)
                for (size_t k = 0; p->s[b].b && k < (size_t)p->s[b].cw * p->s[b].ch; k++) {
                    kj_bloque *q = &p->s[b].b[k];
                    const kj_banda *z = q->banda;
                    if (!q->pasadas || !q->planos || !z->coef || q->x >= z->rx1 || q->y >= z->ry1 ||
                        (int64_t)q->x + q->w <= z->rx0 || (int64_t)q->y + q->h <= z->ry0) continue;
                    if (vuelta) t->bloque[n] = q;
                    n++;
                }
        }
        if (!vuelta) {
            if (!n) return 0;
            t->bloque = (kj_bloque **)malloc(n * sizeof(*t->bloque));
            if (!t->bloque) return 0;
        }
    }
    for (t->n_bloque = 0; t->n_bloque < n; t->n_bloque++) {
        const kj_bloque *q = t->bloque[t->n_bloque];
        const uint32_t max = 3u * q->planos - 2u;
        const int64_t k = (int64_t)(q->pasadas < max ? q->pasadas : max) * q->w * q->h + 256;
        if (!kj_gasta(t->d, k)) break;
        suma += k;
    }
    for (int c = 0; c < t->d->nc; c++) {
        kj_tcomp *tc = &t->c[c];
        const int n = tc->g ? 3 * (tc->niveles + 1) : 0;
        size_t son = 0;
        for (int i = 0; i < n; i++) son += (size_t)kj_rejilla_ancho(&tc->g[i]) * kj_rejilla_alto(&tc->g[i]);
        uint8_t *p = tc->hay = son ? (uint8_t *)calloc(son, 1) : NULL;
        for (int i = 0; p && i < n; i++) {
            tc->g[i].hay = p;
            p += (size_t)kj_rejilla_ancho(&tc->g[i]) * kj_rejilla_alto(&tc->g[i]);
        }
    }
    for (size_t i = 0; i < t->n_bloque; i++) {
        const kj_bloque *q = t->bloque[i];
        const kj_rejilla *g = q->banda->g;
        const uint32_t x = ((g->x0 + q->x) >> g->xcb) - (g->x0 >> g->xcb), y = ((g->y0 + q->y) >> g->ycb) - (g->y0 >> g->ycb);
        if (g->hay) g->hay[(size_t)y * kj_rejilla_ancho(g) + x] = 1;
    }
    return suma;
}

/* Una tesela con lo suyo, entre sus tres pasos: preparar, descodificar los bloques y acabar. */
typedef struct kj_obra {
    kj_tesela *t; /* NULL: no hay nada que hacer */
    kj_param *a;
    kj_buf datos, cabs;
    int64_t suma; /* lo que pesan sus bloques */
} kj_obra;

/* false si algo no cupo en la cuota de memoria. */
static bool kj_obra_soltar(kj_obra *o) {
    bool cabe = true;
    if (o->t) {
        cabe = !o->t->mem.corta;
        kj_soltar(&o->t->mem);
        free(o->t->orden);
        free(o->t->bloque);
        for (int c = 0; o->t->d && c < o->t->d->nc; c++) {
            free(o->t->c[c].hay);
            free(o->t->c[c].g);
        }
    }
    free(o->datos.p);
    free(o->cabs.p);
    free(o->a);
    free(o->t);
    *o = (kj_obra){0};
    return cabe;
}

/* Lee los paquetes de la tesela cuyas partes son parte[0..n) y elige sus bloques. false si algo no cupo en la cuota de memoria;
 * si no se puede hacer, o->t queda a NULL. */
static bool kj_preparar(kj_obra *o, kj_dec *d, const kj_parte *parte, size_t n) {
    *o = (kj_obra){.t = (kj_tesela *)calloc(1, sizeof(kj_tesela)), .a = (kj_param *)malloc(sizeof(kj_param))};
    kj_tesela *const t = o->t;
    kj_param *const a = o->a;
    if (!t || !a) goto nada;
    *a = d->par;
    memset(a->coc, 0, sizeof(a->coc));
    memset(a->qcc, 0, sizeof(a->qcc));
    t->d = d;
    t->a = a;
    t->mem.queda = d->mem.queda;
    t->prog = -1;
    bool poc = false, aparte = d->ppm.n > 0;
    for (size_t i = 0; i < n; i++) {
        if (aparte && !kj_buf_mas(&o->cabs, d->ppm.p + parte[i].ppm, parte[i].ppm_n)) goto nada;
        for (const uint8_t *p = parte[i].cab; parte[i].cab_fin - p >= 4;) {
            const size_t l = kj_be(p + 2, 2);
            if (p[1] == 0x5F && !poc) { /* el POC de la tesela sustituye al principal */
                a->n_poc = 0;
                poc = true;
            }
            if (p[1] == 0x61) {
                aparte = true;
                if (l > 3 && !kj_buf_mas(&o->cabs, p + 5, l - 3)) goto nada;
            } else if (!kj_marcador(d, a, p[1], p + 4, l - 2)) {
                goto nada;
            }
            p += 2 + l;
        }
        if (n > 1 && !kj_buf_mas(&o->datos, parte[i].p, (size_t)(parte[i].fin - parte[i].p))) goto nada;
    }
    t->p = n > 1 ? o->datos.p : parte[0].p;
    t->fin = n > 1 ? o->datos.p + o->datos.n : parte[0].fin;
    static const uint8_t vacio[1] = {0};
    if (aparte) {
        t->hp = o->cabs.p ? o->cabs.p : vacio;
        t->hfin = t->hp + o->cabs.n;
    }
    const uint32_t tx = parte[0].tesela % d->n_tx, ty = parte[0].tesela / d->n_tx;
    const uint64_t x0 = d->tx0 + (uint64_t)tx * d->tw, y0 = d->ty0 + (uint64_t)ty * d->th;
    const uint32_t ax0 = x0 > d->x0 ? (uint32_t)x0 : d->x0, ax1 = x0 + d->tw < d->x1 ? (uint32_t)(x0 + d->tw) : d->x1;
    const uint32_t ay0 = y0 > d->y0 ? (uint32_t)y0 : d->y0, ay1 = y0 + d->th < d->y1 ? (uint32_t)(y0 + d->th) : d->y1;
    t->x0 = ax0;
    t->y0 = ay0;
    t->cual = parte[0].tesela;
    for (int c = 0; c < d->nc; c++)
        if (!kj_componente(t, c, ax0, ay0, ax1, ay1)) goto nada;

    if (a->n_poc == 0) {
        kj_progresion(t, &(kj_poc){0, KJ_MAX_COMP, a->capas, 0, 33, a->prog});
    } else {
        for (int i = 0; i < a->n_poc; i++)
            if (!kj_progresion(t, &a->poc[i])) break;
    }
    o->suma = kj_elegir_bloques(t);
    if (d->lote && d->trabajo <= 0) goto nada; /* se va a repetir todo */
    return !t->mem.corta;
nada:
    return kj_obra_soltar(o);
}

/* Descodifica la tesela cuyas partes son parte[0..n). false si algo no cupo en la cuota de memoria. */
static bool kj_hacer_tesela(kj_dec *d, const kj_parte *parte, size_t n) {
    kj_obra o;
    const bool cabe = kj_preparar(&o, d, parte, n);
    kj_faena *f = o.t ? (kj_faena *)malloc(sizeof(*f)) : NULL;
    if (f) {
        f->t = o.t;
        kj_hacer_tablas(&f->tab);
        f->hacer = kj_tarea_bloque;
        f->n = o.t->n_bloque;
        if (f->n) kj_repartir(f, d->hilos, o.suma);
        kj_sintetizar(o.t, f, d->hilos < KJ_HILOS_MAX ? d->hilos : KJ_HILOS_MAX);
    }
    free(f);
    kj_obra_soltar(&o);
    return cabe;
}

static int kj_cmp_parte(const void *u, const void *v) {
    const kj_parte *a = (const kj_parte *)u, *b = (const kj_parte *)v;
    if (a->tesela != b->tesela) return a->tesela < b->tesela ? -1 : 1;
    return a->orden < b->orden ? -1 : a->orden > b->orden;
}

/* Lo que no traiga el flujo queda a media escala, como unos coeficientes a cero. */
typedef struct kj_medio { uint16_t *v, medio; uint8_t *px; uint32_t w, h; int m; } kj_medio;

static void kj_medio_banda(void *ctx, int k) {
    const kj_medio *q = (const kj_medio *)ctx;
    int y0, y1;
    bp_p_banda(0, (int)q->h, q->m, k, &y0, &y1);
    if (q->px) memset(q->px + (size_t)y0 * q->w, 128, (size_t)(y1 - y0) * q->w);
    for (size_t i = (size_t)y0 * q->w, n = (size_t)y1 * q->w; !q->px && i < n; i++) q->v[i] = q->medio;
}

/* En cuántas bandas de filas se reparten las muestras de h filas. */
static int kj_bandas(const kj_dec *d, uint64_t muestras, uint32_t h) {
    return muestras < 2u * (uint64_t)KJ_MUESTRAS_HILOS ? 1 : bp_p_trozos((int)h, d->hilos < KJ_HILOS_MAX ? d->hilos : KJ_HILOS_MAX);
}

static void kj_a_medio(kj_dec *d) {
    if (d->px) {
        kj_medio q = {NULL, 0, d->px, d->plano[d->canal[0]].w * (uint32_t)d->nk, d->plano[d->canal[0]].h, 1};
        q.m = kj_bandas(d, (uint64_t)q.w * q.h, q.h);
        kj_a_la_vez(kj_medio_banda, &q, q.m);
        return;
    }
    for (int c = 0; c < d->nc; c++) {
        if (!d->c[c].util) continue;
        kj_medio q = {d->plano[c].v, (uint16_t)(1u << ((d->c[c].prec > 16 ? 16 : d->c[c].prec) - 1)), NULL, d->plano[c].w, d->plano[c].h, 1};
        q.m = kj_bandas(d, (uint64_t)q.w * q.h, q.h);
        kj_a_la_vez(kj_medio_banda, &q, q.m);
    }
}

/* Lo corriente es que las teselas llenen los planos: llenarlos antes sería tocar toda su memoria dos veces. true si basta con
 * mirar al final qué falta (kj_huecos): cuando de la imagen hacen falta todas las filas. */
static bool kj_sin_medio(kj_dec *d) {
    for (int c = 0; c < d->nc; c++)
        if (d->c[c].util && (d->plano[c].ry0 > (int64_t)d->plano[c].y0 ||
                             d->plano[c].ry1 < (int64_t)d->plano[c].y0 + d->plano[c].h)) return false;
    const size_t n = kj_cuenta(d, (size_t)d->n_tx * d->n_ty, 0);
    d->hechas = n <= (size_t)1 << 18 ? (uint64_t *)calloc(n, sizeof(*d->hechas)) : NULL;
    return d->hechas != NULL;
}

/* A media escala, el sitio de cada tesela que no se ha escrito entero. */
static void kj_huecos(kj_dec *d) {
    if (!d->hechas) return;
    for (uint32_t t = 0; t < d->n_tx * d->n_ty; t++) {
        const uint64_t tx = d->tx0 + (uint64_t)(t % d->n_tx) * d->tw, ty = d->ty0 + (uint64_t)(t / d->n_tx) * d->th;
        const uint64_t x0 = tx > d->x0 ? tx : d->x0, x1 = tx + d->tw < d->x1 ? tx + d->tw : d->x1;
        const uint64_t y0 = ty > d->y0 ? ty : d->y0, y1 = ty + d->th < d->y1 ? ty + d->th : d->y1;
        for (int i = 0; i < (d->px ? d->nk : d->nc); i++) {
            const int c = d->px ? d->canal[i] : i;
            if (!d->c[c].util) continue;
            const uint32_t dx = d->c[c].dx, dy = d->c[c].dy, px = d->plano[c].x0, py = d->plano[c].y0;
            const uint32_t a = kj_techo2(kj_techo_div(x0, dx), d->red) - px, b = kj_techo2(kj_techo_div(x1, dx), d->red) - px;
            const uint32_t e = kj_techo2(kj_techo_div(y0, dy), d->red) - py, h = kj_techo2(kj_techo_div(y1, dy), d->red) - py;
            if (d->hechas[kj_cuenta(d, t, i)] == (uint64_t)(h - e) * (b - a)) continue;
            const uint16_t medio = (uint16_t)(1u << ((d->c[c].prec > 16 ? 16 : d->c[c].prec) - 1));
            for (size_t y = e; y < h; y++)
                for (size_t x = a; x < b; x++) {
                    const size_t o = y * d->plano[c].w + x;
                    if (d->px) d->px[o * (size_t)d->nk + (size_t)i] = 128;
                    else d->plano[c].v[o] = medio;
                }
        }
    }
    free(d->hechas);
    d->hechas = NULL;
}

/* Varias teselas a la vez, una por hilo: cada una escribe en su rectángulo de los planos y no depende de las demás. Lo
 * único común son los topes. Cada hilo tiene una parte del trabajo y de la memoria; si todas las teselas caben y la suma
 * del trabajo también, en serie habrían salido igual. Si no, se repiten en serie, que es lo que dice dónde se corta. */
typedef struct kj_lote {
    kj_dec *d;
    const size_t *desde; /* la primera parte de cada tesela, y el total */
    size_t n, sig;
    int64_t gastado;
    int hilos;
    bool no;
} kj_lote;

static void kj_lote_hilo(void *ctx, int sin_uso) {
    (void)sin_uso;
    kj_lote *l = (kj_lote *)ctx;
    kj_dec *d = (kj_dec *)malloc(sizeof(*d));
    if (!d) { /* sin memoria: las teselas las hacen los demás, o la vuelta en serie */
        __atomic_store_n(&l->no, true, __ATOMIC_RELAXED);
        return;
    }
    *d = *l->d;
    const int64_t tope = d->trabajo / l->hilos;
    d->hilos = 1;
    d->lote = true;
    d->mem.t = NULL;
    d->mem.queda /= (size_t)l->hilos;
    while (!__atomic_load_n(&l->no, __ATOMIC_RELAXED)) {
        const size_t i = __atomic_fetch_add(&l->sig, 1, __ATOMIC_RELAXED);
        if (i >= l->n) break;
        d->trabajo = tope;
        const bool cabe = kj_gasta(d, 4096) && kj_hacer_tesela(d, l->d->parte + l->desde[i], l->desde[i + 1] - l->desde[i]);
        const int64_t suma = __atomic_add_fetch(&l->gastado, tope - d->trabajo, __ATOMIC_RELAXED);
        if (!cabe || d->trabajo <= 0 || suma >= l->d->trabajo) __atomic_store_n(&l->no, true, __ATOMIC_RELAXED);
    }
    free(d);
}

/* Pocas teselas: no dan para una por hilo, y una detrás de otra los hilos se juntarían varias veces en cada una. Van por fases: se
 * preparan todas; los bloques de todas, en una sola cola; y las componentes de todas, con el último de cada tesela llevándola a los
 * planos. Los topes, como en kj_lote. Tras la primera fase ya se sabe si caben, y no se ha escrito en los planos. */
typedef struct kj_fases {
    kj_dec *d;
    const size_t *desde;
    size_t n;
    kj_dec *copia;     /* de cada tesela, con su parte de los topes */
    kj_obra *obra;
    kj_faena f;
    kj_bloque **cola;  /* los de todas */
    int *faltan;       /* componentes por sintetizar de cada tesela */
    int64_t gastado;
    bool no;
} kj_fases;

static void kj_fase_preparar(void *ctx, int k) {
    kj_fases *l = (kj_fases *)ctx;
    kj_dec *d = &l->copia[k];
    *d = *l->d;
    const int64_t tope = d->trabajo / (int64_t)l->n;
    d->hilos = 1;
    d->lote = true;
    d->mem.t = NULL;
    d->mem.queda /= l->n;
    d->trabajo = tope;
    const bool cabe = kj_gasta(d, 4096) && kj_preparar(&l->obra[k], d, l->d->parte + l->desde[k], l->desde[k + 1] - l->desde[k]);
    const int64_t suma = __atomic_add_fetch(&l->gastado, tope - d->trabajo, __ATOMIC_RELAXED);
    if (!cabe || d->trabajo <= 0 || suma >= l->d->trabajo) __atomic_store_n(&l->no, true, __ATOMIC_RELAXED);
}

static void kj_fase_bloque(kj_faena *f, size_t i, kj_t1 *t) { kj_bloque_descodificar(t, f->cola[i]); }

enum { KJ_FASE_TROZOS = 2 }; /* en los que se acaba cada tesela */
static void kj_fase_acabar(void *ctx, int k) {
    kj_fases *l = (kj_fases *)ctx;
    kj_obra *o = &l->obra[k / KJ_FASE_TROZOS];
    if (!o->t) return;
    kj_acabar(o->t, k % KJ_FASE_TROZOS, KJ_FASE_TROZOS);
    if (__atomic_sub_fetch(&l->faltan[k / KJ_FASE_TROZOS], 1, __ATOMIC_ACQ_REL) == 0) kj_obra_soltar(o);
}

/* true si ha hecho las n teselas; si no, no ha tocado nada. */
static bool kj_por_fases(kj_dec *d, const size_t *desde, size_t n, int hilos) {
    kj_fases *l = (kj_fases *)calloc(1, sizeof(*l));
    if (!l) return false;
    *l = (kj_fases){.d = d, .desde = desde, .n = n, .copia = (kj_dec *)malloc(n * sizeof(kj_dec)),
                    .obra = (kj_obra *)calloc(n, sizeof(kj_obra)), .faltan = (int *)malloc(n * sizeof(int))};
    bool hecho = l->copia && l->obra && l->faltan;
    if (hecho) {
        bp_p_repartir(kj_fase_preparar, l, (int)n, hilos);
        size_t bloques = 0;
        for (size_t i = 0; i < n; i++) {
            l->faltan[i] = KJ_FASE_TROZOS;
            bloques += l->obra[i].t ? l->obra[i].t->n_bloque : 0;
        }
        l->cola = l->no ? NULL : (kj_bloque **)malloc((bloques + 1) * sizeof(*l->cola));
        hecho = l->cola != NULL;
        for (size_t i = 0, k = 0; hecho && i < n; i++) {
            const kj_tesela *t = l->obra[i].t;
            if (!t || !t->n_bloque) continue;
            memcpy(l->cola + k, t->bloque, t->n_bloque * sizeof(*l->cola));
            k += t->n_bloque;
        }
        if (hecho) {
            kj_hacer_tablas(&l->f.tab);
            l->f.hacer = kj_fase_bloque;
            l->f.cola = l->cola;
            l->f.n = bloques;
            if (bloques) kj_repartir(&l->f, hilos, KJ_HILOS_MIN);
            bp_p_repartir(kj_fase_acabar, l, (int)n * KJ_FASE_TROZOS, hilos);
            d->trabajo -= l->gastado;
        }
        for (size_t i = 0; i < n; i++) kj_obra_soltar(&l->obra[i]);
    }
    free(l->copia);
    free(l->obra);
    free(l->faltan);
    free(l->cola);
    free(l);
    return hecho;
}

/* true si ha hecho las n teselas. */
static bool kj_hacer_lote(kj_dec *d, const size_t *desde, size_t n, int64_t muestras) {
    int hilos = d->hilos < KJ_HILOS_MAX ? d->hilos : KJ_HILOS_MAX;
    if (hilos < 2 || n < 2 || muestras < KJ_MUESTRAS_HILOS) return false;
    if (n <= 2 * (size_t)hilos && n * (size_t)d->nc >= (size_t)hilos && kj_por_fases(d, desde, n, hilos)) return true;
    /* Pocas teselas y grandes: rinde más repartir cada una por dentro. */
    if (n < (size_t)hilos && muestras / (int64_t)n >= KJ_MUESTRAS_HILOS) return false;
    if ((size_t)hilos > n) hilos = (int)n;
    kj_lote l = {.d = d, .desde = desde, .n = n, .hilos = hilos};
    kj_a_la_vez(kj_lote_hilo, &l, hilos);
    if (l.no) {
        free(d->hechas);
        d->hechas = NULL;
        kj_a_medio(d);
        return false;
    }
    d->trabajo -= l.gastado;
    return true;
}

/* Reserva los planos y descodifica las teselas. */
static bool kj_teselas(kj_dec *d) {
    qsort(d->parte, d->n_parte, sizeof(*d->parte), kj_cmp_parte);
    int64_t muestras = 0;
    for (int c = 0; c < d->nc; c++) {
        if (!d->c[c].util) continue;
        const size_t n = (size_t)d->plano[c].w * d->plano[c].h;
        if (n == 0 || !kj_gasta(d, (int64_t)n)) return false;
        if (d->px && 2u * n > 65536u) { /* no hace falta, pero cuenta: una imagen no puede caber o no según cómo se haga */
            const size_t k = (2u * n + 15u) & ~(size_t)15u;
            if (n > d->mem.queda / 2u || k > d->mem.queda) return false;
            d->mem.queda -= k;
        } else {
            d->plano[c].v = (uint16_t *)kj_pedir(&d->mem, n, sizeof(uint16_t));
            if (!d->plano[c].v) return false;
        }
        muestras += (int64_t)n;
    }
    if (!d->n_parte || !kj_sin_medio(d)) kj_a_medio(d);
    size_t *desde = d->n_parte ? (size_t *)malloc((d->n_parte + 1) * sizeof(*desde)) : NULL, n = 0;
    if (!desde) {
        kj_huecos(d);
        return d->n_parte == 0;
    }
    for (size_t i = 0; i < d->n_parte; i++)
        if (i == 0 || d->parte[i].tesela != d->parte[i - 1].tesela) desde[n++] = i;
    desde[n] = d->n_parte;
    if (!kj_hacer_lote(d, desde, n, muestras))
        for (size_t i = 0; i < n && kj_gasta(d, 4096); i++) (void)kj_hacer_tesela(d, d->parte + desde[i], desde[i + 1] - desde[i]);
    kj_huecos(d);
    free(desde);
    return true;
}

/* ==================== El fichero JP2 (anexo I) ==================== */

typedef struct kj_jp2 {
    const uint8_t *cod;  /* el codestream */
    size_t n_cod;
    bool hay_color;
    int cs;              /* EnumCS, o 0 */
    int comps;           /* las del perfil ICC, o 0 */
    const uint8_t *pclr, *cmap, *cdef;
    size_t n_pclr, n_cmap, n_cdef;
} kj_jp2;

/* Recorre las cajas de p[0..n), y las de jp2h. */
static void kj_cajas(kj_jp2 *j, const uint8_t *p, size_t n) {
    const uint8_t *dentro = NULL;
    size_t n_dentro = 0;
    for (int vuelta = 0; vuelta < 2; vuelta++) {
        while (n >= 8) {
            uint64_t l = kj_be(p, 4);
            const uint32_t tipo = kj_be(p + 4, 4);
            size_t cab = 8;
            if (l == 1 && n >= 16) {
                l = ((uint64_t)kj_be(p + 8, 4) << 32) | kj_be(p + 12, 4);
                cab = 16;
            }
            if (l == 0 || l > n) l = n;
            if (l < cab) return;
            const uint8_t *q = p + cab;
            const size_t k = (size_t)l - cab;
            if (tipo == 0x6A703263u && !j->cod) { /* jp2c */
                j->cod = q;
                j->n_cod = k;
            } else if (tipo == 0x6A703268u && !vuelta) { /* jp2h */
                dentro = q;
                n_dentro = k;
            } else if (tipo == 0x636F6C72u && !j->hay_color && k >= 7) { /* colr: el primero que se entienda */
                if (q[0] == 1) {
                    j->cs = (int)(kj_be(q + 3, 4) & 0xFFFFu);
                    j->hay_color = true;
                } else if ((q[0] == 2 || q[0] == 3) && k >= 3 + 20) {
                    const uint32_t e = kj_be(q + 3 + 16, 4); /* el espacio de los datos del perfil */
                    j->comps = e == 0x47524159u ? 1 : e == 0x434D594Bu ? 4 : 3;
                    j->hay_color = true;
                }
            } else if (tipo == 0x70636C72u) {
                j->pclr = q;
                j->n_pclr = k;
            } else if (tipo == 0x636D6170u) {
                j->cmap = q;
                j->n_cmap = k;
            } else if (tipo == 0x63646566u) {
                j->cdef = q;
                j->n_cdef = k;
            }
            p += l;
            n -= (size_t)l;
        }
        if (!dentro) return;
        p = dentro;
        n = n_dentro;
    }
}

/* ==================== De componentes a canales ==================== */

typedef struct kj_canal {
    int comp;            /* de qué componente sale */
    uint8_t *lut;        /* su valor de 8 bits por cada valor de la muestra (65536) */
    uint32_t *x;         /* la columna del plano de cada columna de la imagen */
} kj_canal;

/* v, de prec bits, a 8. */
static uint8_t kj_a8(uint32_t v, int prec) {
    const uint32_t max = (uint32_t)(((uint64_t)1 << prec) - 1u);
    return v >= max ? 255 : (uint8_t)(((uint64_t)v * 255u + max / 2u) / max);
}

/* La tabla del canal, de n valores, cuando va por la columna col de la paleta. */
static bool kj_lut_paleta(const kj_jp2 *j, int col, uint32_t n, uint8_t *lut) {
    const uint32_t ne = j->n_pclr >= 3 ? kj_be(j->pclr, 2) : 0, npc = j->n_pclr >= 3 ? j->pclr[2] : 0;
    if (!ne || (uint32_t)col >= npc || j->n_pclr < 3 + npc) return false;
    size_t fila = 0, sitio = 0;
    for (uint32_t i = 0; i < npc; i++) {
        if (i == (uint32_t)col) sitio = fila;
        fila += ((j->pclr[3 + i] & 127u) + 8u) / 8u;
    }
    const int bits = (j->pclr[3 + col] & 127) + 1, bytes = (bits + 7) / 8;
    if (bits > 32 || (j->n_pclr - 3 - npc) / fila < ne) return false;
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t *q = j->pclr + 3 + npc + (size_t)(i < ne ? i : ne - 1) * fila + sitio;
        lut[i] = kj_a8(kj_be(q, bytes), bits);
    }
    return true;
}

static uint8_t kj_u8(int32_t v) { return v < 0 ? 0 : v > 255 ? 255 : (uint8_t)v; }

/* sYCC (EnumCS 18) a RGB. */
static void kj_sycc(uint8_t *p, size_t n) {
    for (; n > 0; n--, p += 3) {
        const int32_t y = p[0], cb = p[1] - 128, cr = p[2] - 128;
        p[0] = kj_u8(y + ((91881 * cr + 32768) >> 16));
        p[1] = kj_u8(y - ((22554 * cb + 46802 * cr + 32768) >> 16));
        p[2] = kj_u8(y + ((116130 * cb + 32768) >> 16));
    }
}

/* De los planos a los octetos que salen, por bandas de filas. */
typedef struct kj_salida {
    const kj_dec *d;
    const uint8_t *luts;
    const uint32_t *cols;
    const int *comp; /* la componente de cada canal */
    uint8_t *px, *alfa;
    uint32_t w, h;
    int n_sal, nk, m;
    bool sycc;
} kj_salida;

static void kj_sycc_banda(void *ctx, int k) {
    const kj_salida *s = (const kj_salida *)ctx;
    int y0, y1;
    bp_p_banda(0, (int)s->h, s->m, k, &y0, &y1);
    kj_sycc(s->px + (size_t)y0 * s->w * 3u, (size_t)(y1 - y0) * s->w);
}

static void kj_salida_banda(void *ctx, int k) {
    const kj_salida *s = (const kj_salida *)ctx;
    int y0, y1;
    bp_p_banda(0, (int)s->h, s->m, k, &y0, &y1);
    for (int i = 0; i < s->n_sal; i++) {
        const int c = s->comp[i];
        const uint32_t pw = s->d->plano[c].w, ph = s->d->plano[c].h, *cols = s->cols + (size_t)i * s->w;
        const uint8_t *lut = s->luts + (size_t)i * 65536u;
        const size_t salto = i < s->nk ? (size_t)s->nk : 1u;
        uint8_t *o = (i < s->nk ? s->px + i : s->alfa) + (size_t)y0 * s->w * salto;
        for (int y = y0; y < y1; y++) {
            const uint16_t *f = s->d->plano[c].v + (size_t)((uint64_t)y * ph / s->h) * pw;
            for (uint32_t x = 0; x < s->w; x++, o += salto) *o = lut[f[cols[x]]];
        }
    }
    if (s->sycc) kj_sycc(s->px + (size_t)y0 * s->w * 3u, (size_t)(y1 - y0) * s->w);
}

/* Reduce la imagen mientras siga teniendo al menos min_w x min_h muestras o hasta que quepa en la cuota de memoria, y
 * apunta las medidas de los planos y, en img, con qué min_w x min_h saldría igual. false si no cabe. */
static bool kj_medidas(kj_dec *d, const kripta_jpx_op *op, bool sin_reducir, int canales, kripta_jpx_img *img) {
    int max = 32;
    for (int c = 0; c < d->nc; c++)
        if (d->par.cod[c].niveles < max) max = d->par.cod[c].niveles;
    const uint64_t iw = d->x1 - d->x0, ih = d->y1 - d->y0;
    int red = 0;
    while (!sin_reducir && red < max && (iw >> (red + 1)) >= op->min_w && (ih >> (red + 1)) >= op->min_h) red++;
    img->hasta_w = red ? (uint32_t)(iw >> red) : UINT32_MAX;
    img->hasta_h = red ? (uint32_t)(ih >> red) : UINT32_MAX;
    img->mitad_w = !sin_reducir && red < max ? (uint32_t)(iw >> (red + 1)) : 0;
    img->mitad_h = !sin_reducir && red < max ? (uint32_t)(ih >> (red + 1)) : 0;
    for (;; red++) {
        uint64_t bytes = 0, w = 0, h = 0;
        const uint64_t tw = d->tw < iw ? d->tw : iw, th = d->th < ih ? d->th : ih;
        for (int c = 0; c < d->nc; c++) {
            const uint32_t dx = d->c[c].dx, dy = d->c[c].dy;
            if (!d->c[c].util) continue;
            d->plano[c].x0 = kj_techo2(kj_techo_div(d->x0, dx), red);
            d->plano[c].y0 = kj_techo2(kj_techo_div(d->y0, dy), red);
            d->plano[c].w = kj_techo2(kj_techo_div(d->x1, dx), red) - d->plano[c].x0;
            d->plano[c].h = kj_techo2(kj_techo_div(d->y1, dy), red) - d->plano[c].y0;
            if (d->plano[c].w > w) w = d->plano[c].w;
            if (d->plano[c].h > h) h = d->plano[c].h;
            bytes += (uint64_t)d->plano[c].w * d->plano[c].h * 2u + ((tw / dx >> red) + 1u) * ((th / dy >> red) + 1u) * 4u;
            if (bytes > ((uint64_t)1 << 60)) return false;
        }
        if (w <= (uint64_t)BP_IMG_MAX_LADO && h <= (uint64_t)BP_IMG_MAX_LADO &&
            bytes + w * h * (uint64_t)canales <= (uint64_t)d->mem.queda / 8u * 7u) {
            d->red = red;
            for (int c = 0; c < d->nc; c++) {
                const uint32_t x0 = d->plano[c].x0, y0 = d->plano[c].y0, pw = d->plano[c].w, ph = d->plano[c].h;
                d->plano[c].rx0 = x0;
                d->plano[c].ry0 = y0;
                d->plano[c].rx1 = (int64_t)x0 + pw;
                d->plano[c].ry1 = (int64_t)y0 + ph;
                if (!op->parte) continue;
                d->plano[c].rx0 = x0 + (int64_t)(op->u0 * pw);
                d->plano[c].ry0 = y0 + (int64_t)(op->v0 * ph);
                d->plano[c].rx1 = x0 + (int64_t)(op->u1 * pw) + 1;
                d->plano[c].ry1 = y0 + (int64_t)(op->v1 * ph) + 1;
            }
            return w > 0 && h > 0;
        }
        if (sin_reducir || red >= max) return false;
    }
}

bool kripta_jpx(const uint8_t *datos, size_t n, const kripta_jpx_op *op, int64_t *trabajo, kripta_jpx_img *img) {
    memset(img, 0, sizeof(*img));
    kj_jp2 j;
    memset(&j, 0, sizeof(j));
    if (n >= 2 && datos[0] == 0xFF && datos[1] == 0x4F) {
        j.cod = datos;
        j.n_cod = n;
    } else {
        kj_cajas(&j, datos, n);
        for (size_t i = 0; !j.cod && i + 4 <= n; i++) /* cajas rotas: SOC y SIZ seguidos */
            if (datos[i] == 0xFF && datos[i + 1] == 0x4F && datos[i + 2] == 0xFF && datos[i + 3] == 0x51) {
                j.cod = datos + i;
                j.n_cod = n - i;
            }
    }
    kj_dec *d = j.cod ? (kj_dec *)calloc(1, sizeof(*d)) : NULL;
    if (!d) return false;
    d->mem.queda = op->mem;
    d->trabajo = *trabajo;
    d->hilos = op->hilos;
    bool ok = false;
    uint8_t *luts = NULL, *px = NULL, *alfa = NULL;
    uint32_t *cols = NULL;
    if (!kj_leer_principal(d, j.cod, j.n_cod)) goto fin;

    /* Los canales, su columna de la paleta y cuáles son color y opacidad. */
    const bool paleta = j.pclr && j.n_pclr >= 3 && !op->indices;
    int n_can = paleta ? (j.cmap ? (int)(j.n_cmap / 4) : j.pclr[2]) : d->nc;
    if (n_can > KJ_MAX_COMP) n_can = KJ_MAX_COMP;
    /* Los de color que se buscan: los cuatro de un espacio normal o las tintas de un DeviceN. */
    const int tope = op->comps <= 4 ? 4 : op->comps < KJ_MAX_COMP ? op->comps : KJ_MAX_COMP;
    int comp[KJ_MAX_COMP], col[KJ_MAX_COMP], color[KJ_MAX_COMP], opaco = -1, mayor = 0;
    for (int k = 0; k < tope; k++) color[k] = -1;
    for (int i = 0; i < n_can; i++) {
        const uint8_t *m = paleta && j.cmap ? j.cmap + 4 * i : NULL;
        comp[i] = m ? (int)kj_be(m, 2) : paleta ? 0 : i;
        col[i] = !paleta ? -1 : !m ? i : m[2] == 1 ? m[3] : -1;
        if (comp[i] >= d->nc) goto fin;
    }
    bool dicho[KJ_MAX_COMP] = {0};
    const size_t n_def = j.cdef && j.n_cdef >= 2 && !op->indices ? (j.n_cdef - 2) / 6 : 0;
    for (size_t i = 0; i < n_def; i++) {
        const uint32_t c = kj_be(j.cdef + 2 + 6 * i, 2), tipo = kj_be(j.cdef + 4 + 6 * i, 2), de = kj_be(j.cdef + 6 + 6 * i, 2);
        if (c >= (uint32_t)n_can) continue;
        dicho[c] = true;
        if (tipo == 0 && de >= 1 && de <= (uint32_t)tope) {
            color[de - 1] = (int)c;
            if ((int)de > mayor) mayor = (int)de;
        } else if ((tipo == 1 || tipo == 2) && opaco < 0) {
            opaco = (int)c;
            img->premultiplicada = tipo == 2;
        }
    }
    for (int i = 0; i < n_can; i++) { /* los que no define cdef, en su orden */
        if (dicho[i]) continue;
        for (int k = 0; k < tope; k++)
            if (color[k] < 0) {
                color[k] = i;
                if (k + 1 > mayor) mayor = k + 1;
                break;
            }
    }
    /* Cuántas son de color: las del espacio del PDF; si no lo da, las del JP2; si tampoco, por el número. */
    int nk = op->indices ? 1 : op->comps ? op->comps : j.cs == 17 ? 1 : j.cs == 16 || j.cs == 18 ? 3 : j.cs == 12 ? 4 : j.comps;
    if (nk == 0) nk = mayor;
    if (nk > mayor) nk = mayor;
    if (nk > 4 && nk != op->comps) nk = 4;
    if (nk == 2 && op->comps != 2) nk = 1;
    if (nk < 1) goto fin;
    if (opaco < 0 && op->opacidad && nk < tope && color[nk] >= 0 && mayor == nk + 1) opaco = color[nk]; /* sin cdef: la que sobra */
    if (!op->opacidad) opaco = -1;
    int can[KJ_MAX_COMP + 1], comp_sal[KJ_MAX_COMP + 1], n_sal = nk;
    for (int i = 0; i < nk; i++) {
        if (color[i] < 0) goto fin;
        can[i] = color[i];
    }
    if (opaco >= 0) can[n_sal++] = opaco;
    for (int i = 0; i < n_sal; i++) d->c[comp[can[i]]].util = true;
    if (d->par.mct && d->nc >= 3 && (d->c[0].util || d->c[1].util || d->c[2].util))
        d->c[0].util = d->c[1].util = d->c[2].util = true;

    if (!kj_medidas(d, op, op->indices || paleta, n_sal, img)) goto fin;
    uint32_t w = 0, h = 0;
    for (int i = 0; i < n_sal; i++) {
        const int c = comp[can[i]];
        if (d->plano[c].w > w) w = d->plano[c].w;
        if (d->plano[c].h > h) h = d->plano[c].h;
    }
    const size_t np = (size_t)w * h;
    bool directa = !paleta && n_sal == nk && (nk == 1 || nk == 3 || nk == 4);
    for (int i = 0; directa && i < nk; i++) {
        d->canal[i] = comp[can[i]];
        directa = d->c[d->canal[i]].prec == 8 && d->plano[d->canal[i]].w == w && d->plano[d->canal[i]].h == h;
    }
    if (directa) {
        d->nk = nk;
        d->px = px = (uint8_t *)malloc(np * (size_t)nk);
        if (!px || !kj_teselas(d)) goto fin;
        kj_salida s = {.px = px, .w = w, .h = h, .m = 1};
        s.m = kj_bandas(d, (uint64_t)np * 3u, h);
        if (j.cs == 18 && nk == 3) kj_a_la_vez(kj_sycc_banda, &s, s.m);
        goto bien;
    }
    if (!kj_teselas(d)) goto fin;
    luts = (uint8_t *)malloc((size_t)n_sal * 65536u);
    cols = (uint32_t *)malloc((size_t)n_sal * w * sizeof(*cols));
    px = (uint8_t *)malloc(np * (size_t)nk);
    alfa = opaco >= 0 ? (uint8_t *)malloc(np) : NULL;
    if (!luts || !cols || !px || (opaco >= 0 && !alfa)) goto fin;
    for (int i = 0; i < n_sal; i++) {
        const int c = comp[can[i]], prec = d->c[c].prec > 16 ? 16 : d->c[c].prec;
        const uint32_t valores = 1u << prec; /* kj_a_plano no deja otros */
        uint8_t *lut = luts + (size_t)i * 65536u;
        if (col[can[i]] >= 0) {
            if (!kj_lut_paleta(&j, col[can[i]], valores, lut)) goto fin;
        } else {
            for (uint32_t v = 0; v < valores; v++) lut[v] = op->indices ? (uint8_t)(v < 255u ? v : 255u) : kj_a8(v, prec);
        }
        for (uint32_t x = 0; x < w; x++) cols[(size_t)i * w + x] = (uint32_t)((uint64_t)x * d->plano[c].w / w);
        comp_sal[i] = c;
    }
    kj_salida s = {d, luts, cols, comp_sal, px, alfa, w, h, n_sal, nk, 1, j.cs == 18 && nk == 3 && !paleta};
    s.m = kj_bandas(d, (uint64_t)np * (uint64_t)n_sal, h);
    kj_a_la_vez(kj_salida_banda, &s, s.m);
bien:
    img->w = (int)w;
    img->h = (int)h;
    img->comps = nk;
    img->bits = col[can[0]] >= 0 ? 8 : d->c[comp[can[0]]].prec;
    img->px = px;
    img->alfa = alfa;
    px = alfa = NULL;
    ok = true;
fin:
    free(px);
    free(alfa);
    free(luts);
    free(cols);
    kj_soltar(&d->mem);
    free(d->ppm.p);
    free(d->parte);
    *trabajo = d->trabajo;
    free(d);
    return ok;
}
