/* SPDX-License-Identifier: AGPL-3.0-only */
/* Apariencias de anotaciones (ISO 32000-1, 12.5.5): cada anotación visible con /AP /N se dibuja tras el
 * contenido de la página. La forma de apariencia se coloca así: su /BBox, transformada por su /Matrix, se lleva
 * al /Rect de la anotación con escala y traslación (algoritmo 8.1 de 12.5.5). Se saltan las anotaciones con
 * Hidden o NoView en /F, las de /OC apagado y, con Invisible, las de un tipo que no es de la norma. Con NoRotate, en una
 * página con /Rotate la apariencia se queda derecha: gira alrededor de la esquina superior izquierda del /Rect. En vez de pintar a mano, se arma un contenido pequeño
 * («q a b c d e f cm /An Do Q» por anotación) con unos recursos cuyo /XObject apunta a cada apariencia, y se
 * ejecuta con el intérprete de siempre: el Do ya aplica /Matrix, recorte por /BBox, grupos y /OC de la forma.
 * Código propio de Kripta Studios. */

#define BP_ANOT_MAX 4096

/* Los tipos de la tabla 169, y los dos que añade ISO 32000-2. */
static bool bp_anot_de_la_norma(const bp_val *tipo) {
    static const char *const tipos[] = {
        "Text", "Link", "FreeText", "Line", "Square", "Circle", "Polygon", "PolyLine", "Highlight", "Underline",
        "Squiggly", "StrikeOut", "Stamp", "Caret", "Ink", "Popup", "FileAttachment", "Sound", "Movie", "Widget",
        "Screen", "PrinterMark", "TrapNet", "Watermark", "3D", "Redact", "Projection", "RichMedia"};
    for (size_t i = 0; i < sizeof(tipos) / sizeof(tipos[0]); i++)
        if (bp_val_is_name(tipo, tipos[i])) return true;
    return false;
}

