/* SPDX-License-Identifier: AGPL-3.0-only */
/* Anotaciones de dibujo que no traen apariencia (ISO 32000-1, 12.5.6.7 a 12.5.6.10 y 12.5.6.13): la hace quien las
 * enseña, con las entradas del diccionario. Kripta Studios. Lo incluye kripta_anotaciones.inc.
 *
 * bp_anot_dibujar escribe, en el espacio de usuario de la página, el contenido de una de Square, Circle, Line, Polygon,
 * PolyLine, Ink, Highlight, Underline, StrikeOut y Squiggly: borde de /BS o /Border (1 si faltan) con el color /C, interior
 * /IC, puntas /LE y la opacidad /CA. Sin /C no hay color con que trazar, y no se traza. La norma no fija el tamaño de las
 * puntas ni el grueso de los subrayados: van en proporción a la línea y al texto. Un borde de nube (/BE) se queda liso, y
 * el rótulo de una línea (/Cap) no se escribe. */

#include <stdarg.h>

#define BP_ANOT_PUNTOS 65536           /* de una anotación; las que tienen más no se dibujan */
#define BP_ANOT_TEXTO ((size_t)1 << 24) /* de las apariencias de una página */
#define BP_ANOT_DIBUJO ((size_t)1 << 21) /* de ese texto, lo que escriben entre todas las dibujadas */
#define BP_ANOT_NUMEROS ((int64_t)1 << 18) /* que leen entre todas; al llegar a uno de los dos, no se dibujan más */

typedef struct bp_anot_texto {
    bp_arena *arena;
    char *b;
    size_t n, cap;
    bool mal; /* sin memoria, o demasiado largo */
    size_t tope;     /* mientras se dibuja una, hasta dónde puede llegar n; 0: sin él */
    size_t dibujado; /* lo que han escrito las dibujadas */
    int64_t numeros; /* y lo que han leído */
    bool agotado;
    struct bp_campo_listas *listas; /* lo apuntado de las /Opt de la página (kripta_anot_campos.inc), o NULL */
    size_t comparado; /* bytes de sus valores ya comparados */
    bool sin_valores, callado; /* no se escriben los valores de los campos, y alguno se ha dejado sin escribir */
} bp_anot_texto;

static __attribute__((format(printf, 2, 3))) void bp_anot_poner(bp_anot_texto *t, const char *fmt, ...) {
    if (t->mal) return;
    if (t->tope && t->n > t->tope) {
        t->mal = true;
        return;
    }
    if (t->n + 256 > t->cap) {
        const size_t cap = t->cap ? t->cap * 2 : 1024;
        char *b = cap <= BP_ANOT_TEXTO ? (char *)bp_arena_alloc(t->arena, cap) : NULL;
        if (!b) {
            t->mal = true;
            return;
        }
        if (t->n) memcpy(b, t->b, t->n);
        t->b = b;
        t->cap = cap;
    }
    va_list ap;
    va_start(ap, fmt);
    int w = vsnprintf(t->b + t->n, t->cap - t->n, fmt, ap);
    va_end(ap);
    if (w > 0 && (size_t)w < t->cap - t->n && strstr(fmt, "%.")) w = bp_con_punto(t->b + t->n, w); /* el texto de un campo va sin números */
    if (w < 0 || (size_t)w >= t->cap - t->n) t->mal = true;
    else t->n += (size_t)w;
}

static bool bp_anot_cobrar(bp_anot_texto *t, int n) {
    t->numeros += n;
    if (t->numeros > BP_ANOT_NUMEROS) t->agotado = true;
    return !t->agotado;
}

/* Los números de la matriz v en p, a lo sumo tope; cuántos, o -1 si no es una matriz de números razonables. */
static int bp_anot_numeros(bp_doc *doc, bp_arena *arena, const bp_val *v, double *p, int tope) {
    if (!v || v->type != BP_VAL_ARRAY || v->u.arr.len > tope) return -1;
    for (int i = 0; i < v->u.arr.len; i++) {
        const bp_val *e = bp_resolve(doc, arena, v->u.arr.items[i]);
        p[i] = bp_val_num(e, 1e300);
        if (!(fabs(p[i]) <= 1e9)) return -1;
    }
    return v->u.arr.len;
}

