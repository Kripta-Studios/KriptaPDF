/* SPDX-License-Identifier: AGPL-3.0-only */
/* Lo que dicen las cadenas de una página, para bp_extract_text: de sus códigos al Unicode y a lo que avanzan (ISO 32000-1, 9.10.2 y
 * 9.2.4). Kripta Studios. Lo incluye kripta_fuentes.c.
 *
 * El Unicode de un código sale de /ToUnicode, con todas sus letras (una ligadura lleva varias); si no lo da, en una fuente simple, del
 * nombre que le pone /Encoding, y en una compuesta, de la colección de caracteres de Adobe a la que lleva su CMap. Lo que no se puede
 * saber es U+FFFD. Los anchos son los de /Widths y /W. No se abre el programa de la fuente.
 *
 * Nada de esto se guarda en el documento ni gasta de lo que el dibujo tiene para fuentes: lo leído es de quien lee (bp_kf_lector) y
 * dibujar da lo mismo haya leído alguien o no. Cada página tiene KT_TRABAJO pasos entre buscar fuentes, leer sus tablas y sus letras. */

#define KT_TRABAJO ((int64_t)64 << 20)
#define KT_TABLA ((size_t)4 << 20)     /* bytes, ya inflados, de un CMap */
#define KT_GUARDADO ((size_t)48 << 20) /* de tablas: al empezar una página con más, se sueltan */
#define KT_LARGOS ((size_t)1 << 20)
#define KT_UNIDADES 16 /* de UTF-16, en un destino de /ToUnicode */
#define KT_NO_SE 0xFFFDu

/* Lo que vale un código: un Unicode (0, no se sabe) o, si es largo, el sitio en largos de su texto, que lleva delante lo que mide. La marca
 * va aparte: v puede tener cualquier bit, porque los códigos y los rangos los pone el PDF. */
typedef struct kt_valor {
    uint32_t v;
    bool largo;
} kt_valor;

typedef struct kt_fuente {
    bp_kf_fuente f; /* la primera: es lo que ve quien lee. Sin programa; solo CMap, colección y anchos */
    kf_rangos u;    /* código -> Unicode, de /ToUnicode */
    bool u_codigo;  /* /ToUnicode es Identity: el código es su Unicode */
    uint8_t *largos;
    size_t n_largos, cap_largos;
    kt_valor nombre[256]; /* simple: lo que dice /Encoding */
} kt_fuente;

struct bp_kf_lector {
    kf_indice ind;
    kt_fuente **v;
    int n, cap;
    size_t guardado;
    int64_t queda;
    bool a_medias; /* a alguna le falta algo, por el trabajo o la memoria de esta página: no valen para la siguiente */
    kf_rangos de_cid[KF_N_COLECCIONES];
    const bp_val *ult_recursos; /* el último Tf de esta página */
    const kt_fuente *ult;
    char ult_nombre[KF_NOMBRE_MAX + 1];
};

static size_t kt_utf8(uint32_t u, char *o) {
    if (u < 0x80) {
        o[0] = (char)u;
        return 1;
    }
    if (u < 0x800) {
        o[0] = (char)(0xC0 | (u >> 6));
        o[1] = (char)(0x80 | (u & 0x3F));
        return 2;
    }
    if (u < 0x10000) {
        o[0] = (char)(0xE0 | (u >> 12));
        o[1] = (char)(0x80 | ((u >> 6) & 0x3F));
        o[2] = (char)(0x80 | (u & 0x3F));
        return 3;
    }
    o[0] = (char)(0xF0 | (u >> 18));
    o[1] = (char)(0x80 | ((u >> 12) & 0x3F));
    o[2] = (char)(0x80 | ((u >> 6) & 0x3F));
    o[3] = (char)(0x80 | (u & 0x3F));
    return 4;
}

