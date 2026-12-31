/* SPDX-License-Identifier: AGPL-3.0-only */
/* Campos de formulario que no traen apariencia (ISO 32000-1, 12.7.3.3 y 12.7.4): el valor de un campo de texto o de
 * elección, la marca de una casilla y el rótulo de un botón los pinta quien los enseña, con /DA (fuente, cuerpo y
 * color), /Q (alineación), /Ff (varias líneas, casillas de «peine», contraseña) y /MK (fondo, borde, giro y rótulo). Kripta
 * Studios. Lo incluye kripta_anotaciones.inc.
 *
 * bp_anot_campo escribe ese contenido en el espacio de usuario de la página. La fuente es una de las catorce estándar,
 * elegida por el nombre que da /DA (Courier, Times o, si no, Helvetica), con WinAnsiEncoding y, para las letras que no están ahí,
 * otra codificación de la misma fuente (kripta_anot_letras.inc: latín extendido, griego, cirílico y algunos signos). Las chinas, japonesas y
 * coreanas van en una fuente compuesta sin incrustar, que se dibuja como las de un PDF que no las lleva dentro (bp_kf_tiene). Si el valor de un
 * campo lleva alguna otra (árabe, tailandés...) o no hay de dónde sacar una de ésas, no se escribe; en una FreeText o en el rótulo de un pulsador, en el sitio de cada una sale un recuadro vacío.
 * Los anchos para centrar, alinear a la derecha y partir líneas son los de
 * esas fuentes. Con cuerpo 0 (automático) el texto se ajusta al alto de la caja y, si no cabe, al ancho. Una anotación
 * FreeText sin apariencia (12.5.6.6) se escribe igual, como un campo de varias líneas: /Contents con su /DA y su /Q, el
 * fondo de /C y el borde de /BS. No se hace:
 * texto enriquecido (/RV y /RC), las listas con todas sus opciones a la vista (se escribe solo la elegida), estilos de borde biselado, ni la
 * línea de llamada (/CL) y los márgenes /RD de una FreeText. */

#include "contenido/kripta_anot_letras.inc"

/* Las cuatro fuentes; desde BP_CAMPO_MAS, las tres de texto con cada tanda de bp_campo_letras en los códigos desde BP_CAMPO_PRIMERO; y desde
 * BP_CAMPO_ASIA, dos por escritura (BP_SCRIPT_…): de palo seco y con serifa. */
enum {
    BP_CAMPO_HELV = 0, BP_CAMPO_COUR, BP_CAMPO_TIMES, BP_CAMPO_ZADB, BP_CAMPO_MAS,
    BP_CAMPO_LETRAS = sizeof(bp_campo_letras) / sizeof(bp_campo_letras[0]),
    BP_CAMPO_FALTA = 256 + BP_CAMPO_LETRAS, /* una letra que no se sabe escribir */
    BP_CAMPO_PRIMERO = 33, BP_CAMPO_TANDA = 256 - BP_CAMPO_PRIMERO,
    BP_CAMPO_ASIA = BP_CAMPO_MAS + 3 * ((BP_CAMPO_LETRAS + BP_CAMPO_TANDA - 1) / BP_CAMPO_TANDA),
    BP_CAMPO_FUENTES = BP_CAMPO_ASIA + 8,
    BP_CAMPO_ORIENTAL = 0x1100 /* desde aquí, el código es el propio carácter, de una de esas escrituras */
};
_Static_assert(BP_CAMPO_FALTA < BP_CAMPO_ORIENTAL && BP_CAMPO_FUENTES <= 32, "los códigos y los bits de las fuentes");
static const char *const bp_campo_nombre[] = {"KFh", "KFc", "KFt", "KFz", "KFh1", "KFc1", "KFt1", "KFh2", "KFc2", "KFt2",
                                              "KFa0", "KFa1", "KFa2", "KFa3", "KFa4", "KFa5", "KFa6", "KFa7"};
static const char *const bp_campo_base[BP_CAMPO_MAS] = {"Helvetica", "Courier", "Times-Roman", "ZapfDingbats"};
_Static_assert(sizeof(bp_campo_nombre) / sizeof(bp_campo_nombre[0]) == BP_CAMPO_FUENTES, "un nombre por fuente");

#define BP_CAMPO_TEXTO 4096 /* letras del valor que se escriben */
#define BP_CAMPO_LEIDO ((size_t)4 * BP_CAMPO_TEXTO) /* y los que se miran: miles de campos pueden compartir uno de millones de letras que no se escriben */
#define BP_CAMPO_LINEAS 512
#define BP_CAMPO_RECUADRO 761.0 /* lo que mide el cuadrado de ZapfDingbats (n), que se pinta sin relleno donde falta una letra */

/* La entrada clave del campo: la suya o la del primer antepasado que la tenga (12.7.3.1). */
static const bp_val *bp_campo_heredado(bp_doc *doc, bp_arena *arena, const bp_val *an, const char *clave) {
    const bp_val *d = an;
    for (int i = 0; i < 32 && d && d->type == BP_VAL_DICT; i++) {
        const bp_val *v = bp_dict_get_resolved(doc, arena, d, clave);
        if (v && v->type != BP_VAL_NULL) return v;
        d = bp_dict_get_resolved(doc, arena, d, "Parent");
    }
    return NULL;
}

/* Un carácter Unicode en WinAnsiEncoding, o 0 si no está. */
static uint8_t bp_campo_a_winansi(uint32_t cp) {
    if (cp == '\n' || cp == '\r' || (cp >= 0x20 && cp < 0x7F) || (cp >= 0xA0 && cp <= 0xFF)) return (uint8_t)cp;
    switch (cp) {
    case '\t': return ' ';
    case 0x20AC: return 0x80; case 0x201A: return 0x82; case 0x0192: return 0x83; case 0x201E: return 0x84;
    case 0x2026: return 0x85; case 0x2020: return 0x86; case 0x2021: return 0x87; case 0x02C6: return 0x88;
    case 0x2030: return 0x89; case 0x0160: return 0x8A; case 0x2039: return 0x8B; case 0x0152: return 0x8C;
    case 0x017D: return 0x8E; case 0x2018: return 0x91; case 0x2019: return 0x92; case 0x201C: return 0x93;
    case 0x201D: return 0x94; case 0x2022: return 0x95; case 0x2013: return 0x96; case 0x2014: return 0x97;
    case 0x02DC: return 0x98; case 0x2122: return 0x99; case 0x0161: return 0x9A; case 0x203A: return 0x9B;
    case 0x0153: return 0x9C; case 0x017E: return 0x9E; case 0x0178: return 0x9F;
    default: return 0;
    }
}

/* ¿Es una letra o un signo del chino, el japonés o el coreano? Los que pasan de FFFF no caben en un código de aquí. */
static bool bp_campo_oriental(uint32_t cp) {
    return (cp >= 0x1100 && cp <= 0x11FF) || (cp >= 0x2E80 && cp <= 0x9FFF && cp != 0x3000) || (cp >= 0xAC00 && cp <= 0xD7A3) ||
           (cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0xFE30 && cp <= 0xFE4F) || (cp >= 0xFF01 && cp <= 0xFFE6);
}

/* Escribe cp en o[*k]: su código en WinAnsi o, desde 256, 256 más su puesto en bp_campo_letras; el de bp_campo_oriental, tal cual. false si no se sabe escribir. Lo que no
 * se ve (controles, marcas de dirección, espacios sin ancho) se salta. */
