/* SPDX-License-Identifier: AGPL-3.0-only */
/* Filtro JPXDecode (Kripta Studios, 2026), escrito a partir de ITU-T T.800 / ISO 15444-1 y de ISO 32000-1, 7.4.9.
 * Entra un fichero JP2 o un codestream suelto y salen muestras de 8 bits intercaladas, con su opacidad aparte. Hace
 * las dos transformadas (5/3 y 9/7), las de componentes, capas, las cinco progresiones y sus cambios (POC), precintos,
 * cabeceras de paquete aparte (PPM, PPT), región de interés, todos los estilos de bloque de la parte 1, submuestreo,
 * paleta y definición de canales. No hace HTJ2K (parte 15).
 *
 * La 9/7 va en coma fija: el dibujo es el mismo en todas las máquinas y con cualquier número de hilos. Si la imagen se
 * va a pintar mucho más pequeña, no se descodifican los niveles de resolución que sobran.
 *
 * Los datos no son de fiar. Cada longitud se compara con lo que queda; la memoria tiene una cuota; y el trabajo
 * (coeficientes por pasada, paquetes, muestras) se descuenta del que da quien llama. Un flujo cortado o roto se dibuja
 * con los paquetes leídos hasta ahí. Nada es recursivo y no hay estado global.
 *
 * Implementación propia: las tablas y constantes son las de la norma y no hay código copiado ni traducido de otro
 * descodificador. Dos ideas son de OpenJPEG (BSD de 2 cláusulas; NOTICE): llevar las magnitudes por dos, con la media
 * unidad de la reconstrucción en el bit bajo, y guardar en cada coeficiente qué vecinos son significativos. */
#include "bp_internal.h"
#include "kripta_mq.inc"

#define KJ_MAX_COMP 64
#define KJ_MAX_PREC 24                /* bits por muestra: por encima no hay imágenes de verdad */
#define KJ_FIJO 13                    /* bits de fracción de la 9/7 con muestras de hasta KJ_FIJO bits */
#define KJ_HILOS_MIN ((int64_t)1 << 19) /* coeficientes por pasada a partir de los que compensa lanzar hilos */

/* ==================== Memoria ==================== */

typedef struct kj_trozo_mem {
    struct kj_trozo_mem *sig;
    size_t usado, cap;
    _Alignas(16) uint8_t b[];
} kj_trozo_mem;

typedef struct kj_mem {
    kj_trozo_mem *t;
    size_t queda; /* de la cuota */
} kj_mem;

