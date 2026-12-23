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
 * la primera ocasión. 0: hay que dar más vueltas. Sin trampa (tr NULL), +1 o 0. */

#define KP3_NEWTON 5

#define kp3_fijo_forma KP2_(kp3_fijo_forma)
KP2_ATR static inline __attribute__((always_inline))
void kp3_fijo_forma(const kp2_plan *p, const kp2_plan *tr, uint64_t n, int m, const double *CU, const double *CV,
                    const double *IX, const double *IY, int8_t *dec, const int forma) {
    const int dyx = p->dyx;
    const kp2_v uno = KP3_V(1.0), min = KP3_V(0x1p-12), dos = KP3_V(2.0);
    const kp2_m bit = KP2_DUP(INT64_MIN);
    KP2_CONST_PASO(p)
    const double pasos = (double)n * 1.44;
    for (int i = 0; i < m; i += KP2_L) {
        int nl = m - i < KP2_L ? m - i : KP2_L;
        kp2_v cu = kp3_leer(CU + i, nl), cv = kp3_leer(CV + i, nl), zx = kp3_leer(IX + i, nl), zy = kp3_leer(IY + i, nl);
        /* |a| < 1/2 y |z| < 1: con |c| > 1 + K no hay nada que hacer. */
        kp2_m ok = (KP3_ABS(cu) < 4.0) & (KP3_ABS(cv) < 4.0) & (KP3_ABS(zx) < 1.0) & (KP3_ABS(zy) < 1.0);
        if (!KP2_ALGUNO(ok)) { memset(dec + i, 0, (size_t)nl); continue; }
        cu = KP3_ELIGE(ok, cu, KP3_V(0.0));
        cv = KP3_ELIGE(ok, cv, KP3_V(0.0));
        kp2_v x = KP3_ELIGE(ok, zx, KP3_V(0.0)), y = KP3_ELIGE(ok, zy, KP3_V(0.0));
        for (int j = 0; j < KP3_NEWTON; j++) {
            KP2_PASO(forma, x, y, cu, cv, un, vn, su)
            (void)su;
            /* Derivada con los signos de este lado de los pliegues: el producto es q·X·Y y la resta g·(Y² − X²). */
            kp2_v q = (kp2_v)((kp2_m)k2v ^ ((kp2_m)x & mxv) ^ ((kp2_m)y & myv));
            kp2_v d = y * y - x * x; KP2_BV(d);
            kp2_m sg = ((dyx ? (kp2_m)KP2_DUP(0) : bit) & dav) ^ ((kp2_m)d & bit & ~dav) ^ dnv;
            kp2_v g = (kp2_v)((kp2_m)dos ^ sg);
            kp2_v a = q * y - uno, b = q * x, c = -(g * x), e = g * y - uno, r0 = x - un, r1 = y - vn;
            kp2_v det = a * e - b * c;
            det = KP3_ELIGE(KP3_ABS(det) > min, det, min);
            kp2_v nx = x + (e * r0 - b * r1) / det, ny = y + (a * r1 - c * r0) / det;
            x = KP3_ELIGE(KP3_ABS(nx) < 1.0, nx, KP3_V(0.0));
            y = KP3_ELIGE(KP3_ABS(ny) < 1.0, ny, KP3_V(0.0));
        }
        KP2_PASO(forma, x, y, cu, cv, un, vn, su)
        kp2_v dx = zx - x, dy = zy - y;
        /* 1 + 2^-40 cubre las restas (|z|, |a| < 2) y el cálculo de cada módulo; 2^-20 es la holgura de R. */
        kp2_v ma = KP3_RAIZ(su * KP2_HOLGURA + 0x1p-60), R = KP3_RAIZ((dx * dx + dy * dy) * KP2_HOLGURA + 0x1p-60) + 0x1p-20;
        kp2_v l = p->kap * (2.0 * ma + R) + 0x1p-40, h = ma + R;
        ok &= (KP3_ABS(un - x) < 0x1p-40) & (KP3_ABS(vn - y) < 0x1p-40) & (l <= 1.0 - 0x1p-10) & (h * h < radv);
        if (!tr) { kp3_escribir(dec + i, nl, ok & 1LL); continue; }
        if (!KP2_ALGUNO(ok)) { memset(dec + i, 0, (size_t)nl); continue; }
        /* -log2(1 − u) >= 1,44·u·(1 + u/2) con u = 1 − l; 1,001 cubre el redondeo de kp3_potencia. */
        kp2_v u = KP3_ELIGE(ok, uno - l, KP3_V(0.0));
        kp2_v r = 1.001 * R * kp3_potencia(uno, (u + 0.5 * u * u) * pasos, ok) + 0x1p-25;
        kp3_escribir(dec + i, nl, kp3_producto(tr, x, y, r, ok));
    }
}

KP2_ATR static void kp3_fijo_v(const kp2_plan *p, const kp2_plan *tr, uint64_t n, int m, const double *cu, const double *cv,
                               const double *ix, const double *iy, int8_t *dec) {
    if (tr && !(fabs(tr->tr_k[0]) <= 1e7 && fabs(tr->tr_k[1]) <= 1e7)) {
        memset(dec, 0, (size_t)m);
        return;
    }
    if (p->orden == 0) kp3_fijo_forma(p, tr, n, m, cu, cv, ix, iy, dec, 1);
    else if (p->orden == 1) kp3_fijo_forma(p, tr, n, m, cu, cv, ix, iy, dec, 2);
    else kp3_fijo_forma(p, tr, n, m, cu, cv, ix, iy, dec, 3);
}
