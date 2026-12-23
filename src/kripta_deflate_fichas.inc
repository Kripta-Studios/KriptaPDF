/* SPDX-License-Identifier: AGPL-3.0-only */
/* Fichas (Kripta Studios, 2026-12-23): una zona especulada, en dos pasos y sin marcadores. Lo incluye
 * kripta_deflate_tuberia.inc.
 *
 * Una referencia a la ventana desconocida se puede escribir como marcador de 16 bits (g60_nucleo16) y resolver después, pero si
 * los marcadores no desaparecen toda la salida pasa dos veces por la memoria, y una de ellas con el doble de tamaño. Aquí el
 * hilo que descomprime la zona solo separa los símbolos: los literales van seguidos a un búfer y cada copia deja una ficha con
 * los literales que lleva delante, su longitud y su distancia. El cosedor las aplica en bytes cuando conoce la ventana real.
 * Con contenido de página, que arrastra copias de copias, cuesta menos que resolver, y ocupa menos memoria.
 *
 * La idea de guardar los símbolos y aplicarlos en orden es de ZigZagPdf 0.1.0 (NOTICE, 7); no se ha leído ni copiado su código.
 * El formato, los pasos sin mirar los límites y la escritura sin saltos son de Kripta Studios. Las tablas y el orden de las
 * consultas son los de g60_nucleo16, adaptado de Quijote 2 v2.0.0 (MIT, (c) 2026 Damián Verde; LICENSES/Quijote-MIT.txt).
 *
 * Ficha: bits 0-7, literales delante; 8-16, longitud de la copia (0: ninguna); 17-31, distancia - 1.
 * Las paradas y los errores de g60_leer_fichas son los de g60_nucleo16, en la misma frontera de símbolo. */

enum {
    G60_F_PASOS = 64,      /* símbolos por tanda: a dos literales como mucho por paso, no pasan de 255 por ficha */
    G60_F_SUELTOS = 127,   /* literales sin ficha al empezar una tanda */
    G60_F_COPIA_MAX = 258
};

typedef struct g60_fichas {
    uint32_t *t;           /* fichas */
    uint8_t *l;            /* literales */
    size_t nt, nl, cap;    /* cap: el sitio de los dos búferes, en elementos */
    size_t sueltos;        /* literales al final de l sin ficha todavía */
    size_t sal;            /* bytes que darán */
} g60_fichas;

/* Los literales sueltos, en fichas sin copia. */
static void g60_fichas_soltar(g60_fichas *f) {
    while (f->sueltos) {
        const size_t n = f->sueltos < 255u ? f->sueltos : 255u;
        f->t[f->nt++] = (uint32_t)n;
        f->sueltos -= n;
    }
}