/* Lo que se escribe de un carácter: las ligaduras latinas, por sus letras, que es como se buscan; un control, un espacio o nada. */
static size_t kt_caracter(uint32_t u, char *o) {
    static const char ligadura[7][4] = {"ff", "fi", "fl", "ffi", "ffl", "st", "st"};
    if (u >= 0xFB00 && u <= 0xFB06) {
        const size_t n = strlen(ligadura[u - 0xFB00]);
        memcpy(o, ligadura[u - 0xFB00], n);
        return n;
    }
    if (u < 0x20 || (u >= 0x7F && u < 0xA0)) {
        o[0] = ' ';
        return u == '\t' || u == '\n' || u == '\r';
    }
    if (u > 0x10FFFF || (u >= 0xD800 && u < 0xE000)) u = KT_NO_SE;
    return kt_utf8(u, o);
}

/* Guarda n unidades de UTF-16 (como mucho KT_UNIDADES) y da su sitio; si no caben, no se sabe. */
static kt_valor kt_guardar(kt_fuente *t, const uint32_t *u, int n) {
    char s[4 * KT_UNIDADES];
    size_t k = 0;
    for (int i = 0; i < n; i++) {
        uint32_t c = u[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < n && u[i + 1] >= 0xDC00 && u[i + 1] < 0xE000) c = 0x10000u + ((c - 0xD800u) << 10) + (u[++i] - 0xDC00u);
        if (k + 4 <= sizeof(s)) k += kt_caracter(c, s + k);
    }
    if (t->n_largos + k + 1 > t->cap_largos) {
        const size_t nc = t->cap_largos ? 2 * t->cap_largos : 1024;
        uint8_t *q = nc <= KT_LARGOS ? (uint8_t *)realloc(t->largos, nc) : NULL;
        if (!q) {
            t->u.falta |= nc <= KT_LARGOS;
            return (kt_valor){0, false};
        }
        t->largos = q;
        t->cap_largos = nc;
    }
    const uint32_t sitio = (uint32_t)t->n_largos;
    t->largos[t->n_largos++] = (uint8_t)k;
    memcpy(t->largos + t->n_largos, s, k);
    t->n_largos += k;
    return (kt_valor){sitio, true};
}

/* Los códigos lo..hi van al destino que acaba de leer l, y los que siguen a lo, a los que siguen a su última unidad (9.10.3). */
static bool kt_destino(kt_fuente *t, const kf_lex *l, uint32_t lo, uint32_t hi, int nb) {
    if (l->tipo == 3) { /* un nombre de glifo */
        char nombre[64];
        const size_t n = l->n - 1 < sizeof(nombre) ? l->n - 1 : sizeof(nombre) - 1;
        memcpy(nombre, l->s + 1, n);
        nombre[n] = '\0';
        const uint32_t u = kfp_unicode_de_nombre(nombre);
        return !u || kf_rango_mas(&t->u, lo, lo, u, nb);
    }
    if (l->nbytes <= 4) {
        const uint32_t u = kf_utf16_primero(l), baja = l->val & 0xFFFFu;
        if (l->nbytes <= 2 || u >= 0x10000u) return kf_rango_mas(&t->u, lo, hi, u, nb);
        if (u == 0) return kf_rango_mas(&t->u, lo, hi, baja, nb); /* 0000 y una letra: escrito con cuatro octetos */
    }
    uint32_t u[KT_UNIDADES] = {0};
    int cifras = 0;
    for (size_t i = 1; i < l->n && cifras < 4 * KT_UNIDADES; i++) {
        const int c = l->s[i], d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (d < 0) continue;
        u[cifras / 4] = (u[cifras / 4] << 4) | (uint32_t)d;
        cifras++;
    }
    const int n = cifras / 4;
    for (uint32_t k = 0; n > 0 && k <= hi - lo && k < 256; k++) { /* uno a uno: con más de 256, el octeto bajo daría la vuelta */
        const kt_valor v = kt_guardar(t, u, n);
        if (!v.largo || !kf_rango_mas(&t->u, lo + k, lo + k, v.v, nb)) return false;
        t->u.v[t->u.n - 1].largo = true; /* de un solo código: al ordenar no se parte */
        u[n - 1] = (u[n - 1] + 1u) & 0xFFFFu;
    }
    return true;
}

