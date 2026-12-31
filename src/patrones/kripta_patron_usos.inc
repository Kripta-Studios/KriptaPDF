/* SPDX-License-Identifier: AGPL-3.0-only */
/* Cuántos rellenos de la página usan cada patrón (Kripta Studios, 2026-12-26). Lo incluye bp_render.c tras bp_load_page_contents.
 *
 * Un patrón que la página usa en un solo relleno se puede pintar a su resolución (bp_patron_una). Con varios, cada uno necesitaría su
 * celda, y sale más barata la ampliada, que vale para todos. Se cuentan en el contenido y no según se dibujan, porque una ventana no
 * dibuja los que no ve. Solo se hace si un relleno lo pregunta, y de una vez para todos los de la página. */

#define BP_PATRON_USOS_CRUDO (128u * 1024u)         /* contenidos comprimidos mayores: ninguno se da por único */
#define BP_PATRON_USOS_BYTES ((size_t)16 << 20)     /* ni descomprimidos mayores que estos */
#define BP_PATRON_USOS_NIVELES 256                  /* ni con más q anidados */

/* Empieza la página page. */
static void bp_patron_usos_pagina(const bp_page_resolved *page) {
    bp_patron_usos = (bp_patron_usos_de){.dicc = page->page_dict, .res = page->resources};
}

/* El sitio de obj en la tabla de t, de cap (potencia de dos) sitios. */
static bp_patron_uso *bp_patron_uso_de(bp_patron_uso *t, uint32_t cap, int obj) {
    uint32_t i = ((uint32_t)obj * 2654435761u) & (cap - 1u);
    while (t[i].obj != 0 && t[i].obj != obj) i = (i + 1u) & (cap - 1u);
    return &t[i];
}

static inline bool bp_patron_regular(uint8_t c) { return !bp_is_ws(c) && !bp_is_delim(c); }

/* El final de la cadena entre paréntesis que empieza en p. */
static const uint8_t *bp_patron_tras_cadena(const uint8_t *p, const uint8_t *fin) {
    int nivel = 0;
    for (; p < fin; p++) {
        if (*p == '\\') p++;
        else if (*p == '(') nivel++;
        else if (*p == ')' && --nivel == 0) return p + 1;
    }
    return fin;
}

/* Recorre el contenido [p, fin) y suma en usos los rellenos de cada patrón de dicc. false si algo no se entiende. */
static bool bp_patron_usos_contar(const uint8_t *p, const uint8_t *fin, const bp_val *dicc, bp_patron_uso *usos, uint32_t cap) {
    int32_t pila[BP_PATRON_USOS_NIVELES], act = 0; /* objeto del patrón con el que se rellena, o 0 */
    int n = 0;
    uint32_t distintos = 0;
    char nombre[KF_NOMBRE_MAX + 1] = "";
    while (p < fin) {
        const uint8_t c = *p;
        if (c == '(') {
            p = bp_patron_tras_cadena(p, fin);
        } else if (c == '%') {
            while (p < fin && *p != '\n' && *p != '\r') p++;
        } else if (c == '/') {
            const uint8_t *q = ++p;
            while (p < fin && bp_patron_regular(*p)) p++;
            const size_t k = (size_t)(p - q);
            if (k == 0 || k > KF_NOMBRE_MAX || memchr(q, '#', k)) {
                nombre[0] = '\0';
            } else {
                memcpy(nombre, q, k);
                nombre[k] = '\0';
            }
        } else if (!bp_patron_regular(c)) {
            p++;
        } else {
            const uint8_t *q = p;
            while (p < fin && bp_patron_regular(*p)) p++;
            const size_t k = (size_t)(p - q);
            if (k > 3 || (c >= '+' && c <= '9')) continue; /* números, y órdenes que no cambian nada de esto */
            const uint32_t op = c | (k > 1 ? (uint32_t)q[1] << 8 : 0u) | (k > 2 ? (uint32_t)q[2] << 16 : 0u);
#define BP_USOS_OP(a, b, c) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16)
            switch (op) {
            case BP_USOS_OP('q', 0, 0):
                if (n == BP_PATRON_USOS_NIVELES) return false;
                pila[n++] = act;
                break;
            case BP_USOS_OP('Q', 0, 0):
                if (n > 0) act = pila[--n];
                break;
            case BP_USOS_OP('s', 'c', 'n'): case BP_USOS_OP('s', 'c', 0): {
                const bp_val *v = nombre[0] ? bp_dict_get(dicc, nombre) : NULL;
                act = v && v->type == BP_VAL_REF && v->u.ref.num > 0 ? v->u.ref.num : 0;
                if (!act) break;
                bp_patron_uso *u = bp_patron_uso_de(usos, cap, act);
                if (u->obj == 0) {
                    if (++distintos > cap / 2u) return false;
                    u->obj = act;
                }
                break;
            }
            case BP_USOS_OP('g', 0, 0): case BP_USOS_OP('r', 'g', 0): case BP_USOS_OP('k', 0, 0): case BP_USOS_OP('c', 's', 0):
                act = 0;
                break;
            case BP_USOS_OP('f', 0, 0): case BP_USOS_OP('F', 0, 0): case BP_USOS_OP('f', '*', 0): case BP_USOS_OP('B', 0, 0):
            case BP_USOS_OP('B', '*', 0): case BP_USOS_OP('b', 0, 0): case BP_USOS_OP('b', '*', 0): case BP_USOS_OP('T', 'j', 0):
            case BP_USOS_OP('T', 'J', 0): case BP_USOS_OP('\'', 0, 0): case BP_USOS_OP('"', 0, 0):
                if (act) bp_patron_uso_de(usos, cap, act)->n++;
                break;
            case BP_USOS_OP('B', 'I', 0): return false; /* los datos de una imagen en línea no son órdenes */
            default: break;
            }
#undef BP_USOS_OP
            nombre[0] = '\0';
        }
    }
    return true;
}

