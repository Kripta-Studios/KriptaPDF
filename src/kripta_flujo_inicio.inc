/* SPDX-License-Identifier: AGPL-3.0-only */
/* El principio de un flujo Flate. Kripta Studios, 2026-12-24. Lo incluye src/bp_stream.c; lo usa decode_objstm.
 *
 * De un object stream de miles de objetos (ISO 32000-1, 7.5.7) una página suele necesitar uno o dos. Aquí se infla solo
 * hasta donde haga falta, en una o más veces. Los bytes son los mismos que daría bp_decode_stream; el Adler-32 del final
 * no se llega a mirar (bp_decode_stream tampoco descarta los datos si no cuadra). */
struct bp_inicio {
    bp_zstream zs;
    uint8_t *buf;
    size_t len, cap;
};

/* Abre el flujo si es un FlateDecode sin parámetros, del fichero (no descifrado en memoria), de al menos minimo bytes y con
 * la cabecera zlib corriente. Si no, NULL: hay que leerlo con bp_decode_stream. */
bp_inicio *bp_inicio_abrir(bp_doc *doc, bp_arena *arena, const bp_val *stm_val, size_t minimo) {
    if (!doc || !stm_val || stm_val->type != BP_VAL_STREAM || stm_val->u.stream.en_memoria) return NULL;
    const size_t off = stm_val->u.stream.data_off, len = stm_val->u.stream.data_len;
    if (len < minimo || len < 6 || len > 0x40000000u || off > doc->data_len || len > doc->data_len - off) return NULL;
    const bp_val *dict = stm_val->u.stream.dict;
    if (!dict || bp_dict_get(dict, "DecodeParms") || bp_dict_get(dict, "DP") ||
        !bp_name_eq(bp_dict_get_resolved(doc, arena, dict, "Filter"), "FlateDecode", "Fl"))
        return NULL;
    const uint8_t *src = doc->data + off;
    if ((src[0] & 0x0Fu) != 8u || (src[0] >> 4) > 7u || (((unsigned)src[0] << 8) | src[1]) % 31u != 0u || (src[1] & 0x20u))
        return NULL;
    bp_inicio *h = (bp_inicio *)calloc(1, sizeof(*h));
    if (!h) return NULL;
    if (bp_inflateInit(&h->zs) != Z_OK) {
        free(h);
        return NULL;
    }
    h->zs.next_in = (Bytef *)(uintptr_t)src;
    h->zs.avail_in = (uint32_t)len;
    return h;
}

/* Infla hasta tener al menos n bytes. false si el flujo no los da, no hay memoria o la página ya ha gastado lo suyo. */
bool bp_inicio_hasta(bp_doc *doc, bp_inicio *h, size_t n) {
    if (h->len >= n) return true;
    const int64_t usado = __atomic_load_n(&bp_cuenta_de(doc)->dec_pagina, __ATOMIC_RELAXED);
    const size_t tope = bp_dec_tope(doc);
    if (n > 0x40000000u || usado < 0 || (size_t)usado >= tope || n > tope - (size_t)usado) return false;
    if (n > h->cap) {
        uint8_t *b = (uint8_t *)realloc(h->buf, n);
        if (!b) return false;
        h->buf = b;
        h->cap = n;
    }
    h->zs.next_out = (Bytef *)(h->buf + h->len);
    h->zs.avail_out = (uint32_t)(n - h->len);
    const int r = bp_inflate(&h->zs, Z_NO_FLUSH);
    const size_t da = n - h->len - h->zs.avail_out;
    h->len += da;
    __atomic_add_fetch(&bp_cuenta_de(doc)->dec_pagina, (int64_t)da, __ATOMIC_RELAXED);
    return (r == Z_OK || r == Z_STREAM_END) && h->len >= n;
}

/* Los bytes que hay hasta ahora; siguen siendo de h. */
const uint8_t *bp_inicio_datos(const bp_inicio *h, size_t *len) {
    *len = h->len;
    return h->buf;
}

/* Cierra h y, con len, devuelve sus bytes, que pasan a ser del llamador. Sin len no se usan, y lo que gastaron se devuelve a
 * la página: quien llama va a inflar el flujo entero. */
uint8_t *bp_inicio_cerrar(bp_doc *doc, bp_inicio *h, size_t *len) {
    if (!h) return NULL;
    uint8_t *b = h->buf;
    if (len) *len = h->len;
    else {
        /* sin bajar de cero: el explorador (kripta_objstm_adelantado.inc) puede haberlos gastado antes de que la página
         * pusiera la cuenta a cero, y en negativo no se descodifica nada más y sale en blanco */
        int64_t v = __atomic_load_n(&bp_cuenta_de(doc)->dec_pagina, __ATOMIC_RELAXED);
        while (v > 0 && !__atomic_compare_exchange_n(&bp_cuenta_de(doc)->dec_pagina, &v, v > (int64_t)h->len ? v - (int64_t)h->len : 0, true,
                                                     __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {}
        free(b);
        b = NULL;
    }
    bp_inflateEnd(&h->zs);
    free(h);
    return b;
}