static bool bp_campo_anadir(uint32_t cp, uint16_t *o, size_t *k) {
    unsigned c = bp_campo_a_winansi(cp);
    if (c != 0) {
        /* está en WinAnsi */
    } else if (cp < 0xA0 || (cp >= 0x200B && cp <= 0x200F) || (cp >= 0x202A && cp <= 0x202E) || (cp >= 0x2060 && cp <= 0x206F) ||
               (cp >= 0xFE00 && cp <= 0xFE0F) || cp == 0xFEFF) {
        return true;
    } else if ((cp >= 0x2000 && cp <= 0x200A) || cp == 0x202F || cp == 0x205F || cp == 0x3000) {
        c = ' ';
    } else if (cp == 0x2010 || cp == 0x2011) {
        c = '-';
    } else if (cp == 0x2028 || cp == 0x2029) {
        c = '\n';
    } else if (bp_campo_oriental(cp)) {
        c = cp;
    } else {
        size_t lo = 0, hi = BP_CAMPO_LETRAS;
        while (lo < hi) {
            const size_t mid = (lo + hi) / 2;
            if (bp_campo_letras[mid].u < cp) lo = mid + 1;
            else hi = mid;
        }
        if (lo == BP_CAMPO_LETRAS || bp_campo_letras[lo].u != cp) return false;
        c = 256 + (unsigned)lo;
    }
    o[(*k)++] = (uint16_t)c;
    return true;
}

/* El valor v (cadena de texto, 7.9.2.2: PDFDocEncoding, UTF-16BE o UTF-8 con su marca) en los códigos de bp_campo_anadir; cuántos. Con
 * entero, 0 si no se sabe escribir alguna de sus letras: un dato al que le falta una engaña más que un campo sin texto. Si no,
 * BP_CAMPO_FALTA en el sitio de cada una. */
static size_t bp_campo_leer(const bp_val *v, uint16_t *o, size_t cap, bool entero) {
    static const uint16_t pdfdoc[32] = {0x2022, 0x2020, 0x2021, 0x2026, 0x2014, 0x2013, 0x0192, 0x2044, 0x2039, 0x203A, 0x2212,
                                        0x2030, 0x201E, 0x201C, 0x201D, 0x2018, 0x2019, 0x201A, 0x2122, 0xFB01, 0xFB02, 0x0141,
                                        0x0152, 0x0160, 0x0178, 0x017D, 0x0131, 0x0142, 0x0153, 0x0161, 0x017E, 0};
    if (!v || (v->type != BP_VAL_STR && v->type != BP_VAL_NAME) || !v->u.str.s) return 0;
    const uint8_t *s = (const uint8_t *)v->u.str.s;
    const size_t n = v->u.str.len < BP_CAMPO_LEIDO ? v->u.str.len : BP_CAMPO_LEIDO;
    const bool utf16 = n >= 2 && s[0] == 0xFE && s[1] == 0xFF, utf8 = n >= 3 && s[0] == 0xEF && s[1] == 0xBB && s[2] == 0xBF;
    size_t k = 0, i = utf16 ? 2 : utf8 ? 3 : 0;
    while (i < n && k < cap) {
        uint32_t cp = s[i++];
        if (utf16) {
            if (i == n) break;
            cp = (cp << 8) | s[i++];
            if ((cp & 0xFC00u) == 0xD800u && i + 1 < n && (s[i] & 0xFC) == 0xDC) {
                cp = 0x10000u + ((cp & 0x3FFu) << 10) + ((s[i] & 3u) << 8) + s[i + 1];
                i += 2;
            }
        } else if (utf8) {
            int mas = cp >= 0xF0 ? 3 : cp >= 0xE0 ? 2 : cp >= 0xC0 ? 1 : 0;
            if (mas) cp &= 0x3Fu >> mas;
            for (; mas > 0 && i < n && (s[i] & 0xC0) == 0x80; mas--) cp = (cp << 6) | (s[i++] & 0x3Fu);
        } else {
            cp = cp >= 0x80 && cp <= 0x9F ? pdfdoc[cp - 0x80] : cp == 0xA0 ? 0x20ACu : cp;
        }
        if (bp_campo_anadir(cp, o, &k)) continue;
        if (entero) return 0;
        o[k++] = BP_CAMPO_FALTA;
    }
    return k;
}

/* Lo que mide una letra oriental: las de media anchura (el silabario japonés y el coreano), la mitad */
#define BP_CAMPO_ORIENTAL_ANCHO(c) ((c) >= 0xFF61 && (c) <= 0xFFDC ? 500u : 1000u)

/* El ancho de n letras de s (bp_campo_anadir) en la fuente, con cuerpo 1. */
static double bp_campo_ancho(int fuente, const uint16_t *s, size_t n) {
    static const uint16_t helv[95] = {278, 278, 355, 556, 556, 889, 667, 191, 333, 333, 389, 584, 278, 333, 278, 278, 556, 556, 556,
                                      556, 556, 556, 556, 556, 556, 556, 278, 278, 584, 584, 584, 556, 1015, 667, 667, 722, 722, 667,
                                      611, 778, 722, 278, 500, 667, 556, 833, 722, 778, 667, 778, 722, 667, 611, 722, 667, 944, 667,
                                      667, 611, 278, 278, 278, 469, 556, 333, 556, 556, 500, 556, 556, 278, 556, 556, 222, 222, 500,
                                      222, 833, 556, 556, 556, 556, 333, 500, 278, 556, 500, 722, 500, 500, 500, 334, 260, 334, 584};
    static const uint16_t times[95] = {250, 333, 408, 500, 500, 833, 778, 180, 333, 333, 500, 564, 250, 333, 250, 278, 500, 500, 500,
                                       500, 500, 500, 500, 500, 500, 500, 278, 278, 564, 564, 564, 444, 921, 722, 667, 667, 722, 611,
                                       556, 722, 722, 333, 389, 722, 611, 889, 722, 722, 556, 722, 667, 556, 611, 722, 722, 944, 722,
                                       722, 611, 333, 278, 333, 469, 500, 333, 444, 500, 444, 500, 444, 333, 500, 500, 278, 278, 500,
                                       278, 778, 500, 500, 500, 500, 333, 389, 278, 500, 500, 722, 500, 500, 444, 480, 200, 480, 541};
    static const char sin_tilde[65] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYPsaaaaaaaceeeeiiiidnooooo/ouuuuypy";
    if (fuente == BP_CAMPO_COUR) {
        size_t faltan = 0, milesimas = 0;
        for (size_t i = 0; i < n; i++) {
            faltan += s[i] == BP_CAMPO_FALTA;
            if (s[i] >= BP_CAMPO_ORIENTAL) milesimas += BP_CAMPO_ORIENTAL_ANCHO(s[i]) - 600u;
        }
        return 0.6 * (double)(n - faltan) + BP_CAMPO_RECUADRO / 1000.0 * (double)faltan + (double)(int64_t)milesimas / 1000.0;
    }
    const uint16_t *t = fuente == BP_CAMPO_TIMES ? times : helv;
    double w = 0.0;
    for (size_t i = 0; i < n; i++) {
        unsigned c = s[i];
        if (c == BP_CAMPO_FALTA) {
            w += BP_CAMPO_RECUADRO;
            continue;
        }
        if (c >= BP_CAMPO_ORIENTAL) {
            w += BP_CAMPO_ORIENTAL_ANCHO(c);
            continue;
        }
        if (c >= 256) {
            w += fuente == BP_CAMPO_TIMES ? bp_campo_letras[c - 256].times : bp_campo_letras[c - 256].helv;
            continue;
        }
        if (c == 0xA0) c = ' '; /* el espacio duro mide como el espacio */
        if (c >= 0xC0) c = (unsigned char)sin_tilde[c - 0xC0];
        w += c >= 32 && c < 127 ? (double)t[c - 32] : fuente == BP_CAMPO_TIMES ? 500.0 : 556.0;
    }
    return w / 1000.0;
}

