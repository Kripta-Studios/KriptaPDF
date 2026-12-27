/* SPDX-License-Identifier: AGPL-3.0-only */
/* Imágenes en línea BI ... ID ... EI (ISO 32000-1, 8.9.7). Kripta Studios, 2026-12-20.
 * Incluido por bp_render.c después de bp_skip_inline_image.
 *
 * Lectura byte a byte a través de bp_inl_rd, que pide más datos al lector de contenido cuando hace falta
 * (bp_cr_refill puede mover el búfer: aquí nunca se guardan punteros a él, todo se copia).
 *   1. Diccionario: de BI hasta el operador ID (fuera de cadenas), como mucho BP_INL_DICT_MAX bytes.
 *   2. Un espacio en blanco tras ID (CR LF cuenta como uno).
 *   3. Datos: si el diccionario da /L (o /Length) o, sin filtros, el tamaño se calcula de W, H, BPC y los
 *      componentes, se leen esos bytes y se comprueba que siga EI; si no, se busca EI tras un blanco o tras el
 *      fin de los datos (bp_inl_buscar_ei), seguido de blanco, delimitador o fin, y de texto que parezca contenido
 *      (no binario). Tope BP_INL_DATOS_MAX.
 *   4. Claves y nombres abreviados (tabla 93: BPC CS D DP F H IM I W L; G RGB CMYK I AHx A85 LZW Fl RL CCF DCT)
 *      a los nombres de un XObject imagen; un /CS con nombre que no sea de dispositivo se busca en
 *      /Resources /ColorSpace.
 *   5. Se pinta como un XObject imagen invocado con Do (bp_pintar_imagen), con un flujo en memoria
 *      (u.stream.en_memoria: data_off es la dirección de los datos; ver bp_decode_stream).
 * Si algo falla se salta la imagen y el intérprete sigue tras EI. */

#define BP_INL_DICT_MAX  (64u * 1024u)
#define BP_INL_DATOS_MAX (64u * 1024u * 1024u)

typedef struct bp_inl_rd {
    const uint8_t **pp;
    const uint8_t **pend;
    bp_content_reader *cr;
} bp_inl_rd;

static inline int bp_inl_peek(bp_inl_rd *r) {
    if (*r->pp >= *r->pend && r->cr && !r->cr->eof) bp_cr_refill(r->cr, r->pp, r->pend);
    return (*r->pp < *r->pend) ? **r->pp : -1;
}

static inline int bp_inl_get(bp_inl_rd *r) {
    int c = bp_inl_peek(r);
    if (c >= 0) (*r->pp)++;
    return c;
}

typedef struct bp_inl_buf {
    uint8_t *d;
    size_t n, cap, max;
    bool roto;
} bp_inl_buf;

static bool bp_inl_put(bp_inl_buf *b, int c) {
    if (b->roto) return false;
    if (b->n + 1 > b->cap) {
        if (b->n + 1 > b->max) { b->roto = true; return false; }
        size_t nc = b->cap ? b->cap * 2 : 256;
        if (nc > b->max) nc = b->max;
        uint8_t *nd = (uint8_t *)realloc(b->d, nc);
        if (!nd) { b->roto = true; return false; }
        b->d = nd;
        b->cap = nc;
    }
    b->d[b->n++] = (uint8_t)c;
    return true;
}

static inline bool bp_inl_blanco(int c) {
    return c == 0 || c == 9 || c == 10 || c == 12 || c == 13 || c == 32;
}

static inline bool bp_inl_delim(int c) {
    return c == '(' || c == ')' || c == '<' || c == '>' || c == '[' || c == ']' ||
           c == '{' || c == '}' || c == '/' || c == '%';
}

