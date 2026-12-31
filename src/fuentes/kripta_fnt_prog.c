/* SPDX-License-Identifier: AGPL-3.0-only */
/* Programas de fuente incrustados; ver kripta_fnt_prog.h.
 * Código propio de Kripta Studios (2026-12-20), escrito a partir de las especificaciones públicas:
 * «TrueType Reference Manual» / OpenType (tablas sfnt, glyf, cmap), nota técnica 5176 de Adobe (CFF), nota
 * técnica 5177 (charstrings Type 2) y «Adobe Type 1 Font Format» (eexec y charstrings Type 1). No deriva
 * del código de ningún otro lector. */
#include "kripta_fnt_prog.h"
#include "kripta_fnt_datos.h"
#include "fuentes/kripta_fnt_unicode.inc"

#include <errno.h>
#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
#include "sistema/kripta_reserva.h"
#include <string.h>

/* ------------------------------------------------------------------------------------------ topes */
#define KFP_MAX_OPS 400000        /* operaciones de contorno por glifo */
#define KFP_MAX_PASOS 4000000L    /* pasos del intérprete de charstrings por glifo */
#define KFP_MAX_SUBR 12           /* profundidad de subrutinas (las especificaciones piden 10) */
#define KFP_MAX_COMP 8            /* profundidad de glifos compuestos TrueType */
#define KFP_MAX_COMP_TOTAL 512    /* componentes totales por glifo compuesto */
#define KFP_MAX_COORD 1.0e7       /* coordenada máxima de un contorno, en unidades de glifo */
#define KFP_MAX_GLIFOS 65535

/* ------------------------------------------------------------------------------------- contornos */
void kfp_contorno_ini(kfp_contorno_t *c) { memset(c, 0, sizeof(*c)); }
void kfp_contorno_vaciar(kfp_contorno_t *c) {
    c->n_ops = 0;
    c->n_xy = 0;
    c->err = false;
}
void kfp_contorno_liberar(kfp_contorno_t *c) {
    free(c->ops);
    free(c->xy);
    memset(c, 0, sizeof(*c));
}

typedef struct kfp_xf { double a, b, c, d, e, f; } kfp_xf; /* x' = a x + c y + e; y' = b x + d y + f */
static const kfp_xf KFP_XF_ID = {1.0, 0.0, 0.0, 1.0, 0.0, 0.0};

static bool co_sitio(kfp_contorno_t *c, int npts) {
    if (c->err) return false;
    if (c->n_ops >= KFP_MAX_OPS) {
        c->err = true;
        return false;
    }
    if (c->n_ops + 1 > c->cap_ops) {
        int nc = c->cap_ops ? c->cap_ops * 2 : 64;
        uint8_t *p = (uint8_t *)realloc(c->ops, (size_t)nc);
        if (!p) {
            c->err = true;
            return false;
        }
        c->ops = p;
        c->cap_ops = nc;
    }
    if (c->n_xy + 2 * npts > c->cap_xy) {
        int nc = c->cap_xy ? c->cap_xy * 2 : 256;
        while (nc < c->n_xy + 2 * npts) nc *= 2;
        float *p = (float *)realloc(c->xy, (size_t)nc * sizeof(float));
        if (!p) {
            c->err = true;
            return false;
        }
        c->xy = p;
        c->cap_xy = nc;
    }
    return true;
}

static inline void co_pt(kfp_contorno_t *c, const kfp_xf *t, double x, double y) {
    double tx = t->a * x + t->c * y + t->e;
    double ty = t->b * x + t->d * y + t->f;
    if (!(fabs(tx) < KFP_MAX_COORD) || !(fabs(ty) < KFP_MAX_COORD)) { /* también NaN */
        c->err = true;
        tx = ty = 0.0;
    }
    c->xy[c->n_xy++] = (float)tx;
    c->xy[c->n_xy++] = (float)ty;
}

static void co_move(kfp_contorno_t *c, const kfp_xf *t, double x, double y) {
    if (!co_sitio(c, 1)) return;
    c->ops[c->n_ops++] = KFP_MOVE;
    co_pt(c, t, x, y);
}
static void co_line(kfp_contorno_t *c, const kfp_xf *t, double x, double y) {
    if (!co_sitio(c, 1)) return;
    c->ops[c->n_ops++] = KFP_LINE;
    co_pt(c, t, x, y);
}
static void co_quad(kfp_contorno_t *c, const kfp_xf *t, double x1, double y1, double x, double y) {
    if (!co_sitio(c, 2)) return;
    c->ops[c->n_ops++] = KFP_QUAD;
    co_pt(c, t, x1, y1);
    co_pt(c, t, x, y);
}
static void co_cubic(kfp_contorno_t *c, const kfp_xf *t, double x1, double y1, double x2, double y2,
                     double x, double y) {
    if (!co_sitio(c, 3)) return;
    c->ops[c->n_ops++] = KFP_CUBIC;
    co_pt(c, t, x1, y1);
    co_pt(c, t, x2, y2);
    co_pt(c, t, x, y);
}
static void co_close(kfp_contorno_t *c) {
    if (c->n_ops == 0 || c->ops[c->n_ops - 1] == KFP_CLOSE) return;
    if (!co_sitio(c, 0)) return;
    c->ops[c->n_ops++] = KFP_CLOSE;
}

/* ---------------------------------------------------------------------------- lectura con límites */
typedef struct kfp_buf {
    const uint8_t *d;
    size_t n;
} kfp_buf;

static inline bool cabe(const kfp_buf *b, size_t off, size_t k) { return off <= b->n && b->n - off >= k; }
static inline unsigned r8(const kfp_buf *b, size_t o) { return cabe(b, o, 1) ? b->d[o] : 0u; }
static inline unsigned r16(const kfp_buf *b, size_t o) {
    return cabe(b, o, 2) ? ((unsigned)b->d[o] << 8) | b->d[o + 1] : 0u;
}
static inline int rs16(const kfp_buf *b, size_t o) { return (int)(int16_t)r16(b, o); }
static inline uint32_t r32(const kfp_buf *b, size_t o) {
    return cabe(b, o, 4) ? ((uint32_t)b->d[o] << 24) | ((uint32_t)b->d[o + 1] << 16) |
                               ((uint32_t)b->d[o + 2] << 8) | b->d[o + 3]
                         : 0u;
}
static inline kfp_buf sub(const kfp_buf *b, size_t off, size_t k) {
    kfp_buf r = {NULL, 0};
    if (cabe(b, off, k)) {
        r.d = b->d + off;
        r.n = k;
    }
    return r;
}

/* --------------------------------------------------------------------------------- estructuras */
typedef struct cff_idx {
    uint32_t n;      /* elementos */
    unsigned tam;    /* bytes por desplazamiento */
    size_t offs;     /* posición de la tabla de desplazamientos */
    size_t base;     /* posición del desplazamiento 0 (los desplazamientos empiezan en 1) */
    size_t fin;      /* primer byte tras el INDEX */
} cff_idx;

typedef struct cff_fd {
    cff_idx subrs;
    double defw, nomw;
    bool propia;   /* su FontMatrix no es la de la fuente (kfp_fuente.fmat) */
    double rel[6]; /* de su espacio de glifo al de la fuente */
} cff_fd;

typedef struct kfp_nom {
    const uint8_t *s;
    uint32_t n;
    int32_t v;
} kfp_nom;

typedef struct t1_cs {
    uint32_t nom_off, off, len;
    uint16_t nom_len;
} t1_cs;
typedef struct t1_sub {
    uint32_t off, len;
} t1_sub;

struct kfp_fuente {
    int clase;
    kfp_buf todo; /* el búfer prestado */
    long *presupuesto; /* ver kfp_presupuesto; se descuenta con atómicos */
    long tope;         /* pasos de una letra */
    int n_glifos;
    double fmat[6];

    /* sfnt */
    bool sfnt;
    kfp_buf glyf, loca, hmtx, cmap, post, gsub;
    kfp_buf maxp, fpgm, prep, cvt;    /* para ejecutar sus instrucciones */
    const struct tt_maquina *maq;     /* ver tt_maquina_de */
    long preparar;                    /* ver kfp_preparar */
    int loca_largo, n_hm;
    struct {
        uint16_t plat, cod;
        uint32_t off;
    } cmaps[24];
    int n_cmaps;

    /* CFF */
    kfp_buf cff;
    cff_idx cs, gsubrs, cadenas;
    cff_fd *fds; /* al menos 1 */
    int n_fd;
    uint8_t *fdsel;    /* n_glifos, o NULL */
    uint16_t *gid_sid; /* n_glifos: SID (o CID) de cada glifo */
    uint16_t *cid_gid; /* 65536 si es CID */
    bool cid;
    int16_t cod_gid[256]; /* codificación propia: -1 = ninguno */

    /* Type 1 */
    uint8_t *t1_claro;  /* texto en claro (propio si venía en PFB, si no apunta a `todo`) */
    size_t t1_claro_n;
    bool t1_claro_propio;
    uint8_t *t1_priv; /* parte privada descifrada (propia) */
    t1_cs *t1_cs;
    t1_sub *t1_subrs;
    int t1_n_subrs;
    struct {
        uint32_t off;
        uint16_t len;
    } t1_cod[256]; /* nombres de /Encoding en t1_claro; len 0 = .notdef */
    bool t1_cod_std;

    /* Índices de nombres (kfp_indice_de): se hacen la primera vez que hace falta buscar por nombre más de
     * KFP_LINEALES veces; hasta entonces se recorre la tabla. La mayoría de las fuentes no busca ningún nombre. */
    struct kfp_indice *ind;
    int consultas;
};

/* =========================================================================================== AGL */
uint32_t kfp_unicode_de_nombre(const char *nombre) {
    if (!nombre || !nombre[0]) return 0;
    char k[64];
    size_t n = strcspn(nombre, ".");
    if (n == 0 || n >= sizeof(k)) return 0;
    memcpy(k, nombre, n);
    k[n] = 0;
    size_t lo = 0, hi = KFD_N_AGL;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        const char *const nm = kfd_agl[mid].nombre;
        const int c = k[0] != nm[0] ? (int)(unsigned char)k[0] - (int)(unsigned char)nm[0] : strcmp(k, nm);
        if (c == 0) return kfd_agl[mid].cp;
        if (c < 0) hi = mid;
        else lo = mid + 1;
    }
    /* uniXXXX (el primer componente) y uXXXX..uXXXXXX */
    const char *h = NULL;
    size_t nh = 0;
    if (n >= 7 && k[0] == 'u' && k[1] == 'n' && k[2] == 'i') {
        h = k + 3;
        nh = 4;
    } else if (n >= 5 && n <= 7 && k[0] == 'u') {
        h = k + 1;
        nh = n - 1;
    }
    if (h) {
        uint32_t v = 0;
        for (size_t i = 0; i < nh; i++) {
            char ch = h[i];
            unsigned d;
            if (ch >= '0' && ch <= '9') d = (unsigned)(ch - '0');
            else if (ch >= 'A' && ch <= 'F') d = (unsigned)(ch - 'A' + 10);
            else return 0;
            v = v * 16u + d;
        }
        if (v <= 0x10FFFFu && !(v >= 0xD800u && v <= 0xDFFFu)) return v;
    }
    return 0;
}

const char *kfp_nombre_base(int tabla, int codigo) {
    if (codigo < 0 || codigo > 255) return "";
    if (tabla == 1) return kfd_winansi[codigo];
    if (tabla == 2) return kfd_macroman[codigo];
    if (tabla == 3) return kfd_macexpert[codigo];
    return kfd_standard[codigo];
}

/* Los de la codificación Roman de Mac OS que no están en la MacRomanEncoding de PDF (ISO 32000-1, tabla 115). */
static const struct { unsigned char codigo; const char *nombre; } kfp_mac[] = {
    {0xAD, "notequal"}, {0xB0, "infinity"}, {0xB2, "lessequal"}, {0xB3, "greaterequal"}, {0xB6, "partialdiff"},
    {0xB7, "summation"}, {0xB8, "product"}, {0xB9, "pi"}, {0xBA, "integral"}, {0xBD, "Omega"}, {0xC3, "radical"},
    {0xC5, "approxequal"}, {0xC6, "Delta"}, {0xD7, "lozenge"}, {0xDB, "Euro"}, {0xF0, "apple"}};

int kfp_codigo_mac(const char *nombre) {
    for (int c = 0; c < 256; c++)
        if (kfd_macroman[c][0] == nombre[0] && strcmp(kfd_macroman[c], nombre) == 0) return c;
    for (size_t i = 0; i < sizeof(kfp_mac) / sizeof(kfp_mac[0]); i++)
        if (strcmp(kfp_mac[i].nombre, nombre) == 0) return kfp_mac[i].codigo;
    return -1;
}

uint32_t kfp_unicode_base(int tabla, int codigo) {
    if (codigo < 0 || codigo > 255) return 0;
    if (tabla == 3) return kfp_unicode_de_nombre(kfd_macexpert[codigo]);
    return kfd_unicode_base[(tabla == 1 || tabla == 2) ? tabla : 0][codigo];
}

/* ================================================================================ índices de nombres */
/* Buscar un glifo por su nombre recorre la tabla entera, y una fuente simple puede hacer 256 búsquedas (más las de
 * seac): miles de diccionarios de fuente sobre un programa de 65.535 glifos tardarían minutos. Pasadas KFP_LINEALES
 * búsquedas en una fuente, se hacen una vez una tabla de dispersión con los nombres (GID de cada CharString de Type 1, SID de cada
 * cadena estándar y propia de CFF, índice de cada nombre de 'post') y otra con el GID de cada SID o índice de nombre. Si los
 * nombres chocan demasiado (KFP_CHOQUES), que solo pasa adrede, se ordenan y la búsqueda es binaria. No se hace al abrir porque las fuentes del sistema casi nunca buscan por nombre.
 * A igual nombre gana el valor menor, que es el que da el recorrido. */
enum { KFP_LINEALES = 8, KFP_CHOQUES = 8 /* pasos por nombre, de media, para hacer la tabla */ };

typedef struct kfp_ent { /* un kfp_nom del índice: valores y posiciones caben en 16 bits (KFP_MAX_GLIFOS) */
    const uint8_t *s;
    uint32_t n;
    uint16_t v, sig; /* sig: posición + 1 del siguiente de su lista, o 0 */
} kfp_ent;

typedef struct kfp_indice {
    kfp_ent *noms; /* nombre -> valor, de menor a mayor valor; ordenados por nombre si no hay tabla */
    int n_noms;
    uint16_t *tabla; /* posición + 1 en noms del primero de cada lista, o 0: potencia de dos, con dos nombres por lista como mucho, de media */
    uint32_t tapa;   /* su tamaño menos uno */
    uint16_t *gids;  /* de cada clave menor que n_claves, su GID menor más uno, o 0 */
    uint32_t *sueltas; /* o esto, si las claves son pocas para lo grandes que son: (clave << 16) | GID, ordenados */
    uint32_t n_claves;
} kfp_indice;

static kfp_buf cff_elem(const kfp_buf *b, const cff_idx *ix, uint32_t i);

typedef bool (*kfp_visita_nom)(void *ctx, const uint8_t *s, uint32_t n, int32_t v);
typedef bool (*kfp_visita_clave)(void *ctx, uint32_t clave, int gid);

/* Cada nombre con su valor, de valor menor a mayor, hasta que fn devuelve false: glifos de Type 1 (GID), cadenas
 * propias de una CFF sin clave CID (SID; las estándar, en kfp_sid_estandar) o nombres propios de 'post' formato 2.0 (índice, >= 258). */