/* La opción i de opt, si es un par de cadenas: su valor, y en *visto la que se ve. NULL si no. */
static const bp_val *bp_campo_par(bp_doc *doc, bp_arena *ar, const bp_val *opt, int i, const bp_val **visto) {
    const bp_val *o = bp_resolve(doc, ar, opt->u.arr.items[i]);
    if (!o || o->type != BP_VAL_ARRAY || o->u.arr.len < 2) return NULL;
    const bp_val *valor = bp_resolve(doc, ar, o->u.arr.items[0]);
    *visto = bp_resolve(doc, ar, o->u.arr.items[1]);
    return valor && valor->type == BP_VAL_STR && *visto && (*visto)->type == BP_VAL_STR ? valor : NULL;
}

/* Un impreso puede llevar miles de desplegables con la misma lista de miles de opciones, y recorrerla en cada uno cuesta campos por
 * opciones: a la segunda vez que se busca en una lista larga se le hace un índice. Y una lista puede ser de miles de referencias a los
 * mismos valores largos: pasado BP_CAMPO_COMPARADO, cada cadena larga de la página se lee una vez, se apunta a cuál es igual, y desde ahí
 * se comparan direcciones. Nada de esto cambia lo que se encuentra, solo lo que se tarda, y sin memoria se recorre la lista. */
enum { BP_CAMPO_LARGA = 64, BP_CAMPO_LISTAS = 256, BP_CAMPO_CORTA = 32 };
#define BP_CAMPO_COMPARADO ((size_t)1 << 20)

typedef struct bp_campo_valor { /* una cadena; si es larga, s es la primera de la página igual que ella */
    const char *s;
    size_t len;
    uint64_t huella;
} bp_campo_valor;

/* lugar, de mascara + 1 sitios: 1 + la primera opción de cada valor, y encima media huella suya; 0, vacío. NULL hasta que se hace. */
typedef struct bp_campo_indice {
    const bp_val *opt;
    uint32_t mascara;
    bool mal; /* no hubo memoria */
    uint64_t *lugar;
    struct bp_campo_indice *otro;
} bp_campo_indice;

typedef struct bp_campo_larga { /* leida: la dirección de una cadena, con lo que vale; NULL, la primera de su valor */
    uint64_t clave;
    const char *leida;
    bp_campo_valor v;
} bp_campo_larga;

struct bp_campo_listas {
    uint64_t semilla;
    bp_campo_indice *lista[BP_CAMPO_LISTAS];
    bp_campo_larga *larga; /* de sitios sitios, una potencia de dos, con n ocupados */
    size_t sitios, n;
};

static struct bp_campo_listas *bp_campo_listas_de(bp_anot_texto *t) {
    if (!t->listas && (t->listas = (struct bp_campo_listas *)bp_arena_alloc(t->arena, sizeof(*t->listas)))) {
        memset(t->listas, 0, sizeof(*t->listas));
        t->listas->semilla = (uint64_t)(uintptr_t)t->listas * 0x9E3779B97F4A7C15u;
    }
    return t->listas;
}

/* La semilla es de esta vez, y a y b, los factores, salen de ella pero no son sus mitades: con ellas, el primer producto solo dependería
 * de la cadena, y un PDF podría traer los choques hechos. */
static uint64_t bp_campo_huella(const char *s, size_t n, uint64_t semilla) {
    uint64_t k = (semilla ^ semilla >> 29) * 0xBF58476D1CE4E5B9u;
    k = (k ^ k >> 32) * 0x94D049BB133111EBu;
    const uint32_t a = (uint32_t)(k >> 32), b = (uint32_t)(k ^ k >> 31);
    uint64_t h = semilla ^ n;
    for (size_t i = 0; i < n; i += 8) {
        uint64_t p = 0;
        memcpy(&p, s + i, n - i < 8 ? n - i : 8);
        h ^= p;
        h = (h << 23 | h >> 41) + (uint64_t)((uint32_t)h ^ a) * ((uint32_t)(h >> 32) ^ b);
    }
    h = (h ^ h >> 32) * 0x9E3779B97F4A7C15u;
    return h ^ h >> 32;
}

/* El sitio de una cadena larga: por su dirección o, sin ella, por lo que dice. */
static bp_campo_larga *bp_campo_larga_en(const struct bp_campo_listas *l, uint64_t clave, const char *leida, const bp_campo_valor *v) {
    for (size_t i = (size_t)clave & (l->sitios - 1);; i = (i + 1) & (l->sitios - 1)) {
        bp_campo_larga *q = &l->larga[i];
        if (!q->v.s) return q;
        if (q->clave == clave && q->leida == leida && q->v.len == v->len && (leida || memcmp(q->v.s, v->s, v->len) == 0)) return q;
    }
}

static bool bp_campo_crecer(bp_arena *ar, struct bp_campo_listas *l) {
    const size_t sitios = l->sitios ? 2 * l->sitios : 256;
    bp_campo_larga *q = (bp_campo_larga *)bp_arena_alloc(ar, sitios * sizeof(*q));
    if (!q) return false;
    memset(q, 0, sitios * sizeof(*q));
    for (size_t k = 0; k < l->sitios; k++) {
        if (!l->larga[k].v.s) continue;
        size_t i = (size_t)l->larga[k].clave & (sitios - 1);
        while (q[i].v.s) i = (i + 1) & (sitios - 1);
        q[i] = l->larga[k];
    }
    l->larga = q;
    l->sitios = sitios;
    return true;
}

/* Qué cadena es v. false sin memoria. */
static bool bp_campo_cual(bp_arena *ar, struct bp_campo_listas *l, const bp_val *v, bp_campo_valor *o) {
    *o = (bp_campo_valor){.s = v->u.str.s, .len = v->u.str.len};
    if (o->len <= BP_CAMPO_CORTA) {
        o->huella = bp_campo_huella(o->s, o->len, l->semilla);
        return true;
    }
    if (2 * (l->n + 2) > l->sitios && !bp_campo_crecer(ar, l)) return false;
    const char *const leida = o->s;
    uint64_t clave = ((uint64_t)(uintptr_t)leida ^ l->semilla) * 0x9E3779B97F4A7C15u;
    clave ^= clave >> 32;
    bp_campo_larga *q = bp_campo_larga_en(l, clave, leida, o);
    if (!q->v.s) {
        o->huella = bp_campo_huella(o->s, o->len, l->semilla);
        q = bp_campo_larga_en(l, o->huella, NULL, o);
        if (!q->v.s) {
            *q = (bp_campo_larga){.clave = o->huella, .v = *o};
            l->n++;
        }
        const bp_campo_valor primera = q->v;
        q = bp_campo_larga_en(l, clave, leida, o); /* otra vez: puede haberse ocupado el sitio */
        *q = (bp_campo_larga){.clave = clave, .leida = leida, .v = primera};
        l->n++;
    }
    *o = q->v;
    return true;
}

static bool bp_campo_mismo(const bp_campo_valor *a, const bp_campo_valor *b) {
    return a->huella == b->huella && a->len == b->len &&
           (a->s == b->s || a->len == 0 || (a->len <= BP_CAMPO_CORTA && memcmp(a->s, b->s, a->len) == 0));
}

static bool bp_campo_iguales(bp_anot_texto *t, const bp_val *a, const bp_val *b) {
    const size_t n = a->u.str.len;
    if (n != b->u.str.len) return false;
    if (n == 0 || a->u.str.s == b->u.str.s) return true;
    if (n > BP_CAMPO_CORTA && t->comparado > BP_CAMPO_COMPARADO) {
        struct bp_campo_listas *l = bp_campo_listas_de(t);
        bp_campo_valor x, y;
        if (l && bp_campo_cual(t->arena, l, a, &x) && bp_campo_cual(t->arena, l, b, &y)) return bp_campo_mismo(&x, &y);
    }
    t->comparado += n;
    return memcmp(a->u.str.s, b->u.str.s, n) == 0;
}

