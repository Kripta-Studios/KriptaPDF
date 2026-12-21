/* SPDX-License-Identifier: AGPL-3.0-only */
/* G60 (Kripta Studios, 2026-12-18): bucle Huffman de la tubería continua de Gigapíxel.
 * Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie). kripta_g60_flujo.inc lo incluye dos veces:
 *   G60_SIM = uint8_t  (ventana real conocida: bytes)
 *   G60_SIM = uint16_t (ventana desconocida: las referencias anteriores al tramo son marcadores
 *                       0x8000 + k, k = 0 el byte más antiguo de los 32 KiB anteriores).
 * Idea de la tabla combinada (una consulta de 11 bits da uno o dos literales, o una copia entera
 * con su longitud y el código de distancia) tomada de Quijote 2 v2.0.0 (MIT, (c) 2026 Damián
 * Verde, github.com/DVerdeV/quijote@76eb41b, src/inflar_nucleo.h; texto de la licencia en
 * LICENSES/Quijote-MIT.txt). Este bucle está adaptado del de Quijote 2 y sigue de cerca su
 * estructura; se usa bajo los términos de esa licencia.
 *
 * G63 (Kripta Studios, 2026-12-18): con KRIPTA_G63_NUCLEO, los dos literales de la tabla par se
 * escriben como una palabra elegida sin salto, lim_in va en un registro y las copias solapadas a
 * menos de 16 bytes usan un patrón NEON (idea de COPIA_CORTA de Quijote 2 v2.0.0, src/inflar.c,
 * MIT, (c) 2026 Damián Verde; reimplementada). Sin la macro, igual que G61.
 * G64: la copia corta NEON solo toma dist en [1, 15] bytes; dist 0 (hoy
 * inalcanzable) va a la copia de 16 bytes, que siempre avanza, y no al bucle de g63_salto[0] = 0.
 * En x86-64 las mismas copias cortas: patrón con pshufb si la CPU tiene SSSE3 y 16 bytes por paso.
 *
 * Devuelve siempre en una frontera de símbolo (se puede volver a llamar para seguir):
 *   G60_R_FIN     terminó el bloque final
 *   G60_R_LLENO   out llegó a lim (el búfer real tiene G60_HOLGURA símbolos más)
 *   G60_R_BLOQUE  empieza un bloque en una posición de bit >= meta (salvo el primero, si saltar)
 *   G60_R_ENT     la entrada cargada es parcial y no alcanza
 *   G60_R_ERR     datos no válidos (o distancia anterior a base)
 */

#if defined(KRIPTA_G63_NUCLEO) && (G60_NEON || G60_X86)
#ifndef G63_PATRON_DEF
#define G63_PATRON_DEF
/* G63_NUCLEO: copia solapada a menos de 16 bytes: patrón de 16 bytes por permutación NEON y
 * escrituras a saltos múltiplos de la distancia (en bytes; con símbolos de 16 bits la distancia en
 * bytes es par, así que cada salto cae en frontera de símbolo). */
