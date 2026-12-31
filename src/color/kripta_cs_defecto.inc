/* SPDX-License-Identifier: AGPL-3.0-only */
/* Espacios de color por defecto (ISO 32000-1, 8.6.5.6). Kripta Studios, 2026-12-23. Incluido por bp_render.c.
 *
 * DefaultGray, DefaultRGB y DefaultCMYK, en /Resources /ColorSpace, sustituyen a DeviceGray, DeviceRGB y DeviceCMYK en
 * todo lo que se pinta con esos recursos: los operadores de color, las imágenes, los sombreados y el espacio en que se
 * apoya uno especial (la base de Indexed y de Pattern, la alternativa de Separation y de DeviceN). Lo que el propio
 * espacio por defecto lleve dentro no se sustituye.
 *
 * Los tres intérpretes de color del motor (bp_render.c, bp_stream.c y bp_mesh_pat.c) no saben nada de esto: reciben el
 * espacio ya cambiado. Uno que el motor dibuja igual que el de dispositivo (ICCBased con sus componentes, sobre todo) no
 * cuenta, y así esas páginas siguen por las vías rápidas. */

/* Lo que ya se ha cambiado, por la dirección del original: cada espacio y cada diccionario se copian una vez por contenido,
 * se pinten las veces que se pinten. Direccionamiento abierto, con 2^k sitios y llena hasta la mitad; vive en la arena. */
typedef struct bp_cs_cambios {
    struct { const bp_val *de; bp_val *a; } *s;
    int cap, n;
} bp_cs_cambios;

typedef struct bp_cs_defecto {
    bool hay;
    bp_val *v[3]; /* de DeviceGray, DeviceRGB y DeviceCMYK; NULL si vale el de dispositivo */
    const bp_val *recursos; /* de quién son */
    bp_cs_cambios espacios, objetos;
} bp_cs_defecto;

static int bp_cs_cambio_sitio(const bp_cs_cambios *t, const bp_val *de) {
    uint64_t h = (uint64_t)(uintptr_t)de * 0x9E3779B97F4A7C15ull;
    int i = (int)(h >> 33) & (t->cap - 1);
    while (t->s[i].de && t->s[i].de != de) i = (i + 1) & (t->cap - 1);
    return i;
}

/* En qué se cambió de, o NULL si aún no se ha cambiado. */
static bp_val *bp_cs_cambio(const bp_cs_cambios *t, const bp_val *de) {
    return t->cap ? t->s[bp_cs_cambio_sitio(t, de)].a : NULL;
}

/* Sin memoria no se apunta: la próxima vez se copia otra vez. */
static void bp_cs_cambio_apuntar(bp_arena *arena, bp_cs_cambios *t, const bp_val *de, bp_val *a) {
    if (2 * t->n >= t->cap) {
        if (t->cap > INT_MAX / 4) return;
        bp_cs_cambios m = {.cap = t->cap ? 2 * t->cap : 16, .n = t->n};
        m.s = bp_arena_alloc(arena, (size_t)m.cap * sizeof(*m.s));
        if (!m.s) return;
        memset(m.s, 0, (size_t)m.cap * sizeof(*m.s));
        for (int i = 0; i < t->cap; i++)
            if (t->s[i].de) m.s[bp_cs_cambio_sitio(&m, t->s[i].de)] = t->s[i];
        *t = m;
    }
    const int i = bp_cs_cambio_sitio(t, de);
    t->s[i].de = de;
    t->s[i].a = a;
    t->n++;
}

/* La máscara suave m que pone el ExtGState gsd, para bp_mascara_suave, que la reconoce por la dirección. Si va escrita dentro, la
 * comparten todas las lecturas de gsd, y cada nombre tiene que tener la suya: la que se guarda para toda la superficie no da los mismos
 * bordes que la de la caja de un objeto. Es de cita, la entrada de los recursos que lo nombra, y no de gsd: si bp_res_lookup lo vuelve a
 * leer, es la misma, y no se dibuja otra vez ni gasta lo que la página tiene para grupos. */
static bp_val *bp_gs_mascara(bp_arena *arena, bp_func_cache *fc, const bp_val *cita, const bp_val *gsd, bp_val *m) {
    if (bp_dict_get(gsd, "SMask") != m) return m; /* citada: ya es otra en cada gs */
    if (!fc->mascaras_gs) {
        fc->mascaras_gs = (bp_cs_cambios *)bp_arena_alloc(arena, sizeof(*fc->mascaras_gs));
        if (!fc->mascaras_gs) return m;
        memset(fc->mascaras_gs, 0, sizeof(*fc->mascaras_gs));
    }
    if (!cita) cita = gsd;
    bp_val *c = bp_cs_cambio(fc->mascaras_gs, cita);
    if (c || !(c = (bp_val *)bp_arena_alloc(arena, sizeof(*c)))) return c ? c : m;
    *c = *m;
    bp_cs_cambio_apuntar(arena, fc->mascaras_gs, cita, c);
    return c;
}