/* El sitio de v en el índice: el de su primera opción, con lo que se ve en *visto, o uno vacío. NULL sin memoria. */
static uint64_t *bp_campo_sitio(bp_doc *doc, bp_arena *ar, struct bp_campo_listas *l, const bp_campo_indice *x, const bp_campo_valor *v,
                                const bp_val **visto) {
    uint32_t i = (uint32_t)v->huella & x->mascara;
    for (; x->lugar[i]; i = (i + 1u) & x->mascara) {
        if ((x->lugar[i] ^ v->huella) >> 32) continue;
        const bp_val *valor = bp_campo_par(doc, ar, x->opt, (int)((uint32_t)x->lugar[i] - 1u), visto);
        bp_campo_valor suyo;
        if (!valor || !bp_campo_cual(ar, l, valor, &suyo)) return NULL;
        if (bp_campo_mismo(&suyo, v)) break;
    }
    return &x->lugar[i];
}

static bool bp_campo_indice_hacer(bp_doc *doc, bp_arena *ar, struct bp_campo_listas *l, bp_campo_indice *x, int n) {
    uint32_t sitios = 2u * BP_CAMPO_LARGA;
    while (sitios < 2u * (uint32_t)n) sitios *= 2u;
    x->mascara = sitios - 1u;
    x->lugar = (uint64_t *)bp_arena_alloc(ar, sitios * sizeof(*x->lugar));
    if (!x->lugar) return false;
    memset(x->lugar, 0, sitios * sizeof(*x->lugar));
    for (int i = 0; i < n; i++) {
        const bp_val *visto, *valor = bp_campo_par(doc, ar, x->opt, i, &visto);
        if (!valor) continue;
        bp_campo_valor v;
        uint64_t *s = bp_campo_cual(ar, l, valor, &v) ? bp_campo_sitio(doc, ar, l, x, &v, &visto) : NULL;
        if (!s) return false;
        if (!*s) *s = (v.huella >> 32 << 32) | ((uint32_t)i + 1u);
    }
    return true;
}

/* El índice de las n primeras opciones de opt; NULL la primera vez que se pide, o sin memoria. */
static const bp_campo_indice *bp_campo_indice_de(bp_doc *doc, bp_anot_texto *t, const bp_val *opt, int n) {
    struct bp_campo_listas *l = bp_campo_listas_de(t);
    if (!l) return NULL;
    bp_campo_indice **lista = &l->lista[((uint64_t)(uintptr_t)opt * 0x9E3779B97F4A7C15u) >> 56], *x = *lista;
    while (x && x->opt != opt) x = x->otro;
    if (!x) {
        if ((x = (bp_campo_indice *)bp_arena_alloc(t->arena, sizeof(*x)))) {
            *x = (bp_campo_indice){.opt = opt, .otro = *lista};
            *lista = x;
        }
        return NULL;
    }
    if (!x->lugar && !x->mal) x->mal = !bp_campo_indice_hacer(doc, t->arena, l, x, n);
    return x->mal ? NULL : x;
}

/* El texto que enseña un campo de elección cuyo valor es v (ISO 32000-1, 12.7.4.4, tabla 231): si una opción de /Opt es un
 * par, su primer texto es el valor y el segundo es el que se ve. Con varias de ese valor, la que señale /I; sin ninguna,
 * el propio valor (un desplegable en el que se ha escrito). */
static const bp_val *bp_campo_opcion(bp_doc *doc, bp_anot_texto *t, const bp_val *an, const bp_val *v) {
    bp_arena *ar = t->arena;
    const bp_val *opt = bp_campo_heredado(doc, ar, an, "Opt"), *visto = NULL;
    if (!v || v->type != BP_VAL_STR || !opt || opt->type != BP_VAL_ARRAY) return v;
    const int n = opt->u.arr.len < 65536 ? opt->u.arr.len : 65536;
    const bp_val *ind = bp_campo_heredado(doc, ar, an, "I");
    const int64_t senalada =
        ind && ind->type == BP_VAL_ARRAY && ind->u.arr.len > 0 ? bp_val_int(bp_resolve(doc, ar, ind->u.arr.items[0]), -1) : -1;
    if (senalada >= 0 && senalada < n) {
        const bp_val *valor = bp_campo_par(doc, ar, opt, (int)senalada, &visto);
        if (valor && bp_campo_iguales(t, valor, v)) return visto;
    }
    const bp_campo_indice *x = n > BP_CAMPO_LARGA ? bp_campo_indice_de(doc, t, opt, n) : NULL;
    bp_campo_valor suyo;
    if (x && bp_campo_cual(ar, t->listas, v, &suyo)) {
        const uint64_t *s = bp_campo_sitio(doc, ar, t->listas, x, &suyo, &visto);
        if (s) return *s ? visto : v;
    }
    for (int i = 0; i < n; i++) {
        const bp_val *valor = bp_campo_par(doc, ar, opt, i, &visto);
        if (valor && bp_campo_iguales(t, valor, v)) return visto;
    }
    return v;
}

/* La tanda de bp_campo_letras en la que está c, desde 1; 0, WinAnsi; -1, BP_CAMPO_FALTA; -2, oriental. */
static int bp_campo_tanda(unsigned c) { return c >= BP_CAMPO_ORIENTAL ? -2 : c < 256 ? 0 : c == BP_CAMPO_FALTA ? -1 : 1 + (int)(c - 256) / BP_CAMPO_TANDA; }

/* Escribe n letras de s (bp_campo_anadir) con esa fuente y ese cuerpo, en tantas cadenas como cambios de codificación haya; las orientales, en
 * la fuente `oriental`. *puesta es la que está puesta en el contenido, y las que se usan se apuntan en *fuentes. */
static void bp_campo_cadena(bp_anot_texto *t, int fuente, int oriental, double cuerpo, const uint16_t *s, size_t n, int *puesta, unsigned *fuentes) {
    size_t i = 0;
    do {
        const int tanda = i < n ? bp_campo_tanda(s[i]) : 0;
        const int f = tanda == -2 ? oriental : tanda < 0 ? BP_CAMPO_ZADB : tanda ? BP_CAMPO_MAS + 3 * (tanda - 1) + fuente : fuente;
        const unsigned resta = tanda < 0 ? BP_CAMPO_FALTA - 'n' : tanda ? 256u + (unsigned)(tanda - 1) * BP_CAMPO_TANDA - BP_CAMPO_PRIMERO : 0;
        if (f != *puesta) bp_anot_poner(t, "/%s %.9g Tf ", bp_campo_nombre[f], cuerpo);
        *puesta = f;
        *fuentes |= 1u << f;
        if (tanda == -1) bp_anot_poner(t, "1 Tr %.9g w ", 0.06 * cuerpo);
        bp_anot_poner(t, tanda == -2 ? "<" : "(");
        for (; tanda == -2 && i < n && bp_campo_tanda(s[i]) == tanda; i++) bp_anot_poner(t, "%04x", (unsigned)s[i]);
        for (; tanda != -2 && i < n && bp_campo_tanda(s[i]) == tanda; i++) {
            const unsigned c = s[i] - resta;
            if (c == '(' || c == ')' || c == '\\') bp_anot_poner(t, "\\%c", (int)c);
            else if (c < 0x20 || c >= 0x7F) bp_anot_poner(t, "\\%03o", c);
            else bp_anot_poner(t, "%c", (int)c);
        }
        bp_anot_poner(t, tanda == -2 ? "> Tj " : tanda < 0 ? ") Tj 0 Tr " : ") Tj ");
    } while (i < n);
}

/* El número con que empieza s; false si s no es solo eso. */
static bool bp_campo_numero(const char *s, double *v) {
    const uint8_t *const p = (const uint8_t *)s, *const fin = p + strlen(s);
    bool cifras = false;
    return bp_leer_numero(p, fin, v, &cifras) == fin && cifras;
}

/* De /DA: la fuente (por su nombre), el cuerpo (0: automático) y, en color, los operandos y el operador del color de
 * relleno (g, rg o k), ya escritos; "0 g " si no lo dice. */