static void kt_tounicode(kt_fuente *t, const uint8_t *d, size_t n) {
    kf_lex l = {d, d + n, 0, 0, 0, NULL, 0};
    for (;;) {
        kf_lex_sig(&l);
        if (l.tipo == 0) break;
        const bool rango = kf_lex_es(&l, "beginbfrange");
        if (!rango && !kf_lex_es(&l, "beginbfchar")) continue;
        for (;;) {
            kf_lex_sig(&l);
            if (l.tipo != 1) break;
            const uint32_t lo = l.val;
            const int nb = l.nbytes;
            uint32_t hi = lo;
            if (rango) {
                kf_lex_sig(&l);
                if (l.tipo != 1) break;
                hi = l.val;
            }
            kf_lex_sig(&l);
            if (rango && l.tipo == 5 && l.n == 1 && l.s[0] == '[') { /* un destino por código */
                for (uint32_t k = 0;; k++) {
                    kf_lex_sig(&l);
                    if (l.tipo != 1 && l.tipo != 3) break;
                    if (hi >= lo && k <= hi - lo && !kt_destino(t, &l, lo + k, lo + k, nb) && t->u.n >= KF_MAX_RANGOS) return;
                }
                continue;
            }
            if (l.tipo != 1 && l.tipo != 3) break;
            if (hi >= lo && !kt_destino(t, &l, lo, hi, nb) && t->u.n >= KF_MAX_RANGOS) return;
        }
    }
}

/* Lo que llevan dado los filtros en esta página, también lo que se apunta como imagen. */
static int64_t kt_dado(bp_doc *doc) {
    const bp_cuenta *const c = bp_cuenta_de(doc);
    return __atomic_load_n(&c->dec_pagina, __ATOMIC_RELAXED) + __atomic_load_n(&c->dec_imagenes, __ATOMIC_RELAXED);
}

/* Los primeros KT_TABLA bytes de un CMap, para free(); NULL si no hay o ya no queda trabajo. */
static uint8_t *kt_flujo(struct bp_kf_lector *lec, bp_doc *doc, bp_arena *arena, const bp_val *stm, size_t *n_out) {
    *n_out = 0;
    if (!stm || stm->type != BP_VAL_STREAM || lec->queda <= 0) return NULL;
    const size_t off = stm->u.stream.data_off, len = stm->u.stream.data_len;
    if (off > doc->data_len || len > doc->data_len - off || len > 2 * KT_TABLA) return NULL;
    lec->queda -= (int64_t)len + 4096; /* leerlo cuesta aunque no dé nada, como con bloques vacíos */
    const bp_val *d = stm->u.stream.dict, *fil = bp_dict_get_resolved(doc, arena, d, "Filter"), *dp = bp_dict_get_resolved(doc, arena, d, "DecodeParms");
    if (fil && fil->type == BP_VAL_ARRAY && fil->u.arr.len == 1) fil = bp_resolve(doc, arena, fil->u.arr.items[0]);
    uint8_t *b = NULL;
    size_t n = 0;
    if ((bp_val_is_name(fil, "FlateDecode") || bp_val_is_name(fil, "Fl")) && (!dp || dp->type == BP_VAL_NULL)) {
        if (!bp_flate_doc(doc, off, len, &b, &n, KT_TABLA)) { /* roto o de más: lo que haya */
            bp_flate_stream *fs = bp_flate_stream_open(doc, off, len);
            b = fs ? (uint8_t *)malloc(KT_TABLA) : NULL;
            n = 0;
            for (bool fin = false; b && !fin && n < KT_TABLA;) {
                const int64_t r = bp_flate_stream_read(fs, b + n, KT_TABLA - n, &fin);
                if (r < 0 || (r == 0 && !fin)) break;
                n += (size_t)r;
            }
            if (fs) bp_flate_stream_close(fs);
        }
    } else if (len <= (fil && fil->type != BP_VAL_NULL ? KT_TABLA / 16 : KT_TABLA)) {
        const int64_t antes = kt_dado(doc);
        b = bp_decode_stream(doc, arena, stm, &n);
        lec->queda -= kt_dado(doc) - antes;
        if (n > KT_TABLA) n = KT_TABLA;
    }
    lec->queda -= (int64_t)n;
    lec->a_medias |= !b;
    *n_out = b ? n : 0;
    return b;
}

