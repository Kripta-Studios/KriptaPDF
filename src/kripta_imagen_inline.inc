/* SPDX-License-Identifier: AGPL-3.0-only */
/* Imágenes en línea BI ... ID ... EI (ISO 32000-1, 8.9.7). Kripta Studios, 2026-12-20.
 * Incluido por bp_render.c.
 *
 * Se lee a través de bp_inl_rd, que pide más datos al lector de contenido cuando hace falta
 * (bp_cr_refill puede mover el búfer: aquí nunca se guardan punteros a él, todo se copia).
 *   1. Diccionario: de BI hasta el operador ID (fuera de cadenas), como mucho BP_INL_DICT_MAX bytes.
 *   2. Un espacio en blanco tras ID (CR LF cuenta como uno).
 *   3. Datos: si el diccionario da /L (o /Length) o, sin filtros, el tamaño se calcula de W, H, BPC y los
 *      componentes, se leen esos bytes y se comprueba que siga EI; si no, se busca EI tras un blanco o tras el
 *      fin de los datos (bp_inl_buscar_ei), fuera de los bytes que el filtro da por datos (bp_inl_encajan), seguido de blanco,
 *      delimitador o fin, y de algo que parezca contenido (no binario). En Flate, además, el flujo tiene que haber acabado
 *      (bp_inl_sigue_flate). Tope BP_INL_DATOS_MAX.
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
    bp_inl_saldo *saldo;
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

/* n bytes seguidos. */
static void bp_inl_poner(bp_inl_buf *b, const uint8_t *p, size_t n) {
    if (b->roto || n == 0) return;
    if (n > b->max - b->n) {
        b->roto = true;
        return;
    }
    if (n > b->cap - b->n) {
        size_t nc = b->cap ? b->cap * 2 : 256;
        if (nc < b->n + n) nc = b->n + n;
        if (nc > b->max) nc = b->max;
        uint8_t *nd = (uint8_t *)realloc(b->d, nc);
        if (!nd) {
            b->roto = true;
            return;
        }
        b->d = nd;
        b->cap = nc;
    }
    memcpy(b->d + b->n, p, n);
    b->n += n;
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

static inline bool bp_inl_texto(int c) {
    return (c >= 32 && c < 127) || (c != 0 && bp_inl_blanco(c));
}

/* ¿Parece contenido lo que sigue a un EI candidato? Mira hasta 32 bytes sin consumirlos. Tienen que ser texto, salvo dentro de cadenas, nombres
 * y comentarios, donde cabe cualquier byte (7.3.4.2, 7.3.5 y 7.2.3): con uno que no lo sea, para no tomar los datos por contenido, tiene que
 * verse también un operador. Lo que va tras el ID de otra imagen en línea ya no se mira. */
static bool bp_inl_sigue_contenido(const uint8_t *p, const uint8_t *end) {
    if (end - p > 32) end = p + 32;
    bool raro = false, orden = false, otra = false;
    while (p < end) {
        const uint8_t c = *p;
        if (c == '(') {
            for (int prof = 0; p < end; p++) {
                raro |= !bp_inl_texto(*p);
                if (*p == '\\' && p + 1 < end) raro |= !bp_inl_texto(*++p);
                else if (*p == '(') prof++;
                else if (*p == ')' && --prof == 0) break;
            }
            p++;
        } else if (c == '%') {
            for (; p < end && *p != '\n' && *p != '\r'; p++) raro |= !bp_inl_texto(*p);
        } else if (!bp_inl_texto(c)) {
            return false;
        } else if (bp_inl_blanco(c) || (bp_inl_delim(c) && c != '/')) {
            p++;
        } else {
            const uint8_t *const de = p;
            bool letras = c != '/';
            for (; p < end && (p == de || (!bp_inl_blanco(*p) && !bp_inl_delim(*p))); p++) {
                if (!bp_inl_texto(*p)) {
                    if (c != '/') return false;
                    raro = true;
                }
                letras &= (*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || *p == '*' || *p == '\'' || *p == '"';
            }
            if (!letras || p - de > 3) continue;
            orden = true;
            if (otra && p - de == 2 && de[0] == 'I' && de[1] == 'D') return true;
            otra |= p - de == 2 && de[0] == 'B' && de[1] == 'I';
        }
    }
    return orden || !raro;
}

/* Cómo acaban los datos según su primer filtro. */
typedef enum bp_inl_fin {
    BP_INL_CRUDO,      /* sin filtro, o uno que no se conoce */
    BP_INL_HEX,        /* ASCIIHexDecode: acaban en «>» */
    BP_INL_A85,        /* ASCII85Decode: en «~>» */
    BP_INL_RL,         /* RunLengthDecode: en un byte 128 */
    BP_INL_DCT,        /* DCTDecode: en FF D9 */
    BP_INL_FLATE,
    BP_INL_COMPRIMIDO, /* los demás binarios */
} bp_inl_fin;

static bp_inl_fin bp_inl_fin_de(bp_doc *doc, bp_arena *arena, const bp_val *d) {
    static const struct { const char *nombre; bp_inl_fin fin; } tab[] = {
        {"AHx", BP_INL_HEX}, {"ASCIIHexDecode", BP_INL_HEX}, {"A85", BP_INL_A85}, {"ASCII85Decode", BP_INL_A85},
        {"Fl", BP_INL_FLATE}, {"FlateDecode", BP_INL_FLATE}, {"LZW", BP_INL_COMPRIMIDO},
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

/* Deja n bytes o más por delante, si los hay: hasta medio búfer del lector, para que no lo mueva por cada imagen. */
#define BP_INL_VENTANA (BP_CR_BUF_SIZE / 2u)
static void bp_inl_asegurar(bp_inl_rd *r, size_t n) {
    if (n > BP_INL_VENTANA) n = BP_INL_VENTANA;
    size_t hay = (size_t)(*r->pend - *r->pp);
    while (hay < n && r->cr && !r->cr->eof) {
        const size_t habia = hay;
        bp_cr_refill(r->cr, r->pp, r->pend);
        if ((hay = (size_t)(*r->pend - *r->pp)) <= habia) break;
    }
}

/* ¿Hay en p, tras los blancos que haya, un EI? */
static bool bp_inl_hay_ei(const uint8_t *p, const uint8_t *end) {
    for (int k = 0; p < end && bp_inl_blanco(*p); p++)
        if (++k > 64) return false;
    return end - p >= 2 && p[0] == 'E' && p[1] == 'I' && (end - p == 2 || bp_inl_blanco(p[2]) || bp_inl_delim(p[2]));
}

/* Tramos que se miran sin saber si servirán. Si no encajan ha sido en vano, y la imagen siguiente puede volver a pasar por los mismos: por eso
 * lo mirado en vano se cuenta entre todas las imágenes de un contenido, que se lee siempre en orden desde el principio (bp_inl_saldo). */
#define BP_INL_TRAMOS 512u
#define BP_INL_POR_IMAGEN 64u

/* Los tramos que aún se pueden mirar con ve bytes delante: todos los que caben, que ocupan dos o más, y unos pocos más por cada imagen. */
static size_t bp_inl_puede(bp_inl_saldo *s, size_t ve) {
    const size_t da = 4u * BP_INL_TRAMOS + ve / 2u;
    if (da > s->da) s->da = da;
    const size_t hay = s->da + BP_INL_POR_IMAGEN * s->imagenes;
    return hay > s->vano ? hay - s->vano : 0;
}

/* Hasta el primer EI que podría acabar unos datos RunLength: buscándolo no se acaba antes. */
static size_t bp_inl_primer_ei(const uint8_t *de, const uint8_t *end) {
    for (const uint8_t *e = de; end - e > 2 && (e = (const uint8_t *)memchr(e, 'E', (size_t)(end - e))) != NULL && end - e > 2; e++)
        if (e[1] == 'I' && (e == de || bp_inl_blanco(e[-1]) || e[-1] == 128) && (bp_inl_blanco(e[2]) || bp_inl_delim(e[2]))) return (size_t)(e - de);
    return (size_t)(end - de);
}

/* Hasta dónde se mira: igual con el contenido entero en memoria que leído por trozos. */
static const uint8_t *bp_inl_vista(const bp_inl_rd *r) {
    return (size_t)(*r->pend - *r->pp) > BP_INL_VENTANA ? *r->pp + BP_INL_VENTANA : *r->pend;
}

/* Los tramos mirados, y dónde empieza el último. */
typedef struct bp_inl_mirado {
    size_t tramos, hasta;
} bp_inl_mirado;

/* Bytes que son datos seguro, aunque lleven dentro un EI, porque el filtro dice cuánto ocupan sus tramos y todos encajan; 0 si no se sabe o no
 * encajan (cortados, por ejemplo): entonces se busca EI sin contar con ellos. RunLengthDecode (7.4.5): dan como mucho los tam bytes de la
 * imagen y detrás va EI. FlateDecode: bloques guardados sin comprimir (RFC 1951, 3.2.4), la suma de comprobación, que puede faltar, y EI. DCTDecode: los
 * segmentos de antes de la primera pasada. En *m, lo que se ha mirado. */
static size_t bp_inl_encajan(bp_inl_rd *r, bp_inl_fin fin, size_t tam, bp_inl_mirado *m) {
    if (fin == BP_INL_RL && tam > 0) {
        bp_inl_asegurar(r, tam > BP_INL_VENTANA ? BP_INL_VENTANA : 2u * tam + 256u);
        const uint8_t *const de = *r->pp, *const end = bp_inl_vista(r);
        const size_t ve = (size_t)(end - de), puede = bp_inl_puede(r->saldo, ve < 2u * tam + 256u ? ve : 2u * tam + 256u);
        size_t sale = 0, tope = 4u * BP_INL_TRAMOS;
        for (const uint8_t *p = de; p < end;) {
            m->hasta = (size_t)(p - de);
            if (m->tramos >= puede) return 0;
            if (++m->tramos > tope) { /* más, en proporción a lo que ocupa como poco si no encajan */
                if (tope > 4u * BP_INL_TRAMOS) return 0;
                tope += 16u * bp_inl_primer_ei(de, end) + 1u;
            }
            const int c = *p;
            if (c == 128 && bp_inl_hay_ei(p + 1, end)) return (size_t)(p + 1 - de);
            if (sale == tam && bp_inl_hay_ei(p, end)) return (size_t)(p - de); /* sin su fin */
            const size_t ocupa = c < 128 ? (size_t)c + 2 : 2;
            sale += c < 128 ? (size_t)c + 1 : 257u - (size_t)c;
            if (c == 128 || sale > tam || (size_t)(end - p) < ocupa) return 0;
            p += ocupa;
        }
    } else if (fin == BP_INL_FLATE) {
        bp_inl_asegurar(r, 8);
        const uint8_t *de = *r->pp;
        if (*r->pend - de < 8 || (de[0] & 0x0F) != 8 || (de[0] * 256 + de[1]) % 31 != 0 || (de[1] & 0x20) || (de[2] & 6)) return 0;
        bp_inl_asegurar(r, BP_INL_VENTANA);
        de = *r->pp;
        const uint8_t *const end = bp_inl_vista(r);
        const size_t puede = bp_inl_puede(r->saldo, 0);
        for (const uint8_t *p = de + 2; end - p >= 5 && !(*p & 6) && m->tramos < BP_INL_TRAMOS && m->tramos < puede; ++m->tramos) {
            m->hasta = (size_t)(p - de);
            const size_t n = (size_t)p[1] | (size_t)p[2] << 8, no = (size_t)p[3] | (size_t)p[4] << 8;
            const bool ultimo = *p & 1;
            if ((n ^ no) != 0xFFFFu || (size_t)(end - p) < n + 7) return 0;
            p += n + 5;
            if (ultimo) return end - p > 4 && bp_inl_hay_ei(p + 4, end) ? (size_t)(p + 4 - de) : bp_inl_hay_ei(p, end) ? (size_t)(p - de) : 0;
        }
    } else if (fin == BP_INL_DCT) {
        bp_inl_asegurar(r, 2);
        if (*r->pend - *r->pp < 2 || (*r->pp)[0] != 0xFF || (*r->pp)[1] != 0xD8) return 0;
        bp_inl_asegurar(r, BP_INL_VENTANA);
        const uint8_t *const de = *r->pp, *const end = bp_inl_vista(r);
        const size_t puede = bp_inl_puede(r->saldo, 0);
        for (const uint8_t *p = de + 2; end - p >= 4 && p[0] == 0xFF && m->tramos < BP_INL_TRAMOS && m->tramos < puede; ++m->tramos) {
            m->hasta = (size_t)(p - de);
            if (p[1] == 0xFF) { /* relleno */
                p++;
                continue;
            }
            if (p[1] == 0xDA) return (size_t)(p - de);
            const size_t n = (size_t)p[2] << 8 | p[3];
            if (p[1] < 0xC0 || (p[1] >= 0xD0 && p[1] <= 0xD9) || n < 2 || (size_t)(end - p) < n + 2) return 0;
            p += n + 2;
        }
    }
    return 0;
}

/* Lo mirado que no ha servido, cuando ya se sabe que la imagen ocupa n bytes: solo lo de más allá, que por lo suyo no se vuelve a pasar. */
static void bp_inl_en_vano(bp_inl_saldo *s, const bp_inl_mirado *m, size_t n) {
    const size_t fuera = m->hasta < n ? 0 : m->hasta - n + 1;
    s->vano += fuera < m->tramos ? fuera : m->tramos;
}

/* Unos datos Flate los acaba su último bloque (RFC 1951, 3.2.3), lleven dentro lo que lleven: para saber si un EI es suyo se inflan, sin
 * guardar lo que sale. Se empieza al encontrar el primer EI que valdría, y se sigue por donde se iba. */
#define BP_INL_SALE 65536u
#define BP_INL_INFLADO_MAX ((size_t)1 << 30) /* lo que pueden dar entre todas las imágenes de un contenido; después, vale el primer EI */
#define BP_INL_VANO 128u                     /* bytes que se inflan por lo que cuesta mirar un tramo */
typedef struct bp_inl_inflado {
    bp_zstream z;
    uint8_t *sale;
    size_t van; /* bytes de los datos que ya han entrado */
    size_t dan; /* los que han salido */
    size_t tam; /* los de la imagen, sin filtros, o 0 si no se sabe */
    enum { BP_INL_SIN_EMPEZAR, BP_INL_A_MEDIAS, BP_INL_ENTERO, BP_INL_NO_SE_SABE } como;
} bp_inl_inflado;

static void bp_inl_empezar(bp_inl_inflado *x, const uint8_t *d, size_t n) {
    x->como = BP_INL_NO_SE_SABE;
    if (!d || n < 3 || (d[0] & 0x0F) != 8 || (d[0] * 256 + d[1]) % 31 != 0 || (d[1] & 0x20)) return;
    if (!(x->sale = (uint8_t *)malloc(BP_INL_SALE)) || bp_inflateInit2(&x->z, -15) != Z_OK) {
        free(x->sale);
        x->sale = NULL;
        return;
    }
    x->van = 2;
    x->como = BP_INL_A_MEDIAS;
}

static void bp_inl_dejar(bp_inl_inflado *x) {
    if (x->sale) bp_inflateEnd(&x->z);
    free(x->sale);
}

/* Infla los n bytes siguientes; devuelve los que ha usado, que son menos si el flujo acaba en ellos o está roto. */
static size_t bp_inl_inflar(bp_inl_inflado *x, bp_inl_saldo *s, const uint8_t *p, size_t n) {
    size_t usa = 0;
    while (x->como == BP_INL_A_MEDIAS && usa < n) {
        const unsigned da = n - usa < BP_INL_DATOS_MAX ? (unsigned)(n - usa) : BP_INL_DATOS_MAX;
        x->z.next_in = (uint8_t *)(uintptr_t)(p + usa);
        x->z.avail_in = da;
        do {
            x->z.next_out = x->sale;
            x->z.avail_out = BP_INL_SALE;
            const int r = bp_inflate(&x->z, Z_NO_FLUSH);
            const size_t sale = BP_INL_SALE - x->z.avail_out;
            x->dan += sale;
            s->inflado += sale;
            if (r == Z_STREAM_END) x->como = BP_INL_ENTERO;
            else if ((r != Z_OK && r != Z_BUF_ERROR) || s->inflado > BP_INL_INFLADO_MAX) x->como = BP_INL_NO_SE_SABE;
        } while (x->como == BP_INL_A_MEDIAS && (x->z.avail_in > 0 || x->z.avail_out == 0));
        usa += da - x->z.avail_in;
    }
    x->van += usa;
    return usa;
}

/* Los n bytes siguientes son datos. */
static void bp_inl_tomar(bp_inl_rd *r, bp_inl_buf *pb, size_t n, size_t *pasa) {
    bp_inl_poner(pb, *r->pp, n);
    *r->pp += n;
    *pasa += n;
}

/* Si el flujo que acaba en *pp lleva detrás su suma, que puede faltar o estar cortada, y EI, los pasa. */
static bool bp_inl_tras_flate(bp_inl_rd *r, bp_inl_buf *pb, size_t *pasa) {
    bp_inl_asegurar(r, 80);
    for (size_t k = 5; k-- > 0;) {
        if ((size_t)(*r->pend - *r->pp) < k || !bp_inl_hay_ei(*r->pp + k, *r->pend)) continue;
        bp_inl_tomar(r, pb, k, pasa);
        while (bp_inl_blanco(**r->pp)) ++*r->pp;
        *r->pp += 2;
        return true;
    }
    return false;
}

typedef enum bp_inl_ei { BP_INL_ES_EI, BP_INL_ES_DATO, BP_INL_PASADO } bp_inl_ei;

/* ¿Es de los datos el EI cuya E se acaba de leer? Los n bytes de antes están en d. Si con ellos el flujo no ha acabado se sigue inflando, y
 * hasta saberlo no se pasa nada: si está roto, o se acaba el contenido, ese EI es el bueno. Son datos si el flujo acaba más allá y detrás va
 * EI (PASADO: se ha pasado también), o si llena una ventana entera sin un fallo (DATO). Un contenido que se repite puede llenarla detrás de
 * uno cortado, pero entonces sale mucho más de lo que ocupa la imagen. */
static bp_inl_ei bp_inl_sigue_flate(bp_inl_rd *r, bp_inl_buf *pb, bp_inl_inflado *x, const uint8_t *d, size_t n, size_t *pasa) {
    if (x->como == BP_INL_SIN_EMPEZAR) bp_inl_empezar(x, d, n);
    if (x->como == BP_INL_A_MEDIAS) (void)bp_inl_inflar(x, r->saldo, d + x->van, n - x->van);
    if (x->como != BP_INL_A_MEDIAS) return BP_INL_ES_EI;
    if (bp_inl_puede(r->saldo, 0) == 0) {
        x->como = BP_INL_NO_SE_SABE;
        return BP_INL_ES_EI;
    }
    (void)bp_inl_inflar(x, r->saldo, (const uint8_t *)"E", 1);
    for (bool primera = true;; primera = false) {
        bp_inl_asegurar(r, BP_INL_VENTANA);
        const uint8_t *const p = *r->pp, *const end = bp_inl_vista(r);
        const size_t hay = (size_t)(end - p), usa = bp_inl_inflar(x, r->saldo, p, hay);
        const bool cabe = x->tam == 0 || x->dan / 4u <= x->tam + BP_INL_SALE;
        const bool llena = hay == BP_INL_VENTANA && ((x->como == BP_INL_A_MEDIAS && cabe) || (x->como == BP_INL_ENTERO && hay - usa < 80));
        if (primera && !llena) {
            bool ei = false;
            for (size_t k = 0; x->como == BP_INL_ENTERO && k <= 4 && k <= hay - usa; k++) ei |= bp_inl_hay_ei(p + usa + k, end);
            if (!ei) {
                x->como = BP_INL_NO_SE_SABE;
                r->saldo->vano += usa / BP_INL_VANO + 1;
                return BP_INL_ES_EI;
            }
        }
        if (primera) bp_inl_put(pb, 'E');
        if (x->como == BP_INL_A_MEDIAS && !llena) x->como = BP_INL_NO_SE_SABE; /* cortado */
        if (x->como == BP_INL_NO_SE_SABE) return BP_INL_ES_DATO;
        bp_inl_tomar(r, pb, usa, pasa);
        if (x->como == BP_INL_ENTERO) return bp_inl_tras_flate(r, pb, pasa) ? BP_INL_PASADO : BP_INL_ES_DATO;
    }
}

/* Paso 3 sin longitud conocida: copia en *pb hasta EI, y lo consume; en *pasa suma los bytes por los que pasa, se guarden o no. Delante de
 * EI va un blanco, pero los datos con filtro saben dónde acaban: detrás de su fin puede ir pegado. En ASCII85, «EI» y los delimitadores
 * también son datos: hasta su fin, solo vale un EI entre blancos. */
static bool bp_inl_buscar_con(bp_inl_rd *r, bp_inl_buf *pb, bp_inl_fin fin, size_t *pasa, bp_inl_inflado *x) {
    const uint8_t *const datos = r->cr ? NULL : *r->pp; /* con lector, el búfer se mueve: están en pb */
    int prev = -1, antes = -1;
    bool acabado = false; /* ya ha salido «~>», o «>» */
    for (;;) {
        bp_inl_asegurar(r, 40); /* lo que se mira por delante */
        size_t n = (size_t)(*r->pend - *r->pp);
        /* De una vez, lo que hay hasta la E siguiente (o el «>», si acaba en él). */
        if (fin == BP_INL_HEX || fin == BP_INL_A85) {
            const uint8_t *const p = *r->pp;
            size_t k = 0;
            while (k < n && p[k] != 'E' && p[k] != '>') k++;
            n = k;
        } else {
            const uint8_t *const p = *r->pp, *const end = p + n, *e = p;
            /* las que a la vista está que no acaban nada: sin I, sin blanco ni delimitador, o con un byte que no es texto detrás del blanco */
            while (e < end && (e = (const uint8_t *)memchr(e, 'E', (size_t)(end - e))) != NULL && end - e > 3 &&
                   (e[1] != 'I' || !(bp_inl_blanco(e[2]) || bp_inl_delim(e[2])) || (bp_inl_blanco(e[2]) && !bp_inl_texto(e[3])))) e++;
            if (e) n = (size_t)(e - p);
        }
        if (n > 0) {
            bp_inl_poner(pb, *r->pp, n);
            *r->pp += n;
            *pasa += n;
            antes = n > 1 ? (*r->pp)[-2] : prev;
            prev = (*r->pp)[-1];
            continue;
        }
        if (*r->pp >= *r->pend) return false;
        const int c = *(*r->pp)++;
        ++*pasa;
        const uint8_t *const p = *r->pp;
        const size_t hay = (size_t)(*r->pend - p);
        if (c == '>' && (fin == BP_INL_HEX || (fin == BP_INL_A85 && prev == '~'))) acabado = true;
        const bool blanco = prev < 0 || bp_inl_blanco(prev);
        const bool binario = fin == BP_INL_COMPRIMIDO || fin == BP_INL_FLATE || (fin == BP_INL_RL && prev == 128) ||
                             (fin == BP_INL_DCT && prev == 0xD9 && antes == 0xFF);
        if (c == 'E' && (blanco || binario || (prev == '>' && (fin == BP_INL_HEX || antes == '~'))) &&
            hay > 0 && p[0] == 'I') {
            const int d = hay > 1 ? p[1] : -1;
            const bool entre_blancos = fin == BP_INL_A85 ? !acabado : !blanco && binario;
            if (d < 0 || ((bp_inl_blanco(d) || (bp_inl_delim(d) && !entre_blancos)) && (acabado || bp_inl_sigue_contenido(p + 1, *r->pend)))) {
                if (fin == BP_INL_FLATE) {
                    const bp_inl_ei es = bp_inl_sigue_flate(r, pb, x, datos ? datos : pb->roto ? NULL : pb->d, *pasa - 1, pasa);
                    if (es == BP_INL_PASADO) return true;
                    if (es == BP_INL_ES_DATO) {
                        antes = prev = 'E'; /* uno que no es blanco: los que han pasado pueden no estar ya en el búfer */
                        continue;
                    }
                }
                (*r->pp)++;
                if (pb->n > 0 && prev >= 0 && blanco) pb->n--; /* el blanco antes de EI */
                return true;
            }
        }
        bp_inl_put(pb, c);
        antes = prev;
        prev = c;
    }
}

/* Dónde acaban las imágenes Flate de un contenido que se lee entero otra vez en cada ventana (kripta_ventana_releido.inc). Lo que da
 * bp_inl_buscar_con depende solo del contenido, de dónde empiezan los datos, de tam y del saldo: si todo coincide, no se vuelve a inflar.
 * Solo se apuntan las que han acabado con su flujo, y si sus datos son los bytes seguidos del contenido. */
#define BP_INL_FINALES 16384u
typedef struct bp_inl_final {
    uint32_t desde, hasta; /* dónde empiezan los datos, y lo que sigue a su EI */
    uint32_t n, pasa, tam;
    uint32_t antes[4], luego[4]; /* el saldo */
} bp_inl_final;
typedef struct bp_inl_finales {
    const uint8_t *datos;
    bp_releido_id id;
    bp_releido *leido;    /* los de otra ventana, en el orden del contenido; NULL: se apuntan */
    const bp_inl_final *v;
    bp_inl_final *van;  /* los que se apuntan */
    size_t n, cap, i;
} bp_inl_finales;

static bool bp_inl_finales_abrir(bp_inl_finales *f, bp_doc *doc, const bp_val *stm, const uint8_t *datos, size_t n) {
    memset(f, 0, sizeof(*f));
    if (n >= UINT32_MAX || !bp_releido_id_de(stm, BP_RELEIDO_FINALES, &f->id)) return false;
    f->id.len = n;
    f->datos = datos;
    f->leido = bp_releido_buscar(doc, &f->id);
    if (f->leido) {
        f->v = (const bp_inl_final *)(const void *)f->leido->d;
        f->n = f->leido->n / sizeof(*f->v);
    }
    return true;
}

static void bp_inl_finales_cerrar(bp_inl_finales *f, bp_doc *doc) {
    if (f->leido) {
        bp_releido_soltar(f->leido);
        return;
    }
    bp_releido *const x = f->n > 0 ? bp_releido_nuevo(doc, &f->id, f->n * sizeof(*f->van)) : NULL;
    if (x) {
        memcpy(x->d, f->van, x->n);
        bp_releido_poner(doc, x);
    }
    free(f->van);
}

static bool bp_inl_saldo_en(const bp_inl_saldo *s, uint32_t v[4]) {
    const size_t c[4] = {s->vano, s->da, s->imagenes, s->inflado};
    for (int k = 0; k < 4; k++) {
        if (c[k] > UINT32_MAX) return false;
        v[k] = (uint32_t)c[k];
    }
    return true;
}

/* La imagen cuyos datos empiezan en r, si ya se sabe dónde acaba: como bp_inl_buscar_con. */
static bool bp_inl_final_sabido(bp_inl_finales *f, bp_inl_rd *r, bp_inl_buf *pb, size_t tam, size_t *pasa) {
    const size_t desde = (size_t)(*r->pp - f->datos);
    while (f->i < f->n && f->v[f->i].desde < desde) f->i++;
    if (f->i >= f->n) return false;
    const bp_inl_final *const e = &f->v[f->i];
    uint32_t antes[4];
    if (e->desde != desde || e->tam != tam || !bp_inl_saldo_en(r->saldo, antes) || memcmp(antes, e->antes, sizeof(antes)) != 0) return false;
    bp_inl_poner(pb, *r->pp, e->n);
    *r->pp = f->datos + e->hasta;
    *pasa += e->pasa;
    r->saldo->vano = e->luego[0];
    r->saldo->da = e->luego[1];
    r->saldo->imagenes = e->luego[2];
    r->saldo->inflado = e->luego[3];
    return true;
}

static void bp_inl_final_apuntar(bp_inl_finales *f, const bp_inl_rd *r, const bp_inl_saldo *antes, const uint8_t *de, const bp_inl_buf *pb,
                                 size_t tam, size_t pasa) {
    bp_inl_final e = {.desde = (uint32_t)(de - f->datos), .hasta = (uint32_t)(*r->pp - f->datos), .n = (uint32_t)pb->n,
                      .pasa = (uint32_t)pasa, .tam = (uint32_t)tam};
    if (f->n >= BP_INL_FINALES || pb->n == 0 || pb->n > (size_t)(*r->pp - de) || memcmp(pb->d, de, pb->n) != 0 ||
        !bp_inl_saldo_en(antes, e.antes) || !bp_inl_saldo_en(r->saldo, e.luego)) return;
    if (f->n == f->cap) {
        const size_t cap = f->cap ? f->cap * 2u : 64u;
        bp_inl_final *const v = (bp_inl_final *)(realloc)(f->van, cap * sizeof(*v)); /* si falla, no se apunta */
        if (!v) return;
        f->van = v;
        f->cap = cap;
    }
    f->van[f->n++] = e;
}

/* tam: los bytes de la imagen sin filtros, si se saben; solo se mira en Flate. */
static bool bp_inl_buscar_ei(bp_inl_rd *r, bp_inl_buf *pb, bp_inl_fin fin, size_t tam, size_t *pasa) {
    bp_inl_finales *const f = fin == BP_INL_FLATE && !r->cr && pb->n == 0 && !pb->roto && pb->max > 0 ? r->saldo->finales : NULL;
    if (f && f->leido && bp_inl_final_sabido(f, r, pb, tam, pasa)) return true;
    const uint8_t *const de = *r->pp;
    const bp_inl_saldo antes = *r->saldo;
    const size_t ya = *pasa;
    const unsigned faltas = bp_releido_faltas();
    bp_inl_inflado x;
    memset(&x, 0, sizeof(x));
    x.tam = tam;
    const bool acaba = bp_inl_buscar_con(r, pb, fin, pasa, &x);
    if (f && !f->leido && acaba && x.como == BP_INL_ENTERO && !pb->roto && faltas == bp_releido_faltas())
        bp_inl_final_apuntar(f, r, &antes, de, pb, tam, *pasa - ya);
    bp_inl_dejar(&x);
    return acaba;
}

/* Paso 3 con longitud: lee n bytes; luego blancos y EI. Si EI no está ahí, sigue buscándolo (los datos
 * leídos se quedan como están: la longitud declarada manda). */
static bool bp_inl_leer_n(bp_inl_rd *r, bp_inl_buf *pb, size_t n) {
    while (n > 0) {
        if (bp_inl_peek(r) < 0) return false;
        const size_t hay = (size_t)(*r->pend - *r->pp), k = hay < n ? hay : n;
        bp_inl_poner(pb, *r->pp, k);
        *r->pp += k;
        n -= k;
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
    size_t pasa = 0;
    bool ok = bp_inl_buscar_ei(r, &sobra, BP_INL_CRUDO, 0, &pasa);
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
        bp_val *r = rc ? bp_res_lookup(rc, doc, arena, resources, "ColorSpace", n) : NULL;
        if (!rc && resources && resources->type == BP_VAL_DICT) {
            const bp_val *todos = bp_dict_get_resolved(doc, arena, resources, "ColorSpace");
            if (todos && todos->type == BP_VAL_DICT) r = bp_dict_get_resolved(doc, arena, todos, n);
        }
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

/* Bytes de una imagen, ya sin filtros, según su diccionario, o 0 si no se puede saber (o pasa del tope). */
static size_t bp_inl_tam_crudo(bp_doc *doc, bp_arena *arena, const bp_val *d) {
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
        else {
            const bp_val *de = cs->type == BP_VAL_ARRAY && cs->u.arr.len >= 2 ? bp_resolve(doc, arena, cs->u.arr.items[1]) : NULL;
            int64_t cuantos = 0;
            if (de && de->type == BP_VAL_ARRAY && !strcmp(nom, "DeviceN")) cuantos = de->u.arr.len;
            else if (de && de->type == BP_VAL_STREAM && !strcmp(nom, "ICCBased")) cuantos = bp_val_int(bp_dict_get_resolved(doc, arena, de->u.stream.dict, "N"), 0);
            if (cuantos < 1 || cuantos > 32) return 0;
            comps = (int)cuantos;
        }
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

/* ¿Sigue EI, tras los blancos que haya, a los n bytes siguientes? Si no se tienen todos, o son muchos blancos, se supone que sí. */
static bool bp_inl_llega(bp_inl_rd *r, size_t n) {
    bp_inl_asegurar(r, n + 66);
    const uint8_t *p = *r->pp, *const end = *r->pend;
    if ((size_t)(end - p) < n) return r->cr && !r->cr->eof;
    p += n;
    for (int k = 0; p < end && bp_inl_blanco(*p); p++)
        if (++k > 64) return true;
    if (end - p < 2) return r->cr && !r->cr->eof;
    return p[0] == 'E' && p[1] == 'I';
}

/* Lee la imagen en línea que empieza en r (justo tras BI) hasta pasar su EI: *dict, su diccionario, o NULL; en pb, sus datos. false: no acaba. */
static bool bp_inl_leer(bp_doc *doc, bp_arena *arena, bp_res_cache *rc, const bp_val *resources, bp_inl_rd *r, bp_val **sale, bp_inl_buf *pb) {
    const uint8_t **const pp = r->pp;
    bp_inl_buf db = {NULL, 0, 0, BP_INL_DICT_MAX, false};
    bp_inl_put(&db, '<');
    bp_inl_put(&db, '<');
    if (!bp_inl_leer_dict(r, &db)) {
        free(db.d);
        return false;
    }
    int c = bp_inl_peek(r);
    if (c >= 0 && bp_inl_blanco(c)) (*pp)++;
    if (c == '\r' && bp_inl_peek(r) == '\n') (*pp)++; /* CR LF es un solo fin de línea */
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
    bp_inl_mirado m = {0, 0};
    bp_inl_fin fin = BP_INL_CRUDO;
    if (dict) {
        const int64_t l = bp_val_int(bp_dict_get_resolved(doc, arena, dict, "Length"), -1);
        if (l > 0 && (uint64_t)l <= BP_INL_DATOS_MAX && bp_inl_llega(r, (size_t)l)) {
            n = (size_t)l;
        } else {
            const bp_val *f = bp_dict_get_resolved(doc, arena, dict, "Filter");
            const int filtros = !f ? 0 : f->type == BP_VAL_ARRAY ? f->u.arr.len : 1;
            fin = bp_inl_fin_de(doc, arena, dict);
            if (filtros == 0) {
                n = bp_inl_tam_crudo(doc, arena, dict);
            } else {
                r->saldo->imagenes++;
                n = bp_inl_encajan(r, fin, filtros == 1 && fin == BP_INL_RL ? bp_inl_tam_crudo(doc, arena, dict) : 0, &m);
            }
        }
    }
    *sale = dict;
    if (n > 0 && fin != BP_INL_DCT) return bp_inl_leer_n(r, pb, n);
    bp_inl_poner(pb, *r->pp, n);
    *pp += n;
    size_t pasa = 0;
    const bool acaba = bp_inl_buscar_ei(r, pb, fin, fin == BP_INL_FLATE ? bp_inl_tam_crudo(doc, arena, dict) : 0, &pasa);
    if (n == 0) bp_inl_en_vano(r->saldo, &m, pasa);
    return acaba;
}

/* Pasa *pp, que está justo tras BI, a detrás de su EI. */
static void bp_saltar_imagen_linea(bp_doc *doc, bp_arena *arena, const bp_val *resources, bp_inl_saldo *saldo, const uint8_t **pp, const uint8_t *end) {
    bp_inl_rd r = {pp, &end, NULL, saldo};
    bp_inl_buf nada = {NULL, 0, 0, 0, false};
    bp_val *dict;
    (void)bp_inl_leer(doc, arena, NULL, resources, &r, &dict, &nada);
}

/* BI: lee la imagen en línea que empieza en *pp (justo tras BI), deja *pp tras EI y la pinta. */
static void bp_inline_image_op(bp_doc *doc, bp_arena *arena, bp_res_cache *rc, bp_func_cache *fc,
                               const bp_val *resources, const bp_gstate *gs, bp_surface *surf,
                               int num_threads, int depth, bp_mat base_ctm,
                               bp_inl_saldo *saldo, const uint8_t **pp, const uint8_t **pend, bp_content_reader *cr) {
    bp_inl_rd r = {pp, pend, cr, saldo};
    bp_inl_buf pb = {NULL, 0, 0, BP_INL_DATOS_MAX, false};
    bp_val *dict = NULL;
    const bool ok = bp_inl_leer(doc, arena, rc, resources, &r, &dict, &pb);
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