static void bp_campo_da(const bp_val *da, int *fuente, double *cuerpo, char *color, size_t cap) {
    *fuente = BP_CAMPO_HELV;
    *cuerpo = 0.0;
    snprintf(color, cap, "0 g ");
    if (!da || da->type != BP_VAL_STR || !da->u.str.s) return;
    const char *s = da->u.str.s;
    const size_t n = da->u.str.len < 512 ? da->u.str.len : 512;
    char tok[6][40];
    int nt = 0;
    for (size_t i = 0; i < n;) {
        while (i < n && (s[i] == ' ' || s[i] == '\t' || s[i] == '\f' || s[i] == '\r' || s[i] == '\n' || s[i] == '\0')) i++;
        size_t j = i;
        while (j < n && s[j] != ' ' && s[j] != '\t' && s[j] != '\f' && s[j] != '\r' && s[j] != '\n' && s[j] != '\0') j++;
        if (j == i) break;
        if (nt == 6) {
            memmove(tok[0], tok[1], sizeof(tok[0]) * 5);
            nt = 5;
        }
        const size_t l = j - i < sizeof(tok[0]) - 1 ? j - i : sizeof(tok[0]) - 1;
        memcpy(tok[nt], s + i, l);
        tok[nt][l] = '\0';
        nt++;
        i = j;
        const char *op = tok[nt - 1];
        const int pide = strcmp(op, "g") == 0 ? 1 : strcmp(op, "rg") == 0 ? 3 : strcmp(op, "k") == 0 ? 4 : 0;
        if (strcmp(op, "Tf") == 0 && nt >= 3) {
            const char *f = tok[nt - 3];
            double c;
            (void)bp_campo_numero(tok[nt - 2], &c);
            *cuerpo = c > 0.0 && c <= 1000.0 ? c : 0.0;
            *fuente = strstr(f, "Cour") ? BP_CAMPO_COUR : (strstr(f, "TiRo") || strstr(f, "Times") || strstr(f, "Serif")) ? BP_CAMPO_TIMES : BP_CAMPO_HELV;
        } else if (pide && nt > pide) {
            double v[4];
            bool bien = true;
            for (int k = 0; k < pide; k++) {
                if (!bp_campo_numero(tok[nt - 1 - pide + k], &v[k]) || !(v[k] >= 0.0) || !(v[k] <= 1.0)) bien = false;
            }
            if (bien && pide == 1) snprintf(color, cap, "%.6g g ", v[0]);
            else if (bien && pide == 3) snprintf(color, cap, "%.6g %.6g %.6g rg ", v[0], v[1], v[2]);
            else if (bien) snprintf(color, cap, "%.6g %.6g %.6g %.6g k ", v[0], v[1], v[2], v[3]);
            (void)bp_con_punto(color, (int)strlen(color));
        }
    }
}

/* La escritura que dice un idioma (14.9.2.2), o -1. */
static int bp_campo_idioma(const bp_val *l) {
    if (!l || l->type != BP_VAL_STR || l->u.str.len < 2) return -1;
    char s[12] = "";
    for (size_t i = 0; i < l->u.str.len && i + 1 < sizeof(s); i++) s[i] = (char)(l->u.str.s[i] | 0x20); /* el guion se queda como está */
    if (strncmp(s, "ja", 2) == 0) return BP_SCRIPT_JAPANESE;
    if (strncmp(s, "ko", 2) == 0) return BP_SCRIPT_KOREAN;
    if (strncmp(s, "zh", 2) != 0) return -1;
    return strstr(s, "hant") || strstr(s, "tw") || strstr(s, "hk") || strstr(s, "mo") ? BP_SCRIPT_CHINESE_TRADITIONAL : BP_SCRIPT_CHINESE_SIMPLIFIED;
}

/* La fuente para las letras orientales de txt. Su escritura la da el silabario; si no hay, la colección de la fuente de /DA o el idioma del
 * documento, y si tampoco, chino simplificado. Con serifa, si la de /DA es una Times. Si alguna letra no está en ninguna parte,
 * con entero el campo se queda sin texto (*n a 0); si no, BP_CAMPO_FALTA en su sitio. */
static int bp_campo_que_oriental(bp_doc *doc, bp_arena *ar, const bp_val *an, uint16_t *txt, size_t *n, bool entero) {
    int escritura = -1;
    for (size_t i = 0; i < *n && escritura < 0; i++) {
        if ((txt[i] >= 0x3041 && txt[i] <= 0x30FA) || (txt[i] >= 0xFF66 && txt[i] <= 0xFF9D)) escritura = BP_SCRIPT_JAPANESE;
        else if ((txt[i] >= 0xAC00 && txt[i] <= 0xD7A3) || (txt[i] >= 0x1100 && txt[i] <= 0x11FF) || (txt[i] >= 0x3131 && txt[i] <= 0x318E)) escritura = BP_SCRIPT_KOREAN;
    }
    const bp_val *cat = doc->root_obj_num > 0 ? bp_load_obj(doc, ar, doc->root_obj_num) : NULL;
    if (cat && cat->type != BP_VAL_DICT) cat = NULL;
    const bp_val *af = cat ? bp_dict_get_resolved(doc, ar, cat, "AcroForm") : NULL, *da = bp_campo_heredado(doc, ar, an, "DA");
    if (af && af->type != BP_VAL_DICT) af = NULL;
    if (!da && af) da = bp_dict_get_resolved(doc, ar, af, "DA");
    char nombre[64] = "";
    if (da && da->type == BP_VAL_STR) { /* lo que sigue a la última barra */
        size_t b = da->u.str.len, k = 0;
        while (b > 0 && da->u.str.s[b - 1] != '/') b--;
        for (; b > 0 && b + k < da->u.str.len && k + 1 < sizeof(nombre) && (uint8_t)da->u.str.s[b + k] > ' '; k++) nombre[k] = da->u.str.s[b + k];
        nombre[k] = '\0';
    }
    if (escritura < 0 && af && nombre[0]) {
        static const char *const orden[] = {"Japan1", "GB1", "CNS1", "Korea1"};
        const bp_val *f = bp_dict_get_resolved(doc, ar, bp_dict_get_resolved(doc, ar, bp_dict_get_resolved(doc, ar, af, "DR"), "Font"), nombre);
        const bp_val *h = bp_dict_get_resolved(doc, ar, f, "DescendantFonts");
        if (h && h->type == BP_VAL_ARRAY && h->u.arr.len > 0) h = bp_resolve(doc, ar, h->u.arr.items[0]);
        const bp_val *o = bp_dict_get_resolved(doc, ar, bp_dict_get_resolved(doc, ar, h, "CIDSystemInfo"), "Ordering");
        for (int k = 0; k < 4 && o && o->type == BP_VAL_STR; k++)
            if (o->u.str.len == strlen(orden[k]) && memcmp(o->u.str.s, orden[k], o->u.str.len) == 0) escritura = k;
    }
    if (escritura < 0 && cat) escritura = bp_campo_idioma(bp_dict_get_resolved(doc, ar, cat, "Lang"));
    /* si no lo dice nadie: letras muy corrientes que el chino simplificado escribe de otra forma, 們這個來說時會國為學對發過後還與經開關見長問無現實點電話機車門東語讀書寫愛讓體種應當顯臺灣 */
    static const uint16_t tradicional[] = {
        0x5011, 0x9019, 0x500B, 0x4F86, 0x8AAA, 0x6642, 0x6703, 0x570B, 0x70BA, 0x5B78, 0x5C0D, 0x767C, 0x904E, 0x5F8C, 0x9084, 0x8207, 0x7D93, 0x958B,
        0x95DC, 0x898B, 0x9577, 0x554F, 0x7121, 0x73FE, 0x5BE6, 0x9EDE, 0x96FB, 0x8A71, 0x6A5F, 0x8ECA, 0x9580, 0x6771, 0x8A9E, 0x8B80, 0x66F8, 0x5BEB,
        0x611B, 0x8B93, 0x9AD4, 0x7A2E, 0x61C9, 0x7576, 0x986F, 0x81FA, 0x7063};
    for (size_t i = 0; i < *n && escritura < 0; i++)
        for (size_t k = 0; k < sizeof(tradicional) / sizeof(tradicional[0]); k++)
            if (txt[i] == tradicional[k]) escritura = BP_SCRIPT_CHINESE_TRADITIONAL;
    if (escritura < 0) escritura = BP_SCRIPT_CHINESE_SIMPLIFIED;
    int fuente;
    double cuerpo;
    char color[96];
    bp_campo_da(da, &fuente, &cuerpo, color, sizeof(color));
    const bool serifa = fuente == BP_CAMPO_TIMES;
    for (size_t i = 0; i < *n; i++) {
        if (txt[i] < BP_CAMPO_ORIENTAL || bp_kf_tiene(doc, escritura, serifa ? BP_FONT_SERIF : 0, txt[i])) continue;
        if (entero) *n = 0;
        else txt[i] = BP_CAMPO_FALTA;
    }
    return BP_CAMPO_ASIA + 2 * escritura + serifa;
}