/* El Unicode del nombre de un glifo; de uno compuesto (f_i), el de sus partes. */
static kt_valor kt_de_nombre(kt_fuente *t, const char *s) {
    const uint32_t u = kfp_unicode_de_nombre(s);
    if (u || !strchr(s, '_') || s[0] == '_') return (kt_valor){u, false};
    uint32_t v[KT_UNIDADES];
    int n = 0;
    while (*s && *s != '.' && n < KT_UNIDADES) {
        char parte[32];
        const size_t k = strcspn(s, "_.");
        if (k == 0 || k >= sizeof(parte)) return (kt_valor){0, false};
        memcpy(parte, s, k);
        parte[k] = '\0';
        v[n] = kfp_unicode_de_nombre(parte);
        if (v[n] == 0 || v[n] > 0xFFFF) return (kt_valor){0, false};
        n++;
        s += k + (s[k] == '_');
    }
    return kt_guardar(t, v, n);
}

static void kt_simple(struct bp_kf_lector *lec, bp_doc *doc, bp_arena *arena, const bp_val *fd, bool truetype, bool tipo3, kt_fuente *t) {
    const bp_val *desc = bp_dict_get_resolved(doc, arena, fd, "FontDescriptor");
    const bp_val *enc = bp_dict_get_resolved(doc, arena, fd, "Encoding");
    const bp_val *base = enc && enc->type == BP_VAL_DICT ? bp_dict_get_resolved(doc, arena, enc, "BaseEncoding") : enc;
    /* Sin decir cuál, la estándar (9.6.6.1); una TrueType, la de Windows, que es la que llevan de hecho. Una simbólica incrustada tiene la
     * de su programa, que no se mira: casi siempre son las letras de siempre en su sitio. */
    int tabla = truetype ? 1 : 0;
    if (bp_val_is_name(base, "WinAnsiEncoding")) tabla = 1;
    else if (bp_val_is_name(base, "MacRomanEncoding")) tabla = 2;
    else if (bp_val_is_name(base, "StandardEncoding")) tabla = 0;
    else if (bp_val_is_name(base, "MacExpertEncoding")) tabla = 3;
    for (int c = 0; c < 256 && !tipo3; c++) t->nombre[c].v = tabla == 3 ? kfp_unicode_de_nombre(kfp_nombre_base(3, c)) : kfp_unicode_base(tabla, c);
    const bp_val *dif = enc && enc->type == BP_VAL_DICT ? bp_dict_get_resolved(doc, arena, enc, "Differences") : NULL;
    int64_t cod = 0;
    for (int i = 0; dif && dif->type == BP_VAL_ARRAY && i < dif->u.arr.len && lec->queda > 0; i++, lec->queda -= 8) {
        const bp_val *v = bp_resolve(doc, arena, dif->u.arr.items[i]);
        if (!v) continue;
        if (v->type == BP_VAL_INT || v->type == BP_VAL_REAL) cod = bp_val_int(v, 0);
        else if (v->type == BP_VAL_NAME) {
            if (cod >= 0 && cod < 256 && v->u.str.s) {
                lec->queda -= (int64_t)v->u.str.len;
                t->nombre[cod] = kt_de_nombre(t, v->u.str.s);
            }
            if (cod < 100000) cod++;
        }
    }
    /* anchos: en milésimas o, en una Type 3, en las unidades de su /FontMatrix */
    double em = 0.001;
    const bp_val *fm = tipo3 ? bp_dict_get_resolved(doc, arena, fd, "FontMatrix") : NULL;
    if (fm && fm->type == BP_VAL_ARRAY && fm->u.arr.len == 6) em = kf_num_ok(bp_resolve(doc, arena, fm->u.arr.items[0]), em);
    const bp_val *wv = bp_dict_get_resolved(doc, arena, fd, "Widths");
    const bool hay = wv && wv->type == BP_VAL_ARRAY;
    const int64_t primero = bp_val_int(bp_dict_get_resolved(doc, arena, fd, "FirstChar"), 0);
    const double falta = hay ? em * kf_num_ok(bp_dict_get_resolved(doc, arena, desc, "MissingWidth"), 0.0) : 0.5;
    for (int c = 0; c < 256; c++) {
        const uint64_t i = (uint64_t)c - (uint64_t)primero; /* sin desbordar */
        const bool esta = hay && primero <= c && i < (uint64_t)wv->u.arr.len;
        t->f.ancho[c] = (float)(esta ? em * kf_num_ok(bp_resolve(doc, arena, wv->u.arr.items[i]), 0.0) : falta);
    }
    lec->queda -= 512;
}