/* Pone el color de la entrada clave de an; false si no tiene. */
static bool bp_anot_color(bp_doc *doc, bp_anot_texto *t, const bp_val *an, const char *clave, bool trazo) {
    double c[4];
    const int n = bp_anot_numeros(doc, t->arena, bp_dict_get_resolved(doc, t->arena, an, clave), c, 4);
    if (n == 1) bp_anot_poner(t, "%.6g %s ", c[0], trazo ? "G" : "g");
    else if (n == 3) bp_anot_poner(t, "%.6g %.6g %.6g %s ", c[0], c[1], c[2], trazo ? "RG" : "rg");
    else if (n == 4) bp_anot_poner(t, "%.6g %.6g %.6g %.6g %s ", c[0], c[1], c[2], c[3], trazo ? "K" : "k");
    else return false;
    return true;
}

/* El grueso del borde (12.5.4), y pone sus guiones. */
static double bp_anot_borde(bp_doc *doc, bp_anot_texto *t, const bp_val *an) {
    double w = 1.0, d[8];
    int nd = 0;
    const bp_val *bs = bp_dict_get_resolved(doc, t->arena, an, "BS");
    const bp_val *b = bp_dict_get_resolved(doc, t->arena, an, "Border");
    if (bs && bs->type == BP_VAL_DICT) {
        w = bp_val_num(bp_dict_get_resolved(doc, t->arena, bs, "W"), 1.0);
        if (bp_val_is_name(bp_dict_get_resolved(doc, t->arena, bs, "S"), "D")) {
            nd = bp_anot_numeros(doc, t->arena, bp_dict_get_resolved(doc, t->arena, bs, "D"), d, 8);
            if (nd <= 0) d[0] = 3.0, nd = 1;
        }
    } else if (b && b->type == BP_VAL_ARRAY && b->u.arr.len >= 3) {
        w = bp_val_num(bp_resolve(doc, t->arena, b->u.arr.items[2]), 1.0);
        if (b->u.arr.len > 3) nd = bp_anot_numeros(doc, t->arena, bp_resolve(doc, t->arena, b->u.arr.items[3]), d, 8);
    }
    if (!(w > 0.0) || !(w <= 1e6)) return 0.0;
    bp_anot_poner(t, "%.9g w ", w);
    if (nd > 0) {
        bp_anot_poner(t, "[");
        for (int i = 0; i < nd; i++) bp_anot_poner(t, "%.9g ", d[i]);
        bp_anot_poner(t, "] 0 d ");
    }
    return w;
}

static void bp_anot_elipse(bp_anot_texto *t, double x, double y, double rx, double ry) {
    const double k = 0.5522847498307936;
    bp_anot_poner(t, "%.9g %.9g m ", x + rx, y);
    bp_anot_poner(t, "%.9g %.9g %.9g %.9g %.9g %.9g c ", x + rx, y + k * ry, x + k * rx, y + ry, x, y + ry);
    bp_anot_poner(t, "%.9g %.9g %.9g %.9g %.9g %.9g c ", x - k * rx, y + ry, x - rx, y + k * ry, x - rx, y);
    bp_anot_poner(t, "%.9g %.9g %.9g %.9g %.9g %.9g c ", x - rx, y - k * ry, x - k * rx, y - ry, x, y - ry);
    bp_anot_poner(t, "%.9g %.9g %.9g %.9g %.9g %.9g c h ", x + k * rx, y - ry, x + rx, y - k * ry, x + rx, y);
}