static void kfp_recorrer_nombres(const kfp_fuente *f, kfp_visita_nom fn, void *ctx) {
    if (f->clase == KFP_TYPE1) {
        for (int i = 0; i < f->n_glifos; i++) {
            if (!fn(ctx, f->t1_priv + f->t1_cs[i].nom_off, f->t1_cs[i].nom_len, i)) return;
        }
    } else if (f->clase == KFP_CFF) {
        if (f->cid) return;
        uint32_t nc = f->cadenas.n < 65535u - KFD_N_CFF_STD ? f->cadenas.n : 65535u - KFD_N_CFF_STD;
        for (uint32_t i = 0; i < nc; i++) {
            kfp_buf c = cff_elem(&f->cff, &f->cadenas, i);
            if (c.d && !fn(ctx, c.d, (uint32_t)c.n, KFD_N_CFF_STD + (int32_t)i)) return;
        }
    } else if (f->clase == KFP_GLYF) {
        const kfp_buf *b = &f->post;
        if (r32(b, 0) != 0x00020000u) return;
        size_t p = 34 + 2u * (size_t)r16(b, 32);
        for (int i = 258; i < 65536 && cabe(b, p, 1) && cabe(b, p + 1, b->d[p]); i++, p += 1u + b->d[p]) {
            if (!fn(ctx, b->d + p + 1, b->d[p], i)) return;
        }
    }
}

/* Cada (clave, GID), de GID menor a mayor: SID de cada glifo de una CFF sin clave CID, o índice del nombre de cada
 * glifo en 'post' formato 2.0 (los menores de 258, en el orden estándar de Macintosh; los demás, propios). */
static void kfp_recorrer_claves(const kfp_fuente *f, kfp_visita_clave fn, void *ctx) {
    if (f->clase == KFP_CFF) {
        if (f->cid || !f->gid_sid) return;
        for (int g = 1; g < f->n_glifos; g++) {
            if (!fn(ctx, (uint32_t)f->gid_sid[g], g)) return;
        }
    } else if (f->clase == KFP_GLYF) {
        const kfp_buf *b = &f->post;
        if (r32(b, 0) != 0x00020000u) return;
        unsigned ng = r16(b, 32);
        if ((int)ng > f->n_glifos) ng = (unsigned)f->n_glifos;
        for (unsigned g = 0; g < ng; g++) {
            unsigned idx = r16(b, 34 + 2u * (size_t)g);
            if (!fn(ctx, idx, (int)g)) return;
        }
    }
}

static int kfp_letras_cmp(const uint8_t *a, uint32_t na, const uint8_t *b, uint32_t nb) {
    int c = memcmp(a, b, na < nb ? na : nb);
    return c ? c : (na > nb) - (na < nb);
}
static int kfp_ent_cmp(const void *pa, const void *pb) {
    const kfp_ent *a = (const kfp_ent *)pa, *b = (const kfp_ent *)pb;
    int c = kfp_letras_cmp(a->s, a->n, b->s, b->n);
    return c ? c : (int)a->v - (int)b->v;
}

static int kfp_u32_cmp(const void *pa, const void *pb) {
    uint32_t a = *(const uint32_t *)pa, b = *(const uint32_t *)pb;
    return a < b ? -1 : (a > b ? 1 : 0);
}

static bool kfp_contar_nom(void *ctx, const uint8_t *s, uint32_t n, int32_t v) {
    (void)s, (void)n, (void)v;
    ++*(int *)ctx;
    return true;
}
static bool kfp_contar_clave(void *ctx, uint32_t clave, int gid) {
    uint32_t *const n = (uint32_t *)ctx; /* cuántas y la mayor más una */
    (void)gid;
    n[0]++;
    if (clave >= n[1]) n[1] = clave + 1u;
    return true;
}
static bool kfp_poner_nom(void *ctx, const uint8_t *s, uint32_t n, int32_t v) {
    kfp_indice *ix = (kfp_indice *)ctx;
    ix->noms[ix->n_noms++] = (kfp_ent){s, n, (uint16_t)v, 0};
    return true;
}
static bool kfp_poner_clave(void *ctx, uint32_t clave, int gid) {
    kfp_indice *ix = (kfp_indice *)ctx;
    if (ix->sueltas) ix->sueltas[ix->n_claves++] = (clave << 16) | (uint32_t)gid;
    else if (ix->gids[clave] == 0) ix->gids[clave] = (uint16_t)(gid + 1);
    return true;
}

static void kfp_indice_liberar(kfp_indice *ix) {
    if (!ix) return;
    free(ix->noms);
    free(ix->tabla);
    free(ix->gids);
    free(ix->sueltas);
    free(ix);
}

/* Del largo, los 16 primeros bytes y los 8 últimos: los nombres de una CFF pueden ser enormes y solaparse. */
static uint32_t kfp_nom_huella(const uint8_t *s, uint32_t n) {
    uint32_t h = 2166136261u ^ n;
    const uint32_t m = n < 16u ? n : 16u;
    for (uint32_t i = 0; i < m; i++) h = (h ^ s[i]) * 16777619u;
    for (uint32_t i = n < 24u ? m : n - 8u; i < n; i++) h = (h ^ s[i]) * 16777619u;
    return h ^ (h >> 15);
}

/* Posición + 1 de un nombre en noms, o 0; en *lista, la suya. Suma a *pasos los nombres que mira y no son. */
static uint32_t kfp_nom_sitio(const kfp_indice *ix, const uint8_t *s, uint32_t n, uint32_t *lista, size_t *pasos) {
    *lista = kfp_nom_huella(s, n) & ix->tapa;
    uint32_t i = ix->tabla[*lista];
    for (; i != 0; i = ix->noms[i - 1u].sig) {
        const kfp_ent *k = &ix->noms[i - 1u];
        if (k->n == n && memcmp(k->s, s, n) == 0) break;
        ++*pasos;
    }
    return i;
}

/* false si no hay memoria o si los nombres chocan demasiado. */
static bool kfp_tabular(kfp_indice *ix) {
    uint32_t cap = 16;
    if (ix->n_noms > 65535) return false; /* posición + 1, en 16 bits */
    while (2u * cap < (uint32_t)ix->n_noms) cap *= 2u;
    ix->tabla = (uint16_t *)calloc(cap, sizeof(*ix->tabla));
    if (!ix->tabla) return false;
    ix->tapa = cap - 1u;
    size_t pasos = 0;
    const size_t tope = (size_t)KFP_CHOQUES * (size_t)ix->n_noms + 256u;
    for (int i = 0; i < ix->n_noms; i++) {
        uint32_t h;
        if (kfp_nom_sitio(ix, ix->noms[i].s, ix->noms[i].n, &h, &pasos) == 0) {
            ix->noms[i].sig = ix->tabla[h];
            ix->tabla[h] = (uint16_t)(i + 1);
        }
        if (pasos > tope) {
            free(ix->tabla);
            ix->tabla = NULL;
            return false;
        }
    }
    return true;
}

static kfp_indice *kfp_indexar(const kfp_fuente *f) {
    int nn = 0;
    uint32_t nc[2] = {0, 0};
    kfp_recorrer_nombres(f, kfp_contar_nom, &nn);
    kfp_recorrer_claves(f, kfp_contar_clave, nc);
    kfp_indice *ix = (kfp_indice *)calloc(1, sizeof(kfp_indice));
    if (!ix) return NULL;
    ix->noms = (kfp_ent *)malloc((size_t)(nn ? nn : 1) * sizeof(kfp_ent));
    const bool sueltas = nc[1] > 2u * nc[0] + 512u; /* directa ocuparía mucho más que la fuente */
    if (sueltas) ix->sueltas = (uint32_t *)malloc((size_t)(nc[0] + 1u) * sizeof(uint32_t));
    else ix->gids = (uint16_t *)calloc(nc[1] + 1u, sizeof(uint16_t));
    ix->n_claves = sueltas ? 0u : nc[1];
    if (!ix->noms || (!ix->gids && !ix->sueltas)) {
        kfp_indice_liberar(ix);
        return NULL;
    }
    kfp_recorrer_nombres(f, kfp_poner_nom, ix);
    kfp_recorrer_claves(f, kfp_poner_clave, ix);
    if (ix->sueltas) qsort(ix->sueltas, ix->n_claves, sizeof(uint32_t), kfp_u32_cmp);
    if (!kfp_tabular(ix)) qsort(ix->noms, (size_t)ix->n_noms, sizeof(kfp_ent), kfp_ent_cmp);
    return ix;
}

/* El índice de la fuente, hecho aquí si hace falta; NULL mientras se busque recorriendo (o sin memoria). Varios
 * hilos pueden buscar a la vez en el mismo programa: el primero que lo publica gana y los demás tiran el suyo. */
static const kfp_indice *kfp_indice_de(const kfp_fuente *f) {
    kfp_fuente *m = (kfp_fuente *)f;
    kfp_indice *ix = __atomic_load_n(&m->ind, __ATOMIC_ACQUIRE);
    if (ix || __atomic_fetch_add(&m->consultas, 1, __ATOMIC_RELAXED) < KFP_LINEALES) return ix;
    ix = kfp_indexar(f);
    if (!ix) return NULL;
    kfp_indice *antes = NULL;
    if (!__atomic_compare_exchange_n(&m->ind, &antes, ix, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        kfp_indice_liberar(ix);
        return antes;
    }
    return ix;
}

static bool kfp_igual_nom(void *ctx, const uint8_t *s, uint32_t n, int32_t v) {
    kfp_nom *k = (kfp_nom *)ctx;
    if (n != k->n || memcmp(s, k->s, n) != 0) return true;
    k->v = v;
    return false;
}

/* El SID de una de las cadenas estándar de CFF (nota 5176, apéndice A), o -1. */
static int kfp_sid_estandar(const char *nombre) {
    int lo = 0, hi = KFD_N_CFF_STD - 1;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2, sid = kfd_cff_std_orden[mid], c = strcmp(nombre, kfd_cff_std[sid]);
        if (c == 0) return sid;
        if (c < 0) hi = mid - 1;
        else lo = mid + 1;
    }
    return -1;
}

/* valor de un nombre, o -1 */
static int kfp_nom_buscar(const kfp_fuente *f, const char *nombre) {
    if (f->clase == KFP_CFF) {
        const int sid = f->cid ? -1 : kfp_sid_estandar(nombre);
        if (f->cid || sid >= 0 || f->cadenas.n == 0) return sid;
    }
    kfp_nom k = {(const uint8_t *)nombre, (uint32_t)strlen(nombre), -1};
    const kfp_indice *ix = kfp_indice_de(f);
    if (!ix) {
        kfp_recorrer_nombres(f, kfp_igual_nom, &k);
        return k.v;
    }
    if (ix->tabla) {
        size_t pasos = 0;
        uint32_t h;
        const uint32_t i = kfp_nom_sitio(ix, k.s, k.n, &h, &pasos);
        return i ? ix->noms[i - 1u].v : -1;
    }
    int lo = 0, hi = ix->n_noms;
    while (lo < hi) { /* la primera que no va antes que el nombre */
        int mid = lo + (hi - lo) / 2;
        if (kfp_letras_cmp(ix->noms[mid].s, ix->noms[mid].n, k.s, k.n) < 0) lo = mid + 1;
        else hi = mid;
    }
    if (lo < ix->n_noms && ix->noms[lo].n == k.n && memcmp(ix->noms[lo].s, k.s, k.n) == 0) return ix->noms[lo].v;
    return -1;
}

typedef struct {
    uint32_t clave;
    int gid;
} kfp_busca_clave;

static bool kfp_igual_clave(void *ctx, uint32_t clave, int gid) {
    kfp_busca_clave *k = (kfp_busca_clave *)ctx;
    if (clave != k->clave) return true;
    k->gid = gid;
    return false;
}

/* GID menor con esa clave, o -1 */
static int kfp_clave_gid(const kfp_fuente *f, uint32_t clave) {
    const kfp_indice *ix = kfp_indice_de(f);
    if (!ix) {
        kfp_busca_clave k = {clave, -1};
        kfp_recorrer_claves(f, kfp_igual_clave, &k);
        return k.gid;
    }
    if (!ix->sueltas) return clave < ix->n_claves ? (int)ix->gids[clave] - 1 : -1;
    uint32_t lo = 0, hi = ix->n_claves;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2u;
        if ((ix->sueltas[mid] >> 16) < clave) lo = mid + 1u;
        else hi = mid;
    }
    return lo < ix->n_claves && (ix->sueltas[lo] >> 16) == clave ? (int)(ix->sueltas[lo] & 0xFFFFu) : -1;
}

/* ========================================================================================== sfnt */
static kfp_buf sfnt_tabla(const kfp_buf *b, size_t base, const char *tag) {
    kfp_buf r = {NULL, 0};
    unsigned nt = r16(b, base + 4);
    for (unsigned i = 0; i < nt; i++) {
        size_t e = base + 12 + (size_t)i * 16;
        if (!cabe(b, e, 16)) break;
        if (memcmp(b->d + e, tag, 4) == 0) {
            uint32_t off = r32(b, e + 8), len = r32(b, e + 12);
            if (off <= b->n) {
                r.d = b->d + off;
                r.n = (len <= b->n - off) ? len : b->n - off; /* tabla truncada: lo que haya */
            }
            return r;
        }
    }
    return r;
}

/* `cara` es la que se abre de una colección (0, la primera; también si no tiene tantas). */
static bool sfnt_abrir(kfp_fuente *f, int cara, bool *tiene_cff) {
    const kfp_buf *b = &f->todo;
    size_t base = 0;
    if (cabe(b, 0, 12) && memcmp(b->d, "ttcf", 4) == 0) {
        base = r32(b, 12 + 4 * (size_t)(cara > 0 && (uint32_t)cara < r32(b, 8) ? cara : 0));
        if (!cabe(b, base, 12)) return false;
    }
    if (!cabe(b, base, 12)) return false;
    kfp_buf head = sfnt_tabla(b, base, "head");
    f->maxp = sfnt_tabla(b, base, "maxp");
    f->fpgm = sfnt_tabla(b, base, "fpgm");
    f->prep = sfnt_tabla(b, base, "prep");
    f->cvt = sfnt_tabla(b, base, "cvt ");
    kfp_buf hhea = sfnt_tabla(b, base, "hhea");
    f->glyf = sfnt_tabla(b, base, "glyf");
    f->loca = sfnt_tabla(b, base, "loca");
    f->hmtx = sfnt_tabla(b, base, "hmtx");
    f->cmap = sfnt_tabla(b, base, "cmap");
    f->post = sfnt_tabla(b, base, "post");
    f->gsub = sfnt_tabla(b, base, "GSUB");
    f->cff = sfnt_tabla(b, base, "CFF ");
    int upem = (int)r16(&head, 18);
    /* sin su número mágico y con 0 unidades por em la cabecera no está donde dice el directorio (un programa al que
     * le falta o le sobra algún byte): lo demás tampoco, y vale más la cara del sistema */
    if (cabe(&head, 0, 54) && upem == 0 && r32(&head, 12) != 0x5F0F3CF5u) return false;
    if (upem < 16 || upem > 16384) upem = 1000;
    f->loca_largo = rs16(&head, 50) != 0;
    f->n_glifos = (int)r16(&f->maxp, 4);
    f->n_hm = (int)r16(&hhea, 34);
    f->sfnt = true;
    *tiene_cff = f->cff.n >= 4;
    if (!*tiene_cff) {
        if (f->glyf.n == 0 || f->loca.n == 0) return false;
        /* maxp ausente o mentiroso: lo que quepa en loca */
        size_t ent = f->loca.n / (f->loca_largo ? 4u : 2u);
        if (ent < 2) return false;
        if (f->n_glifos <= 0 || (size_t)f->n_glifos > ent - 1) f->n_glifos = (int)(ent - 1 > KFP_MAX_GLIFOS ? KFP_MAX_GLIFOS : ent - 1);
    }
    /* subtablas del cmap */
    unsigned nsub = r16(&f->cmap, 2);
    for (unsigned i = 0; i < nsub && f->n_cmaps < 24; i++) {
        size_t e = 4 + (size_t)i * 8;
        if (!cabe(&f->cmap, e, 8)) break;
        uint32_t off = r32(&f->cmap, e + 4);
        if (!cabe(&f->cmap, off, 4)) continue;
        f->cmaps[f->n_cmaps].plat = (uint16_t)r16(&f->cmap, e);
        f->cmaps[f->n_cmaps].cod = (uint16_t)r16(&f->cmap, e + 2);
        f->cmaps[f->n_cmaps].off = off;
        f->n_cmaps++;
    }
    f->fmat[0] = f->fmat[3] = 1.0 / (double)upem;
    return true;
}