/* Lee símbolos hasta un comienzo de bloque (salvo el primero, si z->saltar), lim bytes de salida o el final de los búferes. */
static int g60_leer_fichas(g60_inf *z, g60_fichas *f, size_t lim) {
    for (;;) {
        if (f->cap - f->nt < 2u * G60_F_PASOS || f->cap - f->nl < 4u * G60_F_PASOS || f->sal >= lim) return G60_R_LLENO;
        if (z->fase == G60_F_CAB) {
            if (z->final) return G60_R_FIN;
            if (!z->saltar) {
                z->saltar = 1;
                return G60_R_BLOQUE;
            }
            if (z->in > z->lim_in) return z->parcial ? G60_R_ENT : G60_R_ERR;
            z->saltar = 0;
            if (!g60_cabecera(z)) return G60_R_ERR;
            continue;
        }
        if (z->fase == G60_F_ALM) {
            const size_t hay = z->in < z->fin ? (size_t)(z->fin - z->in) : 0u;
            size_t n = z->resto < 255u ? z->resto : 255u;
            if (n > hay) n = hay;
            if (n == 0) return z->parcial ? G60_R_ENT : G60_R_ERR;
            g60_fichas_soltar(f);
            memcpy(f->l + f->nl, z->in, n);
            f->nl += n;
            f->sal += n;
            f->sueltos = n;
            z->in += n;
            z->resto -= (uint32_t)n;
            if (!z->resto) z->fase = G60_F_CAB;
            continue;
        }
        if (z->in > z->lim_in) return z->parcial ? G60_R_ENT : G60_R_ERR;
        if (f->sueltos > G60_F_SUELTOS) g60_fichas_soltar(f);
        /* Pasos seguros sin mirar los límites: cada uno gasta 8 bytes de entrada como mucho y da 258 de salida. */
        size_t pasos = (size_t)(z->lim_in - z->in) / 8u + 1u;
        const size_t caben = (lim - f->sal - 1u) / G60_F_COPIA_MAX + 1u;
        if (pasos > caben) pasos = caben;
        if (pasos > G60_F_PASOS) pasos = G60_F_PASOS;

        const uint32_t *lit = z->lit, *dis = z->dis;
        const uint64_t *par = z->par;
        const uint8_t *in = z->in;
        uint64_t bb = z->bb;
        int bc = z->bc;
        uint32_t *t = f->t + f->nt;
        uint8_t *l = f->l + f->nl, *l0 = l - f->sueltos;
        size_t sal = f->sal;
        int r = 0;
        G60_RECARGA();
        uint64_t e = par[bb & G60_LMASK];
        do {
            G60_RECARGA();
            if (G60_PROB(e & (G60_P_COPIA | G60_P_LIT))) {
                /* Literales o copia sin salto: se escriben los dos y avanza el que es. */
                const uint64_t x = bb;
                const unsigned n = (unsigned)(e & 0xFFu);
                bb >>= n;
                bc -= (int)n;
                const size_t largo = (size_t)((e >> 16) & 0x1FFu);
                const size_t dist = (size_t)((e >> 32) & 0x7FFFu) + (size_t)((x & G60_MASCARA(n)) >> ((e >> 25) & 31u));
                const uint16_t dos = (uint16_t)(e >> 48);
                uint64_t eslit = (e >> 9) & 1u;
                __asm__("" : "+r"(eslit)); /* que el compilador no lo convierta en un salto */
                const uintptr_t si = (uintptr_t)0 - (uintptr_t)eslit;
                e = par[bb & G60_LMASK];
                memcpy(l, &dos, 2);
                *t = (uint32_t)(l - l0) | (uint32_t)largo << 8 | (uint32_t)(dist - 1u) << 17;
                t += eslit ^ 1u;
                l += largo & si;
                l0 = (uint8_t *)(((uintptr_t)l0 & si) | ((uintptr_t)l & ~si));
                sal += largo;
                continue;
            }
            uint32_t el = lit[bb & G60_LMASK];
            if (el & G60_E_SUB) el = lit[(el >> 16) + (uint32_t)((bb >> G60_LB) & G60_MASCARA((el >> 5) & 15u))];
            if (G60_RARO(el & G60_E_MAL)) {
                r = G60_R_ERR;
                break;
            }
            if (el & (G60_E_FIN | G60_E_LIT)) {
                const unsigned n = el & 31u;
                bb >>= n;
                bc -= (int)n;
                if (el & G60_E_FIN) {
                    z->fase = G60_F_CAB;
                    break;
                }
                *l++ = (uint8_t)(el >> 16);
                sal++;
                e = par[bb & G60_LMASK];
                continue;
            }
            unsigned c = (el >> 5) & 15u, tt = el & 31u;
            const size_t largo = (size_t)(el >> 16) + (size_t)((bb >> c) & G60_MASCARA(tt - c));
            bb >>= tt;
            bc -= (int)tt;
            uint32_t d = dis[bb & G60_DMASK];
            if (d & G60_E_SUB) d = dis[(d >> 16) + (uint32_t)((bb >> G60_DB) & G60_MASCARA((d >> 5) & 15u))];
            if (G60_RARO(d & G60_E_MAL)) {
                r = G60_R_ERR;
                break;
            }
            c = (d >> 5) & 15u;
            tt = d & 31u;
            const size_t dist = (size_t)(d >> 16) + (size_t)((bb >> c) & G60_MASCARA(tt - c));
            bb >>= tt;
            bc -= (int)tt;
            G60_RECARGA();
            e = par[bb & G60_LMASK];
            *t++ = (uint32_t)(l - l0) | (uint32_t)largo << 8 | (uint32_t)(dist - 1u) << 17;
            l0 = l;
            sal += largo;
        } while (--pasos);
        z->in = in;
        z->bb = bb;
        z->bc = bc;
        f->nt = (size_t)(t - f->t);
        f->nl = (size_t)(l - f->l);
        f->sueltos = (size_t)(l - l0);
        f->sal = sal;
        if (r) return r;
    }
}

/* Los f->sal bytes de las fichas, en o: delante están los G60_VENT de la ventana, y detrás, G60_HOLGURA libres. */
static void g60_aplicar_fichas(const g60_fichas *f, uint8_t *o) {
    const uint8_t *l = f->l;
    for (const uint32_t *t = f->t, *fin = t + f->nt; t < fin; t++) {
        const size_t n = *t & 255u, m = (*t >> 8) & 511u, d = (size_t)(*t >> 17) + 1u;
        uint8_t v[16];
        memcpy(v, l, 16);
        memcpy(o, v, 16);
        for (size_t k = 16; G60_RARO(k < n); k += 16) {
            memcpy(v, l + k, 16);
            memcpy(o + k, v, 16);
        }
        o += n;
        l += n;
        if (G60_RARO(d < 16u)) {
            if (m) g60_copia8(o, d, m);
        } else {
            size_t k = 0;
            do {
                memcpy(v, o - d + k, 16);
                memcpy(o + k, v, 16);
                k += 16;
            } while (k < m);
        }
        o += m;
    }
}