/* ¿Usa la página el patrón del objeto obj en un solo relleno? resources: los del contenido que lo pide. */
static bool bp_patron_uso_unico(bp_doc *doc, bp_arena *arena, const bp_val *resources, int obj) {
    bp_patron_usos_de *u = &bp_patron_usos;
    if (obj <= 0 || !u->res || resources != u->res) return false;
    if (!u->hecho) {
        u->hecho = true;
        const bp_val *cont = bp_dict_get_resolved(doc, arena, u->dicc, "Contents");
        const bp_val *dicc = bp_dict_get_resolved(doc, arena, u->res, "Pattern");
        size_t crudo = 0, n = 0;
        if (cont && cont->type == BP_VAL_STREAM) crudo = cont->u.stream.data_len;
        for (int i = 0; cont && cont->type == BP_VAL_ARRAY && i < cont->u.arr.len; i++) {
            const bp_val *v = bp_resolve(doc, arena, cont->u.arr.items[i]);
            if (v && v->type == BP_VAL_STREAM) crudo += v->u.stream.data_len;
        }
        if (crudo == 0 || crudo > BP_PATRON_USOS_CRUDO || !dicc || dicc->type != BP_VAL_DICT) return false;
        uint8_t *datos = bp_load_page_contents(doc, arena, u->dicc, &n);
        uint32_t cap = 16;
        while (cap < 65536u && cap < 4u * (uint32_t)dicc->u.dict.len) cap *= 2u;
        bp_patron_uso *t = datos && n > 0 && n <= BP_PATRON_USOS_BYTES ? (bp_patron_uso *)bp_arena_alloc(arena, cap * sizeof(*t)) : NULL;
        if (t) {
            memset(t, 0, cap * sizeof(*t));
            if (bp_patron_usos_contar(datos, datos + n, dicc, t, cap)) {
                u->t = t;
                u->cap = cap;
            }
        }
        free(datos);
    }
    return u->t && bp_patron_uso_de(u->t, u->cap, obj)->n == 1;
}

/* Recorre el contenido [p, fin) y suma en usos los Do de cada objeto de dicc. false si algo no se entiende. Solo se para en lo que empieza un
 * nombre, una cadena o un comentario y en las letras de Do y BI, que son la orden si están solas. */