/* Paso 1: copia el diccionario en *db hasta ID (sin incluirlo). Devuelve false si no hay ID. */
static bool bp_inl_leer_dict(bp_inl_rd *r, bp_inl_buf *db) {
    int prev = ' ';
    for (;;) {
        int c = bp_inl_get(r);
        if (c < 0) return false;
        if (c == '(') { /* cadena literal: paréntesis anidados y escapes */
            bp_inl_put(db, c);
            int prof = 1;
            while (prof > 0) {
                int d = bp_inl_get(r);
                if (d < 0) return false;
                bp_inl_put(db, d);
                if (d == '\\') {
                    int e = bp_inl_get(r);
                    if (e < 0) return false;
                    bp_inl_put(db, e);
                } else if (d == '(') {
                    prof++;
                } else if (d == ')') {
                    prof--;
                }
            }
            prev = ')';
            continue;
        }
        if (c == '%') { /* comentario hasta fin de línea */
            int d;
            while ((d = bp_inl_peek(r)) >= 0 && d != '\n' && d != '\r') (*r->pp)++;
            prev = ' ';
            bp_inl_put(db, ' ');
            continue;
        }
        if (c == 'I' && (bp_inl_blanco(prev) || (bp_inl_delim(prev) && prev != '/')) && bp_inl_peek(r) == 'D') {
            (*r->pp)++;
            int d = bp_inl_peek(r);
            if (d < 0 || bp_inl_blanco(d) || bp_inl_delim(d)) return true;
            bp_inl_put(db, 'I');
            bp_inl_put(db, 'D');
            prev = 'D';
            continue;
        }
        bp_inl_put(db, c);
        prev = c;
    }
}

/* ¿Parece contenido lo que sigue a un EI candidato? Mira hasta 32 bytes sin consumirlos: deben ser texto. */
static bool bp_inl_sigue_texto(const uint8_t *p, const uint8_t *end) {
    size_t n = (size_t)(end - p);
    if (n > 32) n = 32;
    for (size_t i = 0; i < n; i++) {
        uint8_t c = p[i];
        if (!(c >= 32 && c < 127) && c != 9 && c != 10 && c != 12 && c != 13) return false;
    }
    return true;
}

/* Cómo acaban los datos según su primer filtro. */
typedef enum bp_inl_fin {
    BP_INL_CRUDO,      /* sin filtro, o uno que no se conoce */
    BP_INL_HEX,        /* ASCIIHexDecode: acaban en «>» */
    BP_INL_A85,        /* ASCII85Decode: en «~>» */
    BP_INL_RL,         /* RunLengthDecode: en un byte 128 */
    BP_INL_DCT,        /* DCTDecode: en FF D9 */
    BP_INL_COMPRIMIDO, /* los demás binarios */
} bp_inl_fin;

static bp_inl_fin bp_inl_fin_de(bp_doc *doc, bp_arena *arena, const bp_val *d) {
    static const struct { const char *nombre; bp_inl_fin fin; } tab[] = {
        {"AHx", BP_INL_HEX}, {"ASCIIHexDecode", BP_INL_HEX}, {"A85", BP_INL_A85}, {"ASCII85Decode", BP_INL_A85},
        {"Fl", BP_INL_COMPRIMIDO}, {"FlateDecode", BP_INL_COMPRIMIDO}, {"LZW", BP_INL_COMPRIMIDO},
        {"LZWDecode", BP_INL_COMPRIMIDO}, {"RL", BP_INL_RL}, {"RunLengthDecode", BP_INL_RL},
        {"CCF", BP_INL_COMPRIMIDO}, {"CCITTFaxDecode", BP_INL_COMPRIMIDO}, {"DCT", BP_INL_DCT},
        {"DCTDecode", BP_INL_DCT},
    };
    const bp_val *f = d ? bp_dict_get_resolved(doc, arena, d, "Filter") : NULL;
    if (f && f->type == BP_VAL_ARRAY) f = f->u.arr.len > 0 ? bp_resolve(doc, arena, f->u.arr.items[0]) : NULL;
    if (f && f->type == BP_VAL_NAME)
        for (size_t i = 0; i < sizeof(tab) / sizeof(tab[0]); i++)
            if (!strcmp(f->u.str.s, tab[i].nombre)) return tab[i].fin;
    return BP_INL_CRUDO;
}