/* ¿Puede empezar un renglón con esta letra oriental? No, si es un signo que cierra. */
static bool bp_campo_empieza(unsigned c) {
    static const uint16_t no[] = {0x3001, 0x3002, 0x3009, 0x300B, 0x300D, 0x300F, 0x3011, 0x3015, 0x30FC, 0xFF01, 0xFF09, 0xFF0C, 0xFF0E, 0xFF1A, 0xFF1B, 0xFF1F, 0xFF3D, 0xFF5D};
    for (size_t i = 0; i < sizeof(no) / sizeof(no[0]); i++)
        if (no[i] == c) return false;
    return c >= BP_CAMPO_ORIENTAL;
}

/* El giro de /MK /R (12.5.6.19, tabla 189): en contra de las agujas y de 90 en 90 grados; otro valor no es un giro. Escribe la matriz que
 * lleva a r la caja [0 0 ancho alto] en la que se ve derecho lo escrito y la deja en caja, que es lo que devuelve; sin giro, r. */
static const double *bp_campo_girar(bp_anot_texto *t, int64_t grados, const double r[4], double caja[4]) {
    const int cuartos = grados % 90 ? 0 : (int)((grados / 90 % 4 + 4) % 4);
    if (cuartos == 0) return r;
    const double ancho = r[2] - r[0], alto = r[3] - r[1];
    if (cuartos == 1) bp_anot_poner(t, "0 1 -1 0 %.9g %.9g cm ", r[2], r[1]);
    else if (cuartos == 2) bp_anot_poner(t, "-1 0 0 -1 %.9g %.9g cm ", r[2], r[3]);
    else bp_anot_poner(t, "0 -1 1 0 %.9g %.9g cm ", r[0], r[3]);
    caja[0] = caja[1] = 0.0;
    caja[2] = cuartos & 1 ? alto : ancho;
    caja[3] = cuartos & 1 ? ancho : alto;
    return caja;
}

/* Escribe el dibujo del campo an (un Widget sin /AP /N o, con libre, una FreeText), de rectángulo r (en orden); en *fuentes, las que usa. false
 * si no hay qué pintar. */