static bool bp_form_usos_contar(bp_doc *doc, bp_arena *arena, const uint8_t *p, const uint8_t *fin, const bp_val *dicc, bp_patron_uso *usos,
                                uint32_t cap) {
    static const uint8_t mira[256] = {['('] = 1, ['%'] = 1, ['/'] = 1, ['B'] = 1, ['D'] = 1};
    const uint8_t *const ini = p;
    uint32_t distintos = 0;
    char nombre[KF_NOMBRE_MAX + 1] = "";
    while (p < fin) {
        const uint8_t c = *p;
        if (!mira[c]) {
            p++;
        } else if (c == '(') {
            p = bp_patron_tras_cadena(p, fin);
        } else if (c == '%') {
            while (p < fin && *p != '\n' && *p != '\r') p++;
        } else if (c == '/') {
            const uint8_t *q = ++p;
            while (p < fin && bp_patron_regular(*p)) p++;
            const size_t k = (size_t)(p - q);
            const bool vale = k > 0 && k <= KF_NOMBRE_MAX && !memchr(q, '#', k);
            if (vale) memcpy(nombre, q, k);
            nombre[vale ? k : 0u] = '\0';
        } else {
            const uint8_t *q = p++;
            if (p == fin || *p != (c == 'B' ? 'I' : 'o') || (q > ini && bp_patron_regular(q[-1])) || (p + 1 < fin && bp_patron_regular(p[1]))) continue;
            if (c == 'B') return false; /* los datos de una imagen en línea no son órdenes */
            const bp_val *v = nombre[0] ? bp_dict_get_resolved(doc, arena, dicc, nombre) : NULL;
            if (!v || v->type != BP_VAL_STREAM || v->u.stream.obj_num <= 0) return false;
            bp_patron_uso *u = bp_patron_uso_de(usos, cap, v->u.stream.obj_num);
            if (u->obj == 0 && ++distintos > cap / 2u) return false;
            u->obj = v->u.stream.obj_num;
            u->n++;
        }
    }
    return true;
}

#define BP_FORM_USOS_BYTES ((size_t)BP_SITIO_PARALELO) /* desde ahí, como antes: con varios hilos no lo lee un solo intérprete */

/* El formulario obj, de mayor píxeles de lado, ya ha salido directo en la página, y lo vuelve a pintar el contenido en curso, de recursos
 * resources: ¿directo otra vez, y no por su textura, de tope de lado? Sí, si ese contenido lo pinta dos veces justas y las dos juntas son menos
 * píxeles que la textura, que se dibuja entera. Se cuentan en el contenido y no según se dibujan. Como mucho, una vez más por página: con unos
 * dentro de otros, cada uno dos veces, el trabajo crecería en exponencial. */
static bool bp_form_dos_directas(bp_doc *doc, bp_arena *arena, const bp_val *resources, int obj, double mayor, double tope) {
    return bp_form_n_directos < BP_FORM_DIRECTOS && bp_form_veces_directo(obj) == 1 && bp_form_dos_veces(doc, arena, resources, obj, mayor, tope);
}

/* Lo de esa cuenta que no depende de lo que ya ha salido. Con los recursos de un nodo del árbol de páginas, no: la textura la aprovechan las demás. */
static bool bp_form_dos_veces(bp_doc *doc, bp_arena *arena, const bp_val *resources, int obj, double mayor, double tope) {
    if (bp_form_de_varias || obj <= 0 || 2.0 * mayor * mayor > tope * tope ||
        (doc->mem_budget_bytes > 0 && doc->mem_budget_bytes <= 96u * 1024u * 1024u)) return false; /* con poca memoria no lleva muestras de más */
    bp_contenido *c = bp_contenido_tls;
    if (!c || !c->res || c->res != resources) return false;
    if (!c->hecho) {
        c->hecho = true;
        const bp_val *dicc = bp_dict_get_resolved(doc, arena, resources, "XObject");
        size_t n = c->n, crudo = 0;
        for (int i = 0; !c->datos && c->cr && i < c->cr->n_stms; i++) crudo += c->cr->stms[i] ? c->cr->stms[i]->u.stream.data_len : 0;
        if (!dicc || dicc->type != BP_VAL_DICT || crudo >= BP_FORM_USOS_BYTES) return false;
        uint8_t *leidos = crudo > 0 ? bp_unir_flujos(doc, arena, c->cr->stms, c->cr->n_stms, 1, &n) : NULL;
        const uint8_t *const datos = leidos ? leidos : c->datos;
        uint32_t cap = 16;
        while (cap < 65536u && cap < 4u * (uint32_t)dicc->u.dict.len) cap *= 2u;
        bp_patron_uso *t = datos && n > 0 && n <= BP_FORM_USOS_BYTES ? (bp_patron_uso *)bp_arena_alloc(arena, cap * sizeof(*t)) : NULL;
        if (t) {
            memset(t, 0, cap * sizeof(*t));
            if (bp_form_usos_contar(doc, arena, datos, datos + n, dicc, t, cap)) {
                c->usos = t;
                c->cap = cap;
            }
        }
        free(leidos);
    }
    return c->usos && bp_patron_uso_de(c->usos, c->cap, obj)->n == 2;
}