/* Paso 3 sin longitud conocida: copia en *pb hasta EI, y lo consume. Delante de EI va un blanco, pero los datos con filtro
 * saben dónde acaban: detrás de su fin puede ir pegado. En ASCII85, «EI» y los delimitadores también son datos: hasta su
 * fin, solo vale un EI entre blancos. */
static bool bp_inl_buscar_ei(bp_inl_rd *r, bp_inl_buf *pb, bp_inl_fin fin) {
    int prev = -1, antes = -1;
    bool acabado = false; /* ya ha salido «~>» */
    for (;;) {
        int c = bp_inl_get(r);
        if (c < 0) return false;
        if (c == '>' && prev == '~') acabado = true;
        const bool blanco = prev < 0 || bp_inl_blanco(prev);
        const bool binario = fin == BP_INL_COMPRIMIDO || (fin == BP_INL_RL && prev == 128) || (fin == BP_INL_DCT && prev == 0xD9 && antes == 0xFF);
        if (c == 'E' && (blanco || binario || (prev == '>' && (fin == BP_INL_HEX || antes == '~'))) &&
            bp_inl_peek(r) == 'I') {
            (*r->pp)++;
            int d = bp_inl_peek(r);
            const bool entre_blancos = fin == BP_INL_A85 ? !acabado : !blanco && binario;
            if (d < 0 || ((bp_inl_blanco(d) || (bp_inl_delim(d) && !entre_blancos)) && bp_inl_sigue_texto(*r->pp, *r->pend))) {
                if (pb->n > 0 && prev >= 0 && blanco) pb->n--; /* el blanco antes de EI */
                return true;
            }
            bp_inl_put(pb, 'E');
            bp_inl_put(pb, 'I');
            antes = 'E';
            prev = 'I';
            continue;
        }
        bp_inl_put(pb, c);
        antes = prev;
        prev = c;
    }
}

/* Paso 3 con longitud: lee n bytes; luego blancos y EI. Si EI no está ahí, sigue buscándolo (los datos
 * leídos se quedan como están: la longitud declarada manda). */
static bool bp_inl_leer_n(bp_inl_rd *r, bp_inl_buf *pb, size_t n) {
    for (size_t i = 0; i < n; i++) {
        int c = bp_inl_get(r);
        if (c < 0) return false;
        bp_inl_put(pb, c);
    }
    int c;
    while ((c = bp_inl_peek(r)) >= 0 && bp_inl_blanco(c)) (*r->pp)++;
    if (bp_inl_peek(r) == 'E') {
        (*r->pp)++;
        if (bp_inl_peek(r) == 'I') {
            (*r->pp)++;
            return true;
        }
    }
    bp_inl_buf sobra = {NULL, 0, 0, BP_INL_DATOS_MAX, false};
    bool ok = bp_inl_buscar_ei(r, &sobra, BP_INL_CRUDO);
    free(sobra.d);
    return ok;
}

static const char *bp_inl_clave(const char *k) {
    static const char *const tab[][2] = {
        {"BPC", "BitsPerComponent"}, {"CS", "ColorSpace"}, {"D", "Decode"}, {"DP", "DecodeParms"},
        {"F", "Filter"}, {"H", "Height"}, {"IM", "ImageMask"}, {"I", "Interpolate"}, {"W", "Width"},
        {"L", "Length"},
    };
    for (size_t i = 0; i < sizeof(tab) / sizeof(tab[0]); i++)
        if (strcmp(k, tab[i][0]) == 0) return tab[i][1];
    return k;
}

static bp_val *bp_inl_nombre(bp_arena *arena, const char *s) {
    bp_val *v = (bp_val *)bp_arena_alloc(arena, sizeof(bp_val));
    if (!v) return NULL;
    memset(v, 0, sizeof(*v));
    v->type = BP_VAL_NAME;
    v->u.str.s = s;
    v->u.str.len = strlen(s);
    return v;
}