/* 0, 1 o 2 si es DeviceGray, DeviceRGB o DeviceCMYK (o su abreviatura en una imagen en línea); si no, -1. */
static int bp_cs_dispositivo(const bp_val *v) {
    static const char *const n[3][2] = {{"DeviceGray", "G"}, {"DeviceRGB", "RGB"}, {"DeviceCMYK", "CMYK"}};
    for (int i = 0; i < 3; i++)
        if (bp_val_is_name(v, n[i][0]) || bp_val_is_name(v, n[i][1])) return i;
    return -1;
}

/* Los que hay en resources y cambian algo. Tienen que tener las componentes del que sustituyen y no ser Lab, Indexed ni
 * Pattern. */
static void bp_cs_defecto_leer(bp_doc *doc, bp_arena *arena, const bp_val *resources, bp_cs_defecto *d) {
    static const char *const clave[3] = {"DefaultGray", "DefaultRGB", "DefaultCMYK"};
    static const bp_cs_kind propio[3] = {BP_CS_GRAY, BP_CS_RGB, BP_CS_CMYK};
    static const int comps[3] = {1, 3, 4};
    memset(d, 0, sizeof(*d));
    const bp_val *cs = resources ? bp_dict_get(resources, "ColorSpace") : NULL;
    if (!cs) return;
    cs = bp_resolve(doc, arena, (bp_val *)cs);
    for (int i = 0; i < 3; i++) {
        bp_val *v = bp_dict_get(cs, clave[i]);
        v = v ? bp_resolve(doc, arena, v) : NULL;
        if (!v || v->type != BP_VAL_ARRAY) continue; /* con un nombre solo puede ser uno de dispositivo */
        bp_val *obj = NULL;
        const bp_cs_kind k = bp_classify_cs(doc, arena, v, &obj);
        if ((k == propio[i] && !obj) || k == BP_CS_LAB || k == BP_CS_INDEXED || k == BP_CS_PATTERN) continue;
        if (k == BP_CS_SEPARATION && comps[i] != 1) continue;
        if (k == BP_CS_DEVICEN) {
            const bp_val *t = v->u.arr.len > 1 ? bp_resolve(doc, arena, v->u.arr.items[1]) : NULL;
            if (!t || t->type != BP_VAL_ARRAY || t->u.arr.len != comps[i]) continue;
        }
        if (k == BP_CS_GRAY || k == BP_CS_RGB || (k == BP_CS_CMYK && comps[i] != 4) || (k == BP_CS_CALGRAY && comps[i] != 1) ||
            (k == BP_CS_CALRGB && comps[i] != 3)) continue; /* de otro número de componentes */
        d->v[i] = v;
        d->hay = true;
    }
}

bool bp_cs_hay_defecto(bp_doc *doc, bp_arena *arena, const bp_val *resources) {
    bp_cs_defecto d;
    bp_cs_defecto_leer(doc, arena, resources, &d);
    return d.hay;
}

/* El espacio con el que se pinta lo que pide cs, que es él mismo si no hay nada que cambiar. */
static bp_val *bp_cs_con_defecto(bp_doc *doc, bp_arena *arena, const bp_cs_defecto *d, bp_val *cs, int prof) {
    bp_val *v = cs ? bp_resolve(doc, arena, cs) : NULL;
    if (!v || prof > 8) return cs;
    const int i = bp_cs_dispositivo(v);
    if (i >= 0) return d->v[i] ? d->v[i] : cs;
    if (v->type != BP_VAL_ARRAY || v->u.arr.len < 2) return cs;
    const bp_val *tag = bp_resolve(doc, arena, v->u.arr.items[0]);
    int base = 0;
    if (bp_val_is_name(tag, "Indexed") || bp_val_is_name(tag, "Pattern")) base = 1;
    if (bp_val_is_name(tag, "Separation") || bp_val_is_name(tag, "DeviceN")) base = 2;
    if (base == 0 || base >= v->u.arr.len) return cs;
    bp_val *nueva = bp_cs_con_defecto(doc, arena, d, v->u.arr.items[base], prof + 1);
    if (nueva == v->u.arr.items[base]) return cs;
    const int n = v->u.arr.len < 5 ? v->u.arr.len : 5; /* DeviceN, el que más lleva; lo que venga detrás sobra */
    bp_val *copia = (bp_val *)bp_arena_alloc(arena, sizeof(bp_val));
    bp_val **items = (bp_val **)bp_arena_alloc(arena, (size_t)n * sizeof(bp_val *));
    if (!copia || !items) return cs;
    *copia = *v;
    memcpy(items, v->u.arr.items, (size_t)n * sizeof(bp_val *));
    items[base] = nueva;
    copia->u.arr.items = items;
    copia->u.arr.len = copia->u.arr.cap = n;
    return copia;
}

