/* SPDX-License-Identifier: AGPL-3.0-only */
/* V5 (Kripta Studios, 2026-12-18; brecha_v/PLAN.md §5): puerta por la forma del contenido para
 * la ruta multistream K5/K5b/K5c. Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie).
 * src/bp_render.c lo incluye solo con KRIPTA_V5 (que exige KRIPTA_K5), antes de bp_k5_exec_multi.
 *
 * Qué mira. El principio del contenido de la página (la concatenación de los segmentos que ya ha
 * aceptado la comprobación previa de K5, con el ' ' entre segmentos de bp_content_reader), hasta
 * BP_V5_VENTANA bytes descomprimidos. Si en esa ventana solo hay construcción de caminos (m l c v
 * y h re) y estado gráfico (q Q cm w J j M d i ri gs g G rg RG k K cs CS sc SC scn SCN), con al
 * menos BP_V5_MIN_CAMINO operadores de camino y ningún operador que pinte, termine el camino o
 * no se reconozca, el contenido empieza por un camino enorme todavía abierto: K5 no tiene nada que
 * pintar en paralelo hasta que se cierre (Ovillo es un único camino de un millón de aristas) y la
 * ruta original es más rápida. Entonces bp_k5_exec_multi declina (devuelve 1) ANTES de ejecutar
 * nada, que es lo que su contrato ya permite: no se ha tocado la superficie.
 * No mira nombres, semillas ni tamaños de un documento concreto. Ante cualquier duda (cadenas,
 * hexadecimal, diccionarios, imágenes en línea, fallo de lectura, contenido más corto que la
 * ventana) no declina: K5 sigue como hasta ahora.
 * Por qué el píxel es el de K0. Declinar lleva a la ruta original, que es K0; no declinar deja K5,
 * que ya era idéntico a K0. La puerta solo lee bytes. */
#ifndef BP_V5_INC
#define BP_V5_INC

#define BP_V5_VENTANA (64u * 1024u)
#define BP_V5_BLOQUE (8u * 1024u)
#define BP_V5_MIN_CAMINO 1024u

enum { BP_V5_SIGUE = 0, BP_V5_PINTA = 1 };

static inline bool bp_v5_ws(uint8_t c) {
    return c == ' ' || c == '\n' || c == '\r' || c == '\t' || c == '\f' || c == 0;
}
static inline bool bp_v5_delim(uint8_t c) {
    return c == '(' || c == ')' || c == '<' || c == '>' || c == '[' || c == ']' ||
           c == '{' || c == '}' || c == '/' || c == '%';
}

/* 0 = camino, 1 = estado, 2 = otro (pinta, termina el camino o desconocido). */
static int bp_v5_clase(const uint8_t *t, size_t n) {
    if (n == 1) {
        switch (t[0]) {
        case 'm': case 'l': case 'c': case 'v': case 'y': case 'h':
            return 0;
        case 'q': case 'Q': case 'w': case 'J': case 'j': case 'M': case 'd': case 'i':
        case 'g': case 'G': case 'k': case 'K':
            return 1;
        default:
            return 2;
        }
    }
    if (n == 2) {
        if (t[0] == 'r' && t[1] == 'e') return 0;
        static const char est[][3] = {"cm", "rg", "RG", "cs", "CS", "sc", "SC", "ri", "gs"};
        for (size_t k = 0; k < sizeof(est) / sizeof(est[0]); k++) {
            if (t[0] == (uint8_t)est[k][0] && t[1] == (uint8_t)est[k][1]) return 1;
        }
        return 2;
    }
    if (n == 3 && ((t[0] == 's' && t[1] == 'c' && t[2] == 'n') ||
                   (t[0] == 'S' && t[1] == 'C' && t[2] == 'N'))) {
        return 1;
    }
    return 2;
}

typedef struct bp_v5_estado {
    size_t pos;      /* primer byte sin analizar */
    size_t caminos;  /* operadores de camino vistos */
} bp_v5_estado;