/* Espacio de color: abreviaturas de dispositivo; un nombre de recurso se sustituye por su valor. En una
 * matriz (Indexed abreviado como /I) se cambia la cabeza y la base por sus nombres completos. */
static bp_val *bp_inl_cs(bp_doc *doc, bp_arena *arena, bp_res_cache *rc, const bp_val *resources, bp_val *cs) {
    if (!cs) return NULL;
    if (cs->type == BP_VAL_NAME) {
        const char *n = cs->u.str.s;
        if (!strcmp(n, "G") || !strcmp(n, "DeviceGray")) return bp_inl_nombre(arena, "DeviceGray");
        if (!strcmp(n, "RGB") || !strcmp(n, "DeviceRGB")) return bp_inl_nombre(arena, "DeviceRGB");
        if (!strcmp(n, "CMYK") || !strcmp(n, "DeviceCMYK")) return bp_inl_nombre(arena, "DeviceCMYK");
        bp_val *r = bp_res_lookup(rc, doc, arena, resources, "ColorSpace", n);
        return r ? r : cs;
    }
    if (cs->type == BP_VAL_ARRAY && cs->u.arr.len >= 1) {
        bp_val *cab = bp_resolve(doc, arena, cs->u.arr.items[0]);
        if (cab && cab->type == BP_VAL_NAME && !strcmp(cab->u.str.s, "I")) {
            bp_val *copia = (bp_val *)bp_arena_alloc(arena, sizeof(bp_val));
            bp_val **items = (bp_val **)bp_arena_alloc(arena, (size_t)cs->u.arr.len * sizeof(bp_val *));
            if (!copia || !items) return cs;
            *copia = *cs;
            memcpy(items, cs->u.arr.items, (size_t)cs->u.arr.len * sizeof(bp_val *));
            copia->u.arr.items = items;
            copia->u.arr.cap = cs->u.arr.len;
            if (!(items[0] = bp_inl_nombre(arena, "Indexed"))) return cs;
            if (cs->u.arr.len >= 2) {
                bp_val *base = bp_resolve(doc, arena, cs->u.arr.items[1]);
                if (base && base->type == BP_VAL_NAME) {
                    bp_val *b2 = bp_inl_cs(doc, arena, rc, resources, base);
                    if (b2) items[1] = b2;
                }
            }
            return copia;
        }
    }
    return cs;
}

/* Copia en arena de v, de otra que se va a soltar. De lo que hay directamente en el diccionario, solo las claves que se miran y, de las
 * listas, los primeros elementos: ninguna tiene más, y un espacio de color, cinco como mucho. Lo de dentro (paletas, funciones), entero. */
