/* SPDX-License-Identifier: AGPL-3.0-only */
/* Interior de los pasos cuadráticos con abs o con |k| distinto de 2 (Kripta Studios, 2026-12-23): decide de una vez, en
 * vectores, las órbitas que caen en un punto fijo. Las cuentas cerradas de z² + c (kp3_dentro, kp3_decidir, kp3_revisar)
 * no valen para ellos. Se incluye desde kripta_ps_cuadratica_trampa.inc, una vez por ancho de carril.
 *
 * Sea z el estado de la órbita, F la vuelta exacta, K = max(1, |k|/2) y a un candidato a punto fijo, el que sea: aquí, unas
 * vueltas de Newton desde z. Para todo w, |F(w) − F(a)| <= K·|w − a|·(2|a| + |w − a|), también con los abs (ver
 * kripta_ps_cuadratica_certificado.inc). Sea e >= |F(a) − a| + el error de redondeo de una vuelta y R >= |z − a|. Si
 *     l = K·(2|a| + R) < 1,   l·R + e <= R   y   (|a| + R)² < rad,
 * por inducción la órbita en coma flotante no sale del disco D(a, R), el paso se cumple siempre y tras n vueltas
 *     |z_n − a| <= l^n·R + e/(1 − l).
 * Newton no entra en la prueba: si va a otro sitio, no se cumplen las condiciones.
 * De l < 1 sale |w| <= 1 en el disco, así que el error de una vuelta es <= K·KP2_ERR(1) = K·2^-48. Con el residuo
 * calculado < 2^-40 por componente y K < 1e3 (kp2_con_certificado), e < 2^-36; se pide 1 − l >= 2^-10 y R lleva 2^-20
 * de más: e <= R·(1 − l), y e/(1 − l) < 2^-26.
 *
 * +1: el paso se cumple siempre y la trampa, que empieza dentro de n vueltas, no salta nunca. -1: se cumplen las n y salta en
 * la primera ocasión. 0: hay que dar más vueltas. Sin trampa (tr NULL), +1 o 0.
 *
 * sondeo: los puntos son vecinos en la página. Los que escapan van juntos, y con ellos la cuenta se tira: tras un grupo sin
 * ninguna órbita decidida, los KP3_SONDEO - 1 siguientes salen a 0 sin mirarlos, y se verán unas vueltas después. */

#define KP3_NEWTON 5
/* Vectores que se llevan a la vez: Newton es una cadena larga de divisiones, y con 2 carriles Neoverse pasa casi todo el rato
 * esperándola. */
#if defined(__aarch64__) && !defined(__APPLE__)
#define KP3_FIJO_G 2
#else
#define KP3_FIJO_G 1
#endif
#define KP3_SONDEO 4    /* donde ninguna se decide, se mira un grupo de KP3_FIJO_G vectores de cada tantos */