/* /W (9.7.4.3): «c [w1 w2 ...]» o «c0 c1 w». */
static void kt_anchos(struct bp_kf_lector *lec, bp_doc *doc, bp_arena *arena, const bp_val *w, bp_kf_fuente *f) {
    int cap = 0;
    for (int i = 0; w && w->type == BP_VAL_ARRAY && i + 1 < w->u.arr.len;) {
        const bp_val *b = bp_resolve(doc, arena, w->u.arr.items[i + 1]);
        const int64_t c0 = bp_val_int(bp_resolve(doc, arena, w->u.arr.items[i]), -1);
        const bool lista = b && b->type == BP_VAL_ARRAY;
        if (!lista && i + 2 >= w->u.arr.len) break;
        const bool cabe = c0 >= 0 && c0 <= 0xFFFFFFFFLL; /* antes de sumarle nada */
        const int64_t c1 = !cabe ? -1 : lista ? c0 + b->u.arr.len - 1 : bp_val_int(b, -1);
        const int nuevos = lista ? b->u.arr.len : 1;
        if (f->n_anchos + (int64_t)nuevos > KF_MAX_ANCHOS || (lec->queda -= 8 + 8 * (int64_t)nuevos) <= 0) break;
        if (cabe && c1 >= c0 && c1 <= 0xFFFFFFFFLL) {
            if (f->n_anchos + nuevos > cap) {
                cap = 2 * (f->n_anchos + nuevos);
                kf_ancho *q = (kf_ancho *)realloc(f->anchos, (size_t)cap * sizeof(*q));
                if (!q) {
                    lec->a_medias = true;
                    break;
                }
                f->anchos = q;
            }
            for (int k = 0; k < nuevos; k++) {
                const bp_val *v = bp_resolve(doc, arena, lista ? b->u.arr.items[k] : w->u.arr.items[i + 2]);
                f->anchos[f->n_anchos++] = (kf_ancho){(uint32_t)(c0 + k), (uint32_t)(lista ? c0 + k : c1), (float)(kf_num_ok(v, 0.0) / 1000.0)};
            }
        }
        i += lista ? 2 : 3;
    }
    if (f->n_anchos > 1) qsort(f->anchos, (size_t)f->n_anchos, sizeof(kf_ancho), kf_cmp_ancho);
}

