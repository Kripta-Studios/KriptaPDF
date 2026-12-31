/* SPDX-License-Identifier: AGPL-3.0-only */
/* Un PDF que aún se está bajando (Kripta Studios). Solo se compila con BP_TROZOS: la web y su prueba.
 *
 * Quien abre el documento reserva el sitio del fichero entero y da una función que trae un trozo. El motor la llama antes de mirar los
 * bytes de cada objeto, que van desde donde dice la tabla hasta el objeto siguiente. Lo que obliga a recorrer el fichero (una tabla
 * dañada, un flujo sin final, el cifrado) lo pide entero. Se incluye desde bp_pdf.c. */
static struct {
    const uint8_t *datos;
    size_t n;
    bp_traer_fn traer;
    size_t *ini; /* dónde empieza cada objeto suelto, en orden; NULL hasta que se ha leído la tabla */
    size_t n_ini;
} bp_tz;

void bp_trozos_poner(const uint8_t *datos, size_t n, bp_traer_fn traer) {
    free(bp_tz.ini);
    bp_tz.ini = NULL;
    bp_tz.n_ini = 0;
    bp_tz.datos = datos;
    bp_tz.n = n;
    bp_tz.traer = traer;
}

static bool bp_tz_es(const uint8_t *p) { return bp_tz.traer && p >= bp_tz.datos && p < bp_tz.datos + bp_tz.n; }

void bp_trozos_pedir(const uint8_t *p, size_t n) {
    if (!bp_tz_es(p) || n == 0) return;
    const size_t off = (size_t)(p - bp_tz.datos);
    bp_tz.traer(off, n < bp_tz.n - off ? n : bp_tz.n - off);
}

bool bp_trozos_quedan(const uint8_t *p) { return bp_tz_es(p); }

void bp_trozos_todo(const uint8_t *p) {
    if (bp_tz_es(p)) bp_tz.traer(0, 0);
}

/* Desde p hasta un poco después de la palabra fin. */
void bp_trozos_hasta(const uint8_t *p, const char *fin) {
    if (!bp_tz_es(p)) return;
    enum { TROZO = 1 << 16, COLA = 64 };
    const size_t n = strlen(fin), hay = bp_tz.n - (size_t)(p - bp_tz.datos);
    for (size_t i = 0, lee = 0; lee < hay;) {
        lee = hay - lee > TROZO ? lee + TROZO : hay;
        bp_trozos_pedir(p, lee);
        for (; i + n <= lee; i++) {
            if (p[i] != (uint8_t)fin[0] || memcmp(p + i, fin, n) != 0) continue;
            bp_trozos_pedir(p + i, n + COLA);
            return;
        }
    }
}

static int bp_tz_orden(const void *a, const void *b) {
    const size_t x = *(const size_t *)a, y = *(const size_t *)b;
    return x < y ? -1 : x > y;
}

/* La tabla del documento ya se ha leído. */
void bp_trozos_tabla(const bp_doc *doc) {
    if (!bp_tz_es(doc->data) || bp_tz.ini) return;
    size_t n = 0;
    bp_tz.ini = (size_t *)malloc(((size_t)doc->xref_cap + 1u) * sizeof(size_t));
    if (!bp_tz.ini) return;
    for (int i = 1; i < doc->xref_cap; i++) {
        const bp_xref_entry e = bp_xref_get(doc, i);
        if (BP_XREF_TYPE(e) == 1 && (size_t)BP_XREF_HIGH(e) < bp_tz.n) bp_tz.ini[n++] = (size_t)BP_XREF_HIGH(e);
    }
    qsort(bp_tz.ini, n, sizeof(size_t), bp_tz_orden);
    bp_tz.n_ini = n;
}

/* El objeto que empieza en off, hasta el siguiente. Devuelve dónde acaba lo pedido. */
size_t bp_trozos_objeto(const bp_doc *doc, size_t off) {
    if (!bp_tz_es(doc->data) || off >= bp_tz.n) return SIZE_MAX;
    if (!bp_tz.ini) { /* aún no se sabe dónde acaba */
        bp_trozos_todo(doc->data);
        return SIZE_MAX;
    }
    size_t a = 0, b = bp_tz.n_ini;
    while (a < b) {
        const size_t m = a + (b - a) / 2;
        if (bp_tz.ini[m] <= off) a = m + 1;
        else b = m;
    }
    const size_t fin = a < bp_tz.n_ini ? bp_tz.ini[a] : bp_tz.n;
    bp_trozos_pedir(doc->data + off, fin - off + BP_TROZOS_COLA);
    return fin;
}

/* Lo que hay en pos, un objeto que acaba en tope, ¿se lee sin salir de él? A uno sin cerrar se le va el resto del fichero. */
void bp_trozos_cabe(bp_doc *doc, size_t pos, size_t tope) {
    if (tope == SIZE_MAX || !bp_tz_es(doc->data)) return;
    const size_t fin = bp_tz.n - tope > BP_TROZOS_COLA ? tope + BP_TROZOS_COLA : bp_tz.n;
    if (fin == bp_tz.n) return; /* detrás no hay nada más */
    bp_arena t;
    bp_arena_init(&t, 4096);
    (void)parse_obj_depth(NULL, &t, doc->data, fin, &pos, 0, -1);
    skip_ws_comments(doc->data, fin, &pos);
    if (pos > tope) bp_trozos_todo(doc->data);
    bp_arena_free(&t);
}

/* Cuántos hijos de un nodo del árbol se pueden saltar para llegar a su página número `pagina`: todos los de delante, si tiene tantas
 * páginas como hijos y ese es una. Leerlos uno a uno, cada uno en un sitio del fichero, sería bajarlo casi entero. */
int bp_trozos_salto(bp_doc *doc, bp_arena *arena, const bp_val *nodo, const bp_val *hijos, int pagina) {
    if (!bp_tz_es(doc->data) || pagina <= 0 || pagina >= hijos->u.arr.len) return 0;
    if (bp_val_int(bp_dict_get_resolved(doc, arena, nodo, "Count"), 0) != hijos->u.arr.len) return 0;
    const bp_val *h = hijos->u.arr.items[pagina];
    const bp_val *v = h && h->type == BP_VAL_REF ? bp_load_obj(doc, arena, h->u.ref.num) : NULL;
    return v && v->type == BP_VAL_DICT && bp_val_is_name(bp_dict_get(v, "Type"), "Page") && !bp_dict_get(v, "Kids") ? pagina : 0;
}