/* Lo mismo para el operando de cs y CS, que se repite. */
static bp_val *bp_cs_defecto_operador(bp_doc *doc, bp_arena *arena, bp_cs_defecto *d, bp_val *cs) {
    if (!cs) return NULL;
    bp_val *r = bp_cs_cambio(&d->espacios, cs);
    if (r) return r;
    r = bp_cs_con_defecto(doc, arena, d, cs, 0);
    bp_cs_cambio_apuntar(arena, &d->espacios, cs, r);
    return r;
}

/* Los de resources, que el intérprete recuerda en fc (nace a cero): el puntero vale hasta que se pidan los de otros. */
static bp_cs_defecto *bp_cs_defecto_de(bp_doc *doc, bp_arena *arena, bp_func_cache *fc, const bp_val *resources) {
    static bp_cs_defecto ninguno;
    if (!fc->defecto) {
        fc->defecto = (bp_cs_defecto *)bp_arena_alloc(arena, sizeof(bp_cs_defecto));
        if (!fc->defecto) return &ninguno;
        memset(fc->defecto, 0, sizeof(bp_cs_defecto));
    }
    if (fc->defecto->recursos != resources) {
        bp_cs_defecto_leer(doc, arena, resources, fc->defecto);
        fc->defecto->recursos = resources;
    }
    return fc->defecto;
}

/* ¿Se mira la clave k al pintar una imagen o un sombreado? */
static bool bp_dic_de_pintar(const char *k) {
    static const char *const n[] = {
        "Type", "Subtype", "Width", "Height", "BitsPerComponent", "ColorSpace", "Decode", "DecodeParms", "Filter", "ImageMask", "Interpolate",
        "Intent", "Length", "Mask", "SMask", "SMaskInData", "Matte", "OC", "Alternates", "Metadata", "Name", "DP", "F", "W", "H", "BPC", "CS",
        "D", "IM", "I", "L", "ShadingType", "Background", "BBox", "AntiAlias", "Function", "Coords", "Domain", "Extend", "Matrix",
        "BitsPerCoordinate", "BitsPerFlag", "VerticesPerRow"};
    for (size_t i = 0; i < sizeof(n) / sizeof(n[0]); i++)
        if (strcmp(k, n[i]) == 0) return true;
    return false;
}

/* dict con nuevo en vez de cs, o él mismo si son iguales. De uno ancho, que se copia en cada uso, solo lo que se mira. */
static const bp_val *bp_dic_con_espacio(bp_arena *arena, const bp_val *dict, const bp_val *cs, bp_val *nuevo) {
    if (nuevo == cs) return dict;
    const bool ancho = dict->u.dict.len > BP_DIC_CORTO;
    int n = ancho ? 0 : dict->u.dict.len;
    for (int i = 0; ancho && i < dict->u.dict.len; i++) n += bp_dic_de_pintar(dict->u.dict.kvs[i].key);
    bp_val *nd = (bp_val *)bp_arena_alloc(arena, sizeof(bp_val));
    bp_dict_kv *kvs = (bp_dict_kv *)bp_arena_alloc(arena, (size_t)n * sizeof(bp_dict_kv));
    if (!nd || !kvs) return dict;
    *nd = *dict;
    for (int i = 0, q = 0; i < dict->u.dict.len; i++) {
        if (ancho && !bp_dic_de_pintar(dict->u.dict.kvs[i].key)) continue;
        kvs[q] = dict->u.dict.kvs[i];
        if (kvs[q].val == cs) kvs[q].val = nuevo;
        q++;
    }
    nd->u.dict.kvs = kvs;
    nd->u.dict.len = nd->u.dict.cap = n;
    if (ancho) nd->u.dict.orden = NULL;
    nd->u.dict.obj_num = 0;
    return nd;
}

/* La imagen o el sombreado v, que se pinta con resources: él mismo o, si cambia su /ColorSpace, una copia en *copia sin
 * número de objeto, para que las cachés no la confundan con el que se pinta con otros recursos. */
static const bp_val *bp_objeto_con_defecto(bp_doc *doc, bp_arena *arena, bp_func_cache *fc, const bp_val *resources,
                                           const bp_val *v, bp_val *copia) {
    const bp_val *dict = v && v->type == BP_VAL_STREAM ? v->u.stream.dict : v;
    bp_val *cs = bp_dict_get(dict, "ColorSpace");
    if (!cs) return v;
    bp_cs_defecto *d = bp_cs_defecto_de(doc, arena, fc, resources);
    if (!d->hay) return v;
    const bp_val *nd = bp_cs_cambio(&d->objetos, dict);
    if (!nd) {
        nd = bp_dic_con_espacio(arena, dict, cs, bp_cs_defecto_operador(doc, arena, d, cs));
        bp_cs_cambio_apuntar(arena, &d->objetos, dict, (bp_val *)nd);
    }
    if (nd == dict) return v;
    *copia = *v;
    if (v->type != BP_VAL_STREAM) {
        *copia = *nd;
    } else {
        copia->u.stream.dict = (bp_val *)nd;
        copia->u.stream.obj_num = -1;
    }
    return copia;
}