static void kt_compuesta(struct bp_kf_lector *lec, bp_doc *doc, bp_arena *arena, const bp_val *fd, kt_fuente *t) {
    bp_kf_fuente *const f = &t->f;
    const bp_val *cidf = bp_dict_get_resolved(doc, arena, fd, "DescendantFonts"), *enc = bp_dict_get_resolved(doc, arena, fd, "Encoding");
    if (cidf && cidf->type == BP_VAL_ARRAY) cidf = cidf->u.arr.len > 0 ? bp_resolve(doc, arena, cidf->u.arr.items[0]) : NULL;
    f->compuesta = f->cmap_identidad = true;
    if (enc && enc->type == BP_VAL_NAME && enc->u.str.s) {
        const char *nm = enc->u.str.s;
        const size_t l = strlen(nm);
        if (strncmp(nm, "Identity-", 9) != 0 && kf_cmap_predefinido(f, nm, l)) f->cmap_identidad = false;
        else f->vertical = l >= 2 && nm[l - 2] == '-' && nm[l - 1] == 'V';
    } else if (enc && enc->type == BP_VAL_STREAM) {
        const bp_val *padre = bp_dict_get_resolved(doc, arena, enc->u.stream.dict, "UseCMap");
        const bool con_padre = padre && padre->type == BP_VAL_NAME && padre->u.str.s && kf_cmap_predefinido(f, padre->u.str.s, strlen(padre->u.str.s));
        size_t n = 0;
        uint8_t *d = kt_flujo(lec, doc, arena, enc, &n);
        f->vertical = false;
        if (d) kf_cmap_leer(f, d, n, false, con_padre);
        free(d);
        if (bp_val_int(bp_dict_get_resolved(doc, arena, enc->u.stream.dict, "WMode"), 0) == 1) f->vertical = true;
        if (f->cmap.n > 0) {
            f->cmap_identidad = false;
            if (f->n_esp == 0) kf_espacio_mas(f, 0, 0xFFFF, 2);
        }
    }
    kf_rangos_ordenar(&f->cmap, false);
    kf_rangos_ordenar(&f->notdef, true);
    if (t->u.n == 0 && !t->u_codigo)
        kf_unicode_de_cid(lec->de_cid, f, bp_dict_get_resolved(doc, arena, bp_dict_get_resolved(doc, arena, cidf, "CIDSystemInfo"), "Ordering"));
    if (f->con_tablas) lec->queda -= 1 << 18; /* inflar y ordenar las de Adobe */
    f->dw = kf_num_ok(bp_dict_get_resolved(doc, arena, cidf, "DW"), 1000.0) / 1000.0;
    f->dw2_w1 = -1.0;
    const bp_val *dw2 = bp_dict_get_resolved(doc, arena, cidf, "DW2");
    if (dw2 && dw2->type == BP_VAL_ARRAY && dw2->u.arr.len >= 2) f->dw2_w1 = kf_num_ok(bp_resolve(doc, arena, dw2->u.arr.items[1]), -1000.0) / 1000.0;
    kt_anchos(lec, doc, arena, bp_dict_get_resolved(doc, arena, cidf, "W"), f);
}

static void kt_liberar(kt_fuente *t) {
    free(t->u.v);
    free(t->largos);
    if (!t->f.unicode_prestado) free(t->f.unicode.v);
    free(t->f.cmap.v);
    free(t->f.notdef.v);
    free(t->f.anchos);
    free(t);
}

static void kt_vaciar(struct bp_kf_lector *lec) {
    for (int i = 0; i < lec->n; i++) kt_liberar(lec->v[i]);
    for (int i = 0; i < KF_N_COLECCIONES; i++) free(lec->de_cid[i].v);
    free(lec->v);
    kf_indice_liberar(&lec->ind);
    memset(lec, 0, sizeof(*lec));
}

bp_kf_lector *bp_kf_lector_nuevo(void) { return (bp_kf_lector *)calloc(1, sizeof(bp_kf_lector)); }