#define BP_INL_CORTO 512 /* bytes de un diccionario que se lee en la arena, sin copia */
#define BP_INL_LISTA_MAX 512
#define BP_INL_ESPACIO_MAX 5
static bp_val *bp_inl_copiar(bp_arena *arena, const bp_val *v, int prof, int lista_max) {
    bp_val *c = v ? (bp_val *)bp_arena_alloc(arena, sizeof(*c)) : NULL;
    if (!c) return NULL;
    *c = *v;
    if (v->type == BP_VAL_NAME || v->type == BP_VAL_STR) {
        if (!(c->u.str.s = bp_arena_strdup(arena, v->u.str.s, v->u.str.len))) return NULL;
    } else if (v->type == BP_VAL_ARRAY) {
        const int n = v->u.arr.len < lista_max ? v->u.arr.len : lista_max;
        c->u.arr.len = c->u.arr.cap = n;
        if (!(c->u.arr.items = (bp_val **)bp_arena_alloc(arena, (size_t)(n ? n : 1) * sizeof(bp_val *)))) return NULL;
        for (int i = 0; i < n; i++)
            if (!(c->u.arr.items[i] = bp_inl_copiar(arena, v->u.arr.items[i], prof + 1, INT_MAX))) return NULL;
    } else if (v->type == BP_VAL_DICT) {
        int n = 0;
        for (int i = 0; i < v->u.dict.len; i++) n += prof || bp_dic_de_pintar(v->u.dict.kvs[i].key);
        c->u.dict.len = c->u.dict.cap = 0;
        c->u.dict.orden = NULL;
        if (!(c->u.dict.kvs = (bp_dict_kv *)bp_arena_alloc(arena, (size_t)(n ? n : 1) * sizeof(bp_dict_kv)))) return NULL;
        for (int i = 0; c->u.dict.len < n; i++) {
            const bp_dict_kv *q = &v->u.dict.kvs[i];
            if (!prof && !bp_dic_de_pintar(q->key)) continue;
            const bool espacio = !prof && (strcmp(q->key, "CS") == 0 || strcmp(q->key, "ColorSpace") == 0);
            bp_dict_kv k = {bp_arena_strdup(arena, q->key, strlen(q->key)),
                            bp_inl_copiar(arena, q->val, prof + 1, prof ? INT_MAX : espacio ? BP_INL_ESPACIO_MAX : BP_INL_LISTA_MAX)};
            if (!k.key || !k.val) return NULL;
            c->u.dict.kvs[c->u.dict.len++] = k;
        }
    }
    return c;
}

/* Diccionario de la imagen con las claves completas y /ColorSpace resuelto. La última repetida gana, y las abreviadas van
 * después de las enteras: si una clave viene de las dos formas vale la abreviada (ISO 32000-2, 8.9.7). */
static bp_val *bp_inl_canon(bp_doc *doc, bp_arena *arena, bp_res_cache *rc, const bp_val *resources,
                            const bp_val *raw) {
    if (!raw || raw->type != BP_VAL_DICT) return NULL;
    int n = raw->u.dict.len;
    bp_val *d = (bp_val *)bp_arena_alloc(arena, sizeof(bp_val));
    bp_dict_kv *kvs = (bp_dict_kv *)bp_arena_alloc(arena, (size_t)(n > 0 ? n : 1) * sizeof(bp_dict_kv));
    if (!d || !kvs) return NULL;
    memset(d, 0, sizeof(*d));
    d->type = BP_VAL_DICT;
    int cnt = 0;
    const bool ancho = n > BP_DIC_CORTO; /* las repetidas, todas al final */
    for (int vez = 0; vez < 2 * n; vez++) {
        const int i = vez % n;
        const char *k = bp_inl_clave(raw->u.dict.kvs[i].key);
        if ((k != raw->u.dict.kvs[i].key) != (vez >= n)) continue; /* primero las enteras */
        bp_val *v = raw->u.dict.kvs[i].val;
        if (!strcmp(k, "ColorSpace")) v = bp_inl_cs(doc, arena, rc, resources, bp_resolve(doc, arena, v));
        int j;
        for (j = ancho ? cnt : 0; j < cnt; j++)
            if (!strcmp(kvs[j].key, k)) break;
        kvs[j].key = k;
        kvs[j].val = v;
        if (j == cnt) cnt++;
    }
    if (ancho && (cnt = bp_dict_juntar(arena, kvs, cnt, &d->u.dict.orden)) < 0) return NULL;
    d->u.dict.kvs = kvs;
    d->u.dict.len = cnt;
    d->u.dict.cap = cnt;
    return d;
}