/* Devuelve el contenido (en la arena) o NULL si la página no tiene ninguna apariencia que dibujar. */
static uint8_t *bp_anot_preparar(bp_doc *doc, bp_arena *arena, const bp_page_resolved *page,
                                 const bp_val **res_out, size_t *len_out) {
    *res_out = NULL;
    *len_out = 0;
    if (!page || !page->page_dict || !bp_dict_get(page->page_dict, "Annots")) return NULL;
    bp_val *annots = bp_dict_get_resolved(doc, arena, page->page_dict, "Annots");
    if (!annots || annots->type != BP_VAL_ARRAY || annots->u.arr.len <= 0) return NULL;
    int n = annots->u.arr.len;
    if (n > BP_ANOT_MAX) n = BP_ANOT_MAX;

    bp_dict_kv *xkv = NULL;
    char *txt = NULL;
    size_t cap = 0, len = 0;
    int nx = 0;
    for (int i = 0; i < n; i++) {
        bp_val *an = bp_resolve(doc, arena, annots->u.arr.items[i]);
        if (!an || an->type != BP_VAL_DICT) continue;
        int64_t f = bp_val_int(bp_dict_get_resolved(doc, arena, an, "F"), 0);
        if (f & (2 | 32)) continue; /* Hidden, NoView */
        const bp_val *tipo = bp_dict_get_resolved(doc, arena, an, "Subtype");
        if (bp_val_is_name(tipo, "Popup")) continue;
        if ((f & 1) && !bp_anot_de_la_norma(tipo)) continue; /* Invisible */
        bp_val *oc = bp_dict_get(an, "OC");
        if (oc && !bp_oc_visible(doc, arena, oc)) continue;
        bp_val *ap = bp_dict_get_resolved(doc, arena, an, "AP");
        if (!ap || ap->type != BP_VAL_DICT) continue;
        bp_val *nv = bp_dict_get_resolved(doc, arena, ap, "N");
        if (nv && nv->type == BP_VAL_DICT) {
            /* subdiccionario de estados: el que diga /AS */
            bp_val *as = bp_dict_get_resolved(doc, arena, an, "AS");
            nv = (as && as->type == BP_VAL_NAME) ? bp_dict_get_resolved(doc, arena, nv, as->u.str.s) : NULL;
        }
        if (!nv || nv->type != BP_VAL_STREAM || !nv->u.stream.dict) continue;

        double r[4];
        bp_val *rv = bp_dict_get_resolved(doc, arena, an, "Rect");
        if (!rv || !bp_read_rect(doc, arena, rv, r)) continue;
        double rx0 = r[0] < r[2] ? r[0] : r[2], rx1 = r[0] < r[2] ? r[2] : r[0];
        double ry0 = r[1] < r[3] ? r[1] : r[3], ry1 = r[1] < r[3] ? r[3] : r[1];

        double bb[4];
        bp_val *bv = bp_dict_get_resolved(doc, arena, nv->u.stream.dict, "BBox");
        if (!bv || !bp_read_rect(doc, arena, bv, bb)) continue;
        bp_mat m = {1.0, 0.0, 0.0, 1.0, 0.0, 0.0};
        bp_val *mv = bp_dict_get_resolved(doc, arena, nv->u.stream.dict, "Matrix");
        if (mv) bp_read_matrix(doc, arena, mv, &m);
        /* caja de la BBox transformada por la Matrix */
        double qx0 = 0, qy0 = 0, qx1 = 0, qy1 = 0;
        for (int k = 0; k < 4; k++) {
            double x = (k & 1) ? bb[2] : bb[0], y = (k & 2) ? bb[3] : bb[1];
            double tx = m.a * x + m.c * y + m.e, ty = m.b * x + m.d * y + m.f;
            if (k == 0 || tx < qx0) qx0 = tx;
            if (k == 0 || tx > qx1) qx1 = tx;
            if (k == 0 || ty < qy0) qy0 = ty;
            if (k == 0 || ty > qy1) qy1 = ty;
        }
        double qw = qx1 - qx0, qh = qy1 - qy0;
        if (!bp_finito(qw) || !bp_finito(qh) || !(qw > 1e-9) || !(qh > 1e-9)) continue;
        double sx = (rx1 - rx0) / qw, sy = (ry1 - ry0) / qh;
        bp_mat a = {sx, 0.0, 0.0, sy, rx0 - sx * qx0, ry0 - sy * qy0};
        if (!bp_mat_razonable(a, 1e9) || !(sx > 0.0) || !(sy > 0.0)) continue;
        if ((f & 16) && page->rotate != 0) { /* NoRotate: el giro contrario al de la página, con (rx0, ry1) fijo */
            const int g = page->rotate / 90 & 3;
            const double cs = g == 0 ? 1.0 : g == 2 ? -1.0 : 0.0, sn = g == 1 ? 1.0 : g == 3 ? -1.0 : 0.0;
            a = bp_mat_mul(a, (bp_mat){cs, sn, -sn, cs, rx0 - cs * rx0 + sn * ry1, ry1 - sn * rx0 - cs * ry1});
        }

        if (!xkv) {
            xkv = (bp_dict_kv *)bp_arena_alloc(arena, (size_t)n * sizeof(bp_dict_kv));
            if (!xkv) return NULL;
        }
        if (len + 160 > cap) {
            size_t nc = cap ? cap * 2 : 1024;
            char *nt = (char *)bp_arena_alloc(arena, nc);
            if (!nt) return NULL;
            if (len) memcpy(nt, txt, len);
            txt = nt;
            cap = nc;
        }
        char nombre[16];
        snprintf(nombre, sizeof(nombre), "A%d", nx);
        xkv[nx].key = bp_arena_strdup(arena, nombre, strlen(nombre));
        xkv[nx].val = nv;
        if (!xkv[nx].key) return NULL;
        int w = snprintf(txt + len, cap - len, "q %.9g %.9g %.9g %.9g %.9g %.9g cm /%s Do Q\n",
                         a.a, a.b, a.c, a.d, a.e, a.f, nombre);
        if (w <= 0 || (size_t)w >= cap - len) return NULL;
        len += (size_t)w;
        nx++;
    }
    if (nx == 0) return NULL;

    /* recursos: los de la página con /XObject sustituido por las apariencias (por si alguna no trae los suyos) */
    bp_val *xd = (bp_val *)bp_arena_alloc(arena, sizeof(bp_val));
    if (!xd) return NULL;
    memset(xd, 0, sizeof(*xd));
    xd->type = BP_VAL_DICT;
    xd->u.dict.kvs = xkv;
    xd->u.dict.len = nx;
    xd->u.dict.cap = n;
    const bp_val *pr = page->resources;
    int np = (pr && pr->type == BP_VAL_DICT) ? pr->u.dict.len : 0;
    bp_dict_kv *rkv = (bp_dict_kv *)bp_arena_alloc(arena, (size_t)(np + 1) * sizeof(bp_dict_kv));
    bp_val *rd = (bp_val *)bp_arena_alloc(arena, sizeof(bp_val));
    if (!rkv || !rd) return NULL;
    int nr = 0;
    rkv[nr].key = "XObject";
    rkv[nr].val = xd;
    nr++;
    for (int i = 0; i < np; i++) {
        if (strcmp(pr->u.dict.kvs[i].key, "XObject") == 0) continue;
        rkv[nr++] = pr->u.dict.kvs[i];
    }
    memset(rd, 0, sizeof(*rd));
    rd->type = BP_VAL_DICT;
    rd->u.dict.kvs = rkv;
    rd->u.dict.len = nr;
    rd->u.dict.cap = np + 1;
    rd->u.dict.obj_num = -page->page_obj_num; /* no son los de la página */
    *res_out = rd;
    *len_out = len;
    return (uint8_t *)txt;
}