void bp_kf_lector_pagina(bp_kf_lector *lec) {
    if (lec->a_medias || lec->guardado > KT_GUARDADO) kt_vaciar(lec);
    lec->ult_recursos = NULL;
    lec->queda = KT_TRABAJO;
}

void bp_kf_lector_liberar(bp_kf_lector *lec) {
    if (lec) kt_vaciar(lec);
    free(lec);
}

/* Sin sitio, o sin trabajo, para una fuente más: la página acaba aquí, y no con los bytes de sus cadenas como si fueran letras. */
static const bp_kf_fuente *kt_rendirse(bp_kf_lector *lec) {
    lec->queda = 0;
    return NULL;
}

bool bp_kf_lector_agotado(const bp_kf_lector *lec) { return lec->queda <= 0; }

const bp_kf_fuente *bp_kf_lector_fuente(bp_kf_lector *lec, bp_doc *doc, bp_arena *arena, const bp_val *resources, const char *nombre) {
    lec->queda -= 16;
    const bool corto = strlen(nombre) < sizeof(lec->ult_nombre);
    if (corto && lec->ult_recursos == resources && resources && strcmp(lec->ult_nombre, nombre) == 0) return lec->ult ? &lec->ult->f : NULL;
    const bp_val *fs = resources ? bp_dict_get_resolved(doc, arena, resources, "Font") : NULL;
    if (!fs || fs->type != BP_VAL_DICT) return NULL;
    lec->queda -= fs->u.dict.len;
    bp_val *const crudo = bp_dict_get(fs, nombre);
    if (!crudo) return NULL;
    if (lec->queda <= 0 || lec->guardado > 2 * KT_GUARDADO) return kt_rendirse(lec);
    uint64_t clave = 0;
    if (crudo->type == BP_VAL_REF) clave = KF_CLAVE_REF(crudo->u.ref.num);
    else {
        int presu = 4096;
        clave = (kf_huella(crudo, 0, 1469598103934665603ULL, &presu) & 0x7FFFFFFFFFFFFFFFULL) | 1u;
        lec->queda -= 4096 - presu;
    }
    kt_fuente *t = NULL;
    const int i = kf_indice_buscar(&lec->ind, clave);
    if (i >= 0) t = lec->v[i];
    else {
        const bp_val *fd = bp_resolve(doc, arena, crudo);
        if (!fd || fd->type != BP_VAL_DICT) return NULL;
        if (lec->n == lec->cap) {
            const int nc = lec->cap ? 2 * lec->cap : 16;
            kt_fuente **q = (kt_fuente **)realloc(lec->v, (size_t)nc * sizeof(*q));
            if (!q) return kt_rendirse(lec);
            lec->v = q;
            lec->cap = nc;
        }
        if (!(t = (kt_fuente *)calloc(1, sizeof(*t)))) return kt_rendirse(lec);
        if (!kf_indice_poner(&lec->ind, clave, lec->n)) {
            free(t);
            return kt_rendirse(lec);
        }
        lec->v[lec->n++] = t;
        const bp_val *tu = bp_dict_get_resolved(doc, arena, fd, "ToUnicode"), *sub = bp_dict_get_resolved(doc, arena, fd, "Subtype");
        t->u_codigo = bp_val_is_name(tu, "Identity-H") || bp_val_is_name(tu, "Identity-V");
        size_t n = 0;
        uint8_t *d = kt_flujo(lec, doc, arena, tu, &n);
        if (d) kt_tounicode(t, d, n);
        free(d);
        kf_rangos_ordenar(&t->u, false);
        if (bp_val_is_name(sub, "Type0")) kt_compuesta(lec, doc, arena, fd, t);
        else kt_simple(lec, doc, arena, fd, bp_val_is_name(sub, "TrueType"), bp_val_is_name(sub, "Type3"), t);
        lec->queda -= 1024;
        lec->a_medias |= lec->queda <= 0 || bp_dec_agotada(doc) || t->u.falta || t->f.cmap.falta || t->f.notdef.falta || t->f.unicode.falta;
        lec->guardado += sizeof(*t) + ((size_t)t->u.cap + (size_t)t->f.cmap.cap + (size_t)t->f.notdef.cap) * sizeof(kf_rango) +
                         (t->f.unicode_prestado ? 0 : (size_t)t->f.unicode.cap * sizeof(kf_rango)) + t->cap_largos + (size_t)t->f.n_anchos * 2 * sizeof(kf_ancho);
    }
    if (corto) {
        lec->ult_recursos = resources;
        lec->ult = t;
        strcpy(lec->ult_nombre, nombre);
    }
    return &t->f;
}