static int cmap_sub(const kfp_buf *b, size_t off, uint32_t code) {
    unsigned fmt = r16(b, off);
    switch (fmt) {
    case 0:
        return code < 256 ? (int)r8(b, off + 6 + code) : 0;
    case 4: {
        if (code > 0xFFFFu) return 0;
        unsigned segs = r16(b, off + 6) / 2u;
        size_t fin = off + 14, ini = fin + 2u * segs + 2u, delta = ini + 2u * segs, ro = delta + 2u * segs;
        if (!cabe(b, ro, 2u * (size_t)segs)) return 0; /* tabla truncada: las cuatro matrices no cuadran */
        unsigned lo = 0, hi = segs;
        while (lo < hi) { /* primer segmento con endCode >= code */
            unsigned mid = (lo + hi) / 2u;
            if (r16(b, fin + 2u * mid) < code) lo = mid + 1;
            else hi = mid;
        }
        if (lo >= segs) return 0;
        unsigned s = r16(b, ini + 2u * lo);
        if (code < s) return 0;
        unsigned r = r16(b, ro + 2u * lo), d = r16(b, delta + 2u * lo);
        if (r == 0) return (int)((code + d) & 0xFFFFu);
        size_t pos = ro + 2u * lo + r + 2u * (size_t)(code - s);
        unsigned g = r16(b, pos);
        return g ? (int)((g + d) & 0xFFFFu) : 0;
    }
    case 6: {
        unsigned first = r16(b, off + 6), cnt = r16(b, off + 8);
        if (code < first || code - first >= cnt) return 0;
        return (int)r16(b, off + 10 + 2u * (size_t)(code - first));
    }
    case 10: { /* como el 6, con códigos de 32 bits */
        uint32_t first = r32(b, off + 12), cnt = r32(b, off + 16);
        if (code < first || code - first >= cnt) return 0;
        return (int)r16(b, off + 20 + 2u * (size_t)(code - first));
    }
    case 12: {
        uint32_t ng = r32(b, off + 12);
        size_t g0 = off + 16;
        if (!cabe(b, g0, 0)) return 0;
        size_t max = (b->n - g0) / 12u;
        if (ng > max) ng = (uint32_t)max;
        uint32_t lo = 0, hi = ng;
        while (lo < hi) { /* primer grupo con endChar >= code */
            uint32_t mid = lo + (hi - lo) / 2u;
            if (r32(b, g0 + 12u * (size_t)mid + 4) < code) lo = mid + 1;
            else hi = mid;
        }
        if (lo >= ng) return 0;
        uint32_t s = r32(b, g0 + 12u * (size_t)lo);
        if (code < s) return 0;
        uint64_t g = (uint64_t)r32(b, g0 + 12u * (size_t)lo + 8) + (code - s);
        return g <= 0xFFFFu ? (int)g : 0;
    }
    default:
        return 0;
    }
}

int kfp_cmap(const kfp_fuente *f, int plat, int cod, uint32_t code) {
    if (!f || !f->sfnt) return -1;
    for (int i = 0; i < f->n_cmaps; i++) {
        if (f->cmaps[i].plat == plat && f->cmaps[i].cod == cod) {
            int g = cmap_sub(&f->cmap, f->cmaps[i].off, code);
            return (g > 0 && g < f->n_glifos) ? g : 0;
        }
    }
    return -1;
}

/* El puesto de un glifo en una tabla de cobertura de OpenType, o -1. */
static int gsub_puesto(const kfp_buf *g, size_t o, unsigned gid) {
    const unsigned forma = r16(g, o), paso = forma == 2 ? 6u : 2u; /* tramos (primero, último, puesto) o glifos, en orden */
    unsigned lo = 0, hi = r16(g, o + 2);
    if (forma != 1 && forma != 2) return -1;
    while (lo < hi) {
        const unsigned mid = (lo + hi) / 2;
        const size_t e = o + 4 + (size_t)mid * paso;
        const unsigned a = r16(g, e), b = forma == 2 ? r16(g, e + 2) : a;
        if (gid < a) hi = mid;
        else if (gid > b) lo = mid + 1;
        else return (int)(forma == 2 ? r16(g, e + 4) + (gid - a) : mid);
    }
    return -1;
}

int kfp_vertical(const kfp_fuente *f, int gid) {
    const kfp_buf *g = f ? &f->gsub : NULL;
    if (!g || g->n < 10 || gid <= 0 || gid >= f->n_glifos) return gid;
    const size_t rasgos = r16(g, 6), listas = r16(g, 8);
    const unsigned nr = r16(g, rasgos), nl = r16(g, listas);
    for (unsigned i = 0, vistos = 0; i < nr && vistos < 4; i++) { /* suele ser el mismo en todas las escrituras */
        const size_t e = rasgos + 2 + 6 * (size_t)i;
        if (!cabe(g, e, 6)) break;
        if (memcmp(g->d + e, "vert", 4) != 0) continue;
        vistos++;
        const size_t r = rasgos + r16(g, e + 4);
        for (unsigned k = 0; k < r16(g, r + 2) && k < 8; k++) {
            const unsigned cual = r16(g, r + 4 + 2 * (size_t)k);
            if (cual >= nl) continue;
            const size_t l = listas + r16(g, listas + 2 + 2 * (size_t)cual);
            const unsigned tipo = r16(g, l);
            for (unsigned s = 0; s < r16(g, l + 4) && s < 32; s++) {
                size_t t = l + r16(g, l + 6 + 2 * (size_t)s);
                if (tipo == 7 && r16(g, t) == 1 && r16(g, t + 2) == 1) t += r32(g, t + 4); /* la misma, más lejos */
                else if (tipo != 1) break;
                const int c = gsub_puesto(g, t + r16(g, t + 2), (unsigned)gid);
                if (c < 0) continue;
                const unsigned forma = r16(g, t);
                const int q = forma == 1 ? (int)(((unsigned)gid + r16(g, t + 4)) & 0xFFFFu)
                              : forma == 2 && (unsigned)c < r16(g, t + 4) ? (int)r16(g, t + 6 + 2 * (size_t)c) : 0;
                return q > 0 && q < f->n_glifos ? q : gid;
            }
        }
    }
    return gid;
}

static double sfnt_avance(const kfp_fuente *f, int gid) {
    if (f->n_hm <= 0 || gid < 0) return -1.0;
    int i = gid < f->n_hm ? gid : f->n_hm - 1;
    if (!cabe(&f->hmtx, (size_t)i * 4u, 2)) return -1.0;
    return (double)r16(&f->hmtx, (size_t)i * 4u);
}

static kfp_buf glyf_de(const kfp_fuente *f, int gid) {
    kfp_buf r = {NULL, 0};
    if (gid < 0 || gid >= f->n_glifos) return r;
    size_t a, b;
    if (f->loca_largo) {
        if (!cabe(&f->loca, (size_t)gid * 4u, 8)) return r;
        a = r32(&f->loca, (size_t)gid * 4u);
        b = r32(&f->loca, (size_t)gid * 4u + 4u);
    } else {
        if (!cabe(&f->loca, (size_t)gid * 2u, 4)) return r;
        a = 2u * (size_t)r16(&f->loca, (size_t)gid * 2u);
        b = 2u * (size_t)r16(&f->loca, (size_t)gid * 2u + 2u);
    }
    if (b == a || a > f->glyf.n) return r;
    if (b < a || b > f->glyf.n) b = f->glyf.n; /* un subconjunto con los glifos desordenados: hasta el final */
    r.d = f->glyf.d + a;
    r.n = b - a;
    return r;
}

/* Bytes de un componente de un glifo compuesto, con los argumentos y la escala que dicen sus banderas. */
static size_t tt_componente_bytes(unsigned banderas) {
    size_t escala = (banderas & 8u) ? 2 : ((banderas & 0x40u) ? 4 : ((banderas & 0x80u) ? 8 : 0));
    return 4 + ((banderas & 1u) ? 4 : 2) + escala;
}

/* El glifo del que `gid` toma las métricas: él mismo o, si es compuesto, su último componente con
 * USE_MY_METRICS (0x200), que a su vez puede tomarlas de otro. */
static int sfnt_glifo_de_metricas(const kfp_fuente *f, int gid) {
    for (int prof = 0; prof <= KFP_MAX_COMP; prof++) {
        kfp_buf g = glyf_de(f, gid);
        if (g.n < 10 || rs16(&g, 0) >= 0) break;
        int de = -1;
        unsigned fl = 0x20u;
        size_t p = 10;
        for (int i = 0; i < KFP_MAX_COMP_TOTAL && (fl & 0x20u) && cabe(&g, p, 4); i++) {
            fl = r16(&g, p);
            if (fl & 0x200u) de = (int)r16(&g, p + 2);
            p += tt_componente_bytes(fl);
        }
        if (de < 0 || de >= f->n_glifos) break;
        gid = de;
    }
    return gid;
}

/* Desplazamiento horizontal del contorno: el origen del glifo es el punto fantasma pp1 = (xMin - lsb, 0),
 * con xMin de la cabecera del glifo y lsb de 'hmtx' (TrueType, 'glyf' y 'hmtx'), así que el contorno se
 * corre lsb - xMin, los del glifo que da las métricas. Sin lsb legible no se corre. */
static double sfnt_desplazamiento(const kfp_fuente *f, int gid) {
    gid = sfnt_glifo_de_metricas(f, gid);
    kfp_buf g = glyf_de(f, gid);
    if (f->n_hm <= 0 || g.n < 10) return 0.0;
    size_t o = gid < f->n_hm ? (size_t)gid * 4u + 2u : (size_t)f->n_hm * 4u + (size_t)(gid - f->n_hm) * 2u;
    if (!cabe(&f->hmtx, o, 2)) return 0.0;
    return (double)rs16(&f->hmtx, o) - (double)rs16(&g, 2);
}

static void tt_contorno(kfp_contorno_t *o, const kfp_xf *t, const uint8_t *fl, const int32_t *xs,
                        const int32_t *ys, int s, int e) {
    int n = e - s + 1;
    if (n < 2) return;
    double sx, sy;
    int i0, cuenta;
    if (fl[s] & 1) {
        sx = xs[s];
        sy = ys[s];
        i0 = s + 1;
        cuenta = n - 1;
    } else if (fl[e] & 1) {
        sx = xs[e];
        sy = ys[e];
        i0 = s;
        cuenta = n - 1;
    } else {
        sx = 0.5 * ((double)xs[s] + (double)xs[e]);
        sy = 0.5 * ((double)ys[s] + (double)ys[e]);
        i0 = s;
        cuenta = n;
    }
    co_move(o, t, sx, sy);
    bool hay_c = false;
    double cx = 0.0, cy = 0.0;
    for (int k = 0; k < cuenta; k++) {
        int i = i0 + k;
        double px = xs[i], py = ys[i];
        if (fl[i] & 1) {
            if (hay_c) co_quad(o, t, cx, cy, px, py);
            else co_line(o, t, px, py);
            hay_c = false;
        } else {
            if (hay_c) co_quad(o, t, cx, cy, 0.5 * (cx + px), 0.5 * (cy + py));
            cx = px;
            cy = py;
            hay_c = true;
        }
    }
    if (hay_c) co_quad(o, t, cx, cy, sx, sy);
    co_close(o);
}

/* Los puntos de un glifo simple: sus banderas en *fl y las x y luego las y en *xy (npts de cada). Los reserva: los suelta
 * quien llama, también si devuelve false (glifo roto; sin memoria, *mem queda en false). */
static bool tt_puntos_simple(const kfp_buf *g, int nc, int npts, uint8_t **pfl, int32_t **pxy, bool *mem) {
    size_t p = 10 + (size_t)nc * 2u;
    p += 2u + r16(g, p);
    if (p > g->n) return false;
    for (int c = 1; c < nc; c++) /* finales de contorno que no crecen: glifo roto, no se pinta a medias */
        if (r16(g, 10 + 2u * (size_t)c) <= r16(g, 8 + 2u * (size_t)c)) return false;
    uint8_t *fl = *pfl = (uint8_t *)malloc((size_t)npts);
    int32_t *xy = *pxy = (int32_t *)malloc((size_t)npts * 2u * sizeof(int32_t));
    if (!fl || !xy) {
        *mem = false;
        return false;
    }
    for (int i = 0; i < npts; i++) {
        if (p >= g->n) return false;
        uint8_t v = g->d[p++];
        fl[i] = v;
        if (v & 8) {
            if (p >= g->n) return false;
            int rep = g->d[p++];
            if (rep > npts - 1 - i) return false; /* más marcas que puntos: glifo roto */
            while (rep-- > 0) fl[++i] = v;
        }
    }
    for (int eje = 0; eje < 2; eje++) { /* x: byte (2) e igual o positivo (16); y: 4 y 32 */
        const unsigned corto = 2u << eje, igual = 16u << eje;
        int32_t *v = xy + eje * npts, act = 0;
        for (int i = 0; i < npts; i++) {
            if (fl[i] & corto) {
                if (p >= g->n) return false;
                int d = g->d[p++];
                act += (fl[i] & igual) ? d : -d;
            } else if (!(fl[i] & igual)) {
                if (!cabe(g, p, 2)) return false;
                act += rs16(g, p);
                p += 2;
            }
            v[i] = act;
        }
    }
    return true;
}

/* Un componente de un glifo compuesto: sus banderas, el glifo, sus dos argumentos y su escala. */
typedef struct tt_componente {
    unsigned fl;
    int gid;
    double a1, a2, m00, m01, m10, m11;
} tt_componente;

/* Lee el componente que empieza en *pp y deja *pp en el siguiente; false si no cabe. Los argumentos son un
 * desplazamiento, con signo, o (sin ARGS_ARE_XY_VALUES) dos números de punto, sin él. */
static bool tt_leer_componente(const kfp_buf *g, size_t *pp, tt_componente *c) {
    size_t p = *pp;
    if (!cabe(g, p, 4)) return false;
    const unsigned fl = c->fl = r16(g, p);
    if (!cabe(g, p, tt_componente_bytes(fl))) return false;
    c->gid = (int)r16(g, p + 2);
    p += 4;
    if (fl & 1u) {
        c->a1 = (fl & 2u) ? rs16(g, p) : (double)r16(g, p);
        c->a2 = (fl & 2u) ? rs16(g, p + 2) : (double)r16(g, p + 2);
        p += 4;
    } else {
        c->a1 = (fl & 2u) ? (int8_t)g->d[p] : (double)g->d[p];
        c->a2 = (fl & 2u) ? (int8_t)g->d[p + 1] : (double)g->d[p + 1];
        p += 2;
    }
    c->m00 = c->m11 = 1.0;
    c->m01 = c->m10 = 0.0;
    if (fl & 8u) {
        c->m00 = c->m11 = rs16(g, p) / 16384.0;
        p += 2;
    } else if (fl & 0x40u) {
        c->m00 = rs16(g, p) / 16384.0;
        c->m11 = rs16(g, p + 2) / 16384.0;
        p += 4;
    } else if (fl & 0x80u) {
        c->m00 = rs16(g, p) / 16384.0;
        c->m01 = rs16(g, p + 2) / 16384.0;
        c->m10 = rs16(g, p + 4) / 16384.0;
        c->m11 = rs16(g, p + 6) / 16384.0;
        p += 8;
    }
    *pp = p;
    return true;
}