/* La punta le (tabla 176) en (x, y), al final de una línea que llega en la dirección (dx, dy), de grueso w. */
static void bp_anot_punta(bp_anot_texto *t, const bp_val *le, double x, double y, double dx, double dy, double w, bool interior) {
    const double r = 3.0 * w, l = 9.0 * w;
    const char *cerrada = interior ? "b " : "s ";
    /* de lo que está a a de la punta hacia atrás y b hacia un lado */
#define BP_EN(a, b) x - (a) * dx - (b) * dy, y - (a) * dy + (b) * dx
    if (bp_val_is_name(le, "Square")) {
        bp_anot_poner(t, "%.9g %.9g m %.9g %.9g l %.9g %.9g l %.9g %.9g l %s", BP_EN(-r, -r), BP_EN(r, -r), BP_EN(r, r), BP_EN(-r, r), cerrada);
    } else if (bp_val_is_name(le, "Diamond")) {
        bp_anot_poner(t, "%.9g %.9g m %.9g %.9g l %.9g %.9g l %.9g %.9g l %s", BP_EN(-r, 0), BP_EN(0, -r), BP_EN(r, 0), BP_EN(0, r), cerrada);
    } else if (bp_val_is_name(le, "Circle")) {
        bp_anot_elipse(t, x, y, r, r);
        bp_anot_poner(t, "%s", cerrada);
    } else if (bp_val_is_name(le, "OpenArrow") || bp_val_is_name(le, "ClosedArrow")) {
        bp_anot_poner(t, "%.9g %.9g m %.9g %.9g l %.9g %.9g l %s", BP_EN(0.866 * l, 0.5 * l), BP_EN(0, 0), BP_EN(0.866 * l, -0.5 * l),
                      bp_val_is_name(le, "OpenArrow") ? "S " : cerrada);
    } else if (bp_val_is_name(le, "ROpenArrow") || bp_val_is_name(le, "RClosedArrow")) {
        bp_anot_poner(t, "%.9g %.9g m %.9g %.9g l %.9g %.9g l %s", BP_EN(-0.866 * l, 0.5 * l), BP_EN(0, 0), BP_EN(-0.866 * l, -0.5 * l),
                      bp_val_is_name(le, "ROpenArrow") ? "S " : cerrada);
    } else if (bp_val_is_name(le, "Butt")) {
        bp_anot_poner(t, "%.9g %.9g m %.9g %.9g l S ", BP_EN(0, r), BP_EN(0, -r));
    } else if (bp_val_is_name(le, "Slash")) { /* la perpendicular, 30 grados a la derecha */
        bp_anot_poner(t, "%.9g %.9g m %.9g %.9g l S ", BP_EN(-0.5 * l, 0.866 * l), BP_EN(0.5 * l, -0.866 * l));
    }
#undef BP_EN
}

/* Las dos puntas de una línea quebrada de n puntos. */
static void bp_anot_puntas(bp_doc *doc, bp_anot_texto *t, const bp_val *an, const double *p, int n, double w, bool interior) {
    const bp_val *le = bp_dict_get_resolved(doc, t->arena, an, "LE");
    if (!le || le->type != BP_VAL_ARRAY || le->u.arr.len < 2 || n < 2) return;
    bp_anot_poner(t, "[] 0 d ");
    for (int e = 0; e < 2; e++) {
        const double *a = e ? p + 2 * n - 2 : p, *b = e ? a - 2 : a + 2;
        const double dx = a[0] - b[0], dy = a[1] - b[1], l = hypot(dx, dy);
        if (l > 0.0) bp_anot_punta(t, bp_resolve(doc, t->arena, le->u.arr.items[e]), a[0], a[1], dx / l, dy / l, w, interior);
    }
}

/* Highlight, Underline, StrikeOut y Squiggly: cada cuatro puntos, lo que ocupa una palabra. La norma los pide en orden
 * alrededor, con el lado de abajo primero; casi todos los programas ponen los de arriba y luego los de abajo, los dos de
 * izquierda a derecha. En lo segundo los dos lados van en el mismo sentido. */