/* Lo que da u al código cod, de nb bytes. */
static kt_valor kt_buscar(const kf_rangos *u, uint32_t cod, int nb) {
    const kf_rango *r = kf_rango_de(u, cod, nb);
    if (!r) return (kt_valor){0, false};
    if (r->largo) return (kt_valor){r->val, true};
    const uint64_t v = (uint64_t)r->val + (cod - r->lo);
    return (kt_valor){v <= 0x10FFFF ? (uint32_t)v : 0, false};
}

/* Escribe el texto guardado en sitio, si está entero en largos y cabe en BP_KF_LEER_SITIO. */
static size_t kt_largo(const kt_fuente *t, size_t sitio, char *o) {
    const size_t n = sitio < t->n_largos ? t->largos[sitio] : 0;
    if (sitio >= t->n_largos || n > BP_KF_LEER_SITIO || n >= t->n_largos - sitio) return kt_caracter(KT_NO_SE, o);
    memcpy(o, t->largos + sitio + 1, n);
    return n;
}

size_t bp_kf_leer(bp_kf_lector *lec, const bp_kf_fuente *f, const uint8_t *s, size_t n, size_t *pos, char *o, size_t cap, bp_kf_avance *av) {
    const kt_fuente *const t = (const kt_fuente *)f;
    size_t k = 0;
    while (*pos < n && k + BP_KF_LEER_SITIO <= cap && lec->queda > 0) {
        uint32_t cod = s[*pos], cid = cod, de_cid = 0;
        kt_valor u = {0, false};
        bool espacio = cod == 32;
        const int nb = f->compuesta ? kf_sig_cid(f, s, n, *pos, &cod, &cid, &espacio) : 1;
        *pos += (size_t)nb;
        if (t->u_codigo) u.v = cod;
        else if (t->u.n > 0) { /* hay /ToUnicode que escriben los códigos con otra medida que la suya */
            u = kt_buscar(&t->u, cod, nb);
            for (int m = 1; !u.largo && !u.v && m <= 2; m++)
                if (m != nb) u = kt_buscar(&t->u, cod, m);
        }
        if (!u.largo && !u.v && !f->compuesta) u = t->nombre[cod];
        if (!u.largo && !u.v && f->unicode_por_cid && kf_rango_buscar(&f->unicode, cid, 4, &de_cid)) u.v = de_cid & ~KF_GIRA;
        const size_t escrito = u.largo ? kt_largo(t, u.v, o + k) : kt_caracter(u.v ? u.v : KT_NO_SE, o + k);
        k += escrito;
        lec->queda -= 16 + 4 * (int64_t)escrito;
        double w = f->dw;
        if (!f->compuesta) w = (double)f->ancho[cod];
        else if (f->vertical) w = f->dw2_w1;
        else if (f->n_anchos > 0) {
            int a = 0, b = f->n_anchos;
            while (a < b) {
                const int m = a + (b - a) / 2;
                if (f->anchos[m].c0 <= cid) a = m + 1;
                else b = m;
            }
            if (a > 0 && cid <= f->anchos[a - 1].c1) w = (double)f->anchos[a - 1].w;
        }
        av->em += w;
        av->letras++;
        av->espacios += espacio;
    }
    return k;
}