#define kp3_fijo_forma KP2_(kp3_fijo_forma)
KP2_ATR static inline __attribute__((always_inline))
void kp3_fijo_forma(const kp2_plan *p, const kp2_plan *tr, uint64_t n, int m, const double *CU, const double *CV,
                    const double *IX, const double *IY, int8_t *dec, bool sondeo, const int forma) {
    const int dyx = p->dyx;
    unsigned fallan = 0;        /* grupos seguidos sin ninguna órbita decidida */
    const kp2_v uno = KP3_V(1.0), min = KP3_V(0x1p-12), dos = KP3_V(2.0);
    const kp2_m bit = KP2_DUP(INT64_MIN);
    KP2_CONST_PASO(p)
    const double pasos = (double)n * 1.44;
    for (int i = 0; i < m; i += KP3_FIJO_G * KP2_L) {
        const int hay = m - i < KP3_FIJO_G * KP2_L ? m - i : KP3_FIJO_G * KP2_L;
        if (sondeo && fallan++ % KP3_SONDEO) { memset(dec + i, 0, (size_t)hay); continue; }
        int de[KP3_FIJO_G], nl[KP3_FIJO_G];
        kp2_v cu[KP3_FIJO_G], cv[KP3_FIJO_G], zx[KP3_FIJO_G], zy[KP3_FIJO_G], x[KP3_FIJO_G], y[KP3_FIJO_G];
        kp2_m ok[KP3_FIJO_G], alguno = KP2_DUP(0);
        for (int g = 0; g < KP3_FIJO_G; g++) {
            de[g] = i + (g * KP2_L < hay ? g * KP2_L : hay);
            nl[g] = i + hay - de[g] < KP2_L ? i + hay - de[g] : KP2_L;
            cu[g] = kp3_leer(CU + de[g], nl[g]); cv[g] = kp3_leer(CV + de[g], nl[g]);
            zx[g] = kp3_leer(IX + de[g], nl[g]); zy[g] = kp3_leer(IY + de[g], nl[g]);
            /* |a| < 1/2 y |z| < 1: con |c| > 1 + K no hay nada que hacer. */
            ok[g] = (KP3_ABS(cu[g]) < 4.0) & (KP3_ABS(cv[g]) < 4.0) & (KP3_ABS(zx[g]) < 1.0) & (KP3_ABS(zy[g]) < 1.0);
            alguno |= ok[g];
            cu[g] = KP3_ELIGE(ok[g], cu[g], KP3_V(0.0));
            cv[g] = KP3_ELIGE(ok[g], cv[g], KP3_V(0.0));
            x[g] = KP3_ELIGE(ok[g], zx[g], KP3_V(0.0));
            y[g] = KP3_ELIGE(ok[g], zy[g], KP3_V(0.0));
        }
        if (!KP2_ALGUNO(alguno)) { memset(dec + i, 0, (size_t)hay); continue; }
        for (int j = 0; j < KP3_NEWTON; j++) {
            for (int g = 0; g < KP3_FIJO_G; g++) {
                const kp2_v X = x[g], Y = y[g];
                KP2_PASO(forma, X, Y, cu[g], cv[g], un, vn, su)
                (void)su;
                /* Derivada con los signos de este lado de los pliegues: el producto es q·X·Y y la resta g·(Y² − X²). */
                kp2_v q = (kp2_v)((kp2_m)k2v ^ ((kp2_m)X & mxv) ^ ((kp2_m)Y & myv));
                kp2_v d = Y * Y - X * X; KP2_BV(d);
                kp2_m sg = ((dyx ? (kp2_m)KP2_DUP(0) : bit) & dav) ^ ((kp2_m)d & bit & ~dav) ^ dnv;
                kp2_v h = (kp2_v)((kp2_m)dos ^ sg);
                kp2_v a = q * Y - uno, b = q * X, c = -(h * X), e = h * Y - uno, r0 = X - un, r1 = Y - vn;
                kp2_v det = a * e - b * c;
                det = KP3_ELIGE(KP3_ABS(det) > min, det, min);
                kp2_v nx = X + (e * r0 - b * r1) / det, ny = Y + (a * r1 - c * r0) / det;
                x[g] = KP3_ELIGE(KP3_ABS(nx) < 1.0, nx, KP3_V(0.0));
                y[g] = KP3_ELIGE(KP3_ABS(ny) < 1.0, ny, KP3_V(0.0));
            }
        }
        for (int g = 0; g < KP3_FIJO_G; g++) {
            const kp2_v X = x[g], Y = y[g];
            KP2_PASO(forma, X, Y, cu[g], cv[g], un, vn, su)
            kp2_v dx = zx[g] - X, dy = zy[g] - Y;
            /* 1 + 2^-40 cubre las restas (|z|, |a| < 2) y el cálculo de cada módulo; 2^-20 es la holgura de R. */
            kp2_v ma = KP3_RAIZ(su * KP2_HOLGURA + 0x1p-60);
            kp2_v R = KP3_RAIZ((dx * dx + dy * dy) * KP2_HOLGURA + 0x1p-60) + 0x1p-20;
            kp2_v l = p->kap * (2.0 * ma + R) + 0x1p-40, h = ma + R;
            kp2_m si = ok[g] & (KP3_ABS(un - X) < 0x1p-40) & (KP3_ABS(vn - Y) < 0x1p-40) & (l <= 1.0 - 0x1p-10) & (h * h < radv);
            if (KP2_ALGUNO(si)) fallan = 0;
            if (!tr) { kp3_escribir(dec + de[g], nl[g], si & 1LL); continue; }
            if (!KP2_ALGUNO(si)) { memset(dec + de[g], 0, (size_t)nl[g]); continue; }
            /* -log2(1 − u) >= 1,44·u·(1 + u/2) con u = 1 − l; 1,001 cubre el redondeo de kp3_potencia. */
            kp2_v u = KP3_ELIGE(si, uno - l, KP3_V(0.0));
            kp2_v r = 1.001 * R * kp3_potencia(uno, (u + 0.5 * u * u) * pasos, si) + 0x1p-25;
            kp3_escribir(dec + de[g], nl[g], kp3_producto(tr, X, Y, r, si));
        }
    }
}

KP2_ATR static void kp3_fijo_v(const kp2_plan *p, const kp2_plan *tr, uint64_t n, int m, const double *cu, const double *cv,
                               const double *ix, const double *iy, int8_t *dec, bool sondeo) {
    if (tr && !(fabs(tr->tr_k[0]) <= 1e7 && fabs(tr->tr_k[1]) <= 1e7)) {
        memset(dec, 0, (size_t)m);
        return;
    }
    if (p->orden == 0) kp3_fijo_forma(p, tr, n, m, cu, cv, ix, iy, dec, sondeo, 1);
    else if (p->orden == 1) kp3_fijo_forma(p, tr, n, m, cu, cv, ix, iy, dec, sondeo, 2);
    else kp3_fijo_forma(p, tr, n, m, cu, cv, ix, iy, dec, sondeo, 3);
}