static const uint8_t g63_salto[16] = {0, 16, 16, 15, 16, 15, 12, 14, 16, 9, 10, 11, 12, 13, 14, 15};
/* g63_perm[d][i] = i % d */
static const uint8_t g63_perm[16][16] = {
    {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
    {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
    {0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1},
    {0, 1, 2, 0, 1, 2, 0, 1, 2, 0, 1, 2, 0, 1, 2, 0},
    {0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3},
    {0, 1, 2, 3, 4, 0, 1, 2, 3, 4, 0, 1, 2, 3, 4, 0},
    {0, 1, 2, 3, 4, 5, 0, 1, 2, 3, 4, 5, 0, 1, 2, 3},
    {0, 1, 2, 3, 4, 5, 6, 0, 1, 2, 3, 4, 5, 6, 0, 1},
    {0, 1, 2, 3, 4, 5, 6, 7, 0, 1, 2, 3, 4, 5, 6, 7},
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 0, 1, 2, 3, 4, 5, 6},
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 0, 1, 2, 3, 4, 5},
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 0, 1, 2, 3, 4},
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 0, 1, 2, 3},
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 0, 1, 2},
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 0, 1},
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 0}};
#if G60_X86
/* El mismo patrón con pshufb (SSSE3; quien llama lo comprueba con __builtin_cpu_supports). */
__attribute__((target("ssse3"))) static void g63_patron_ssse3(uint8_t *q, const uint8_t *fin, unsigned db) {
    const __m128i pat = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)(const void *)(q - db)),
                                         _mm_loadu_si128((const __m128i *)(const void *)g63_perm[db]));
    const unsigned paso = g63_salto[db];
    do {
        _mm_storeu_si128((__m128i *)(void *)q, pat);
        q += paso;
    } while (q < fin);
}
#endif
#endif
#endif
static inline void G60_N(g60_copia)(G60_SIM *dst, size_t dist, size_t largo) {
    const G60_SIM *src = dst - dist;
#if defined(KRIPTA_G63_NUCLEO) && G60_NEON
    if (dist * sizeof(G60_SIM) - 1u < 15u) { /* 1..15 bytes; dist 0 no entra (paso 0) */
        const unsigned db = (unsigned)(dist * sizeof(G60_SIM));
        const uint8x16_t pat = vqtbl1q_u8(vld1q_u8((const uint8_t *)src), vld1q_u8(g63_perm[db]));
        uint8_t *q = (uint8_t *)dst, *fin = (uint8_t *)(dst + largo);
        const unsigned paso = g63_salto[db];
        do {
            vst1q_u8(q, pat);
            q += paso;
        } while (q < fin);
        return;
    }
    if (dist < G60_ANCHO) {
        /* 16 bytes por paso: cada grupo lee solo lo ya escrito (dist >= 16 bytes). */
        uint8_t *q = (uint8_t *)dst, *fin = (uint8_t *)(dst + largo);
        const size_t db = dist * sizeof(G60_SIM);
        do {
            uint8_t tmp[16];
            memcpy(tmp, q - db, 16);
            memcpy(q, tmp, 16);
            q += 16;
        } while (q < fin);
        return;
    }
#elif defined(KRIPTA_G63_NUCLEO) && G60_X86
    const size_t db = dist * sizeof(G60_SIM);
    if (db - 1u < 15u && __builtin_cpu_supports("ssse3")) { /* 1..15 bytes, como en NEON */
        g63_patron_ssse3((uint8_t *)dst, (const uint8_t *)(dst + largo), (unsigned)db);
        return;
    }
    if (db >= 16u && dist < G60_ANCHO) {
        /* 16 bytes por paso: cada grupo lee solo lo ya escrito (dist >= 16 bytes). */
        uint8_t *q = (uint8_t *)dst, *fin = (uint8_t *)(dst + largo);
        do {
            uint8_t tmp[16];
            memcpy(tmp, q - db, 16);
            memcpy(q, tmp, 16);
            q += 16;
        } while (q < fin);
        return;
    }
#endif
    if (dist >= G60_ANCHO) {
        /* Cada grupo lee solo posiciones ya escritas (dist >= G60_ANCHO). */
        size_t k = 0;
        do {
            G60_SIM t[G60_ANCHO];
            memcpy(t, src + k, sizeof t);
            memcpy(dst + k, t, sizeof t);
            k += G60_ANCHO;
        } while (k < largo);
        return;
    }
    /* Distancia corta: primero el patrón símbolo a símbolo hasta p (múltiplo de dist que cabe en
     * G60_ANCHO) y después bloques de p símbolos desde p atrás, que no se solapan. */
    size_t p = dist * (G60_ANCHO / dist);
    size_t m = largo < p ? largo : p;
    size_t k = 0;
    for (; k < m; k++) dst[k] = src[k];
    for (; k < largo; k += p) memcpy(dst + k, dst + k - p, p * sizeof(G60_SIM));
}