/* Analiza buf[st->pos, len) hasta el último elemento completo (si !final, uno que llegue al final
 * del búfer puede estar cortado y se deja). Devuelve BP_V5_PINTA si hay que dejar a K5. */
static int bp_v5_analizar(const uint8_t *buf, size_t len, bool final, bp_v5_estado *st) {
    size_t p = st->pos;
    while (p < len) {
        uint8_t c = buf[p];
        if (bp_v5_ws(c)) { p++; continue; }
        if (c == '%') {
            size_t q = p;
            while (q < len && buf[q] != '\n' && buf[q] != '\r') q++;
            if (q >= len && !final) break;
            p = q;
            continue;
        }
        if (c == '[' || c == ']') { p++; continue; }
        if (c == '(' || c == ')' || c == '<' || c == '>' || c == '{' || c == '}') return BP_V5_PINTA;
        size_t q = p + 1;
        while (q < len && !bp_v5_ws(buf[q]) && !bp_v5_delim(buf[q])) q++;
        if (q >= len && !final) break; /* puede seguir en el bloque siguiente */
        if (c != '/' && !((c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.')) {
            int k = bp_v5_clase(buf + p, q - p);
            if (k == 2) return BP_V5_PINTA;
            if (k == 0) st->caminos++;
        }
        p = q;
    }
    st->pos = p;
    return BP_V5_SIGUE;
}

/* true = declinar K5 (solo construcción de camino al principio del contenido). */
static bool bp_v5_solo_camino(bp_doc *doc, const bp_cr_seg *segs, int nseg) {
    uint8_t *buf = (uint8_t *)malloc(BP_V5_VENTANA);
    if (!buf) return false;
    size_t len = 0;
    bp_v5_estado st = {0, 0};
    bool pinta = false, corto = false;
    for (int i = 0; i < nseg && len < BP_V5_VENTANA && !pinta; i++) {
        const bp_cr_seg *sg = &segs[i];
        if (i > 0) buf[len++] = ' '; /* separador de bp_content_reader entre segmentos */
        if (sg->mode == BP_CR_RAW) {
            size_t off = sg->off, rem = sg->len;
            while (rem > 0 && len < BP_V5_VENTANA && !pinta) {
                size_t want = BP_V5_VENTANA - len;
                if (want > BP_V5_BLOQUE) want = BP_V5_BLOQUE;
                if (want > rem) want = rem;
                int64_t r = bp_doc_read_bytes(doc, buf + len, want, off);
                if (r <= 0) { corto = true; break; }
                size_t got = ((uint64_t)r > (uint64_t)want) ? want : (size_t)r;
                len += got;
                off += got;
                rem -= got;
                pinta = bp_v5_analizar(buf, len, false, &st) == BP_V5_PINTA;
            }
        } else {
            bp_flate_stream *fs = bp_flate_stream_open(doc, sg->off, sg->len);
            if (!fs) { corto = true; break; }
            while (len < BP_V5_VENTANA && !pinta) {
                size_t want = BP_V5_VENTANA - len;
                if (want > BP_V5_BLOQUE) want = BP_V5_BLOQUE;
                bool seof = false;
                int64_t r = bp_flate_stream_read(fs, buf + len, want, &seof);
                if (r > 0) {
                    size_t got = ((uint64_t)r > (uint64_t)want) ? want : (size_t)r;
                    len += got;
                    pinta = bp_v5_analizar(buf, len, false, &st) == BP_V5_PINTA;
                }
                if (seof || r <= 0) break;
            }
            bp_flate_stream_close(fs);
        }
        if (corto) break;
    }
    free(buf);
    /* Solo declina con la ventana llena, sin nada que pinte y con un camino largo en curso. */
    return !pinta && !corto && len >= BP_V5_VENTANA && st.caminos >= BP_V5_MIN_CAMINO;
}

#endif /* BP_V5_INC */
