/* SPDX-License-Identifier: AGPL-3.0-only */
/* Contenidos que dan más de lo que deja bp_dec_otro (Kripta Studios, 2026-12-31). Lo incluye bp_render.c.
 *
 * El tope guarda del trabajo de una bomba, y saltar blancos y comentarios (ISO 32000-1, 7.2.3) apenas da: un contenido con
 * cientos de megas de ellos se dibuja entero. Se lee a trozos, así que tampoco ocupa memoria. Al llegar al tope, y solo entonces,
 * se vuelve a inflar todo desde el principio para saber cuántos de esos bytes sobran; el contenido que no llega no paga nada. De
 * cada tramo seguido de blancos y comentarios cuentan los BP_LARGO_CUENTA primeros bytes: repartidos entre los operadores
 * no dan para hacer más de ellos. Contado todo, un contenido no da más de BP_LARGO_MAX. Detrás de una imagen en línea cuenta todo: en
 * sus datos no se distingue un comentario sin leerla.
 * Lo que sale depende de los bytes y no de cómo se lean: el corte cae en el mismo con uno o con varios hilos, y en el mismo si el
 * contenido se lee entero a la memoria (bp_decode_contenido), donde lo que sobra no se guarda. */
#define BP_LARGO_CUENTA 16u
#define BP_LARGO_MAX ((uint64_t)2 << 30)
#define BP_LARGO_TROZO (256u * 1024u)

typedef enum bp_largo_en { BP_LARGO_FUERA, BP_LARGO_COMENTARIO, BP_LARGO_CADENA, BP_LARGO_MENOR, BP_LARGO_HEX, BP_LARGO_IMAGEN } bp_largo_en;

/* Lo leído sin lo que sobra. */
typedef struct bp_largo_copia {
    uint8_t *b;
    size_t n, cap;
    bool falta; /* sin memoria */
} bp_largo_copia;

typedef struct bp_largo {
    bp_largo_en en;
    int hondo;       /* paréntesis abiertos de la cadena */
    bool escapa;     /* el byte de antes era la barra de la cadena */
    uint32_t antes;  /* los tres últimos bytes: para ver ID, la orden */
    uint64_t racha;  /* bytes seguidos de blancos y comentarios */
    bool comentario; /* en lo que se conserva de la racha hay alguno */
    bool sobra;      /* la racha ya no cuenta */
    bp_largo_copia *copia; /* o NULL */
} bp_largo;

static void bp_largo_copiar(bp_largo *l, const uint8_t *p, size_t n) {
    bp_largo_copia *c = l->copia;
    if (!c || c->falta || n == 0) return;
    if (c->cap - c->n <= n) { /* siempre cabe uno más */
        const size_t cap = c->n + n + (c->n > BP_LARGO_TROZO ? c->n : BP_LARGO_TROZO);
        uint8_t *b = (uint8_t *)realloc(c->b, cap);
        if (!b) {
            c->falta = true;
            return;
        }
        c->b = b;
        c->cap = cap;
    }
    memcpy(c->b + c->n, p, n);
    c->n += n;
}

/* Lee [p, p+n) y resta de *cuenta lo que cuenta. Da cuántos ha leído: menos de n si *cuenta llega a 0. */
static size_t bp_largo_leer(bp_largo *l, const uint8_t *p, size_t n, uint64_t *cuenta) {
    const uint8_t *const ini = p, *const fin = p + n;
    const uint8_t *guarda = p; /* desde aquí hasta p, por copiar, si no sobra */
    while (p < fin && *cuenta > 0) {
        const uint8_t c = *p;
        if (l->en == BP_LARGO_IMAGEN) {
            const size_t k = (uint64_t)(fin - p) < *cuenta ? (size_t)(fin - p) : (size_t)*cuenta;
            p += k;
            *cuenta -= k;
            break;
        }
        if (l->en == BP_LARGO_FUERA && (bp_cc[c] & BP_CC_STOP) && (l->antes & 0xFFFFu) == (('I' << 8) | 'D') &&
            (bp_cc[l->antes >> 16 & 0xFFu] & BP_CC_STOP) && (l->antes >> 16 & 0xFFu) != '/') {
            l->en = BP_LARGO_IMAGEN;
            if (l->sobra) guarda = p;
            l->sobra = false;
            continue;
        }
        const bool blanco = (bp_cc[c] & BP_CC_WS) != 0;
        if (l->en == BP_LARGO_COMENTARIO || (l->en == BP_LARGO_FUERA && (blanco || c == '%'))) {
            if (l->racha >= BP_LARGO_CUENTA) {
                if (!l->sobra) {
                    bp_largo_copiar(l, guarda, (size_t)(p - guarda));
                    l->sobra = true;
                    if (l->en == BP_LARGO_COMENTARIO) bp_largo_copiar(l, (const uint8_t *)"\n", 1);
                }
                for (;;) { /* de una vez, lo que quede de la racha */
                    if (l->en == BP_LARGO_COMENTARIO) {
                        while (p < fin && *p != '\n' && *p != '\r') p++;
                        if (p == fin) break;
                        l->en = BP_LARGO_FUERA;
                    }
                    const uint8_t *const varios = fin - p > 16 ? p + 16 : fin; /* como bp_skip_ws_comments_cr: casi siempre es uno */
                    while (p < varios && (bp_cc[*p] & BP_CC_WS)) p++;
                    if (p == varios) p = bp_saltar_racha_ws(p, fin);
                    if (p == fin || *p != '%') break;
                    if (!l->comentario) { /* con uno entre medias, ET no sigue a Tj (bp_next_op_is_ET) */
                        bp_largo_copiar(l, (const uint8_t *)"%\n", 2);
                        l->comentario = true;
                    }
                    l->en = BP_LARGO_COMENTARIO;
                    p++;
                }
            } else {
                l->racha++;
                --*cuenta;
                if (l->en == BP_LARGO_COMENTARIO) {
                    if (c == '\n' || c == '\r') l->en = BP_LARGO_FUERA;
                } else if (c == '%') {
                    l->en = BP_LARGO_COMENTARIO;
                    l->comentario = true;
                }
                p++;
            }
            l->antes = ' ';
            continue;
        }
        if (l->sobra) guarda = p;
        l->sobra = l->comentario = false;
        l->racha = 0;
        --*cuenta;
        p++;
        l->antes = (l->antes << 8 | c) & 0xFFFFFFu;
        switch (l->en) {
        case BP_LARGO_CADENA:
            if (l->escapa) l->escapa = false;
            else if (c == '\\') l->escapa = true;
            else if (c == '(') l->hondo++;
            else if (c == ')' && --l->hondo == 0) l->en = BP_LARGO_FUERA;
            break;
        case BP_LARGO_MENOR: l->en = c == '<' || c == '>' ? BP_LARGO_FUERA : BP_LARGO_HEX; break;
        case BP_LARGO_HEX:
            if (c == '>') l->en = BP_LARGO_FUERA;
            break;
        default:
            if (c == '(') {
                l->en = BP_LARGO_CADENA;
                l->hondo = 1;
            } else if (c == '<') {
                l->en = BP_LARGO_MENOR;
            }
            break;
        }
    }
    if (!l->sobra) bp_largo_copiar(l, guarda, (size_t)(p - guarda));
    return (size_t)(p - ini);
}