/* Bytes de una imagen sin filtros según su diccionario, o 0 si no se puede saber (o pasa del tope). */
static size_t bp_inl_tam_crudo(bp_doc *doc, bp_arena *arena, const bp_val *d) {
    bp_val *f = bp_dict_get_resolved(doc, arena, d, "Filter");
    if (f && !(f->type == BP_VAL_ARRAY && f->u.arr.len == 0)) return 0;
    int64_t w = bp_val_int(bp_dict_get_resolved(doc, arena, d, "Width"), 0);
    int64_t h = bp_val_int(bp_dict_get_resolved(doc, arena, d, "Height"), 0);
    if (w <= 0 || h <= 0 || w > BP_IMG_MAX_LADO || h > BP_IMG_MAX_LADO) return 0;
    bp_val *im = bp_dict_get_resolved(doc, arena, d, "ImageMask");
    bool mask = im && im->type == BP_VAL_BOOL && im->u.b;
    int64_t bpc = mask ? 1 : bp_val_int(bp_dict_get_resolved(doc, arena, d, "BitsPerComponent"), 8);
    if (bpc != 1 && bpc != 2 && bpc != 4 && bpc != 8 && bpc != 16) return 0;
    int comps = 1;
    if (!mask) {
        bp_val *cs = bp_dict_get_resolved(doc, arena, d, "ColorSpace");
        if (!cs) return 0;
        const char *nom = NULL;
        if (cs->type == BP_VAL_NAME) nom = cs->u.str.s;
        else if (cs->type == BP_VAL_ARRAY && cs->u.arr.len >= 1) {
            bp_val *cab = bp_resolve(doc, arena, cs->u.arr.items[0]);
            if (cab && cab->type == BP_VAL_NAME) nom = cab->u.str.s;
        }
        if (!nom) return 0;
        if (!strcmp(nom, "DeviceGray") || !strcmp(nom, "CalGray") || !strcmp(nom, "Indexed") ||
            !strcmp(nom, "Separation")) comps = 1;
        else if (!strcmp(nom, "DeviceRGB") || !strcmp(nom, "CalRGB") || !strcmp(nom, "Lab")) comps = 3;
        else if (!strcmp(nom, "DeviceCMYK")) comps = 4;
        else return 0;
    }
    uint64_t fila = ((uint64_t)w * (uint64_t)comps * (uint64_t)bpc + 7u) / 8u;
    uint64_t total = fila * (uint64_t)h;
    return total <= BP_INL_DATOS_MAX ? (size_t)total : 0;
}

/* Pintura de imágenes en línea por página, en píxeles de su caja en el lienzo: 2^30 (unos 1.000 lienzos de
 * 1000 x 1000) o 64 lienzos, lo que sea más. Con máscara suave cuenta el lienzo entero (la máscara se
 * dibuja a tamaño de página para cada imagen) y cada imagen cuenta al menos BP_INL_PINTURA_MIN. Sin tope, decenas
 * de miles de imágenes en línea que cubren la página serían minutos de relleno. */
#define BP_INL_MAX_PINTURA 1073741824.0
#define BP_INL_PINTURA_MIN 16384.0

static void bp_inl_pagina(void) {
    bp_cupo.inl = 0;
}

/* Descuenta la imagen que se va a pintar con gs->ctm; false si la página ya no tiene presupuesto. */
static bool bp_inl_pintar(const bp_gstate *gs, const bp_surface *surf) {
    if (!surf) return true;
    double lienzo = (double)surf->w * (double)surf->h;
    double area = lienzo;
    if (!gs->smask_dict) {
        double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
        for (int i = 0; i < 4; i++) {
            double dx, dy;
            bp_mat_apply(gs->ctm, (double)(i & 1), (double)(i >> 1), &dx, &dy);
            x0 = fmin(x0, dx);
            y0 = fmin(y0, dy);
            x1 = fmax(x1, dx);
            y1 = fmax(y1, dy);
        }
        x0 = fmax(x0, 0.0);
        y0 = fmax(y0, 0.0);
        x1 = fmin(x1, (double)surf->w);
        y1 = fmin(y1, (double)surf->h);
        area = (x1 > x0 && y1 > y0) ? (x1 - x0) * (y1 - y0) : 0.0;
    }
    double tope = fmax(64.0 * lienzo, BP_INL_MAX_PINTURA);
    if ((double)bp_cupo.inl <= tope) {
        bp_cupo.inl += (int64_t)fmax(area, BP_INL_PINTURA_MIN);
        if ((double)bp_cupo.inl <= tope) return true;
    }
    bp_cupo.usos++; /* lo que se guarde sin ella es solo de esta página */
    return false;
}