static bool bp_anot_campo(bp_doc *doc, bp_anot_texto *t, const bp_val *an, const double r[4], unsigned *fuentes, bool libre) {
    bp_arena *ar = t->arena;
    double ancho = r[2] - r[0], alto = r[3] - r[1];
    if (!(ancho > 0.5) || !(alto > 0.5) || !(ancho <= 1e6) || !(alto <= 1e6)) return false;
    const bp_val *ft = bp_campo_heredado(doc, ar, an, "FT");
    const bool texto = libre || bp_val_is_name(ft, "Tx"), eleccion = !libre && bp_val_is_name(ft, "Ch"), boton = !libre && bp_val_is_name(ft, "Btn");
    if (!texto && !eleccion && !boton) return false;
    const int64_t ff = libre ? 4096 : bp_val_int(bp_campo_heredado(doc, ar, an, "Ff"), 0);
    const bp_val *mk = libre ? NULL : bp_dict_get_resolved(doc, ar, an, "MK");
    if (mk && mk->type != BP_VAL_DICT) mk = NULL;
    bool algo = false;

    /* fondo y borde de /MK */
    double bw = 0.0;
    if (mk) {
        if (bp_anot_color(doc, t, mk, "BG", false)) {
            bp_anot_poner(t, "%.9g %.9g %.9g %.9g re f ", r[0], r[1], ancho, alto);
            algo = true;
        }
        const size_t antes = t->n;
        if (bp_anot_color(doc, t, mk, "BC", true)) {
            bw = bp_anot_borde(doc, t, an);
            if (bw > 0.0 && 2.0 * bw < ancho && 2.0 * bw < alto) {
                bp_anot_poner(t, "%.9g %.9g %.9g %.9g re S [] 0 d ", r[0] + 0.5 * bw, r[1] + 0.5 * bw, ancho - bw, alto - bw);
                algo = true;
            } else {
                t->n = antes;
                bw = 0.0;
            }
        }
    }

    if (libre) { /* FreeText (12.5.6.6): /C es el fondo, y el borde va en negro con el grueso de /BS o /Border */
        if (bp_anot_color(doc, t, an, "C", false)) {
            bp_anot_poner(t, "%.9g %.9g %.9g %.9g re f ", r[0], r[1], ancho, alto);
            algo = true;
        }
        const size_t antes = t->n;
        bp_anot_poner(t, "0 G ");
        bw = bp_anot_borde(doc, t, an);
        if (bw > 0.0 && 2.0 * bw < ancho && 2.0 * bw < alto) {
            bp_anot_poner(t, "%.9g %.9g %.9g %.9g re S [] 0 d ", r[0] + 0.5 * bw, r[1] + 0.5 * bw, ancho - bw, alto - bw);
            algo = true;
        } else {
            t->n = antes;
            bw = 0.0;
        }
    }

    /* lo que hay que escribir. /DA y /Q se buscan después, y solo si hay algo: en un impreso en blanco, con cientos de
     * campos vacíos, no se lee el catálogo ni una vez */
    uint16_t txt[BP_CAMPO_TEXTO];
    size_t n = 0;
    bool varias = false, peine = false, marca = false, pulsador = false;
    int64_t tope = 0;
    if (boton) {
        const bool radio = (ff & 32768) != 0;
        const bp_val *ca = mk ? bp_dict_get_resolved(doc, ar, mk, "CA") : NULL;
        pulsador = (ff & 65536) != 0;
        if (pulsador) {
            n = bp_campo_leer(ca, txt, BP_CAMPO_TEXTO, false);
        } else {
            const bp_val *as = bp_dict_get_resolved(doc, ar, an, "AS");
            const bp_val *v = bp_campo_heredado(doc, ar, an, "V");
            const bool marcada = as && as->type == BP_VAL_NAME ? !bp_val_is_name(as, "Off")
                                                               : !radio && v && v->type == BP_VAL_NAME && !bp_val_is_name(v, "Off");
            if (!marcada) return algo;
            if (bp_campo_leer(ca, txt, 1, true) == 0 || txt[0] >= 256) txt[0] = radio ? 'l' : '4';
            n = 1;
            marca = true;
        }
    } else {
        const bp_val *v = libre ? bp_dict_get_resolved(doc, ar, an, "Contents") : bp_campo_heredado(doc, ar, an, "V");
        if (v && v->type == BP_VAL_ARRAY && v->u.arr.len > 0) v = bp_resolve(doc, ar, v->u.arr.items[0]);
        if (eleccion) v = bp_campo_opcion(doc, t, an, v);
        n = bp_campo_leer(v, txt, BP_CAMPO_TEXTO, !libre && !(texto && (ff & 8192)));
        varias = texto && (ff & 4096) != 0;
        tope = bp_val_int(bp_campo_heredado(doc, ar, an, "MaxLen"), 0);
        peine = texto && (ff & 16777216) != 0 && !varias && !(ff & 8192) && tope > 0 && tope <= 1024;
        if (texto && (ff & 8192))
            for (size_t i = 0; i < n; i++) txt[i] = '*';
    }
    size_t orientales = 0;
    while (orientales < n && txt[orientales] < BP_CAMPO_ORIENTAL) orientales++;
    const int oriental = orientales < n ? bp_campo_que_oriental(doc, ar, an, txt, &n, !libre && !pulsador) : 0;
    if (!varias) { /* en una línea, los saltos son espacios */
        for (size_t i = 0; i < n; i++)
            if (txt[i] == '\n' || txt[i] == '\r') txt[i] = ' ';
        while (n > 0 && txt[n - 1] == ' ') n--;
    }
    if (n > 0 && t->sin_valores && !libre && !pulsador) { /* bp_hide_field_values */
        t->callado = true;
        return algo;
    }
    if (n == 0) return algo;

    double girada[4];
    r = bp_campo_girar(t, mk ? bp_val_int(bp_dict_get_resolved(doc, ar, mk, "R"), 0) : 0, r, girada);
    ancho = r[2] - r[0];
    alto = r[3] - r[1];

    int fuente;
    double cuerpo;
    char relleno[96], trazo[96] = "", color[192];
    const bp_val *da = bp_campo_heredado(doc, ar, an, "DA");
    const bp_val *q = bp_campo_heredado(doc, ar, an, "Q");
    if (!da || !q) { /* los del formulario entero */
        const bp_val *cat = doc->root_obj_num > 0 ? bp_load_obj(doc, ar, doc->root_obj_num) : NULL;
        const bp_val *af = cat && cat->type == BP_VAL_DICT ? bp_dict_get_resolved(doc, ar, cat, "AcroForm") : NULL;
        if (af && af->type == BP_VAL_DICT) {
            if (!da) da = bp_dict_get_resolved(doc, ar, af, "DA");
            if (!q) q = bp_dict_get_resolved(doc, ar, af, "Q");
        }
    }
    bp_campo_da(da, &fuente, &cuerpo, relleno, sizeof(relleno));
    size_t falta = 0;
    while (falta < n && txt[falta] != BP_CAMPO_FALTA) falta++;
    if (falta < n) /* para los recuadros, el mismo color en el trazo */
        for (size_t i = 0; i < sizeof(trazo) && relleno[i]; i++) trazo[i] = (char)(relleno[i] >= 'f' && relleno[i] <= 'z' ? relleno[i] - 32 : relleno[i]);
    snprintf(color, sizeof(color), "%s%s", relleno, trazo);
    const int alinea = pulsador ? 1 : (int)bp_val_int(q, 0);
    if (marca) { /* la marca de una casilla, centrada y a la medida de la caja */
        const double lado = (ancho < alto ? ancho : alto) - 2.0 * bw;
        const double c = cuerpo > 0.0 ? cuerpo : 0.8 * lado;
        if (!(c > 0.0)) return algo;
        bp_anot_poner(t, "BT /%s %.9g Tf %s%.9g %.9g Td ", bp_campo_nombre[BP_CAMPO_ZADB], c, color, r[0] + 0.5 * ancho - 0.4 * c,
                      r[1] + 0.5 * alto - 0.35 * c);
        int puesta = BP_CAMPO_ZADB;
        bp_campo_cadena(t, BP_CAMPO_ZADB, BP_CAMPO_ZADB, c, txt, 1, &puesta, fuentes);
        bp_anot_poner(t, "ET");
        return true;
    }

    int puesta = fuente;
    const double margen = bw + 2.0, hueco = ancho - 2.0 * margen;
    if (!(hueco > 0.0)) return algo;
    bp_anot_poner(t, "%.9g %.9g %.9g %.9g re W n BT ", r[0] + bw, r[1] + bw, ancho - 2.0 * bw, alto - 2.0 * bw);
    if (varias) {
        const double c = cuerpo > 0.0 ? cuerpo : 12.0, salto = 1.15 * c;
        bp_anot_poner(t, "/%s %.9g Tf %s", bp_campo_nombre[fuente], c, color);
        double y = r[3] - margen - c;
        size_t i = 0;
        for (int lineas = 0; i < n && lineas < BP_CAMPO_LINEAS && y > r[1] - salto; lineas++) {
            /* hasta el salto, o hasta el último espacio que cabe */
            size_t j = i, corte = 0, tras = 0; /* dónde se corta y dónde empieza el siguiente: tras el espacio, o en una letra oriental */
            double w = 0.0;
            while (j < n && txt[j] != '\n' && txt[j] != '\r') {
                w += bp_campo_ancho(fuente, txt + j, 1) * c;
                if (w > hueco && j > i) break;
                if (txt[j] == ' ') corte = j, tras = j + 1;
                else if (j > i && bp_campo_empieza(txt[j]) && corte != j) corte = tras = j;
                j++;
            }
            size_t fin = j, sigue = j;
            if (j < n && (txt[j] == '\n' || txt[j] == '\r')) sigue = j + 1 + (size_t)(txt[j] == '\r' && j + 1 < n && txt[j + 1] == '\n');
            else if (j < n && corte > i) fin = corte, sigue = tras;
            const double lw = bp_campo_ancho(fuente, txt + i, fin - i) * c;
            const double x = alinea == 1 ? r[0] + 0.5 * (ancho - lw) : alinea == 2 ? r[2] - margen - lw : r[0] + margen;
            bp_anot_poner(t, "1 0 0 1 %.9g %.9g Tm ", x, y);
            bp_campo_cadena(t, fuente, oriental, c, txt + i, fin - i, &puesta, fuentes);
            i = sigue;
            y -= salto;
        }
    } else {
        double c = cuerpo;
        const double w1 = bp_campo_ancho(fuente, txt, n);
        if (!(c > 0.0)) { /* automático: al alto de la caja y, si no cabe, al ancho */
            c = (alto - 2.0 * bw - 4.0) / 1.35;
            if (!peine && w1 > 0.0 && w1 * c > hueco) c = hueco / w1;
            c = bp_clampd(c, 4.0, 144.0);
        }
        const double y = r[1] + 0.5 * alto - 0.35 * c;
        bp_anot_poner(t, "/%s %.9g Tf %s", bp_campo_nombre[fuente], c, color);
        if (peine) { /* cada letra, en el centro de su casilla */
            const double casilla = ancho / (double)tope;
            for (size_t i = 0; i < n && (int64_t)i < tope; i++) {
                const double lw = bp_campo_ancho(fuente, txt + i, 1) * c;
                bp_anot_poner(t, "1 0 0 1 %.9g %.9g Tm ", r[0] + ((double)i + 0.5) * casilla - 0.5 * lw, y);
                bp_campo_cadena(t, fuente, oriental, c, txt + i, 1, &puesta, fuentes);
            }
        } else {
            const double lw = w1 * c;
            const double x = alinea == 1 ? r[0] + 0.5 * (ancho - lw) : alinea == 2 ? r[2] - margen - lw : r[0] + margen;
            bp_anot_poner(t, "%.9g %.9g Td ", x, y);
            bp_campo_cadena(t, fuente, oriental, c, txt, n, &puesta, fuentes);
        }
    }
    bp_anot_poner(t, "ET");
    return true;
}