/* El desplazamiento de un componente que lo da con sus argumentos. */
static void tt_desplazamiento(const tt_componente *c, double *dx, double *dy) {
    *dx = c->a1;
    *dy = c->a2;
    if ((c->fl & 0x800u) && !(c->fl & 0x1000u)) {
        *dx *= hypot(c->m00, c->m01);
        *dy *= hypot(c->m10, c->m11);
    }
}

/* Primero la transformación del componente c, desplazado (dx, dy), y luego la del glifo que lo lleva. */
static kfp_xf tt_componer(const tt_componente *c, double dx, double dy, const kfp_xf *t) {
    kfp_xf h;
    h.a = c->m00 * t->a + c->m01 * t->c;
    h.b = c->m00 * t->b + c->m01 * t->d;
    h.c = c->m10 * t->a + c->m11 * t->c;
    h.d = c->m10 * t->b + c->m11 * t->d;
    h.e = dx * t->a + dy * t->c + t->e;
    h.f = dx * t->b + dy * t->d + t->f;
    return h;
}

/* Puntos (x, y) de los glifos que se van poniendo, en el orden en que los numera TrueType. */
typedef struct tt_lista {
    double *xy;
    int n, cap;
    bool err;
} tt_lista;

/* Añade a `l` los puntos del glifo, con la transformación t: los suyos o, si es compuesto, los de sus `hasta` primeros
 * componentes. Un componente colocado por puntos (sin ARGS_ARE_XY_VALUES) va donde su punto a2, ya escalado, cae en el
 * punto a1 de lo que lleva puesto el compuesto. *dx y *dy (si no son NULL) quedan en el desplazamiento del último. */
static void tt_puntos(const kfp_fuente *f, int gid, kfp_xf t, tt_lista *l, int hasta, double *dx, double *dy, int prof,
                      int *presu, long *pasos) {
    if (*presu <= 0 || l->err) return;
    (*presu)--; /* también lo que queda demasiado hondo: lo gasta quien lo pide */
    if (++*pasos > f->tope) {
        l->err = true;
        return;
    }
    if (prof > KFP_MAX_COMP) return;
    kfp_buf g = glyf_de(f, gid);
    if (g.n < 10) return;
    const int nc = rs16(&g, 0);
    if (nc >= 0) {
        if (nc == 0 || !cabe(&g, 10, (size_t)nc * 2u + 2u)) return;
        const int npts = (int)r16(&g, 10 + 2u * (size_t)(nc - 1)) + 1;
        *pasos += npts;
        if (*pasos > f->tope) {
            l->err = true;
            return;
        }
        if (l->n + npts > l->cap) {
            const int ncap = 2 * (l->n + npts);
            double *nxy = (double *)realloc(l->xy, (size_t)ncap * 2u * sizeof(double));
            if (!nxy) {
                l->err = true;
                return;
            }
            l->xy = nxy;
            l->cap = ncap;
        }
        uint8_t *fl = NULL;
        int32_t *xy = NULL;
        bool mem = true;
        if (tt_puntos_simple(&g, nc, npts, &fl, &xy, &mem)) {
            for (int i = 0; i < npts; i++, l->n++) {
                l->xy[2 * l->n] = t.a * xy[i] + t.c * xy[npts + i] + t.e;
                l->xy[2 * l->n + 1] = t.b * xy[i] + t.d * xy[npts + i] + t.f;
            }
        } else {
            l->err = true;
        }
        free(fl);
        free(xy);
        return;
    }
    const int base = l->n;
    size_t p = 10;
    tt_componente c;
    for (int k = 0; k < hasta && *presu > 0 && !l->err && tt_leer_componente(&g, &p, &c); k++) {
        double x = 0.0, y = 0.0;
        if (c.fl & 2u) tt_desplazamiento(&c, &x, &y);
        const int ini = l->n;
        tt_puntos(f, c.gid, tt_componer(&c, x, y, &t), l, KFP_MAX_COMP_TOTAL, NULL, NULL, prof + 1, presu, pasos);
        if (!(c.fl & 2u) && !l->err) {
            const int64_t a = base + (int64_t)c.a1, b = ini + (int64_t)c.a2;
            if (a < ini && b < l->n) { /* mueve lo recién puesto: el desplazamiento, en el espacio de t */
                x = l->xy[2 * a] - l->xy[2 * b];
                y = l->xy[2 * a + 1] - l->xy[2 * b + 1];
                for (int i = ini; i < l->n; i++) {
                    l->xy[2 * i] += x;
                    l->xy[2 * i + 1] += y;
                }
            }
        }
        if (dx) *dx = x;
        if (dy) *dy = y;
        if (!(c.fl & 0x20u)) break;
    }
}

/* presu[0]: componentes que le quedan al glifo; presu[1]: los que aún puede leer tt_puntos para colocarlos. */
static void tt_glifo(const kfp_fuente *f, int gid, kfp_xf t, kfp_contorno_t *o, int prof, int *presu,
                     long *pasos) {
    if (prof > KFP_MAX_COMP || *presu <= 0 || o->err) return;
    (*presu)--;
    if (++*pasos > f->tope) {
        o->err = true;
        return;
    }
    kfp_buf g = glyf_de(f, gid);
    if (g.n < 10) return;
    int nc = rs16(&g, 0);
    if (nc >= 0) {
        if (nc == 0) return;
        if (!cabe(&g, 10, (size_t)nc * 2u + 2u)) return;
        int npts = (int)r16(&g, 10 + 2u * (size_t)(nc - 1)) + 1;
        *pasos += npts; /* cada componente vuelve a leer los puntos de su glifo */
        if (*pasos > f->tope) {
            o->err = true;
            return;
        }
        uint8_t *fl = NULL;
        int32_t *xy = NULL;
        bool mem = true;
        if (tt_puntos_simple(&g, nc, npts, &fl, &xy, &mem)) {
            int ini = 0;
            for (int c = 0; c < nc; c++) {
                int fin = (int)r16(&g, 10 + 2u * (size_t)c);
                if (fin < ini || fin >= npts) break;
                tt_contorno(o, &t, fl, xy, xy + npts, ini, fin);
                ini = fin + 1;
            }
        } else if (!mem) {
            o->err = true;
        }
        free(fl);
        free(xy);
        return;
    }
    size_t p = 10;
    tt_componente c;
    for (int k = 0; k < KFP_MAX_COMP_TOTAL && *presu > 0 && !o->err && tt_leer_componente(&g, &p, &c); k++) {
        double dx = 0.0, dy = 0.0;
        if (c.fl & 2u) {
            tt_desplazamiento(&c, &dx, &dy);
        } else { /* por puntos: hay que poner los anteriores para saber dónde caen */
            tt_lista l = {NULL, 0, 0, false};
            tt_puntos(f, gid, KFP_XF_ID, &l, k + 1, &dx, &dy, prof, &presu[1], pasos);
            free(l.xy);
            if (l.err || presu[1] <= 0) dx = dy = 0.0;
        }
        tt_glifo(f, c.gid, tt_componer(&c, dx, dy, &t), o, prof + 1, presu, pasos);
        if (!(c.fl & 0x20u)) return;
    }
}

#include "fuentes/kripta_fnt_instr.inc"

/* Índice de un nombre en el orden estándar de los 258 glifos de Macintosh (tabla 'post' de TrueType), o -1: desde el 3,
 * los de MacRoman por código (0x20 a 0x7E y 0x80 a 0xFF, el 0xCA es un espacio) y, desde el 226, los de aquí. */
static int post_estandar(const char *nombre) {
    static const char *const resto[] = {
        "Lslash", "lslash", "Scaron", "scaron", "Zcaron", "zcaron", "brokenbar", "Eth", "eth", "Yacute", "yacute",
        "Thorn", "thorn", "minus", "multiply", "onesuperior", "twosuperior", "threesuperior", "onehalf", "onequarter",
        "threequarters", "franc", "Gbreve", "gbreve", "Idotaccent", "Scedilla", "scedilla", "Cacute", "cacute",
        "Ccaron", "ccaron", "dcroat"};
    for (int c = 0x20; c <= 0xFF; c++) {
        const char *n = c == 0x7F || c == 0xCA ? NULL : kfp_nombre_base(2, c);
        if (n && strcmp(n, nombre) == 0) return c < 0x7F ? c - 0x20 + 3 : c - 0x80 + 98;
    }
    for (size_t i = 0; i < sizeof(kfp_mac) / sizeof(kfp_mac[0]); i++)
        if (strcmp(kfp_mac[i].nombre, nombre) == 0) return kfp_mac[i].codigo - 0x80 + 98;
    for (size_t i = 0; i < sizeof(resto) / sizeof(resto[0]); i++)
        if (strcmp(resto[i], nombre) == 0) return 226 + (int)i;
    return -1;
}

/* glifo de un nombre en 'post' formato 2.0 */
static int post_gid(const kfp_fuente *f, const char *nombre) {
    size_t nl = strlen(nombre);
    if (nl == 0 || nl > 255) return -1;
    int idx = kfp_nom_buscar(f, nombre);
    int g = idx < 0 ? -1 : kfp_clave_gid(f, (uint32_t)idx);
    if (g > 0) return g;
    idx = post_estandar(nombre);
    return idx < 0 ? g : kfp_clave_gid(f, (uint32_t)idx);
}

/* =========================================================================================== CFF */
static uint32_t cff_off(const kfp_buf *b, const cff_idx *ix, uint32_t i) {
    size_t p = ix->offs + (size_t)i * ix->tam;
    uint32_t v = 0;
    for (unsigned k = 0; k < ix->tam; k++) v = (v << 8) | r8(b, p + k);
    return v;
}

static bool cff_index(const kfp_buf *b, size_t pos, cff_idx *ix) {
    memset(ix, 0, sizeof(*ix));
    if (!cabe(b, pos, 2)) return false;
    uint32_t n = r16(b, pos);
    if (n == 0) {
        ix->fin = pos + 2;
        return true;
    }
    if (!cabe(b, pos, 3)) return false;
    unsigned tam = b->d[pos + 2];
    if (tam < 1 || tam > 4) return false;
    size_t tabla = ((size_t)n + 1u) * tam;
    if (!cabe(b, pos + 3, tabla)) return false;
    ix->n = n;
    ix->tam = tam;
    ix->offs = pos + 3;
    ix->base = pos + 3 + tabla - 1;
    uint32_t ult = cff_off(b, ix, n);
    if (ult < 1 || !cabe(b, ix->base, ult)) return false;
    ix->fin = ix->base + ult;
    return true;
}

static kfp_buf cff_elem(const kfp_buf *b, const cff_idx *ix, uint32_t i) {
    kfp_buf r = {NULL, 0};
    if (i >= ix->n) return r;
    uint32_t o1 = cff_off(b, ix, i), o2 = cff_off(b, ix, i + 1);
    if (o1 < 1 || o2 < o1) return r;
    if (ix->base + (size_t)o2 > ix->fin) return r; /* desplazamientos no monótonos o fuera del INDEX */
    r.d = b->d + ix->base + o1;
    r.n = o2 - o1;
    return r;
}

typedef struct cff_top {
    double charset, encoding, cs, priv_tam, priv_off, fdarray, fdsel, subrs, defw, nomw;
    bool ros, hay_fmat, hay_priv;
    double fmat[6];
    int cstype;
} cff_top;

static double cff_real(const kfp_buf *b, size_t *pp) {
    /* BCD: 0-9 dígitos, a '.', b 'E', c 'E-', e '-', f fin */
    size_t p = *pp;
    double mant = 0.0, escala = 1.0;
    int expo = 0, sexp = 1, fase = 0; /* 0 entero, 1 fracción, 2 exponente */
    bool neg = false, fin = false;
    int nib_tot = 0;
    while (!fin && p < b->n && nib_tot < 128) {
        unsigned v = b->d[p++];
        for (int k = 0; k < 2 && !fin; k++, nib_tot++) {
            unsigned nb = k == 0 ? (v >> 4) : (v & 15u);
            if (nb <= 9) {
                if (fase == 0) mant = mant * 10.0 + nb;
                else if (fase == 1) {
                    escala *= 0.1;
                    mant += nb * escala;
                } else if (expo < 1000) expo = expo * 10 + (int)nb;
            } else if (nb == 0xA) fase = 1;
            else if (nb == 0xB) fase = 2;
            else if (nb == 0xC) {
                fase = 2;
                sexp = -1;
            } else if (nb == 0xE) neg = true;
            else if (nb == 0xF) fin = true;
        }
    }
    *pp = p;
    if (expo > 300) expo = 300;
    double r = mant * pow(10.0, (double)(sexp * expo));
    if (!(fabs(r) < 1e300)) r = 0.0;
    return neg ? -r : r;
}

static void cff_dict(const kfp_buf *b, cff_top *t) {
    double st[48];
    int sp = 0;
    size_t p = 0;
    while (p < b->n) {
        unsigned v = b->d[p];
        if (v >= 32 && v <= 246) {
            if (sp < 48) st[sp++] = (double)((int)v - 139);
            p++;
        } else if (v >= 247 && v <= 250) {
            if (sp < 48) st[sp++] = (double)(((int)v - 247) * 256 + (int)r8(b, p + 1) + 108);
            p += 2;
        } else if (v >= 251 && v <= 254) {
            if (sp < 48) st[sp++] = (double)(-((int)v - 251) * 256 - (int)r8(b, p + 1) - 108);
            p += 2;
        } else if (v == 28) {
            if (sp < 48) st[sp++] = (double)rs16(b, p + 1);
            p += 3;
        } else if (v == 29) {
            if (sp < 48) st[sp++] = (double)(int32_t)r32(b, p + 1);
            p += 5;
        } else if (v == 30) {
            p++;
            double r = cff_real(b, &p);
            if (sp < 48) st[sp++] = r;
        } else if (v <= 21) {
            unsigned op = v;
            p++;
            if (v == 12) {
                op = 0x0C00u | r8(b, p);
                p++;
            }
            double a0 = sp > 0 ? st[sp - 1] : 0.0;
            switch (op) {
            case 15: t->charset = a0; break;
            case 16: t->encoding = a0; break;
            case 17: t->cs = a0; break;
            case 18:
                if (sp >= 2) {
                    t->priv_tam = st[sp - 2];
                    t->priv_off = st[sp - 1];
                    t->hay_priv = true;
                }
                break;
            case 19: t->subrs = a0; break;
            case 20: t->defw = a0; break;
            case 21: t->nomw = a0; break;
            case 0x0C06: t->cstype = (a0 == 2.0) ? 2 : 1; break;
            case 0x0C07:
                if (sp >= 6) {
                    for (int i = 0; i < 6; i++) t->fmat[i] = st[sp - 6 + i];
                    t->hay_fmat = true;
                }
                break;
            case 0x0C1E: t->ros = true; break;
            case 0x0C24: t->fdarray = a0; break;
            case 0x0C25: t->fdsel = a0; break;
            default: break;
            }
            sp = 0;
        } else {
            p++; /* byte reservado */
        }
    }
}

