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

#define BP_CS_DEFECTO_CAMBIOS 8

typedef struct bp_cs_defecto {
    bool hay;
    bp_val *v[3]; /* de DeviceGray, DeviceRGB y DeviceCMYK; NULL si vale el de dispositivo */
    /* últimos espacios cambiados: un contenido repite los mismos `cs` */
    const bp_val *de[BP_CS_DEFECTO_CAMBIOS];
    bp_val *a[BP_CS_DEFECTO_CAMBIOS];
    int sig;
} bp_cs_defecto;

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
    d->hay = false;
    const bp_val *cs = resources ? bp_dict_get(resources, "ColorSpace") : NULL;
    if (!cs) return;
    cs = bp_resolve(doc, arena, (bp_val *)cs);
    for (int i = 0; i < 3; i++) {
        bp_val *v = bp_dict_get(cs, clave[i]);
        if (i == 0) memset(d, 0, sizeof(*d));
        v = v ? bp_resolve(doc, arena, v) : NULL;
        if (!v || v->type != BP_VAL_ARRAY) continue; /* con un nombre solo puede ser uno de dispositivo */
        bp_val *obj = NULL;
        const bp_cs_kind k = bp_classify_cs(doc, arena, v, &obj);
        if (k == propio[i] || k == BP_CS_LAB || k == BP_CS_INDEXED || k == BP_CS_PATTERN) continue;
        if (k == BP_CS_SEPARATION && comps[i] != 1) continue;
        if (k == BP_CS_DEVICEN) {
            const bp_val *t = v->u.arr.len > 1 ? bp_resolve(doc, arena, v->u.arr.items[1]) : NULL;
            if (!t || t->type != BP_VAL_ARRAY || t->u.arr.len != comps[i]) continue;
        }
        if ((k == BP_CS_GRAY || k == BP_CS_RGB || k == BP_CS_CMYK)) continue; /* de otro número de componentes */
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
    bp_val *copia = (bp_val *)bp_arena_alloc(arena, sizeof(bp_val));
    bp_val **items = (bp_val **)bp_arena_alloc(arena, (size_t)v->u.arr.len * sizeof(bp_val *));
    if (!copia || !items) return cs;
    *copia = *v;
    memcpy(items, v->u.arr.items, (size_t)v->u.arr.len * sizeof(bp_val *));
    items[base] = nueva;
    copia->u.arr.items = items;
    copia->u.arr.cap = v->u.arr.len;
    return copia;
}

/* Lo mismo para el operando de cs y CS, que se repite. */
static bp_val *bp_cs_defecto_operador(bp_doc *doc, bp_arena *arena, bp_cs_defecto *d, bp_val *cs) {
    if (!cs) return NULL;
    for (int i = 0; i < BP_CS_DEFECTO_CAMBIOS; i++)
        if (d->de[i] == cs) return d->a[i];
    bp_val *r = bp_cs_con_defecto(doc, arena, d, cs, 0);
    d->de[d->sig] = cs;
    d->a[d->sig] = r;
    d->sig = (d->sig + 1) % BP_CS_DEFECTO_CAMBIOS;
    return r;
}

/* La imagen o el sombreado v, que se pinta con resources: él mismo o, si cambia su /ColorSpace, una copia en *copia sin
 * número de objeto, para que las cachés no la confundan con el que se pinta con otros recursos. */
static const bp_val *bp_objeto_con_defecto(bp_doc *doc, bp_arena *arena, const bp_val *resources, const bp_val *v,
                                           bp_val *copia) {
    const bp_val *dict = v && v->type == BP_VAL_STREAM ? v->u.stream.dict : v;
    bp_val *cs = bp_dict_get(dict, "ColorSpace");
    if (!cs) return v;
    bp_cs_defecto d;
    bp_cs_defecto_leer(doc, arena, resources, &d);
    if (!d.hay) return v;
    bp_val *nuevo = bp_cs_con_defecto(doc, arena, &d, cs, 0);
    if (nuevo == cs) return v;
    const int n = dict->u.dict.len;
    bp_val *nd = (bp_val *)bp_arena_alloc(arena, sizeof(bp_val));
    bp_dict_kv *kvs = (bp_dict_kv *)bp_arena_alloc(arena, (size_t)n * sizeof(bp_dict_kv));
    if (!nd || !kvs) return v;
    *nd = *dict;
    memcpy(kvs, dict->u.dict.kvs, (size_t)n * sizeof(bp_dict_kv));
    for (int i = 0; i < n; i++)
        if (kvs[i].val == cs) kvs[i].val = nuevo;
    nd->u.dict.kvs = kvs;
    nd->u.dict.cap = n;
    nd->u.dict.obj_num = 0;
    *copia = *v;
    if (v->type != BP_VAL_STREAM) {
        *copia = *nd;
    } else {
        copia->u.stream.dict = nd;
        copia->u.stream.obj_num = -1;
    }
    return copia;
}