/* La codificación de una tanda de bp_campo_letras, por sus nombres; NULL sin memoria. */
static bp_val *bp_campo_codificacion(bp_arena *arena, int tanda) {
    const int desde = tanda * BP_CAMPO_TANDA, n = BP_CAMPO_LETRAS - desde < BP_CAMPO_TANDA ? BP_CAMPO_LETRAS - desde : BP_CAMPO_TANDA;
    bp_val *v = (bp_val *)bp_arena_alloc(arena, (size_t)(n + 3) * sizeof(bp_val));
    bp_val **de = (bp_val **)bp_arena_alloc(arena, (size_t)(n + 1) * sizeof(bp_val *));
    bp_dict_kv *kv = (bp_dict_kv *)bp_arena_alloc(arena, sizeof(bp_dict_kv));
    if (!v || !de || !kv) return NULL;
    memset(v, 0, (size_t)(n + 3) * sizeof(bp_val));
    v[0] = (bp_val){.type = BP_VAL_INT, .u.i = BP_CAMPO_PRIMERO};
    de[0] = &v[0];
    for (int i = 0; i < n; i++) {
        const char *const s = bp_campo_letras[desde + i].nombre;
        v[i + 1] = (bp_val){.type = BP_VAL_NAME, .u.str = {s, strlen(s)}};
        de[i + 1] = &v[i + 1];
    }
    v[n + 1].type = BP_VAL_ARRAY;
    v[n + 1].u.arr.items = de;
    v[n + 1].u.arr.len = v[n + 1].u.arr.cap = n + 1;
    kv[0] = (bp_dict_kv){"Differences", &v[n + 1]};
    v[n + 2].type = BP_VAL_DICT;
    v[n + 2].u.dict.kvs = kv;
    v[n + 2].u.dict.len = v[n + 2].u.dict.cap = 1;
    return &v[n + 2];
}

static bp_val *bp_campo_dic(bp_arena *arena, const bp_dict_kv *kv, int n) {
    bp_dict_kv *k = (bp_dict_kv *)bp_arena_alloc(arena, (size_t)n * sizeof(*k));
    bp_val *v = (bp_val *)bp_arena_alloc(arena, sizeof(*v));
    if (!k || !v) return NULL;
    memcpy(k, kv, (size_t)n * sizeof(*k));
    *v = (bp_val){.type = BP_VAL_DICT, .u.dict = {.kvs = k, .len = n, .cap = n}};
    return v;
}

/* Una compuesta sin incrustar en la que cada código es su Unicode, de la colección de esa escritura. */
static bp_val *bp_campo_fuente_oriental(bp_arena *arena, int escritura, bool serifa) {
    static const char *const orden[] = {"Japan1", "GB1", "CNS1", "Korea1"};
    static const int media[] = {0xFF61, 0xFFDC, 500};
    enum { FUENTE, TIPO0, CID, IDENTIDAD, BASE, ADOBE, ORDEN, SUPLEMENTO, DW, W, HIJAS, N };
    const char *const base = serifa ? "Song" : "Gothic";
    bp_val *v = (bp_val *)bp_arena_alloc(arena, N * sizeof(bp_val));
    bp_val **p = (bp_val **)bp_arena_alloc(arena, 4 * sizeof(*p));
    bp_val *n = (bp_val *)bp_arena_alloc(arena, 3 * sizeof(*n));
    if (!v || !p || !n) return NULL;
    memset(v, 0, N * sizeof(bp_val));
    for (int i = 0; i < 3; i++) {
        n[i] = (bp_val){.type = BP_VAL_INT, .u.i = media[i]};
        p[i] = &n[i];
    }
    v[FUENTE] = (bp_val){.type = BP_VAL_NAME, .u.str = {"Font", 4}};
    v[TIPO0] = (bp_val){.type = BP_VAL_NAME, .u.str = {"Type0", 5}};
    v[CID] = (bp_val){.type = BP_VAL_NAME, .u.str = {"CIDFontType0", 12}};
    v[IDENTIDAD] = (bp_val){.type = BP_VAL_NAME, .u.str = {"Identity-H", 10}};
    v[BASE] = (bp_val){.type = BP_VAL_NAME, .u.str = {base, strlen(base)}};
    v[ADOBE] = (bp_val){.type = BP_VAL_STR, .u.str = {"Adobe", 5}};
    v[ORDEN] = (bp_val){.type = BP_VAL_STR, .u.str = {orden[escritura], strlen(orden[escritura])}};
    v[SUPLEMENTO] = (bp_val){.type = BP_VAL_INT, .u.i = 0};
    v[DW] = (bp_val){.type = BP_VAL_INT, .u.i = 1000};
    v[W] = (bp_val){.type = BP_VAL_ARRAY, .u.arr = {.items = p, .len = 3, .cap = 3}};
    bp_val *const info = bp_campo_dic(arena, (const bp_dict_kv[]){{"Registry", &v[ADOBE]}, {"Ordering", &v[ORDEN]}, {"Supplement", &v[SUPLEMENTO]}}, 3);
    if (!info) return NULL;
    p[3] = bp_campo_dic(arena, (const bp_dict_kv[]){{"Type", &v[FUENTE]}, {"Subtype", &v[CID]}, {"BaseFont", &v[BASE]}, {"CIDSystemInfo", info}, {"DW", &v[DW]}, {"W", &v[W]}}, 6);
    if (!p[3]) return NULL;
    v[HIJAS] = (bp_val){.type = BP_VAL_ARRAY, .u.arr = {.items = p + 3, .len = 1, .cap = 1}};
    return bp_campo_dic(arena, (const bp_dict_kv[]){{"Type", &v[FUENTE]}, {"Subtype", &v[TIPO0]}, {"BaseFont", &v[BASE]}, {"Encoding", &v[IDENTIDAD]}, {"DescendantFonts", &v[HIJAS]}, {"ToUnicode", &v[IDENTIDAD]}}, 6);
}

/* El diccionario de una de las fuentes de bp_anot_campo; NULL sin memoria. */
static bp_val *bp_campo_fuente(bp_arena *arena, int fuente) {
    if (fuente >= BP_CAMPO_ASIA) return bp_campo_fuente_oriental(arena, (fuente - BP_CAMPO_ASIA) / 2, (fuente - BP_CAMPO_ASIA) % 2);
    const char *const base = bp_campo_base[fuente < BP_CAMPO_MAS ? fuente : (fuente - BP_CAMPO_MAS) % 3];
    const bool simbolos = fuente == BP_CAMPO_ZADB;
    const int n = simbolos ? 3 : 4;
    bp_dict_kv *kv = (bp_dict_kv *)bp_arena_alloc(arena, 4 * sizeof(bp_dict_kv));
    bp_val *v = (bp_val *)bp_arena_alloc(arena, 5 * sizeof(bp_val));
    if (!kv || !v) return NULL;
    memset(v, 0, 5 * sizeof(bp_val));
    v[0] = (bp_val){.type = BP_VAL_NAME, .u.str = {"Font", 4}};
    v[1] = (bp_val){.type = BP_VAL_NAME, .u.str = {"Type1", 5}};
    v[2] = (bp_val){.type = BP_VAL_NAME, .u.str = {base, strlen(base)}};
    v[3] = (bp_val){.type = BP_VAL_NAME, .u.str = {"WinAnsiEncoding", 15}};
    kv[0] = (bp_dict_kv){"Type", &v[0]};
    kv[1] = (bp_dict_kv){"Subtype", &v[1]};
    kv[2] = (bp_dict_kv){"BaseFont", &v[2]};
    kv[3] = (bp_dict_kv){"Encoding", fuente < BP_CAMPO_MAS ? &v[3] : bp_campo_codificacion(arena, (fuente - BP_CAMPO_MAS) / 3)};
    if (!kv[3].val) return NULL;
    v[4].type = BP_VAL_DICT;
    v[4].u.dict.kvs = kv;
    v[4].u.dict.len = n;
    v[4].u.dict.cap = 4;
    return &v[4];
}