/* desplazamiento de un DICT como posición válida (o false) */
static bool pos_ok(double v, const kfp_buf *b, size_t *out) {
    if (!(v >= 0.0) || v > (double)b->n) return false;
    *out = (size_t)v;
    return true;
}

static void cff_priv(const kfp_buf *b, const cff_top *t, cff_fd *fd) {
    memset(fd, 0, sizeof(*fd));
    size_t po, pt;
    if (!t->hay_priv || !pos_ok(t->priv_off, b, &po) || !pos_ok(t->priv_tam, b, &pt)) return;
    kfp_buf pb = sub(b, po, pt);
    if (!pb.d) return;
    cff_top pr;
    memset(&pr, 0, sizeof(pr));
    cff_dict(&pb, &pr);
    fd->defw = pr.defw;
    fd->nomw = pr.nomw;
    if (pr.subrs > 0.0) {
        size_t so;
        if (pos_ok(t->priv_off + pr.subrs, b, &so)) {
            if (!cff_index(b, so, &fd->subrs)) memset(&fd->subrs, 0, sizeof(fd->subrs));
        }
    }
}

static int cff_gid_de_sid(const kfp_fuente *f, int sid) {
    if (sid < 0 || !f->gid_sid) return -1;
    if (sid == 0) return 0;
    return kfp_clave_gid(f, (uint32_t)sid);
}

/* m1 y después m2. */
static void mat_por(const double m1[6], const double m2[6], double r[6]) {
    r[0] = m1[0] * m2[0] + m1[1] * m2[2];
    r[1] = m1[0] * m2[1] + m1[1] * m2[3];
    r[2] = m1[2] * m2[0] + m1[3] * m2[2];
    r[3] = m1[2] * m2[1] + m1[3] * m2[3];
    r[4] = m1[4] * m2[0] + m1[5] * m2[2] + m2[4];
    r[5] = m1[4] * m2[1] + m1[5] * m2[3] + m2[5];
}

static bool mat_vale(const double m[6]) {
    for (int k = 0; k < 6; k++) {
        if (!(fabs(m[k]) < 1e6)) return false;
    }
    return (m[0] != 0.0 || m[1] != 0.0) && (m[2] != 0.0 || m[3] != 0.0);
}

/* La FontMatrix del diccionario i del FDArray (nota 5176, 9). Las fuentes CID suelen llevarla ahí: si el Top DICT no
 * trae una, vale la suya, y si la traen los dos, se componen. La matriz de la fuente es la del primero; los glifos de
 * otro que tenga una distinta pasan antes por la suya relativa a esa. */
static void cff_matriz_fd(kfp_fuente *f, const cff_top *top, const cff_top *ft, int i) {
    static const double mil[6] = {0.001, 0.0, 0.0, 0.001, 0.0, 0.0};
    double m[6], inv[6];
    const double *arriba = top->hay_fmat && mat_vale(top->fmat) ? top->fmat : NULL;
    memcpy(m, arriba ? arriba : mil, sizeof(m));
    if (ft->hay_fmat && mat_vale(ft->fmat)) {
        if (arriba) mat_por(ft->fmat, arriba, m);
        else memcpy(m, ft->fmat, sizeof(m));
        if (!mat_vale(m)) return;
    }
    if (i == 0) {
        memcpy(f->fmat, m, sizeof(m));
        return;
    }
    const double *b = f->fmat, det = b[0] * b[3] - b[1] * b[2];
    if (memcmp(m, b, sizeof(m)) == 0 || !(fabs(det) > 1e-30)) return;
    inv[0] = b[3] / det;
    inv[1] = -b[1] / det;
    inv[2] = -b[2] / det;
    inv[3] = b[0] / det;
    inv[4] = (b[2] * b[5] - b[3] * b[4]) / det;
    inv[5] = (b[1] * b[4] - b[0] * b[5]) / det;
    mat_por(m, inv, f->fds[i].rel);
    f->fds[i].propia = mat_vale(f->fds[i].rel);
}

static bool cff_abrir(kfp_fuente *f) {
    const kfp_buf *b = &f->cff;
    if (b->n < 4) return false;
    size_t hdr = b->d[2];
    cff_idx nombres, tops;
    if (!cff_index(b, hdr, &nombres)) return false;
    if (!cff_index(b, nombres.fin, &tops) || tops.n < 1) return false;
    if (!cff_index(b, tops.fin, &f->cadenas)) return false;
    if (!cff_index(b, f->cadenas.fin, &f->gsubrs)) memset(&f->gsubrs, 0, sizeof(f->gsubrs));
    kfp_buf td = cff_elem(b, &tops, 0);
    if (!td.d) return false;
    cff_top top;
    memset(&top, 0, sizeof(top));
    top.cstype = 2;
    cff_dict(&td, &top);
    if (top.cstype != 2) return false;
    size_t cso;
    if (!pos_ok(top.cs, b, &cso) || cso == 0 || !cff_index(b, cso, &f->cs) || f->cs.n == 0) return false;
    f->n_glifos = f->cs.n > KFP_MAX_GLIFOS ? KFP_MAX_GLIFOS : (int)f->cs.n;
    f->cid = top.ros;
    f->fmat[0] = f->fmat[3] = 0.001;
    f->fmat[1] = f->fmat[2] = f->fmat[4] = f->fmat[5] = 0.0;
    if (top.hay_fmat) {
        bool bien = true;
        for (int i = 0; i < 6; i++) {
            if (!(fabs(top.fmat[i]) < 1e6)) bien = false;
        }
        if (bien && (top.fmat[0] != 0.0 || top.fmat[1] != 0.0) && (top.fmat[2] != 0.0 || top.fmat[3] != 0.0)) {
            memcpy(f->fmat, top.fmat, sizeof(f->fmat));
        }
    }

    /* diccionarios privados: uno, o los del FDArray */
    size_t fao;
    cff_idx fda;
    if (top.fdarray > 0.0 && pos_ok(top.fdarray, b, &fao) && cff_index(b, fao, &fda) && fda.n > 0) {
        int n = fda.n > 256 ? 256 : (int)fda.n;
        f->fds = (cff_fd *)calloc((size_t)n, sizeof(cff_fd));
        if (!f->fds) return false;
        f->n_fd = n;
        for (int i = 0; i < n; i++) {
            kfp_buf fdd = cff_elem(b, &fda, (uint32_t)i);
            cff_top ft;
            memset(&ft, 0, sizeof(ft));
            if (fdd.d) cff_dict(&fdd, &ft);
            cff_priv(b, &ft, &f->fds[i]);
            cff_matriz_fd(f, &top, &ft, i);
        }
        /* FDSelect */
        size_t fso;
        if (top.fdsel > 0.0 && pos_ok(top.fdsel, b, &fso) && f->n_fd > 1) {
            f->fdsel = (uint8_t *)calloc((size_t)f->n_glifos, 1);
            if (!f->fdsel) return false;
            unsigned fmt = r8(b, fso);
            if (fmt == 0) {
                for (int g = 0; g < f->n_glifos; g++) f->fdsel[g] = (uint8_t)r8(b, fso + 1 + (size_t)g);
            } else if (fmt == 3) {
                /* los tramos van en orden creciente (nota 5176, FDSelect formato 3); uno que retrocede
                 * acaba la tabla, así que se escribe cada glifo una vez como mucho */
                unsigned nr = r16(b, fso + 1), previo = 0;
                size_t p = fso + 3;
                for (unsigned i = 0; i < nr; i++, p += 3) {
                    if (!cabe(b, p, 5)) break;
                    unsigned g0 = r16(b, p), fdi = r8(b, p + 2), g1 = r16(b, p + 3);
                    if (g0 < previo) break;
                    previo = g0;
                    for (unsigned g = g0; g < g1 && (int)g < f->n_glifos; g++) f->fdsel[g] = (uint8_t)fdi;
                }
            }
        }
    } else {
        f->fds = (cff_fd *)calloc(1, sizeof(cff_fd));
        if (!f->fds) return false;
        f->n_fd = 1;
        cff_priv(b, &top, &f->fds[0]);
    }

    /* charset: SID (o CID) de cada glifo */
    f->gid_sid = (uint16_t *)calloc((size_t)f->n_glifos, sizeof(uint16_t));
    if (!f->gid_sid) return false;
    size_t cho;
    if (top.charset > 2.0 && pos_ok(top.charset, b, &cho)) {
        unsigned fmt = r8(b, cho);
        size_t p = cho + 1;
        int g = 1;
        if (fmt == 0) {
            for (; g < f->n_glifos && cabe(b, p, 2); g++, p += 2) f->gid_sid[g] = (uint16_t)r16(b, p);
        } else if (fmt == 1 || fmt == 2) {
            size_t paso = fmt == 1 ? 3u : 4u;
            while (g < f->n_glifos && cabe(b, p, paso)) {
                unsigned sid = r16(b, p);
                unsigned resto = fmt == 1 ? r8(b, p + 2) : r16(b, p + 2);
                p += paso;
                for (unsigned k = 0; k <= resto && g < f->n_glifos; k++, g++) f->gid_sid[g] = (uint16_t)(sid + k);
            }
        }
    } else {
        /* Charsets predefinidos (nota 5176, 13 y apéndice C): ISOAdobe (0) es SID = GID; Expert (1) y ExpertSubset (2)
         * tienen su lista. Una fuente CID no puede usarlos: con uno, el CID es el glifo, sin el límite de los 228 de
         * ISOAdobe. Un desplazamiento que no vale se queda en ISOAdobe. */
        const uint16_t *lista = NULL;
        int n = f->cid ? KFP_MAX_GLIFOS : 229;
        if (!f->cid && top.charset == 1.0) {
            lista = kfd_cff_expert;
            n = KFD_N_CFF_EXPERT;
        } else if (!f->cid && top.charset == 2.0) {
            lista = kfd_cff_expert_sub;
            n = KFD_N_CFF_EXPERT_SUB;
        }
        for (int g = 0; g < f->n_glifos; g++) f->gid_sid[g] = (uint16_t)(g >= n ? 0 : lista ? lista[g] : g);
    }
    if (f->cid) {
        f->cid_gid = (uint16_t *)calloc(65536, sizeof(uint16_t));
        if (!f->cid_gid) return false;
        for (int g = f->n_glifos - 1; g >= 1; g--) f->cid_gid[f->gid_sid[g]] = (uint16_t)g;
        f->cid_gid[0] = 0;
    }

    /* codificación propia */
    for (int i = 0; i < 256; i++) f->cod_gid[i] = -1;
    if (!f->cid) {
        size_t eo;
        if (top.encoding > 1.0 && pos_ok(top.encoding, b, &eo)) {
            unsigned fmt = r8(b, eo);
            size_t p = eo + 1;
            if ((fmt & 0x7Fu) == 0) {
                unsigned n = r8(b, p++);
                for (unsigned i = 0; i < n && cabe(b, p, 1); i++, p++) {
                    if ((int)i + 1 < f->n_glifos) f->cod_gid[b->d[p]] = (int16_t)(i + 1);
                }
            } else if ((fmt & 0x7Fu) == 1) {
                unsigned n = r8(b, p++);
                int g = 1;
                for (unsigned i = 0; i < n && cabe(b, p, 2); i++, p += 2) {
                    unsigned c0 = b->d[p], resto = b->d[p + 1];
                    for (unsigned k = 0; k <= resto; k++, g++) {
                        if (c0 + k < 256 && g < f->n_glifos && g <= 32767) f->cod_gid[c0 + k] = (int16_t)g;
                    }
                }
            }
            if (fmt & 0x80u) {
                unsigned n = r8(b, p++);
                for (unsigned i = 0; i < n && cabe(b, p, 3); i++, p += 3) {
                    int g = cff_gid_de_sid(f, (int)r16(b, p + 1));
                    if (g >= 0 && g <= 32767) f->cod_gid[b->d[p]] = (int16_t)g;
                }
            }
        } else {
            /* Predefinidas (nota 5176, 12 y apéndice B): Standard (0) y Expert (1). Van de código a SID, valgan para
             * el charset que valgan: código -> SID -> glifo. Un desplazamiento que no vale se queda en Standard. */
            const bool expert = top.encoding == 1.0;
            int gid[KFD_N_CFF_STD] = {0}; /* el primer glifo de cada SID estándar */
            for (int g = f->n_glifos - 1; g > 0; g--)
                if (f->gid_sid[g] < KFD_N_CFF_STD) gid[f->gid_sid[g]] = g;
            for (int c = 0, orden = 0; c < 256; c++) { /* en Standard, los SID van seguidos en el orden de los códigos */
                const int sid = expert ? kfd_cff_expert_cod[c] : kfd_standard[c][0] ? ++orden : 0;
                const int g = sid > 0 && sid < KFD_N_CFF_STD ? gid[sid] : 0;
                if (g > 0 && g <= 32767) f->cod_gid[c] = (int16_t)g;
            }
        }
    }
    return true;
}

/* ------------------------------------------------------------------- intérprete de charstrings 2 */
typedef struct t2_est {
    const kfp_fuente *f;
    kfp_contorno_t *o;
    kfp_xf t;
    const cff_fd *fd;
    double st[48];
    int sp;
    double x, y;
    int nstems;
    bool hay_w, abierto, fin, mal;
    double ancho;
    double trans[32];
    long pasos;
    int seac;
} t2_est;

static inline int cff_sesgo(uint32_t n) { return n < 1240 ? 107 : (n < 33900 ? 1131 : 32768); }

static void t2_cerrar(t2_est *s) {
    if (s->abierto) {
        co_close(s->o);
        s->abierto = false;
    }
}
/* El ancho va delante de los argumentos del primer operador que limpia la pila: `sobra`, si hay uno de más. */
static inline void t2_ancho_si(t2_est *s, bool sobra) {
    if (s->hay_w) return;
    s->hay_w = true;
    if (sobra) {
        s->ancho = s->fd->nomw + s->st[0];
        memmove(s->st, s->st + 1, (size_t)(s->sp - 1) * sizeof(double));
        s->sp--;
    } else {
        s->ancho = s->fd->defw;
    }
}
static void t2_ancho(t2_est *s, int esperados) { t2_ancho_si(s, s->sp > esperados); }
static void t2_ancho_par(t2_est *s) { t2_ancho_si(s, (s->sp & 1) != 0); } /* stems: argumentos pares */
static inline void t2_mover(t2_est *s, double dx, double dy) {
    t2_cerrar(s);
    s->x += dx;
    s->y += dy;
    co_move(s->o, &s->t, s->x, s->y);
    s->abierto = true;
}
static inline void t2_linea(t2_est *s, double dx, double dy) {
    s->x += dx;
    s->y += dy;
    co_line(s->o, &s->t, s->x, s->y);
}
static inline void t2_curva(t2_est *s, double d1x, double d1y, double d2x, double d2y, double d3x, double d3y) {
    double x1 = s->x + d1x, y1 = s->y + d1y;
    double x2 = x1 + d2x, y2 = y1 + d2y;
    s->x = x2 + d3x;
    s->y = y2 + d3y;
    co_cubic(s->o, &s->t, x1, y1, x2, y2, s->x, s->y);
}

static void t2_glifo(const kfp_fuente *f, int gid, kfp_xf t, kfp_contorno_t *o, double *ancho, int seac,
                     long *pasos);