static int G60_N(g60_nucleo)(g60_inf *z, G60_SIM **pout, G60_SIM *lim, const G60_SIM *base,
                              uint64_t meta) {
    G60_SIM *out = *pout;
    const uint8_t *in = z->in;
    uint64_t bb = z->bb;
    int bc = z->bc;
    int r = G60_R_ERR;
    const uint32_t *lit = z->lit;
    const uint32_t *dis = z->dis;
    const uint64_t *par = z->par;
#if defined(KRIPTA_G63_NUCLEO)
    const uint8_t *const lim_in = z->lim_in; /* no cambia dentro del bucle (g60_situar lo fija) */
#define G63_LIM_IN lim_in
#else
#define G63_LIM_IN z->lim_in
#endif

    for (;;) {
        if (z->fase == G60_F_CAB) {
            if (z->final) {
                r = G60_R_FIN;
                break;
            }
            uint64_t pos = (uint64_t)(z->pos0 + (int64_t)(in - z->buf)) * 8u - (uint64_t)bc;
            if (!z->saltar && pos >= meta) {
                z->saltar = 1;
                r = G60_R_BLOQUE;
                break;
            }
            if (in > G63_LIM_IN) {
                r = z->parcial ? G60_R_ENT : G60_R_ERR;
                break;
            }
            z->saltar = 0;
            z->in = in;
            z->bb = bb;
            z->bc = bc;
            int ok = g60_cabecera(z);
            in = z->in;
            bb = z->bb;
            bc = z->bc;
            if (!ok) {
                r = G60_R_ERR;
                break;
            }
            continue;
        }
        if (z->fase == G60_F_ALM) {
            if (out >= lim) {
                r = G60_R_LLENO;
                break;
            }
            size_t n = z->resto;
            size_t hueco = (size_t)(lim - out);
            size_t hay = in < z->fin ? (size_t)(z->fin - in) : 0u;
            if (n > hueco) n = hueco;
            if (n > hay) n = hay;
            if (n == 0) {
                r = z->parcial ? G60_R_ENT : G60_R_ERR;
                break;
            }
            for (size_t i = 0; i < n; i++) out[i] = (G60_SIM)in[i];
            out += n;
            in += n;
            z->resto -= (uint32_t)n;
            if (!z->resto) z->fase = G60_F_CAB;
            continue;
        }

        /* Bloque Huffman. */
        G60_RECARGA();
        uint64_t e = par[bb & G60_LMASK];
        for (;;) {
            if (G60_RARO(out >= lim)) {
                r = G60_R_LLENO;
                goto fin;
            }
            if (G60_RARO(in > G63_LIM_IN)) {
                r = z->parcial ? G60_R_ENT : G60_R_ERR;
                goto fin;
            }
            G60_RECARGA();
            size_t largo, dist;
            if (G60_PROB(e & (G60_P_COPIA | G60_P_LIT))) {
                /* Camino corto: una consulta. Los literales son una «copia» de distancia 0 cuyos
                 * primeros símbolos se sustituyen por los suyos. */
                const uint64_t x = bb;
                const unsigned n = (unsigned)(e & 0xFFu);
                bb >>= n;
                bc -= (int)n;
                largo = (size_t)((e >> 16) & 0x1FFu);
                dist = (size_t)((e >> 32) & 0x7FFFu) +
                       (size_t)((x & G60_MASCARA(n)) >> ((e >> 25) & 31u));
                const int eslit = (e & G60_P_LIT) != 0;
                const uint64_t lits = e >> 48;
                e = par[bb & G60_LMASK];
                if (G60_RARO(dist > (size_t)(out - base))) goto fin;
                /* G63_NUCLEO: los dos literales entran como una palabra de 64 bits elegida sin salto. */
#if G60_X86
                /* En x86 una carga que pisa a medias una escritura aún en vuelo espera a que esta
                 * llegue a la caché: los literales leen ceros, no lo recién escrito, y su palabra
                 * entra con un OR en el registro. */
                const uint8_t *src = eslit ? (const uint8_t *)g60_ceros : (const uint8_t *)(out - dist);
                const uint64_t lw =
                    (sizeof(G60_SIM) == 1 ? (lits & 0xFFFFu) : (lits & 0xFFu) | ((lits & 0xFF00u) << 8)) &
                    (0u - (uint64_t)eslit);
                for (size_t v = 0; v < G60_ANCHO * sizeof(G60_SIM) / 16; v++) {
                    __m128i x = _mm_loadu_si128((const __m128i *)(const void *)(src + 16 * v));
                    if (v == 0) x = _mm_or_si128(x, _mm_cvtsi64_si128((long long)lw));
                    _mm_storeu_si128((__m128i *)(void *)((uint8_t *)out + 16 * v), x);
                }
#else
                uint64_t t[G60_ANCHO * sizeof(G60_SIM) / 8];
                memcpy(t, out - dist, sizeof t);
                const uint64_t w0 = sizeof(G60_SIM) == 1 ? (lits & 0xFFFFu) | (t[0] & ~(uint64_t)0xFFFFu)
                                                         : (lits & 0xFFu) | ((lits & 0xFF00u) << 8) | (t[0] & ~(uint64_t)0xFFFFFFFFu);
                t[0] = eslit ? w0 : t[0];
                memcpy(out, t, sizeof t);
#endif
                const size_t tope = eslit ? (size_t)G60_ANCHO : (dist < G60_ANCHO ? dist : (size_t)G60_ANCHO);
                if (G60_PROB(largo <= tope)) {
                    out += largo;
                    continue;
                }
            } else {
                /* Camino general: tablas de dos niveles (subtablas, fin de bloque, extras que no
                 * caben en el índice, distancias largas). Tras recargar hay >= 56 bits: bastan
                 * para longitud (<= 20) y distancia (<= 28). */
                uint32_t el = lit[bb & G60_LMASK];
                if (el & G60_E_SUB)
                    el = lit[(el >> 16) + (uint32_t)((bb >> G60_LB) & G60_MASCARA((el >> 5) & 15u))];
                if (G60_RARO(el & G60_E_MAL)) goto fin;
                if (el & G60_E_FIN) {
                    const unsigned n = el & 31u;
                    bb >>= n;
                    bc -= (int)n;
                    z->fase = G60_F_CAB;
                    break;
                }
                if (el & G60_E_LIT) {
                    *out++ = (G60_SIM)((el >> 16) & 0xFFu);
                    const unsigned n = el & 31u;
                    bb >>= n;
                    bc -= (int)n;
                    e = par[bb & G60_LMASK];
                    continue;
                }
                unsigned c = (el >> 5) & 15u, tt = el & 31u;
                largo = (size_t)(el >> 16) + (size_t)((bb >> c) & G60_MASCARA(tt - c));
                bb >>= tt;
                bc -= (int)tt;
                uint32_t d = dis[bb & G60_DMASK];
                if (d & G60_E_SUB)
                    d = dis[(d >> 16) + (uint32_t)((bb >> G60_DB) & G60_MASCARA((d >> 5) & 15u))];
                if (G60_RARO(d & G60_E_MAL)) goto fin;
                c = (d >> 5) & 15u;
                tt = d & 31u;
                dist = (size_t)(d >> 16) + (size_t)((bb >> c) & G60_MASCARA(tt - c));
                bb >>= tt;
                bc -= (int)tt;
                G60_RECARGA();
                e = par[bb & G60_LMASK];
                if (G60_RARO(dist > (size_t)(out - base))) goto fin;
            }
            G60_N(g60_copia)(out, dist, largo);
            out += largo;
        }
    }
fin:
#undef G63_LIM_IN
    z->in = in;
    z->bb = bb;
    z->bc = bc;
    *pout = out;
    return r;
}