static bool bp_anot_marcas(bp_doc *doc, bp_anot_texto *t, const bp_val *an, const bp_val *tipo) {
    const bp_val *q = bp_dict_get_resolved(doc, t->arena, an, "QuadPoints");
    if (!q || q->type != BP_VAL_ARRAY || !bp_anot_cobrar(t, q->u.arr.len) || q->u.arr.len < 8 || q->u.arr.len > BP_ANOT_PUNTOS) return false;
    const bool resalta = bp_val_is_name(tipo, "Highlight");
    if (!bp_anot_color(doc, t, an, "C", !resalta)) return false;
    for (int i = 0; i + 8 <= q->u.arr.len; i += 8) {
        double p[8];
        bool bien = true;
        for (int k = 0; k < 8; k++) {
            p[k] = bp_val_num(bp_resolve(doc, t->arena, q->u.arr.items[i + k]), 1e300);
            bien = bien && fabs(p[k]) <= 1e9;
        }
        if (!bien) continue;
        const bool filas = (p[2] - p[0]) * (p[6] - p[4]) + (p[3] - p[1]) * (p[7] - p[5]) > 0.0;
        const double *a0 = filas ? p + 4 : p, *a1 = filas ? p + 6 : p + 2;  /* el lado de abajo */
        const double *b0 = filas ? p : p + 6, *b1 = filas ? p + 2 : p + 4;  /* y el de arriba */
        if (resalta) {
            bp_anot_poner(t, "%.9g %.9g m %.9g %.9g l %.9g %.9g l %.9g %.9g l h ", a0[0], a0[1], a1[0], a1[1], b1[0], b1[1], b0[0], b0[1]);
            continue;
        }
        const double alto = hypot(b0[0] - a0[0], b0[1] - a0[1]), ancho = hypot(a1[0] - a0[0], a1[1] - a0[1]);
        if (!(alto > 0.0) || !(ancho > 0.0)) continue;
#define BP_EN(s, h) a0[0] + (s) * (a1[0] - a0[0]) + (h) * (b0[0] - a0[0]), a0[1] + (s) * (a1[1] - a0[1]) + (h) * (b0[1] - a0[1])
        bp_anot_poner(t, "%.9g w ", alto / 16.0);
        if (bp_val_is_name(tipo, "Squiggly")) {
            const int n = (int)bp_clampd(ceil(ancho / (alto / 8.0)), 1.0, 1024.0);
            for (int k = 0; k <= n; k++) bp_anot_poner(t, "%.9g %.9g %c ", BP_EN((double)k / n, k & 1 ? 0.125 : 0.03125), k ? 'l' : 'm');
        } else {
            const double h = bp_val_is_name(tipo, "StrikeOut") ? 0.4375 : 0.0625;
            bp_anot_poner(t, "%.9g %.9g m %.9g %.9g l ", BP_EN(0.0, h), BP_EN(1.0, h));
        }
        bp_anot_poner(t, "S ");
#undef BP_EN
    }
    if (resalta) bp_anot_poner(t, "f ");
    return true;
}