/* Cuántos bytes se pueden sacar en total de los flujos Flate de segs, que llegan a tope: tope o más. En copia, si se da, lo que
 * dan todos sin lo que sobra. */
static size_t bp_largo_medir(bp_doc *doc, const bp_cr_seg *segs, int n, size_t tope, bp_largo_copia *copia) {
    uint8_t *trozo = (uint8_t *)malloc(BP_LARGO_TROZO);
    bp_largo l = {.antes = ' ', .copia = copia};
    uint64_t cuenta = tope, sale = 0;
    for (int i = 0; trozo && i < n && cuenta > 0 && sale < BP_LARGO_MAX; i++) {
        uint64_t gratis = UINT64_MAX; /* lo que no sale de un flujo Flate no gasta, pero puede abrir una cadena o un comentario */
        if (segs[i].mode == BP_CR_RAW) {
            size_t off = segs[i].off, queda = segs[i].len;
            int64_t r = 1;
            for (; queda > 0 && r > 0; off += (size_t)r, queda -= (size_t)r) {
                r = bp_doc_read_bytes(doc, trozo, queda < BP_LARGO_TROZO ? queda : BP_LARGO_TROZO, off);
                if (r <= 0) break;
                bp_largo_leer(&l, trozo, (size_t)r, &gratis);
            }
        } else if (segs[i].mode == BP_CR_FLATE) {
            bp_flate_stream *fs = bp_flate_stream_open(doc, segs[i].off, segs[i].len);
            bool acaba = fs == NULL;
            while (!acaba && cuenta > 0 && sale < BP_LARGO_MAX) {
                const uint64_t cabe = BP_LARGO_MAX - sale;
                const int64_t r = bp_flate_stream_read(fs, trozo, cabe < BP_LARGO_TROZO ? (size_t)cabe : BP_LARGO_TROZO, &acaba);
                if (r <= 0) break;
                sale += bp_largo_leer(&l, trozo, (size_t)r, &cuenta);
            }
            bp_flate_stream_close(fs);
        }
        bp_largo_leer(&l, (const uint8_t *)" ", 1, &gratis); /* entre dos flujos, un blanco */
    }
    free(trozo);
    return sale > tope ? (size_t)sale : tope;
}

/* bp_decode_stream de un contenido: si llega al tope, lo mismo que si se leyera a trozos (bp_content_reader), que tampoco cuenta los
 * blancos y comentarios que sobran. */
uint8_t *bp_decode_contenido(bp_doc *doc, bp_arena *arena, const bp_val *stm, size_t *n) {
    uint8_t *d = bp_decode_stream(doc, arena, stm, n);
    if (!d || stm->u.stream.en_memoria || *n != bp_dec_otro(stm->u.stream.data_len) || bp_cr_modo(doc, arena, stm) != BP_CR_FLATE) return d;
    const bp_cr_seg seg = {.mode = BP_CR_FLATE, .off = stm->u.stream.data_off, .len = stm->u.stream.data_len};
    const size_t tope = *n;
    free(d);
    bp_largo_copia copia = {0};
    bp_largo_medir(doc, &seg, 1, tope, &copia);
    if (copia.falta || !copia.b) {
        free(copia.b);
        bp_reserva_falto();
        *n = 0;
        return NULL;
    }
    copia.b[copia.n] = 0;
    *n = copia.n;
    return copia.b;
}