/* n objetos de tam bytes, a cero; NULL si no hay memoria o cuota. */
static void *kj_pedir(kj_mem *m, size_t n, size_t tam) {
    if (n > m->queda / tam) return NULL;
    size_t k = (n * tam + 15u) & ~(size_t)15u;
    if (!m->t || k > m->t->cap - m->t->usado) {
        const size_t cap = k > 65536u ? k : 65536u;
        if (cap > m->queda) return NULL;
        kj_trozo_mem *t = (kj_trozo_mem *)calloc(1, sizeof(*t) + cap);
        if (!t) return NULL;
        m->queda -= cap;
        t->cap = cap;
        t->sig = m->t;
        m->t = t;
    }
    void *p = m->t->b + m->t->usado;
    m->t->usado += k;
    return p;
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
    struct { uint32_t x0, y0, w, h; uint16_t *v; } plano[KJ_MAX_COMP]; /* las componentes útiles, reducidas */
    kj_mem mem;
    int64_t trabajo;
    int hilos;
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

typedef struct kj_banda {
    uint8_t orient;      /* 0 LL, 1 HL, 2 LH, 3 HH */
    uint8_t roi, estilo;
    bool rev;
    int planos;          /* Mb, con la región de interés */
    int32_t mant;        /* el paso de cuantización: mant * 2^desp */
    int desp;
    int32_t *coef;       /* la componente entera de la tesela y el ancho de sus filas */
    size_t paso;
} kj_banda;

typedef struct kj_bloque {
    const kj_banda *banda;
    kj_dato *primero, *ultimo, *pend;
    uint32_t x, y;       /* en banda->coef */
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

typedef struct kj_tcomp { /* componente de una tesela, a la resolución que se dibuja */
    uint32_t x0, y0, w, h;
    int32_t *coef;
    int niveles;         /* los que se sintetizan */
    int faltan;          /* los que habría que haber descartado y no tiene */
    int fijo;            /* bits de fracción */
    kj_caja r[33];
} kj_tcomp;

typedef struct kj_tesela {
    kj_dec *d;
    kj_param *a;
    kj_mem mem;
    kj_tcomp c[KJ_MAX_COMP];
    kj_prec **orden;     /* todos los precintos */
    size_t n_orden, cap_orden;
    uint32_t x0, y0;     /* su esquina */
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

/* Los precintos y bloques de la resolución r (de esquinas res) de la componente c. Sus nb bandas ocupan bc y van en pos
 * dentro de los coeficientes de la componente. */
static bool kj_resolucion(kj_tesela *t, int c, int r, const kj_caja *res, int nb, kj_banda *const *banda,
                          const kj_caja *bc, const uint32_t (*pos)[2]) {
    kj_dec *d = t->d;
    const kj_cod *cod = &t->a->cod[c];
    const int ppx = cod->prec[r] & 15, ppy = cod->prec[r] >> 4, nl = cod->niveles - r;
    if (res->x0 >= res->x1 || res->y0 >= res->y1) return true;
    const uint32_t px0 = res->x0 >> ppx, px1 = kj_techo2(res->x1, ppx), py0 = res->y0 >> ppy, py1 = kj_techo2(res->y1, ppy);
    const int sx = r > 0 ? ppx - 1 : ppx, sy = r > 0 ? ppy - 1 : ppy; /* precinto en la banda */
    const int xcb = cod->xcb < sx ? cod->xcb : sx, ycb = cod->ycb < sy ? cod->ycb : sy;
    const bool util = d->c[c].util && nl >= d->red - t->c[c].faltan;
    const uint64_t np = (uint64_t)(px1 - px0) * (py1 - py0);
    if (np > t->mem.queda / sizeof(kj_prec) || !kj_gasta(d, (int64_t)np * 16)) return false;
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
                const uint64_t ax0 = (uint64_t)px << sx, ay0 = (uint64_t)py << sy;
                const uint32_t x0 = ax0 > bc[b].x0 ? (uint32_t)ax0 : bc[b].x0, y0 = ay0 > bc[b].y0 ? (uint32_t)ay0 : bc[b].y0;
                const uint64_t ax1 = ax0 + ((uint64_t)1 << sx), ay1 = ay0 + ((uint64_t)1 << sy);
                const uint32_t x1 = ax1 < bc[b].x1 ? (uint32_t)ax1 : bc[b].x1, y1 = ay1 < bc[b].y1 ? (uint32_t)ay1 : bc[b].y1;
                p->n = (uint8_t)(b + 1);
                if (x0 >= x1 || y0 >= y1) continue;
                const uint32_t cx0 = x0 >> xcb, cy0 = y0 >> ycb, cw = kj_techo2(x1, xcb) - cx0, ch = kj_techo2(y1, ycb) - cy0;
                if (!kj_gasta(d, 4 * (int64_t)cw * ch)) return false;
                kj_bloque *q = (kj_bloque *)kj_pedir(&t->mem, (size_t)cw * ch, sizeof(*q));
                p->s[b].cw = cw;
                p->s[b].ch = ch;
                p->s[b].b = q;
                p->s[b].inc = kj_arbol(&t->mem, cw, ch);
                p->s[b].cero = kj_arbol(&t->mem, cw, ch);
                if (!q || !p->s[b].inc || !p->s[b].cero) return false;
                for (uint32_t j = 0; j < ch; j++)
                    for (uint32_t i = 0; i < cw; i++, q++) {
                        const uint32_t bx0 = i ? (cx0 + i) << xcb : x0, by0 = j ? (cy0 + j) << ycb : y0;
                        const uint32_t bx1 = i + 1 < cw ? (cx0 + i + 1) << xcb : x1;
                        const uint32_t by1 = j + 1 < ch ? (cy0 + j + 1) << ycb : y1;
                        q->banda = banda[b];
                        q->x = bx0 - bc[b].x0 + pos[b][0];
                        q->y = by0 - bc[b].y0 + pos[b][1];
                        q->w = (uint16_t)(bx1 - bx0);
                        q->h = (uint16_t)(by1 - by0);
                    }
            }
        }
    return true;
}

/* Las resoluciones, bandas, precintos y bloques de la componente c de la tesela [x0, x1) x [y0, y1). */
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
        if (!tc->coef) return false;
    }
    kj_caja ant = {0, 0, 0, 0};
    for (int r = 0; r <= nl; r++) {
        const int n = nl - r;
        const kj_caja res = {kj_techo2(cx0, n), kj_techo2(cy0, n), kj_techo2(cx1, n), kj_techo2(cy1, n)};
        kj_caja bc[3];
        kj_banda *banda[3];
        uint32_t pos[3][2];
        const int nb = r ? 3 : 1;
        for (int b = 0; b < nb; b++) {
            const int o = r ? b + 1 : 0, nivel = r ? n + 1 : nl;
            const uint64_t mx = (o & 1) ? (uint64_t)1 << (nivel - 1) : 0, my = (o & 2) ? (uint64_t)1 << (nivel - 1) : 0;
#define KJ_B(v, m) ((v) > (m) ? kj_techo2((v) - (m), nivel) : 0u)
            bc[b] = (kj_caja){KJ_B(cx0, mx), KJ_B(cy0, my), KJ_B(cx1, mx), KJ_B(cy1, my)};
#undef KJ_B
            pos[b][0] = (o & 1) ? ant.x1 - ant.x0 : 0;
            pos[b][1] = (o & 2) ? ant.y1 - ant.y0 : 0;
            const int i = r ? 3 * (r - 1) + o : 0;
            const uint16_t q = cua->estilo == 1 ? cua->paso[0] : i < cua->n ? cua->paso[i] : 0;
            int eps = q >> 11;
            if (cua->estilo == 1 && r > 1) eps = eps > r - 1 ? eps - (r - 1) : 0;
            kj_banda *z = banda[b] = (kj_banda *)kj_pedir(&t->mem, 1, sizeof(kj_banda));
            if (!z) return false;
            z->orient = (uint8_t)o;
            z->rev = cod->rev;
            z->estilo = cod->estilo;
            z->roi = t->a->roi[c];
            z->planos = cua->guarda + eps - 1 + z->roi;
            /* Paso: 2^(R - eps) (1 + mant / 2^11), con R = bits + ganancia de la banda (E.1.1). Los coeficientes salen
             * de los bloques por dos: de ahí el - 1. */
            z->mant = 2048 + (q & 2047);
            z->desp = prec + (o == 0 ? 0 : o == 3 ? 2 : 1) - eps - 11 + tc->fijo - 1;
            z->coef = tc->coef;
            z->paso = tc->w;
        }
        tc->r[r] = res;
        if (!kj_resolucion(t, c, r, &res, nb, banda, bc, (const uint32_t (*)[2])pos)) return false;
        ant = res;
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
        for (size_t i = 0; i < (size_t)p->s[b].cw * p->s[b].ch; i++) {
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

/* Banderas de un coeficiente: qué vecinos son significativos, el signo de los cuatro primeros y las suyas. Van por
 * columnas, así que las cuatro de una columna de una franja se miran de una vez. */
enum {
    KJ_N = 1, KJ_S = 2, KJ_O = 4, KJ_E = 8, KJ_NO = 16, KJ_NE = 32, KJ_SO = 64, KJ_SE = 128, KJ_VEC = 255,
    KJ_SIGNO_N = 8, /* desplazamientos */
    KJ_SIG = 1 << 12, KJ_VISTO = 1 << 13, KJ_REFINADO = 1 << 14, KJ_NEG = 1 << 15
};
#define KJ_X4(b) ((uint64_t)(b) * 0x0001000100010001u)

enum { KJ_CX_SIGNO = 9, KJ_CX_REF = 14, KJ_CX_RACHA = 17, KJ_CX_UNI = 18, KJ_CX_N = 19 };

typedef struct kj_tablas {
    uint8_t cero[4][256]; /* contexto de significación por orientación y vecinos */
    uint8_t signo[256];   /* contexto del signo | inversión << 7, por vecinos (4 bits) y sus signos */
} kj_tablas;

static void kj_hacer_tablas(kj_tablas *t) {
    for (int v = 0; v < 256; v++) {
        const int h = !!(v & KJ_O) + !!(v & KJ_E), ve = !!(v & KJ_N) + !!(v & KJ_S);
        const int d = !!(v & KJ_NO) + !!(v & KJ_NE) + !!(v & KJ_SO) + !!(v & KJ_SE);
        for (int o = 0; o < 4; o++) { /* tabla D.1 */
            const int a = o == 1 ? ve : h, b = o == 1 ? h : ve, s = h + ve;
            int c;
            if (o < 3) c = a == 2 ? 8 : a == 1 ? (b ? 7 : d ? 6 : 5) : b ? 2 + b : d > 1 ? 2 : d;
            else c = d > 2 ? 8 : d == 2 ? (s ? 7 : 6) : d == 1 ? 3 + (s > 1 ? 2 : s) : s > 1 ? 2 : s;
            t->cero[o][v] = (uint8_t)c;
        }
#define KJ_APORTA(b, i) ((v & (b)) ? ((v >> (4 + (i))) & 1 ? -1 : 1) : 0)
        int x = KJ_APORTA(KJ_O, 2) + KJ_APORTA(KJ_E, 3), y = KJ_APORTA(KJ_N, 0) + KJ_APORTA(KJ_S, 1);
#undef KJ_APORTA
        x = x > 0 ? 1 : x < 0 ? -1 : 0;
        y = y > 0 ? 1 : y < 0 ? -1 : 0;
        const bool inv = x < 0 || (x == 0 && y < 0); /* tablas D.2 y D.3 */
        if (inv) { x = -x; y = -y; }
        t->signo[v] = (uint8_t)((x ? 12 + y : 9 + y) | (inv ? 128 : 0));
    }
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
    uint16_t f[(1024 + 2) * (4 + 2) + 16];
    uint32_t v[4096];   /* magnitudes por dos, por columnas; el bit bajo es la mitad del último plano leído */
    int w, h, hs;       /* hs: h + 2, de una columna de f a la siguiente */
    bool causal;
    uint8_t cx[KJ_CX_N];
    mq_dec mq;
    kj_crudo crudo;
    kj_buf buf;
} kj_t1;

/* El coeficiente de bandera f, en la fila y, pasa a ser significativo. */
static inline void kj_significa(kj_t1 *t, uint16_t *f, int y, uint32_t neg) {
    const int s = t->hs;
    f[0] |= (uint16_t)(KJ_SIG | (neg ? KJ_NEG : 0));
    f[1] |= (uint16_t)(KJ_N | neg << KJ_SIGNO_N);
    f[-s] |= (uint16_t)(KJ_E | neg << (KJ_SIGNO_N + 3));
    f[s] |= (uint16_t)(KJ_O | neg << (KJ_SIGNO_N + 2));
    f[-s + 1] |= KJ_NE;
    f[s + 1] |= KJ_NO;
    if (t->causal && (y & 3) == 0) return; /* la franja de arriba no ve esta */
    f[-1] |= (uint16_t)(KJ_S | neg << (KJ_SIGNO_N + 1));
    f[-s - 1] |= KJ_SE;
    f[s - 1] |= KJ_SO;
}

static inline uint32_t kj_leer_signo(kj_t1 *t, uint16_t f) {
    const uint8_t c = t->tab->signo[(f & 15u) | ((f >> 4) & 0xF0u)];
    return mq_bit(&t->mq, &t->cx[c & 127]) ^ (uint32_t)(c >> 7);
}

static void kj_pasada_significa(kj_t1 *t, const uint8_t *cero, int plano, bool crudo) {
    const uint32_t val = 3u << (plano - 1);
    for (int y0 = 0; y0 < t->h; y0 += 4) {
        const int y1 = y0 + 4 < t->h ? y0 + 4 : t->h;
        uint16_t *col = t->f + t->hs + 1;
        uint32_t *v = t->v;
        for (int x = 0; x < t->w; x++, col += t->hs, v += t->h) {
            uint64_t cuatro;
            memcpy(&cuatro, col + y0, 8);
            if (!(cuatro & KJ_X4(KJ_VEC))) continue;
            for (int y = y0; y < y1; y++) {
                uint16_t *f = col + y;
                if ((*f & KJ_SIG) || !(*f & KJ_VEC)) continue;
                if (crudo ? kj_crudo_bit(&t->crudo) : mq_bit(&t->mq, &t->cx[cero[*f & KJ_VEC]])) {
                    kj_significa(t, f, y, crudo ? kj_crudo_bit(&t->crudo) : kj_leer_signo(t, *f));
                    v[y] = val;
                }
                *f |= KJ_VISTO;
            }
        }
    }
}

static void kj_pasada_refina(kj_t1 *t, int plano, bool crudo) {
    const uint32_t medio = 1u << (plano - 1);
    for (int y0 = 0; y0 < t->h; y0 += 4) {
        const int y1 = y0 + 4 < t->h ? y0 + 4 : t->h;
        uint16_t *col = t->f + t->hs + 1;
        uint32_t *v = t->v;
        for (int x = 0; x < t->w; x++, col += t->hs, v += t->h) {
            uint64_t cuatro;
            memcpy(&cuatro, col + y0, 8);
            if (!(cuatro & KJ_X4(KJ_SIG))) continue;
            for (int y = y0; y < y1; y++) {
                uint16_t *f = col + y;
                if ((*f & (KJ_SIG | KJ_VISTO)) != KJ_SIG) continue;
                const int c = KJ_CX_REF + ((*f & KJ_REFINADO) ? 2 : (*f & KJ_VEC) ? 1 : 0);
                v[y] += (crudo ? kj_crudo_bit(&t->crudo) : mq_bit(&t->mq, &t->cx[c])) ? medio : 0u - medio;
                *f |= KJ_REFINADO;
            }
        }
    }
}

static void kj_pasada_limpia(kj_t1 *t, const uint8_t *cero, int plano) {
    const uint32_t val = 3u << (plano - 1);
    for (int y0 = 0; y0 < t->h; y0 += 4) {
        const int y1 = y0 + 4 < t->h ? y0 + 4 : t->h;
        uint16_t *col = t->f + t->hs + 1;
        uint32_t *v = t->v;
        for (int x = 0; x < t->w; x++, col += t->hs, v += t->h) {
            int y = y0;
            bool ya = false; /* la racha dice que el coeficiente y es significativo */
            uint64_t cuatro;
            memcpy(&cuatro, col + y0, 8);
            if (cuatro == 0 && y1 - y0 == 4) {
                if (!mq_bit(&t->mq, &t->cx[KJ_CX_RACHA])) continue;
                y += (int)(mq_bit(&t->mq, &t->cx[KJ_CX_UNI]) << 1);
                y += (int)mq_bit(&t->mq, &t->cx[KJ_CX_UNI]);
                ya = true;
            }
            for (; y < y1; y++) {
                uint16_t *f = col + y;
                if (!(*f & (KJ_SIG | KJ_VISTO)) && (ya || mq_bit(&t->mq, &t->cx[cero[*f & KJ_VEC]]))) {
                    kj_significa(t, f, y, kj_leer_signo(t, *f));
                    v[y] = val;
                }
                ya = false;
                *f &= (uint16_t)~KJ_VISTO;
            }
        }
    }
}

static void kj_cx_iniciar(kj_t1 *t) {
    memset(t->cx, 0, sizeof(t->cx));
    t->cx[0] = 4 << 1; /* tabla D.7 */
    t->cx[KJ_CX_RACHA] = 3 << 1;
    t->cx[KJ_CX_UNI] = 46 << 1;
}

/* Deja los coeficientes del bloque, descuantizados, en su banda. */
static void kj_bloque_descodificar(kj_t1 *t, const kj_bloque *q) {
    const kj_banda *z = q->banda;
    const uint8_t *cero = t->tab->cero[z->orient];
    t->w = q->w;
    t->h = q->h;
    t->hs = q->h + 2;
    t->causal = z->estilo & 8;
    memset(t->f, 0, ((size_t)q->w + 2u) * (size_t)t->hs * sizeof(t->f[0]) + 16u);
    memset(t->v, 0, (size_t)q->w * q->h * sizeof(t->v[0]));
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
        else mq_iniciar(&t->mq, p, n);
        for (; k > 0 && plano > 0; k--, pasada++) {
            if (tipo == 0) {
                kj_pasada_significa(t, cero, plano, crudo);
            } else if (tipo == 1) {
                kj_pasada_refina(t, plano, crudo);
            } else {
                kj_pasada_limpia(t, cero, plano);
                if (z->estilo & 32) /* símbolos de control: cuatro bits que no dicen nada del dibujo */
                    for (int i = 0; i < 4; i++) mq_bit(&t->mq, &t->cx[KJ_CX_UNI]);
                plano--;
            }
            tipo = tipo == 2 ? 0 : tipo + 1;
            if (z->estilo & 2) kj_cx_iniciar(t);
        }
    }
    for (int x = 0; x < t->w; x++) {
        const uint16_t *f = t->f + (size_t)(x + 1) * (size_t)t->hs + 1;
        const uint32_t *v = t->v + (size_t)x * (size_t)t->h;
        int32_t *o = z->coef + (size_t)q->y * z->paso + q->x + (size_t)x;
        for (int y = 0; y < t->h; y++, o += z->paso) {
            uint32_t m = v[y];
            if (!m) continue;
            if (z->roi && z->roi < 31 && m >> (z->roi + 1)) m = m >> z->roi | 1u; /* con su media unidad */
            int64_t r = m >> 1;
            if (!z->rev) {
                r = (int64_t)m * z->mant;
                if (z->desp >= 0) r = z->desp > 18 ? INT32_MAX : r << z->desp;
                else r = z->desp < -62 ? 0 : (r + ((int64_t)1 << (-z->desp - 1))) >> -z->desp;
                if (r > (1 << 28)) r = 1 << 28;
            }
            *o = (int32_t)((f[y] & KJ_NEG) ? -r : r);
        }
    }
}

typedef struct kj_faena { /* tareas que se reparten los hilos */
    void (*hacer)(struct kj_faena *f, size_t i, kj_t1 *t);
    size_t n, sig;
    kj_tesela *t;
    kj_tablas tab;
} kj_faena;

static void *kj_obrero(void *arg) {
    kj_faena *f = (kj_faena *)arg;
    kj_t1 *t = (kj_t1 *)malloc(sizeof(*t));
    if (!t) return NULL;
    memset(&t->buf, 0, sizeof(t->buf));
    t->tab = &f->tab;
    for (;;) {
        const size_t i = __atomic_fetch_add(&f->sig, 1, __ATOMIC_RELAXED);
        if (i >= f->n) break;
        f->hacer(f, i, t);
    }
    free(t->buf.p);
    free(t);
    return NULL;
}

/* Hace las n tareas, con hilos si el trabajo lo merece; cada una escribe en su sitio. */
static void kj_repartir(kj_faena *f, int hilos, int64_t trabajo) {
    pthread_t h[32];
    bool va[32] = {0};
    f->sig = 0;
    if (hilos > 32) hilos = 32;
    if ((size_t)hilos > f->n) hilos = (int)f->n;
    if (trabajo < KJ_HILOS_MIN) hilos = 1;
    for (int i = 1; i < hilos; i++) va[i] = bp_pthread_create_small(&h[i], kj_obrero, f) == 0;
    kj_obrero(f);
    for (int i = 1; i < hilos; i++)
        if (va[i]) pthread_join(h[i], NULL);
}

static void kj_tarea_bloque(kj_faena *f, size_t i, kj_t1 *t) { kj_bloque_descodificar(t, f->t->bloque[i]); }

/* ==================== Transformada inversa (anexo F) ==================== */

/* Sumas que con datos rotos pueden dar la vuelta. */
static inline int32_t kj_mas(int32_t a, int32_t b) { return (int32_t)((uint32_t)a + (uint32_t)b); }
static inline int32_t kj_menos(int32_t a, int32_t b) { return (int32_t)((uint32_t)a - (uint32_t)b); }
/* a * c, con c en 1/65536 */
static inline int32_t kj_por(int32_t a, int32_t c) { return (int32_t)(((int64_t)a * c + 32768) >> 16); }

/* Un paso de elevación sobre las muestras i0, i0 + 2... de n, en k columnas intercaladas, con extensión simétrica. */
#define KJ_PASO(nombre, expr) \
    static inline void nombre(int32_t *restrict t, int n, int k, int i0, int32_t c) { \
        (void)c; \
        for (int i = i0; i < n; i += 2) { \
            int32_t *restrict m = t + (size_t)i * (size_t)k; \
            const int32_t *a = t + (size_t)(i > 0 ? i - 1 : 1) * (size_t)k; \
            const int32_t *b = t + (size_t)(i + 1 < n ? i + 1 : n - 2) * (size_t)k; \
            for (int j = 0; j < k; j++) m[j] = expr; \
        } \
    }
KJ_PASO(kj_53_par, kj_menos(m[j], kj_mas(kj_mas(a[j], b[j]), 2) >> 2))
KJ_PASO(kj_53_impar, kj_mas(m[j], kj_mas(a[j], b[j]) >> 1))
KJ_PASO(kj_97, kj_menos(m[j], kj_por(kj_mas(a[j], b[j]), c)))
#undef KJ_PASO

/* Síntesis de n muestras (las de índice par, contando desde p, son las bajas) en k columnas intercaladas. */
static inline void kj_sintesis(int32_t *t, int n, int k, int p, bool rev) {
    if (n == 1) {
        for (int j = 0; p && j < k; j++) t[j] /= 2;
    } else if (rev) {
        kj_53_par(t, n, k, p, 0);
        kj_53_impar(t, n, k, 1 - p, 0);
    } else {
        for (int i = 0; i < n; i++) {
            const int32_t c = ((i + p) & 1) ? 53274 : 80621; /* 1/K y K = 1,230174105 */
            for (int j = 0; j < k; j++) t[(size_t)i * (size_t)k + (size_t)j] = kj_por(t[(size_t)i * (size_t)k + (size_t)j], c);
        }
        kj_97(t, n, k, p, 29066);         /* delta: 0,443506852 */
        kj_97(t, n, k, 1 - p, 57862);     /* gamma: 0,882911075 */
        kj_97(t, n, k, p, -3472);         /* beta: -0,052980118 */
        kj_97(t, n, k, 1 - p, -103949);   /* alfa: -1,586134342 */
    }
}

enum { KJ_COLS = 16 };

static void kj_tarea_dwt(kj_faena *f, size_t ic, kj_t1 *sin_uso) {
    (void)sin_uso;
    kj_tesela *t = f->t;
    kj_tcomp *c = &t->c[ic];
    if (!c->coef || c->niveles == 0) return;
    const bool rev = t->a->cod[ic].rev;
    const size_t lado = c->w > c->h ? c->w : c->h;
    int32_t *tmp = (int32_t *)malloc((lado + 1) * KJ_COLS * sizeof(int32_t));
    if (!tmp) return;
    for (int r = 1; r <= c->niveles; r++) {
        const int w = (int)(c->r[r].x1 - c->r[r].x0), h = (int)(c->r[r].y1 - c->r[r].y0);
        const int lw = (int)(c->r[r - 1].x1 - c->r[r - 1].x0), lh = (int)(c->r[r - 1].y1 - c->r[r - 1].y0);
        const int px = c->r[r].x0 & 1, py = c->r[r].y0 & 1;
        if (w == 0 || h == 0) continue;
        for (int y = 0; y < h; y++) {
            int32_t *a = c->coef + (size_t)y * c->w;
            for (int i = 0; i < lw; i++) tmp[2 * i + px] = a[i];
            for (int i = 0; i < w - lw; i++) tmp[2 * i + 1 - px] = a[lw + i];
            kj_sintesis(tmp, w, 1, px, rev);
            memcpy(a, tmp, (size_t)w * sizeof(int32_t));
        }
        for (int x = 0; x < w; x += KJ_COLS) {
            const size_t n = (size_t)(w - x < KJ_COLS ? w - x : KJ_COLS) * sizeof(int32_t);
            if (n < KJ_COLS * sizeof(int32_t)) memset(tmp, 0, (size_t)h * KJ_COLS * sizeof(int32_t));
            for (int i = 0; i < h; i++) {
                const int j = i < lh ? 2 * i + py : 2 * (i - lh) + 1 - py;
                memcpy(tmp + (size_t)j * KJ_COLS, c->coef + (size_t)i * c->w + x, n);
            }
            kj_sintesis(tmp, h, KJ_COLS, py, rev);
            for (int i = 0; i < h; i++) memcpy(c->coef + (size_t)i * c->w + x, tmp + (size_t)i * KJ_COLS, n);
        }
    }
    free(tmp);
}

/* ==================== Una tesela entera ==================== */

/* Las transformadas de componentes (anexo G) sobre las tres primeras. */
static void kj_mct(kj_tesela *t) {
    kj_tcomp *c = t->c;
    if (!c[0].coef || !c[1].coef || !c[2].coef || c[1].w != c[0].w || c[2].w != c[0].w || c[1].h != c[0].h ||
        c[2].h != c[0].h || c[1].fijo != c[0].fijo || c[2].fijo != c[0].fijo)
        return;
    const size_t n = (size_t)c[0].w * c[0].h;
    int32_t *restrict a = c[0].coef, *restrict b = c[1].coef, *restrict e = c[2].coef;
    if (t->a->cod[0].rev) {
        for (size_t i = 0; i < n; i++) {
            const int32_t g = kj_menos(a[i], kj_mas(b[i], e[i]) >> 2);
            a[i] = kj_mas(e[i], g);
            e[i] = kj_mas(b[i], g);
            b[i] = g;
        }
    } else {
        for (size_t i = 0; i < n; i++) {
            const int32_t y = a[i], cb = b[i], cr = e[i];
            a[i] = kj_mas(y, kj_por(cr, 91881));                                     /* 1,402 */
            b[i] = kj_menos(kj_menos(y, kj_por(cb, 22554)), kj_por(cr, 46802));      /* 0,344136 y 0,714136 */
            e[i] = kj_mas(y, kj_por(cb, 116130));                                    /* 1,772 */
        }
    }
}

/* Redondea, suma el nivel de continua y deja la componente en su plano. */
static void kj_a_plano(kj_dec *d, const kj_tcomp *tc, int c) {
    const int prec = d->c[c].prec, baja = prec > 16 ? prec - 16 : 0, f = tc->fijo, falta = tc->faltan;
    const int64_t medio = (int64_t)1 << (prec - 1), max = ((int64_t)1 << prec) - 1, redondeo = f ? (int64_t)1 << (f - 1) : 0;
    const uint32_t px = d->plano[c].x0, py = d->plano[c].y0, pw = d->plano[c].w, ph = d->plano[c].h;
    for (uint32_t y = 0; y < tc->h; y++) {
        const uint32_t ay = tc->y0 + y;
        if (falta && (ay & ((1u << falta) - 1u))) continue; /* más resolución de la pedida: se toma una de cada 2^falta */
        const uint32_t oy = (ay >> falta) - py;
        if (oy >= ph) continue;
        const int32_t *a = tc->coef + (size_t)y * tc->w;
        uint16_t *o = d->plano[c].v + (size_t)oy * pw;
        if (!falta && tc->x0 >= px && tc->x0 - px + tc->w <= pw) {
            o += tc->x0 - px;
            for (uint32_t x = 0; x < tc->w; x++) {
                int64_t v = (((int64_t)a[x] + redondeo) >> f) + medio;
                v = v < 0 ? 0 : v > max ? max : v;
                o[x] = (uint16_t)(v >> baja);
            }
            continue;
        }
        for (uint32_t x = 0; x < tc->w; x++) {
            const uint32_t ax = tc->x0 + x, ox = (ax >> falta) - px;
            if ((ax & ((1u << falta) - 1u)) || ox >= pw) continue;
            int64_t v = (((int64_t)a[x] + redondeo) >> f) + medio;
            v = v < 0 ? 0 : v > max ? max : v;
            o[ox] = (uint16_t)(v >> baja);
        }
    }
}

/* Los bloques con algo que descodificar, mientras quede trabajo. Devuelve cuánto suman. */
static int64_t kj_elegir_bloques(kj_tesela *t) {
    int64_t suma = 0;
    size_t n = 0;
    for (int vuelta = 0; vuelta < 2; vuelta++) {
        n = 0;
        for (size_t i = 0; i < t->n_orden; i++) {
            const kj_prec *p = t->orden[i];
            for (int b = 0; p->util && b < p->n; b++)
                for (size_t k = 0; k < (size_t)p->s[b].cw * p->s[b].ch; k++) {
                    kj_bloque *q = &p->s[b].b[k];
                    if (!q->pasadas || !q->planos || !q->banda->coef) continue;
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
    return suma;
}

/* Descodifica la tesela cuyas partes son parte[0..n). */
static void kj_hacer_tesela(kj_dec *d, const kj_parte *parte, size_t n) {
    kj_tesela *t = (kj_tesela *)calloc(1, sizeof(*t));
    kj_param *a = (kj_param *)malloc(sizeof(*a));
    kj_faena *f = (kj_faena *)malloc(sizeof(*f));
    kj_buf datos = {0}, cabs = {0};
    if (!t || !a || !f) goto fin;
    *a = d->par;
    memset(a->coc, 0, sizeof(a->coc));
    memset(a->qcc, 0, sizeof(a->qcc));
    t->d = d;
    t->a = a;
    t->mem.queda = d->mem.queda;
    t->prog = -1;
    bool poc = false, aparte = d->ppm.n > 0;
    for (size_t i = 0; i < n; i++) {
        if (aparte && !kj_buf_mas(&cabs, d->ppm.p + parte[i].ppm, parte[i].ppm_n)) goto fin;
        for (const uint8_t *p = parte[i].cab; parte[i].cab_fin - p >= 4;) {
            const size_t l = kj_be(p + 2, 2);
            if (p[1] == 0x5F && !poc) { /* el POC de la tesela sustituye al principal */
                a->n_poc = 0;
                poc = true;
            }
            if (p[1] == 0x61) {
                aparte = true;
                if (l > 3 && !kj_buf_mas(&cabs, p + 5, l - 3)) goto fin;
            } else if (!kj_marcador(d, a, p[1], p + 4, l - 2)) {
                goto fin;
            }
            p += 2 + l;
        }
        if (n > 1 && !kj_buf_mas(&datos, parte[i].p, (size_t)(parte[i].fin - parte[i].p))) goto fin;
    }
    t->p = n > 1 ? datos.p : parte[0].p;
    t->fin = n > 1 ? datos.p + datos.n : parte[0].fin;
    static const uint8_t nada[1] = {0};
    if (aparte) {
        t->hp = cabs.p ? cabs.p : nada;
        t->hfin = t->hp + cabs.n;
    }
    const uint32_t tx = parte[0].tesela % d->n_tx, ty = parte[0].tesela / d->n_tx;
    const uint64_t x0 = d->tx0 + (uint64_t)tx * d->tw, y0 = d->ty0 + (uint64_t)ty * d->th;
    const uint32_t ax0 = x0 > d->x0 ? (uint32_t)x0 : d->x0, ax1 = x0 + d->tw < d->x1 ? (uint32_t)(x0 + d->tw) : d->x1;
    const uint32_t ay0 = y0 > d->y0 ? (uint32_t)y0 : d->y0, ay1 = y0 + d->th < d->y1 ? (uint32_t)(y0 + d->th) : d->y1;
    t->x0 = ax0;
    t->y0 = ay0;
    for (int c = 0; c < d->nc; c++)
        if (!kj_componente(t, c, ax0, ay0, ax1, ay1)) goto fin;

    if (a->n_poc == 0) {
        kj_progresion(t, &(kj_poc){0, KJ_MAX_COMP, a->capas, 0, 33, a->prog});
    } else {
        for (int i = 0; i < a->n_poc; i++)
            if (!kj_progresion(t, &a->poc[i])) break;
    }
    f->t = t;
    kj_hacer_tablas(&f->tab);
    const int64_t suma = kj_elegir_bloques(t);
    f->hacer = kj_tarea_bloque;
    f->n = t->n_bloque;
    if (f->n) kj_repartir(f, d->hilos, suma);
    int64_t area = 0;
    for (int c = 0; c < d->nc; c++)
        if (t->c[c].coef) area += (int64_t)t->c[c].w * t->c[c].h;
    f->hacer = kj_tarea_dwt;
    f->n = (size_t)d->nc;
    kj_repartir(f, d->hilos, area * 4);
    if (a->mct && d->nc >= 3) kj_mct(t);
    for (int c = 0; c < d->nc; c++)
        if (t->c[c].coef) kj_a_plano(d, &t->c[c], c);
fin:
    if (t) {
        kj_soltar(&t->mem);
        free(t->orden);
        free(t->bloque);
    }
    free(datos.p);
    free(cabs.p);
    free(f);
    free(a);
    free(t);
}

static int kj_cmp_parte(const void *u, const void *v) {
    const kj_parte *a = (const kj_parte *)u, *b = (const kj_parte *)v;
    if (a->tesela != b->tesela) return a->tesela < b->tesela ? -1 : 1;
    return a->orden < b->orden ? -1 : a->orden > b->orden;
}

/* Reserva los planos y descodifica las teselas. */
static bool kj_teselas(kj_dec *d) {
    qsort(d->parte, d->n_parte, sizeof(*d->parte), kj_cmp_parte);
    for (int c = 0; c < d->nc; c++) {
        if (!d->c[c].util) continue;
        const size_t n = (size_t)d->plano[c].w * d->plano[c].h;
        if (n == 0 || !kj_gasta(d, (int64_t)n)) return false;
        d->plano[c].v = (uint16_t *)kj_pedir(&d->mem, n, sizeof(uint16_t));
        if (!d->plano[c].v) return false;
        /* Lo que no traiga el flujo queda a media escala, como unos coeficientes a cero. */
        const uint16_t medio = (uint16_t)(1u << ((d->c[c].prec > 16 ? 16 : d->c[c].prec) - 1));
        for (size_t i = 0; i < n; i++) d->plano[c].v[i] = medio;
    }
    for (size_t i = 0, j; i < d->n_parte && kj_gasta(d, 4096); i = j) {
        for (j = i + 1; j < d->n_parte && d->parte[j].tesela == d->parte[i].tesela;) j++;
        kj_hacer_tesela(d, d->parte + i, j - i);
    }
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

/* Reduce la imagen mientras siga teniendo al menos min_w x min_h muestras o hasta que quepa en la cuota de memoria, y
 * apunta las medidas de los planos. false si no cabe. */
static bool kj_medidas(kj_dec *d, const kripta_jpx_op *op, bool sin_reducir, int canales) {
    int max = 32;
    for (int c = 0; c < d->nc; c++)
        if (d->par.cod[c].niveles < max) max = d->par.cod[c].niveles;
    const uint64_t iw = d->x1 - d->x0, ih = d->y1 - d->y0;
    int red = 0;
    while (!sin_reducir && red < max && (iw >> (red + 1)) >= op->min_w && (ih >> (red + 1)) >= op->min_h) red++;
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
    int can[KJ_MAX_COMP + 1], n_sal = nk;
    for (int i = 0; i < nk; i++) {
        if (color[i] < 0) goto fin;
        can[i] = color[i];
    }
    if (opaco >= 0) can[n_sal++] = opaco;
    for (int i = 0; i < n_sal; i++) d->c[comp[can[i]]].util = true;
    if (d->par.mct && d->nc >= 3 && (d->c[0].util || d->c[1].util || d->c[2].util))
        d->c[0].util = d->c[1].util = d->c[2].util = true;

    if (!kj_medidas(d, op, op->indices || paleta, n_sal)) goto fin;
    if (!kj_teselas(d)) goto fin;

    uint32_t w = 0, h = 0;
    for (int i = 0; i < n_sal; i++) {
        const int c = comp[can[i]];
        if (d->plano[c].w > w) w = d->plano[c].w;
        if (d->plano[c].h > h) h = d->plano[c].h;
    }
    const size_t np = (size_t)w * h;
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
        uint8_t *o = i < nk ? px + i : alfa;
        const size_t salto = i < nk ? (size_t)nk : 1u;
        for (uint32_t y = 0; y < h; y++) {
            const uint16_t *f = d->plano[c].v + (size_t)((uint64_t)y * d->plano[c].h / h) * d->plano[c].w;
            for (uint32_t x = 0; x < w; x++, o += salto) *o = lut[f[cols[(size_t)i * w + x]]];
        }
    }
    if (j.cs == 18 && nk == 3 && !paleta) kj_sycc(px, np);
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