static void t2_correr(t2_est *s, kfp_buf cs, int prof) {
    if (prof > KFP_MAX_SUBR) {
        s->mal = true;
        return;
    }
    const uint8_t *p = cs.d, *e = cs.d + cs.n;
    double *st = s->st;
    while (p < e && !s->fin && !s->mal) {
        if (++s->pasos > s->f->tope || s->o->err) {
            s->mal = true;
            return;
        }
        unsigned v = *p++;
        if (v >= 32 || v == 28) {
            double num;
            if (v == 28) {
                if (e - p < 2) return;
                num = (double)(int16_t)((p[0] << 8) | p[1]);
                p += 2;
            } else if (v <= 246) {
                num = (double)((int)v - 139);
            } else if (v <= 250) {
                if (e - p < 1) return;
                num = (double)(((int)v - 247) * 256 + (int)*p++ + 108);
            } else if (v <= 254) {
                if (e - p < 1) return;
                num = (double)(-((int)v - 251) * 256 - (int)*p++ - 108);
            } else {
                if (e - p < 4) return;
                int32_t fx = (int32_t)(((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]);
                num = (double)fx / 65536.0;
                p += 4;
            }
            if (s->sp >= 48) {
                s->mal = true;
                return;
            }
            st[s->sp++] = num;
            continue;
        }
        int sp = s->sp;
        switch (v) {
        case 1: case 3: case 18: case 23: /* h/vstem(hm) */
            t2_ancho_par(s);
            s->nstems += s->sp / 2;
            s->sp = 0;
            break;
        case 19: case 20: { /* hintmask, cntrmask */
            t2_ancho_par(s);
            s->nstems += s->sp / 2;
            s->sp = 0;
            size_t nb = ((size_t)s->nstems + 7u) / 8u;
            if ((size_t)(e - p) < nb) return;
            p += nb;
            break;
        }
        /* los movimientos usan los últimos argumentos: hay programas que repiten el ancho en cada uno */
        case 21: /* rmoveto */
            t2_ancho(s, 2);
            if (s->sp >= 2) t2_mover(s, st[s->sp - 2], st[s->sp - 1]);
            s->sp = 0;
            break;
        case 22: /* hmoveto */
            t2_ancho(s, 1);
            if (s->sp >= 1) t2_mover(s, st[s->sp - 1], 0.0);
            s->sp = 0;
            break;
        case 4: /* vmoveto */
            t2_ancho(s, 1);
            if (s->sp >= 1) t2_mover(s, 0.0, st[s->sp - 1]);
            s->sp = 0;
            break;
        case 5: /* rlineto */
            for (int i = 0; i + 2 <= sp; i += 2) t2_linea(s, st[i], st[i + 1]);
            s->sp = 0;
            break;
        case 6: case 7: { /* hlineto, vlineto */
            bool h = (v == 6);
            for (int i = 0; i < sp; i++, h = !h) {
                if (h) t2_linea(s, st[i], 0.0);
                else t2_linea(s, 0.0, st[i]);
            }
            s->sp = 0;
            break;
        }
        case 8: /* rrcurveto */
            for (int i = 0; i + 6 <= sp; i += 6) t2_curva(s, st[i], st[i + 1], st[i + 2], st[i + 3], st[i + 4], st[i + 5]);
            s->sp = 0;
            break;
        case 24: { /* rcurveline */
            int i = 0;
            for (; i + 6 <= sp - 2; i += 6) t2_curva(s, st[i], st[i + 1], st[i + 2], st[i + 3], st[i + 4], st[i + 5]);
            if (i + 2 <= sp) t2_linea(s, st[i], st[i + 1]);
            s->sp = 0;
            break;
        }
        case 25: { /* rlinecurve */
            int i = 0;
            for (; i + 2 <= sp - 6; i += 2) t2_linea(s, st[i], st[i + 1]);
            if (i + 6 <= sp) t2_curva(s, st[i], st[i + 1], st[i + 2], st[i + 3], st[i + 4], st[i + 5]);
            s->sp = 0;
            break;
        }
        case 26: { /* vvcurveto */
            int i = 0;
            double dx1 = 0.0;
            if (sp & 1) dx1 = st[i++];
            for (; i + 4 <= sp; i += 4) {
                t2_curva(s, dx1, st[i], st[i + 1], st[i + 2], 0.0, st[i + 3]);
                dx1 = 0.0;
            }
            s->sp = 0;
            break;
        }
        case 27: { /* hhcurveto */
            int i = 0;
            double dy1 = 0.0;
            if (sp & 1) dy1 = st[i++];
            for (; i + 4 <= sp; i += 4) {
                t2_curva(s, st[i], dy1, st[i + 1], st[i + 2], st[i + 3], 0.0);
                dy1 = 0.0;
            }
            s->sp = 0;
            break;
        }
        case 30: case 31: { /* vhcurveto, hvcurveto */
            bool h = (v == 31);
            int i = 0;
            while (i + 4 <= sp) {
                bool ult = (sp - i == 5);
                double extra = ult ? st[i + 4] : 0.0;
                if (h) t2_curva(s, st[i], 0.0, st[i + 1], st[i + 2], extra, st[i + 3]);
                else t2_curva(s, 0.0, st[i], st[i + 1], st[i + 2], st[i + 3], extra);
                i += ult ? 5 : 4;
                h = !h;
            }
            s->sp = 0;
            break;
        }
        case 10: case 29: { /* callsubr, callgsubr */
            if (s->sp < 1) {
                s->mal = true;
                return;
            }
            const cff_idx *ix = (v == 10) ? &s->fd->subrs : &s->f->gsubrs;
            double di = st[--s->sp];
            if (!(fabs(di) < 1e6)) {
                s->mal = true;
                return;
            }
            long idx = (long)di + cff_sesgo(ix->n);
            if (idx < 0 || (uint32_t)idx >= ix->n) { /* subrutina fuera de rango */
                s->mal = true;
                return;
            }
            kfp_buf sb = cff_elem(&s->f->cff, ix, (uint32_t)idx);
            if (!sb.d) {
                s->mal = true;
                return;
            }
            t2_correr(s, sb, prof + 1);
            break;
        }
        case 11: /* return */
            return;
        case 14: /* endchar */
            t2_ancho(s, s->sp >= 4 ? 4 : 0);
            t2_cerrar(s);
            if (s->sp >= 4 && s->seac == 0) { /* seac: adx ady bchar achar */
                double adx = st[0], ady = st[1];
                int bc = (int)fmin(fmax(st[2], 0.0), 255.0), ac = (int)fmin(fmax(st[3], 0.0), 255.0);
                int gb = kfp_gid_nombre(s->f, kfd_standard[bc]), ga = kfp_gid_nombre(s->f, kfd_standard[ac]);
                if (gb >= 0) t2_glifo(s->f, gb, s->t, s->o, NULL, 1, &s->pasos);
                if (ga >= 0) {
                    kfp_xf ta = s->t;
                    ta.e += adx * s->t.a + ady * s->t.c;
                    ta.f += adx * s->t.b + ady * s->t.d;
                    t2_glifo(s->f, ga, ta, s->o, NULL, 1, &s->pasos);
                }
            }
            s->sp = 0;
            s->fin = true;
            return;
        case 12: {
            if (p >= e) return;
            unsigned w = *p++;
            switch (w) {
            case 34: /* hflex */
                if (sp >= 7) {
                    double y0 = s->y;
                    t2_curva(s, st[0], 0.0, st[1], st[2], st[3], 0.0);
                    t2_curva(s, st[4], 0.0, st[5], y0 - s->y, st[6], 0.0);
                }
                s->sp = 0;
                break;
            case 35: /* flex */
                if (sp >= 12) {
                    t2_curva(s, st[0], st[1], st[2], st[3], st[4], st[5]);
                    t2_curva(s, st[6], st[7], st[8], st[9], st[10], st[11]);
                }
                s->sp = 0;
                break;
            case 36: /* hflex1 */
                if (sp >= 9) {
                    double y0 = s->y;
                    t2_curva(s, st[0], st[1], st[2], st[3], st[4], 0.0);
                    double y4 = s->y + st[7]; /* tras c5 */
                    t2_curva(s, st[5], 0.0, st[6], st[7], st[8], y0 - y4);
                }
                s->sp = 0;
                break;
            case 37: /* flex1 */
                if (sp >= 11) {
                    double x0 = s->x, y0 = s->y;
                    double dx = st[0] + st[2] + st[4] + st[6] + st[8];
                    double dy = st[1] + st[3] + st[5] + st[7] + st[9];
                    t2_curva(s, st[0], st[1], st[2], st[3], st[4], st[5]);
                    double x5 = s->x + st[6] + st[8], y5 = s->y + st[7] + st[9];
                    if (fabs(dx) > fabs(dy)) t2_curva(s, st[6], st[7], st[8], st[9], st[10], y0 - y5);
                    else t2_curva(s, st[6], st[7], st[8], st[9], x0 - x5, st[10]);
                }
                s->sp = 0;
                break;
            /* aritmética */
            case 3: if (sp >= 2) { st[sp - 2] = (st[sp - 2] != 0.0 && st[sp - 1] != 0.0) ? 1.0 : 0.0; s->sp--; } break;
            case 4: if (sp >= 2) { st[sp - 2] = (st[sp - 2] != 0.0 || st[sp - 1] != 0.0) ? 1.0 : 0.0; s->sp--; } break;
            case 5: if (sp >= 1) st[sp - 1] = (st[sp - 1] == 0.0) ? 1.0 : 0.0; break;
            case 9: if (sp >= 1) st[sp - 1] = fabs(st[sp - 1]); break;
            case 10: if (sp >= 2) { st[sp - 2] += st[sp - 1]; s->sp--; } break;
            case 11: if (sp >= 2) { st[sp - 2] -= st[sp - 1]; s->sp--; } break;
            case 12: if (sp >= 2) { st[sp - 2] = (st[sp - 1] != 0.0) ? st[sp - 2] / st[sp - 1] : 0.0; s->sp--; } break;
            case 14: if (sp >= 1) st[sp - 1] = -st[sp - 1]; break;
            case 15: if (sp >= 2) { st[sp - 2] = (st[sp - 2] == st[sp - 1]) ? 1.0 : 0.0; s->sp--; } break;
            case 18: if (sp >= 1) s->sp--; break;
            case 20: /* put */
                if (sp >= 2) {
                    double di = st[sp - 1];
                    if (di >= 0.0 && di < 32.0) s->trans[(int)di] = st[sp - 2];
                    s->sp -= 2;
                }
                break;
            case 21: /* get */
                if (sp >= 1) {
                    double di = st[sp - 1];
                    st[sp - 1] = (di >= 0.0 && di < 32.0) ? s->trans[(int)di] : 0.0;
                }
                break;
            case 22: /* ifelse: s1 s2 v1 v2 -> (v1 <= v2) ? s1 : s2 */
                if (sp >= 4) {
                    st[sp - 4] = (st[sp - 2] <= st[sp - 1]) ? st[sp - 4] : st[sp - 3];
                    s->sp -= 3;
                }
                break;
            case 23: /* random: determinista */
                if (sp < 48) st[s->sp++] = 0.5;
                break;
            case 24: if (sp >= 2) { st[sp - 2] *= st[sp - 1]; s->sp--; } break;
            case 26: if (sp >= 1) st[sp - 1] = st[sp - 1] > 0.0 ? sqrt(st[sp - 1]) : 0.0; break;
            case 27: /* dup */
                if (sp >= 1 && sp < 48) {
                    st[sp] = st[sp - 1];
                    s->sp++;
                }
                break;
            case 28: /* exch */
                if (sp >= 2) {
                    double tmp = st[sp - 1];
                    st[sp - 1] = st[sp - 2];
                    st[sp - 2] = tmp;
                }
                break;
            case 29: /* index */
                if (sp >= 1) {
                    double di = st[sp - 1];
                    int i = (di >= 0.0 && di < 48.0) ? (int)di : 0;
                    st[sp - 1] = (sp - 2 - i >= 0) ? st[sp - 2 - i] : 0.0;
                }
                break;
            case 30: /* roll: N J */
                if (sp >= 2) {
                    double dn = st[sp - 2], dj = st[sp - 1];
                    s->sp -= 2;
                    sp = s->sp;
                    if (dn >= 1.0 && dn <= (double)sp && fabs(dj) < 1e6) {
                        int n = (int)dn, j = (int)dj % n;
                        if (j < 0) j += n;
                        if (j) {
                            double tmp[48];
                            double *b0 = st + sp - n;
                            for (int i = 0; i < n; i++) tmp[(i + j) % n] = b0[i];
                            memcpy(b0, tmp, (size_t)n * sizeof(double));
                        }
                    }
                }
                break;
            default: /* operador reservado (incluye el dotsection obsoleto, 12 0) */
                s->sp = 0;
                break;
            }
            /* las operaciones aritméticas pueden fabricar valores no finitos: se aplastan */
            for (int i = 0; i < s->sp; i++) {
                if (!(fabs(st[i]) < 1e12)) st[i] = 0.0;
            }
            break;
        }
        default: /* operador reservado */
            s->sp = 0;
            break;
        }
    }
}

static void t2_glifo(const kfp_fuente *f, int gid, kfp_xf t, kfp_contorno_t *o, double *ancho, int seac,
                     long *pasos) {
    if (ancho) *ancho = -1.0;
    if (gid < 0 || gid >= f->n_glifos) return;
    kfp_buf cs = cff_elem(&f->cff, &f->cs, (uint32_t)gid);
    if (!cs.d) return;
    t2_est *s = (t2_est *)calloc(1, sizeof(t2_est));
    if (!s) {
        o->err = true;
        return;
    }
    s->f = f;
    s->o = o;
    s->t = t;
    int fdi = f->fdsel ? f->fdsel[gid] : 0;
    if (fdi >= f->n_fd) fdi = 0;
    s->fd = &f->fds[fdi];
    if (s->fd->propia) { /* primero, del espacio de glifo de su diccionario al de la fuente */
        const double *r = s->fd->rel;
        s->t = (kfp_xf){r[0] * t.a + r[1] * t.c, r[0] * t.b + r[1] * t.d, r[2] * t.a + r[3] * t.c, r[2] * t.b + r[3] * t.d,
                        r[4] * t.a + r[5] * t.c + t.e, r[4] * t.b + r[5] * t.d + t.f};
    }
    s->seac = seac;
    s->pasos = *pasos;
    t2_correr(s, cs, 0);
    t2_cerrar(s);
    *pasos = s->pasos;
    if (s->mal) o->err = true;
    if (s->fd->propia) s->ancho *= s->fd->rel[0];
    if (ancho && s->hay_w && fabs(s->ancho) < KFP_MAX_COORD) *ancho = s->ancho;
    free(s);
}

/* ========================================================================================= Type 1 */
static void t1_descifrar(uint8_t *d, size_t n, unsigned r) {
    for (size_t i = 0; i < n; i++) {
        unsigned c = d[i];
        d[i] = (uint8_t)(c ^ (r >> 8));
        r = ((c + r) * 52845u + 22719u) & 0xFFFFu;
    }
}

static inline bool t1_blanco(int c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == 0; }
static inline bool t1_delim(int c) {
    return c == '(' || c == ')' || c == '<' || c == '>' || c == '[' || c == ']' || c == '{' || c == '}' ||
           c == '/' || c == '%';
}

/* siguiente token PostScript en [p, e): devuelve su inicio y longitud; *pp queda detrás. */
static const uint8_t *t1_tok(const uint8_t **pp, const uint8_t *e, size_t *len) {
    const uint8_t *p = *pp;
    for (;;) {
        while (p < e && t1_blanco(*p)) p++;
        if (p < e && *p == '%') {
            while (p < e && *p != '\n' && *p != '\r') p++;
            continue;
        }
        break;
    }
    if (p >= e) {
        *pp = e;
        *len = 0;
        return NULL;
    }
    const uint8_t *s = p;
    if (*p == '/') {
        p++;
        while (p < e && !t1_blanco(*p) && !t1_delim(*p)) p++;
    } else if (*p == '(') {
        int prof = 0;
        while (p < e) {
            if (*p == '\\' && p + 1 < e) p++;
            else if (*p == '(') prof++;
            else if (*p == ')' && --prof == 0) {
                p++;
                break;
            }
            p++;
        }
    } else if (t1_delim(*p)) {
        p++;
    } else {
        while (p < e && !t1_blanco(*p) && !t1_delim(*p)) p++;
    }
    *pp = p;
    *len = (size_t)(p - s);
    return s;
}
static inline bool tok_es(const uint8_t *t, size_t n, const char *s) {
    return t && strlen(s) == n && memcmp(t, s, n) == 0;
}
static bool tok_num(const uint8_t *t, size_t n, double *out) {
    if (!t || n == 0 || n > 40) return false;
    size_t i = 0;
    bool neg = false;
    if (t[0] == '-' || t[0] == '+') {
        neg = t[0] == '-';
        i = 1;
    }
    double v = 0.0, esc = 1.0;
    bool dig = false, frac = false;
    for (; i < n; i++) {
        if (t[i] >= '0' && t[i] <= '9') {
            dig = true;
            if (frac) {
                esc *= 0.1;
                v += (t[i] - '0') * esc;
            } else v = v * 10.0 + (t[i] - '0');
        } else if (t[i] == '.' && !frac) frac = true;
        else if (t[i] == '#' && dig && !frac && v >= 2.0 && v <= 36.0) { /* base#número */
            int base = (int)v;
            double w = 0.0;
            for (i++; i < n; i++) {
                int d;
                if (t[i] >= '0' && t[i] <= '9') d = t[i] - '0';
                else if (t[i] >= 'a' && t[i] <= 'z') d = t[i] - 'a' + 10;
                else if (t[i] >= 'A' && t[i] <= 'Z') d = t[i] - 'A' + 10;
                else return false;
                if (d >= base) return false;
                w = w * base + d;
            }
            v = w;
            break;
        } else if ((t[i] == 'e' || t[i] == 'E') && dig) {
            int ex = 0, sg = 1;
            i++;
            if (i < n && (t[i] == '-' || t[i] == '+')) sg = t[i++] == '-' ? -1 : 1;
            for (; i < n; i++) {
                if (t[i] < '0' || t[i] > '9') return false;
                if (ex < 400) ex = ex * 10 + (t[i] - '0');
            }
            v *= pow(10.0, (double)(sg * ex));
            break;
        } else return false;
    }
    if (!dig || !(fabs(v) < 1e300)) return false;
    *out = neg ? -v : v;
    return true;
}

static const uint8_t *t1_busca(const uint8_t *h, size_t hn, const char *aguja) {
    size_t an = strlen(aguja);
    if (an == 0 || hn < an) return NULL;
    for (size_t i = 0; i + an <= hn; i++) {
        if (h[i] == (uint8_t)aguja[0] && memcmp(h + i, aguja, an) == 0) return h + i;
    }
    return NULL;
}

static bool t1_abrir(kfp_fuente *f) {
    const uint8_t *d = f->todo.d;
    size_t n = f->todo.n;
    if (n < 16) return false;
    /* PFB: segmentos 0x80 tipo longitud(LE32) */
    if (d[0] == 0x80) {
        uint8_t *lim = (uint8_t *)malloc(n);
        if (!lim) return false;
        size_t p = 0, w = 0;
        while (p + 6 <= n && d[p] == 0x80 && (d[p + 1] == 1 || d[p + 1] == 2)) {
            size_t l = (size_t)d[p + 2] | ((size_t)d[p + 3] << 8) | ((size_t)d[p + 4] << 16) | ((size_t)d[p + 5] << 24);
            p += 6;
            if (l > n - p) l = n - p;
            memcpy(lim + w, d + p, l);
            w += l;
            p += l;
        }
        f->t1_claro = lim;
        f->t1_claro_n = w;
        f->t1_claro_propio = true;
        d = lim;
        n = w;
    } else {
        f->t1_claro = (uint8_t *)(uintptr_t)d;
        f->t1_claro_n = n;
    }
    const uint8_t *ex = t1_busca(d, n, "eexec");
    if (!ex) return false;
    size_t claro_n = (size_t)(ex - d);
    const uint8_t *p = ex + 5, *e = d + n;
    while (p < e && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    size_t cn = (size_t)(e - p);
    if (cn < 8) return false;
    bool hex = true;
    for (int i = 0; i < 4; i++) {
        int c = p[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) hex = false;
    }
    uint8_t *priv = (uint8_t *)malloc(cn + 1);
    if (!priv) return false;
    size_t pn = 0;
    if (hex) {
        int alto = -1;
        for (size_t i = 0; i < cn; i++) {
            int c = p[i], v;
            if (c >= '0' && c <= '9') v = c - '0';
            else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
            else if (t1_blanco(c)) continue;
            else break;
            if (alto < 0) alto = v;
            else {
                priv[pn++] = (uint8_t)((alto << 4) | v);
                alto = -1;
            }
        }
    } else {
        memcpy(priv, p, cn);
        pn = cn;
    }
    t1_descifrar(priv, pn, 55665u);
    f->t1_priv = priv;
    if (pn < 8) return false;
    const uint8_t *q0 = priv + 4, *qe = priv + pn; /* los 4 primeros bytes son relleno aleatorio */

    /* --- texto en claro: FontMatrix y Encoding --- */
    f->fmat[0] = f->fmat[3] = 0.001;
    const uint8_t *fm = t1_busca(d, claro_n, "/FontMatrix");
    if (fm) {
        const uint8_t *q = fm + 11, *ce = d + claro_n;
        size_t tl;
        const uint8_t *t = t1_tok(&q, ce, &tl);
        double m[6];
        int k = 0;
        if (t && (t[0] == '[' || t[0] == '{')) {
            for (; k < 6; k++) {
                t = t1_tok(&q, ce, &tl);
                if (!tok_num(t, tl, &m[k]) || !(fabs(m[k]) < 1e6)) break;
            }
        }
        if (k == 6 && (m[0] != 0.0 || m[1] != 0.0) && (m[2] != 0.0 || m[3] != 0.0)) memcpy(f->fmat, m, sizeof(m));
    }
    const uint8_t *en = t1_busca(d, claro_n, "/Encoding");
    f->t1_cod_std = true;
    if (en) {
        const uint8_t *q = en + 9, *ce = d + claro_n;
        size_t tl;
        const uint8_t *t = t1_tok(&q, ce, &tl);
        if (!tok_es(t, tl, "StandardEncoding")) {
            f->t1_cod_std = false;
            if (tl == 1 && t[0] == '[') { /* escrita como una lista: un nombre por código */
                for (int c = 0; c < 256 && (t = t1_tok(&q, ce, &tl)) && t[0] == '/'; c++) {
                    if (tl == 1 || tl > 65535 || tok_es(t, tl, "/.notdef")) continue;
                    f->t1_cod[c].off = (uint32_t)(t + 1 - d);
                    f->t1_cod[c].len = (uint16_t)(tl - 1);
                }
                t = NULL;
            }
            for (int vueltas = 0; vueltas < 20000 && t; vueltas++) {
                if (tok_es(t, tl, "def") || tok_es(t, tl, "readonly")) break;
                if (tok_es(t, tl, "dup")) {
                    size_t l1, l2;
                    const uint8_t *t1 = t1_tok(&q, ce, &l1);
                    const uint8_t *t2 = t1_tok(&q, ce, &l2);
                    double cod;
                    if (tok_num(t1, l1, &cod) && t2 && l2 >= 2 && t2[0] == '/' && cod >= 0.0 && cod < 256.0) {
                        int c = (int)cod;
                        bool nd = (l2 == 8 && memcmp(t2, "/.notdef", 8) == 0);
                        f->t1_cod[c].off = (uint32_t)(t2 + 1 - d);
                        f->t1_cod[c].len = nd ? 0 : (uint16_t)(l2 - 1 > 65535 ? 0 : l2 - 1);
                    }
                }
                t = t1_tok(&q, ce, &tl);
            }
        }
    }

    /* --- parte privada: lenIV, Subrs, CharStrings --- */
    int leniv = 4;
    const uint8_t *li = t1_busca(q0, (size_t)(qe - q0), "/lenIV");
    if (li) {
        const uint8_t *q = li + 6;
        size_t tl;
        const uint8_t *t = t1_tok(&q, qe, &tl);
        double v;
        if (tok_num(t, tl, &v) && v >= -1.0 && v <= 64.0) leniv = (int)v;
    }
    const uint8_t *csp = t1_busca(q0, (size_t)(qe - q0), "/CharStrings");
    const uint8_t *sbp = t1_busca(q0, (size_t)(qe - q0), "/Subrs");
    if (!csp) return false;
    if (sbp) {
        const uint8_t *q = sbp + 6;
        size_t tl;
        const uint8_t *t = t1_tok(&q, qe, &tl);
        double cnt;
        if (tok_num(t, tl, &cnt) && cnt >= 1.0 && cnt <= 65536.0) {
            int ns = (int)cnt;
            f->t1_subrs = (t1_sub *)calloc((size_t)ns, sizeof(t1_sub));
            if (!f->t1_subrs) return false;
            f->t1_n_subrs = ns;
            for (int vueltas = 0; vueltas < 4 * 65536; vueltas++) {
                t = t1_tok(&q, qe, &tl);
                if (!t) break;
                if (t[0] == '/' || tok_es(t, tl, "def") || tok_es(t, tl, "ND") || tok_es(t, tl, "|-")) break;
                if (!tok_es(t, tl, "dup")) continue;
                size_t l1, l2, l3;
                const uint8_t *a = t1_tok(&q, qe, &l1);
                const uint8_t *b = t1_tok(&q, qe, &l2);
                const uint8_t *c = t1_tok(&q, qe, &l3);
                double idx, len;
                if (!c || !tok_num(a, l1, &idx) || !tok_num(b, l2, &len)) break;
                if (q >= qe) break;
                q++; /* un único separador tras RD */
                if (len < 0.0 || len > (double)(qe - q)) break;
                if (idx >= 0.0 && idx < (double)ns) {
                    f->t1_subrs[(int)idx].off = (uint32_t)(q - priv);
                    f->t1_subrs[(int)idx].len = (uint32_t)len;
                }
                q += (size_t)len;
            }
        }
    }
    {
        const uint8_t *q = csp + 12;
        size_t tl;
        const uint8_t *t = NULL;
        for (int i = 0; i < 16; i++) { /* «N dict dup begin» */
            t = t1_tok(&q, qe, &tl);
            if (!t || tok_es(t, tl, "begin")) break;
        }
        int cap = 0, ng = 0;
        for (int vueltas = 0; vueltas < 8 * 65536 && t; vueltas++) {
            t = t1_tok(&q, qe, &tl);
            if (!t || tok_es(t, tl, "end")) break;
            if (t[0] != '/' || tl < 2) continue;
            size_t l1, l2;
            const uint8_t *a = t1_tok(&q, qe, &l1);
            const uint8_t *b = t1_tok(&q, qe, &l2);
            double len;
            if (!b || !tok_num(a, l1, &len)) continue;
            if (q >= qe) break;
            q++;
            if (len < 0.0 || len > (double)(qe - q)) break;
            if (ng >= KFP_MAX_GLIFOS) break;
            if (ng >= cap) {
                int nc = cap ? cap * 2 : 256;
                t1_cs *np = (t1_cs *)realloc(f->t1_cs, (size_t)nc * sizeof(t1_cs));
                if (!np) return false;
                f->t1_cs = np;
                cap = nc;
            }
            f->t1_cs[ng].nom_off = (uint32_t)(t + 1 - priv);
            f->t1_cs[ng].nom_len = (uint16_t)(tl - 1 > 65535 ? 65535 : tl - 1);
            f->t1_cs[ng].off = (uint32_t)(q - priv);
            f->t1_cs[ng].len = (uint32_t)len;
            ng++;
            q += (size_t)len;
        }
        f->n_glifos = ng;
    }
    if (f->n_glifos <= 0) return false;
    /* descifrado en sitio de charstrings y subrutinas. Todos los rangos están dentro de `priv`; si una
     * fuente rota los solapa, salen bytes sin sentido que el intérprete rechaza, nada más. */
    if (leniv >= 0) {
        for (int i = 0; i < f->n_glifos; i++) {
            t1_cs *c = &f->t1_cs[i];
            t1_descifrar(priv + c->off, c->len, 4330u);
            uint32_t sal = (uint32_t)leniv < c->len ? (uint32_t)leniv : c->len;
            c->off += sal;
            c->len -= sal;
        }
        for (int i = 0; i < f->t1_n_subrs; i++) {
            t1_sub *sb = &f->t1_subrs[i];
            if (sb->len == 0) continue;
            t1_descifrar(priv + sb->off, sb->len, 4330u);
            uint32_t sal = (uint32_t)leniv < sb->len ? (uint32_t)leniv : sb->len;
            sb->off += sal;
            sb->len -= sal;
        }
    }
    return true;
}

typedef struct t1_est {
    const kfp_fuente *f;
    kfp_contorno_t *o;
    kfp_xf t;
    double st[32];
    int sp;
    double ps[32];
    int nps;
    double x, y, ox, oy, sbx, ancho;
    bool hay_w, fin, mal, flex, abierto;
    double fx[8], fy[8], fsx, fsy;
    int nflex;
    long pasos;
    int seac;
} t1_est;

static void t1_glifo(const kfp_fuente *f, int gid, kfp_xf t, double ox, double oy, kfp_contorno_t *o,
                     double *ancho, int seac, long *pasos);

static void t1_correr(t1_est *s, const uint8_t *p, size_t n, int prof) {
    if (prof > KFP_MAX_SUBR) {
        s->mal = true;
        return;
    }
    const uint8_t *e = p + n;
    double *st = s->st;
    while (p < e && !s->fin && !s->mal) {
        if (++s->pasos > s->f->tope || s->o->err) {
            s->mal = true;
            return;
        }
        unsigned v = *p++;
        if (v >= 32) {
            double num;
            if (v <= 246) num = (double)((int)v - 139);
            else if (v <= 250) {
                if (e - p < 1) return;
                num = (double)(((int)v - 247) * 256 + (int)*p++ + 108);
            } else if (v <= 254) {
                if (e - p < 1) return;
                num = (double)(-((int)v - 251) * 256 - (int)*p++ - 108);
            } else {
                if (e - p < 4) return;
                num = (double)(int32_t)(((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]);
                p += 4;
            }
            if (s->sp >= 32) {
                s->mal = true;
                return;
            }
            st[s->sp++] = num;
            continue;
        }
        int sp = s->sp;
        switch (v) {
        case 1: case 3: /* hstem, vstem */
            s->sp = 0;
            break;
        case 13: /* hsbw */
            if (sp >= 2) {
                s->sbx = st[0];
                if (!s->hay_w) {
                    s->ancho = st[1];
                    s->hay_w = true;
                }
                s->x = s->ox + st[0];
                s->y = s->oy;
            }
            s->sp = 0;
            break;
        case 9: /* closepath */
            if (s->abierto) {
                co_close(s->o);
                s->abierto = false;
            }
            s->sp = 0;
            break;
        case 21: case 22: case 4: { /* rmoveto, hmoveto, vmoveto */
            double dx = 0.0, dy = 0.0;
            if (v == 21 && sp >= 2) {
                dx = st[0];
                dy = st[1];
            } else if (v == 22 && sp >= 1) dx = st[0];
            else if (v == 4 && sp >= 1) dy = st[0];
            s->x += dx;
            s->y += dy;
            if (s->flex) {
                if (s->nflex < 8) {
                    s->fx[s->nflex] = s->x;
                    s->fy[s->nflex] = s->y;
                    s->nflex++;
                }
            } else {
                co_move(s->o, &s->t, s->x, s->y);
                s->abierto = true;
            }
            s->sp = 0;
            break;
        }
        case 5: case 6: case 7: { /* rlineto, hlineto, vlineto */
            double dx = 0.0, dy = 0.0;
            if (v == 5 && sp >= 2) {
                dx = st[0];
                dy = st[1];
            } else if (v == 6 && sp >= 1) dx = st[0];
            else if (v == 7 && sp >= 1) dy = st[0];
            s->x += dx;
            s->y += dy;
            if (!s->abierto) {
                co_move(s->o, &s->t, s->x - dx, s->y - dy);
                s->abierto = true;
            }
            co_line(s->o, &s->t, s->x, s->y);
            s->sp = 0;
            break;
        }
        case 8: case 30: case 31: { /* rrcurveto, vhcurveto, hvcurveto */
            double a[6] = {0, 0, 0, 0, 0, 0};
            bool ok = false;
            if (v == 8 && sp >= 6) {
                memcpy(a, st, sizeof(a));
                ok = true;
            } else if (v == 30 && sp >= 4) { /* dy1 dx2 dy2 dx3 */
                a[1] = st[0];
                a[2] = st[1];
                a[3] = st[2];
                a[4] = st[3];
                ok = true;
            } else if (v == 31 && sp >= 4) { /* dx1 dx2 dy2 dy3 */
                a[0] = st[0];
                a[2] = st[1];
                a[3] = st[2];
                a[5] = st[3];
                ok = true;
            }
            if (ok) {
                if (!s->abierto) {
                    co_move(s->o, &s->t, s->x, s->y);
                    s->abierto = true;
                }
                double x1 = s->x + a[0], y1 = s->y + a[1];
                double x2 = x1 + a[2], y2 = y1 + a[3];
                s->x = x2 + a[4];
                s->y = y2 + a[5];
                co_cubic(s->o, &s->t, x1, y1, x2, y2, s->x, s->y);
            }
            s->sp = 0;
            break;
        }
        case 10: { /* callsubr */
            if (sp < 1) {
                s->mal = true;
                return;
            }
            double di = st[--s->sp];
            if (!(di >= 0.0 && di < (double)s->f->t1_n_subrs)) { /* subrutina fuera de rango */
                s->mal = true;
                return;
            }
            const t1_sub *sb = &s->f->t1_subrs[(int)di];
            if (sb->len) t1_correr(s, s->f->t1_priv + sb->off, sb->len, prof + 1);
            break;
        }
        case 11: /* return */
            return;
        case 14: /* endchar */
            s->fin = true;
            return;
        case 12: {
            if (p >= e) return;
            unsigned w = *p++;
            switch (w) {
            case 0: case 1: case 2: /* dotsection, vstem3, hstem3 */
                s->sp = 0;
                break;
            case 6: /* seac: asb adx ady bchar achar */
                if (sp >= 5 && s->seac == 0) {
                    double asb = st[0], adx = st[1], ady = st[2];
                    int bc = (int)fmin(fmax(st[3], 0.0), 255.0), ac = (int)fmin(fmax(st[4], 0.0), 255.0);
                    int gb = kfp_gid_nombre(s->f, kfd_standard[bc]), ga = kfp_gid_nombre(s->f, kfd_standard[ac]);
                    if (gb >= 0) t1_glifo(s->f, gb, s->t, s->ox, s->oy, s->o, NULL, 1, &s->pasos);
                    if (ga >= 0) t1_glifo(s->f, ga, s->t, s->ox + s->sbx + adx - asb, s->oy + ady, s->o, NULL, 1, &s->pasos);
                }
                s->sp = 0;
                s->fin = true;
                return;
            case 7: /* sbw */
                if (sp >= 4) {
                    s->sbx = st[0];
                    if (!s->hay_w) {
                        s->ancho = st[2];
                        s->hay_w = true;
                    }
                    s->x = s->ox + st[0];
                    s->y = s->oy + st[1];
                }
                s->sp = 0;
                break;
            case 12: /* div */
                if (sp >= 2) {
                    st[sp - 2] = (st[sp - 1] != 0.0) ? st[sp - 2] / st[sp - 1] : 0.0;
                    s->sp--;
                }
                break;
            case 16: { /* callothersubr: arg1..argn n otro */
                if (sp < 2) {
                    s->sp = 0;
                    break;
                }
                double dotro = st[sp - 1], dn = st[sp - 2];
                s->sp -= 2;
                sp = s->sp;
                int na = (dn >= 0.0 && dn <= (double)sp) ? (int)dn : sp;
                int otro = (dotro >= 0.0 && dotro < 1e6) ? (int)dotro : -1;
                double *arg = st + sp - na;
                s->nps = 0;
                if (otro == 1) { /* empieza un flex */
                    s->flex = true;
                    s->nflex = 0;
                    s->fsx = s->x;
                    s->fsy = s->y;
                } else if (otro == 2) { /* punto de flex: ya lo anotó el rmoveto */
                } else if (otro == 0) { /* termina el flex: 7 puntos (referencia + 6) */
                    if (s->flex && s->nflex >= 7) {
                        if (!s->abierto) {
                            co_move(s->o, &s->t, s->fsx, s->fsy);
                            s->abierto = true;
                        }
                        co_cubic(s->o, &s->t, s->fx[1], s->fy[1], s->fx[2], s->fy[2], s->fx[3], s->fy[3]);
                        co_cubic(s->o, &s->t, s->fx[4], s->fy[4], s->fx[5], s->fy[5], s->fx[6], s->fy[6]);
                        s->x = s->fx[6];
                        s->y = s->fy[6];
                    }
                    s->flex = false;
                    /* los dos pop + setcurrentpoint reciben el punto final */
                    s->ps[0] = s->y;
                    s->ps[1] = s->x;
                    s->nps = 2;
                } else { /* 3 (cambio de hints) y desconocidos: los argumentos vuelven con pop */
                    for (int i = 0; i < na && s->nps < 32; i++) s->ps[s->nps++] = arg[i];
                }
                s->sp -= na;
                break;
            }
            case 17: /* pop */
                if (s->sp < 32) {
                    st[s->sp++] = s->nps > 0 ? s->ps[--s->nps] : 0.0;
                }
                break;
            case 33: /* setcurrentpoint (tras un flex recibe el punto final que dejó el othersubr 0) */
                if (sp >= 2) {
                    s->x = st[0];
                    s->y = st[1];
                }
                s->sp = 0;
                break;
            default:
                s->sp = 0;
                break;
            }
            break;
        }
        default:
            s->sp = 0;
            break;
        }
    }
}

static void t1_glifo(const kfp_fuente *f, int gid, kfp_xf t, double ox, double oy, kfp_contorno_t *o,
                     double *ancho, int seac, long *pasos) {
    if (ancho) *ancho = -1.0;
    if (gid < 0 || gid >= f->n_glifos) return;
    const t1_cs *c = &f->t1_cs[gid];
    t1_est *s = (t1_est *)calloc(1, sizeof(t1_est));
    if (!s) {
        o->err = true;
        return;
    }
    s->f = f;
    s->o = o;
    s->t = t;
    s->ox = ox;
    s->oy = oy;
    s->x = ox;
    s->y = oy;
    s->seac = seac;
    s->pasos = *pasos;
    t1_correr(s, f->t1_priv + c->off, c->len, 0);
    *pasos = s->pasos;
    if (s->mal) o->err = true;
    if (ancho && s->hay_w && fabs(s->ancho) < KFP_MAX_COORD) *ancho = s->ancho;
    free(s);
}

/* ====================================================================================== interfaz */
kfp_fuente *kfp_abrir(const uint8_t *datos, size_t n, int pista) { return kfp_abrir_cara(datos, n, pista, 0); }

kfp_fuente *kfp_abrir_cara(const uint8_t *datos, size_t n, int pista, int cara) {
    if (!datos || n < 4 || n > ((size_t)1 << 30)) return NULL;
    kfp_fuente *f = (kfp_fuente *)calloc(1, sizeof(kfp_fuente));
    if (f) f->tope = KFP_MAX_PASOS;
    if (!f) return NULL;
    f->todo.d = datos;
    f->todo.n = n;
    f->fmat[0] = f->fmat[3] = 0.001;
    for (int i = 0; i < 256; i++) f->cod_gid[i] = -1;
    bool es_sfnt = (memcmp(datos, "\0\1\0\0", 4) == 0 || memcmp(datos, "OTTO", 4) == 0 ||
                    memcmp(datos, "true", 4) == 0 || memcmp(datos, "ttcf", 4) == 0 ||
                    memcmp(datos, "typ1", 4) == 0);
    bool es_t1 = (datos[0] == 0x80 || (datos[0] == '%' && datos[1] == '!'));
    bool es_cff = datos[0] == 1 && datos[2] >= 4 && datos[3] >= 1 && datos[3] <= 4; /* versión, cabecera y offSize */
    bool ok = false;
    if (es_sfnt) {
        bool con_cff = false;
        if (sfnt_abrir(f, cara, &con_cff)) {
            if (con_cff) {
                f->clase = KFP_CFF; /* antes de abrirlo: su codificación ya busca glifos por el nombre */
                ok = cff_abrir(f);  /* n_glifos y la matriz pasan a ser los del CFF */
            } else {
                f->clase = KFP_GLYF;
                ok = true;
            }
        }
    } else if (es_t1 || (pista == KFP_PISTA_TYPE1 && !es_cff)) { /* hay CFF en /FontFile */
        f->clase = KFP_TYPE1;
        ok = t1_abrir(f);
    } else {
        f->cff = f->todo;
        f->clase = KFP_CFF;
        ok = cff_abrir(f);
        if (!ok && pista == KFP_PISTA_AUTO) { /* quizá un Type 1 sin cabecera */
            kfp_cerrar(f);
            return kfp_abrir(datos, n, KFP_PISTA_TYPE1);
        }
    }
    if (!ok || f->n_glifos <= 0) {
        kfp_cerrar(f);
        return NULL;
    }
    return f;
}

void kfp_cerrar(kfp_fuente *f) {
    if (!f) return;
    free(f->fds);
    free(f->fdsel);
    free(f->gid_sid);
    free(f->cid_gid);
    if (f->t1_claro_propio) free(f->t1_claro);
    free(f->t1_priv);
    free(f->t1_cs);
    free(f->t1_subrs);
    kfp_indice_liberar(f->ind);
    tt_maquina_soltar(f);
    free(f);
}

int kfp_clase(const kfp_fuente *f) { return f ? f->clase : 0; }
int kfp_n_glifos(const kfp_fuente *f) { return f ? f->n_glifos : 0; }
void kfp_matriz(const kfp_fuente *f, double m[6]) { memcpy(m, f->fmat, 6 * sizeof(double)); }
bool kfp_es_cid(const kfp_fuente *f) { return f && f->clase == KFP_CFF && f->cid; }

void kfp_presupuesto(kfp_fuente *f, long *pasos, long tope) {
    if (!f) return;
    f->presupuesto = pasos;
    f->tope = tope > 0 && tope < KFP_MAX_PASOS ? tope : KFP_MAX_PASOS;
}

bool kfp_se_prepara(const kfp_fuente *f) { return f && tt_puede_montar(f); }
size_t kfp_memoria(const kfp_fuente *f) {
    tt_maquina m = {0};
    if (kfp_se_prepara(f)) tt_medidas(f, &m);
    return m.bytes;
}

long kfp_preparar(const kfp_fuente *f, bool *ahora) {
    *ahora = __atomic_load_n(&f->maq, __ATOMIC_ACQUIRE) == NULL;
    (void)tt_maquina_de(f);
    return __atomic_load_n(&f->preparar, __ATOMIC_RELAXED);
}

bool kfp_contorno(const kfp_fuente *f, int gid, kfp_contorno_t *c, double *avance) {
    kfp_contorno_vaciar(c);
    if (avance) *avance = -1.0;
    if (!f || gid < 0 || gid >= f->n_glifos) return false;
    if (f->presupuesto && __atomic_load_n(f->presupuesto, __ATOMIC_RELAXED) <= 0) return false;
    double a = -1.0;
    long pasos = 0;
    if (f->clase == KFP_GLYF) {
        int presu[2] = {KFP_MAX_COMP_TOTAL, 4 * KFP_MAX_COMP_TOTAL};
        const tt_maquina *m = tt_maquina_de(f);
        if (!m || !tt_glifo_montado(f, m, gid, c, &pasos) || c->err) {
            kfp_contorno_vaciar(c);
            kfp_xf t = KFP_XF_ID;
            t.e = sfnt_desplazamiento(f, gid);
            tt_glifo(f, gid, t, c, 0, presu, &pasos);
        }
        a = sfnt_avance(f, gid);
    } else if (f->clase == KFP_CFF) {
        t2_glifo(f, gid, KFP_XF_ID, c, &a, 0, &pasos);
    } else if (f->clase == KFP_TYPE1) {
        t1_glifo(f, gid, KFP_XF_ID, 0.0, 0.0, c, &a, 0, &pasos);
    }
    if (f->presupuesto) __atomic_sub_fetch(f->presupuesto, pasos, __ATOMIC_RELAXED);
    if (avance) *avance = a;
    if (c->err) {
        c->n_ops = 0;
        c->n_xy = 0;
        return false;
    }
    return true;
}

double kfp_avance(const kfp_fuente *f, int gid) {
    if (!f || gid < 0 || gid >= f->n_glifos) return -1.0;
    if (f->clase == KFP_GLYF) return sfnt_avance(f, gid);
    kfp_contorno_t c;
    kfp_contorno_ini(&c);
    double a = -1.0;
    (void)kfp_contorno(f, gid, &c, &a);
    kfp_contorno_liberar(&c);
    return a;
}

int kfp_gid_nombre(const kfp_fuente *f, const char *nombre) {
    if (!f || !nombre || !nombre[0]) return -1;
    if (f->clase == KFP_TYPE1) return kfp_nom_buscar(f, nombre);
    if (f->clase == KFP_CFF) {
        if (f->cid) return -1;
        if (strcmp(nombre, ".notdef") == 0) return 0;
        int sid = kfp_nom_buscar(f, nombre);
        return sid > 0 ? cff_gid_de_sid(f, sid) : -1;
    }
    if (f->clase == KFP_GLYF) return post_gid(f, nombre);
    return -1;
}

int kfp_gid_cid(const kfp_fuente *f, uint32_t cid) {
    if (!f) return -1;
    if (f->clase == KFP_CFF && f->cid) {
        if (cid == 0) return 0;
        if (cid > 65535u) return -1;
        int g = f->cid_gid[cid];
        return g > 0 ? g : -1;
    }
    return cid < (uint32_t)f->n_glifos ? (int)cid : -1;
}

int kfp_gid_propio(const kfp_fuente *f, int codigo) {
    if (!f || codigo < 0 || codigo > 255) return -1;
    if (f->clase == KFP_CFF) return f->cod_gid[codigo];
    if (f->clase == KFP_TYPE1) {
        if (f->t1_cod_std) {
            const char *nm = kfd_standard[codigo];
            return nm[0] ? kfp_gid_nombre(f, nm) : -1;
        }
        unsigned l = f->t1_cod[codigo].len;
        if (l == 0 || l > 127) return -1;
        if ((size_t)f->t1_cod[codigo].off + l > f->t1_claro_n) return -1;
        char nm[128];
        memcpy(nm, f->t1_claro + f->t1_cod[codigo].off, l);
        nm[l] = 0;
        return kfp_gid_nombre(f, nm);
    }
    return -1;
}