/* Escribe el dibujo de la anotación an, de rectángulo r (en orden). false si no es de estos tipos o no hay qué pintar. */
static bool bp_anot_dibujar(bp_doc *doc, bp_anot_texto *t, const bp_val *an, const bp_val *tipo, const double r[4]) {
    static const char *const marcas[] = {"Highlight", "Underline", "StrikeOut", "Squiggly"};
    for (int i = 0; i < 4; i++)
        if (bp_val_is_name(tipo, marcas[i])) return bp_anot_marcas(doc, t, an, tipo);
    const bool cuadro = bp_val_is_name(tipo, "Square"), circulo = bp_val_is_name(tipo, "Circle"), linea = bp_val_is_name(tipo, "Line"),
               poligono = bp_val_is_name(tipo, "Polygon"), quebrada = bp_val_is_name(tipo, "PolyLine"), tinta = bp_val_is_name(tipo, "Ink");
    if (!cuadro && !circulo && !linea && !poligono && !quebrada && !tinta) return false;
    const double w = bp_anot_borde(doc, t, an);
    const bool traza = bp_anot_color(doc, t, an, "C", true) && w > 0.0;
    const bool interior = !tinta && bp_anot_color(doc, t, an, "IC", false);
    if (cuadro || circulo) {
        double d[4] = {0.0, 0.0, 0.0, 0.0};
        if (bp_anot_numeros(doc, t->arena, bp_dict_get_resolved(doc, t->arena, an, "RD"), d, 4) != 4) memset(d, 0, sizeof(d));
        const double m = traza ? 0.5 * w : 0.0; /* el borde queda dentro */
        const double x = r[0] + d[0] + m, y = r[1] + d[3] + m, a = r[2] - d[2] - m - x, b = r[3] - d[1] - m - y;
        if (!(a > 0.0) || !(b > 0.0) || (!traza && !interior)) return false;
        if (cuadro) bp_anot_poner(t, "%.9g %.9g %.9g %.9g re ", x, y, a, b);
        else bp_anot_elipse(t, x + 0.5 * a, y + 0.5 * b, 0.5 * a, 0.5 * b);
        bp_anot_poner(t, "%s", traza && interior ? "B" : traza ? "S" : "f");
        return true;
    }
    if (tinta) {
        const bp_val *l = bp_dict_get_resolved(doc, t->arena, an, "InkList");
        if (!traza || !l || l->type != BP_VAL_ARRAY || !bp_anot_cobrar(t, l->u.arr.len)) return false;
        bp_anot_poner(t, "1 J 1 j ");
        int puntos = 0;
        for (int i = 0; i < l->u.arr.len; i++) {
            const bp_val *c = bp_resolve(doc, t->arena, l->u.arr.items[i]);
            if (!c || c->type != BP_VAL_ARRAY || c->u.arr.len < 2) continue;
            if (!bp_anot_cobrar(t, c->u.arr.len) || (puntos += c->u.arr.len) > BP_ANOT_PUNTOS) return false;
            for (int k = 0; k + 2 <= c->u.arr.len || k == 2; k += 2) {
                const int q = k + 2 <= c->u.arr.len ? k : 0; /* un punto solo: una línea hasta él mismo */
                const double x = bp_val_num(bp_resolve(doc, t->arena, c->u.arr.items[q]), 0.0), y = bp_val_num(bp_resolve(doc, t->arena, c->u.arr.items[q + 1]), 0.0);
                bp_anot_poner(t, "%.9g %.9g %c ", bp_clampd(x, -1e9, 1e9), bp_clampd(y, -1e9, 1e9), k ? 'l' : 'm');
            }
        }
        bp_anot_poner(t, "S");
        return puntos > 0;
    }
    /* Line, Polygon y PolyLine */
    const bp_val *v = bp_dict_get_resolved(doc, t->arena, an, linea ? "L" : "Vertices");
    if (!v || v->type != BP_VAL_ARRAY || !bp_anot_cobrar(t, v->u.arr.len) || v->u.arr.len < 4 || v->u.arr.len > BP_ANOT_PUNTOS || (linea && v->u.arr.len != 4)) return false;
    const int n = v->u.arr.len / 2;
    double *p = (double *)bp_arena_alloc(t->arena, (size_t)v->u.arr.len * sizeof(double));
    if (!p || bp_anot_numeros(doc, t->arena, v, p, v->u.arr.len) < 0) return false;
    const bool rellena = poligono && interior;
    if (!traza && !rellena) return false;
    if (linea) { /* las líneas de referencia: de cada extremo, a la derecha de quien va del primero al segundo */
        const double ll = bp_val_num(bp_dict_get_resolved(doc, t->arena, an, "LL"), 0.0), s = ll < 0.0 ? -1.0 : 1.0;
        const double lle = bp_val_num(bp_dict_get_resolved(doc, t->arena, an, "LLE"), 0.0), llo = bp_val_num(bp_dict_get_resolved(doc, t->arena, an, "LLO"), 0.0);
        const double l = hypot(p[2] - p[0], p[3] - p[1]);
        if (ll != 0.0 && l > 0.0 && fabs(ll) + fabs(lle) + fabs(llo) <= 1e9) {
            const double nx = s * (p[3] - p[1]) / l, ny = -s * (p[2] - p[0]) / l, de = fmax(llo, 0.0), a = de + fabs(ll), b = a + fmax(lle, 0.0);
            for (int e = 0; e < 4; e += 2) {
                bp_anot_poner(t, "%.9g %.9g m %.9g %.9g l S ", p[e] + de * nx, p[e + 1] + de * ny, p[e] + b * nx, p[e + 1] + b * ny);
                p[e] += a * nx;
                p[e + 1] += a * ny;
            }
        }
    }
    for (int i = 0; i < n; i++) bp_anot_poner(t, "%.9g %.9g %c ", p[2 * i], p[2 * i + 1], i ? 'l' : 'm');
    bp_anot_poner(t, "%s", poligono ? (traza && rellena ? "b " : traza ? "s " : "f ") : "S ");
    if (!poligono) bp_anot_puntas(doc, t, an, p, n, w, interior);
    return true;
}