/* BI: lee la imagen en línea que empieza en *pp (justo tras BI), deja *pp tras EI y la pinta. */
static void bp_inline_image_op(bp_doc *doc, bp_arena *arena, bp_res_cache *rc, bp_func_cache *fc,
                               const bp_val *resources, const bp_gstate *gs, bp_surface *surf,
                               int num_threads, int depth, bp_mat base_ctm,
                               const uint8_t **pp, const uint8_t **pend, bp_content_reader *cr) {
    bp_inl_rd r = {pp, pend, cr};
    bp_inl_buf db = {NULL, 0, 0, BP_INL_DICT_MAX, false};
    bp_inl_buf pb = {NULL, 0, 0, BP_INL_DATOS_MAX, false};
    bp_inl_put(&db, '<');
    bp_inl_put(&db, '<');
    if (!bp_inl_leer_dict(&r, &db)) {
        free(db.d);
        return;
    }
    int c = bp_inl_peek(&r);
    if (c >= 0 && bp_inl_blanco(c)) (*pp)++;
    if (c == '\r' && bp_inl_peek(&r) == '\n') (*pp)++; /* CR LF es un solo fin de línea */
    bp_val *dict = NULL;
    if (!db.roto && bp_inl_put(&db, ' ') && bp_inl_put(&db, '>') && bp_inl_put(&db, '>')) {
        size_t pos = 0;
        if (db.n <= BP_INL_CORTO) {
            dict = bp_inl_canon(doc, arena, rc, resources, bp_parse_obj_at(doc, arena, db.d, db.n, &pos));
        } else {
            bp_arena t; /* lo que no sirve para pintarla no se queda en la memoria de la página */
            bp_arena_init(&t, 4096);
            const bp_val *raw = bp_parse_obj_at(doc, &t, db.d, db.n, &pos);
            dict = raw && raw->type == BP_VAL_DICT ? bp_inl_canon(doc, arena, rc, resources, bp_inl_copiar(arena, raw, 0, 0)) : NULL;
            bp_arena_free(&t);
        }
    }
    free(db.d);
    size_t n = 0;
    if (dict) {
        int64_t l = bp_val_int(bp_dict_get_resolved(doc, arena, dict, "Length"), -1);
        if (l > 0 && (uint64_t)l <= BP_INL_DATOS_MAX) n = (size_t)l;
        else n = bp_inl_tam_crudo(doc, arena, dict);
    }
    bool ok = n > 0 ? bp_inl_leer_n(&r, &pb, n) : bp_inl_buscar_ei(&r, &pb, bp_inl_fin_de(doc, arena, dict));
    if (ok && dict && !pb.roto && pb.n > 0 && bp_inl_pintar(gs, surf)) {
        bp_val stm;
        memset(&stm, 0, sizeof(stm));
        stm.type = BP_VAL_STREAM;
        stm.u.stream.dict = dict;
        stm.u.stream.data_off = (size_t)(uintptr_t)pb.d;
        stm.u.stream.data_len = pb.n;
        stm.u.stream.obj_num = -1;
        stm.u.stream.en_memoria = true;
#ifdef KRIPTA_A70
        /* A70: como Do, se pinta en el coordinador tras vaciar el registro. */
        a70_reg *a70r = a70_tls;
        if (a70r) a70_direct_begin(a70r);
#endif
        bp_mascara_imagen guardada;
        if (!bp_ld_imagen(doc, arena, fc, resources, gs, &stm, surf, num_threads, depth, base_ctm, rc, &guardada))
            bp_pintar_imagen(doc, arena, fc, resources, gs, &stm, surf, num_threads, depth, base_ctm, rc);
#ifdef KRIPTA_A70
        if (a70r) a70_direct_end(a70r);
#endif
    }
    free(pb.d);
}
