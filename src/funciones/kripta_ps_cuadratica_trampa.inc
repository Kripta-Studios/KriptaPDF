/* SPDX-License-Identifier: AGPL-3.0-only */
/* Decisión por intervalos de trampas tras una iteración cuadrática (Kripta Studios). Incluido desde
 * kripta_ps_cuadratica_nucleo.inc una vez por ancho de carril. */

/* g(z)=z²+c, z=sY+iX, c=sV+iU, s=±1 y k=2s. Solo desde el punto crítico 0. Si hay un fijo atractivo alfa
 * con l=|2 alfa|<=60/61, esta cota encierra la órbita REDONDEADA en todas las vueltas desde la n. Demostración:
 *
 * B, la componente inmediata de atracción, es simplemente conexa (máximo módulo en el interior de cada curva
 * de Jordan, aplicado a g^j-alfa). g:B->B es propia: ningún punto de la frontera puede ir al interior. Su grado
 * es 2, ya que el grado 1 daría un automorfismo con fijo atractivo. En coordenadas de Riemann phi:D->B, phi(0)=alfa,
 * es pues un producto de Blaschke de grado 2 que fija 0, de la forma eta·w(w+b)/(1+conj(b)w), |eta|=1, |b|=l.
 * Su crítico interior corresponde a z=0 y tiene módulo l/(1+sqrt(1-l²))<=5/6. En r=|w|, cada paso exacto da
 * r'<=f=r(r+l)/(1+lr). Sea A(r)=r/(1-r)² y h=|phi'(0)|. Por crecimiento de Koebe, |z-alfa|<=T=h·A(r), y
 *     A(f)/A(r) = l + (1-l)²·r/(1+r)² <= (1+l)²/4 = L.
 * 1-l<=h<=1,5 por Schwarz: B contiene D(alfa,1-l) por |g(z)-alfa|<=|z-alfa|(l+|z-alfa|), y B está en |z|<=1,5
 * pues |c|<=3/4. En r<=5/6, por distorsión de Koebe |phi'|>=h(1-r)/(1+r)³. Así T varía por unidad de longitud
 * euclídea como mucho h·A'(r)/|phi'|<=((1+r)/(1-r))^4<=14641. La vuelta tiene error <=KP2_ERR(3)=2^-47, pues
 * |z|², |g(z)|²<=2,25. Su segmento de error no sale de r<=5/6: hasta la primera salida
 * T<=L·30h+14641·2^-47<30h. Por inducción el paso siempre se cumple (rad>=4).
 *
 * La primera imagen del crítico en el disco tiene módulo EXACTO rc², con rc=l/(1+sqrt(1-l²)):
 * el crítico apunta en dirección opuesta a b y l=2rc/(1+rc²), luego rc(l-rc)/(1-l·rc)=rc².
 * Así A(rc²)=l²/(4(1-l²)). Para n>=1, T_n<=1,5·A(rc²)·L^(n-1)+14641·2^-47/(1-L).
 * El último sumando es <2^-27 incluso añadiendo 2^-32 por aproximar el fijo. La cota es decreciente
 * y encierra también el futuro.
 *
 * Periodo 2. Sea delta=1+c, y a-a²=delta con Re(a)<1/2. Los centros son p=-a y q=a-1.
 * Por la prueba de kp3_dentro, el mismo argumento vale para g² en la componente de p que contiene a 0,
 * con l=4|delta|, h en [(1-l)/4, 1,725] y error por pareja <=4,46·2^-47. Las vueltas pares están a
 * <=1,725·A(rc²)·L^(floor(n/2)-1)+14641·4,46·2^-47/(1-L) de p desde la vuelta 2·floor(n/2).
 * El término de error es <2^-25. Se usa solo si el radio calculado es <1/8: 2|p|<=1-sqrt(1-l)<=1-1/sqrt(61),
 * luego g lleva un disco de ese radio en el de q del mismo radio, aun con el redondeo del paso (radio >=2^-25).
 * Se reserva otro 2^-25 para ambos centros aproximados. Para decidir que no salta hacen falta los dos discos;
 * para decidir que salta a la primera basta el que corresponde a la paridad de n.
 *
 * +1: el paso se cumple siempre y la trampa no salta desde n. -1: se cumplen los n pasos y salta en n.
 * 0: usar las vueltas normales. El llamante comprueba que los dos tramos dan el mismo paso y que X e Y mueren. */
#define KP3_ABS(v) ((kp2_v)((kp2_m)(v) & INT64_MAX))
#define KP3_ELIGE(m,a,b) ((kp2_v)(((kp2_m)(a) & (m)) | ((kp2_m)(b) & ~(m))))
#define KP3_V(x) ((kp2_v)KP2_DUP(x))

#define kp3_leer KP2_(kp3_leer)
#define kp3_escribir KP2_(kp3_escribir)
#define kp3_candidato KP2_(kp3_candidato)
#define kp3_potencia KP2_(kp3_potencia)
KP2_ATR static inline kp2_v kp3_leer(const double *p, int n) {
    kp2_v a;
    if (n == KP2_L) memcpy(&a, p, sizeof(a));
    else { a = KP3_V(0.0); memcpy(&a, p, (size_t)n * sizeof(double)); }
    return a;
}
KP2_ATR static inline void kp3_escribir(int8_t *d, int n, kp2_m m) {
    typedef int8_t kp3_bytes __attribute__((vector_size(KP2_L)));
    kp3_bytes res = __builtin_convertvector(m, kp3_bytes);
    if (n == KP2_L) memcpy(d, &res, sizeof(res));
    else memcpy(d, &res, (size_t)n);
}

/* Candidato (1-sqrt(1-4c))/2. Se prueba el residuo, sin confiar en la precisión de las raíces ni del
 * cociente. Un suelo positivo en el denominador evita la división por cero incluso en los descartes.
 * En |x|,|y|<1/2 los errores absolutos de ambos residuos son <16·2^-52. Si pasan, el residuo complejo
 * es <2^-38. El llamante filtra l²=4(x²+y²) con margen antes de usarlo. */
KP2_ATR static inline kp2_m kp3_candidato(kp2_v u, kp2_v v, kp2_v *x, kp2_v *y, kp2_v *l2) {
    kp2_v a = 1.0 - 4.0 * v;
    kp2_v d2 = 0.5 * (KP3_RAIZ(a * a + 16.0 * u * u) + a);
    kp2_v d = KP3_RAIZ(KP3_ELIGE(d2 > 0x1p-12, d2, KP3_V(0x1p-12)));
    *x = u / d;
    *y = 0.5 * (1.0 - d);
    kp2_v xx = *x * *x, yy = *y * *y;
    *l2 = 4.0 * (xx + yy);
    kp2_v rx = (2.0 * *x * *y + u) - *x, ry = ((yy - xx) + v) - *y;
    return (KP3_ABS(rx) < 0x1p-40) & (KP3_ABS(ry) < 0x1p-40);
}

/* escala·2^-e, con escala potencia de dos. e>=0 se satura en 40 y se redondea a 20 bits fraccionarios.
 * Al restar ese número del exponente IEEE de escala, los bits de mantisa interpolan linealmente entre
 * potencias de dos: cota superior por convexidad, salvo un factor de redondeo <1,000001. */
KP2_ATR static inline kp2_v kp3_potencia(kp2_v escala, kp2_v e, kp2_m ok) {
    kp2_v b = KP3_ELIGE(ok & (e < 40.0), e, KP3_V(40.0)) * 0x1p20 + 0x1.8p52;
    KP2_BV(b);
    kp2_m pot = ((kp2_m)b & 0x3ffffffLL) << 32;
    return (kp2_v)((kp2_m)escala - pot);
}

/* Cota de cada factor. La reducción a la cima más cercana da una distancia d en grados. Si su intervalo
 * cruza un cero se descarta el signo. La distancia mínima a CUALQUIER cima es >= max(d-da,0) aun en tal
 * caso. Taylor alternado del coseno en [0,pi/2]: grado 4 arriba, grado 6 abajo. Se trunca la cota inferior
 * en cero antes del producto, pues dos cotas negativas podrían dar una falsa activación. */
KP2_ATR static inline void kp3_factor(kp2_v z, double k, double off, kp2_v r, kp2_v *n, kp2_v *hi, kp2_v *lo,
                                      kp2_m *valido, kp2_m *signo) {
    const double g = 3.14159265358979323846 / 180.0;
    kp2_v a = z * k + (off - 90.0);
    *n = kp2_round(a * (1.0 / 180.0));
    kp2_v d = KP3_ABS(a - *n * 180.0), da = r * fabs(k) + 0x1p-18;
    *valido &= (d <= 90.0) & (da < 90.0);
    *signo &= d + da < 90.0;
    kp2_v l = KP3_ELIGE(d > da, d - da, KP3_V(0.0)) * g;
    kp2_v u = (d + da) * g, w = l * l, v = u * u;
    *hi = 1.0 + w * (w * (1.0 / 24.0) - 0.5);
    kp2_v inf = 1.0 + v * (v * (1.0 / 24.0 - v * (1.0 / 720.0)) - 0.5);
    *lo = KP3_ELIGE(inf > 0.0, inf, KP3_V(0.0));
}

#define kp3_producto KP2_(kp3_producto)
KP2_ATR static inline kp2_m kp3_producto(const kp2_plan *tr, kp2_v x, kp2_v y, kp2_v r, kp2_m ok) {
    /* En los carriles válidos |z|<3/2 y |k|<=1e7. 2^-18 grados cubre k·z, el desplazamiento del coseno,
     * la reducción, la anchura y el paso a radianes del intérprete: 64·2^-52·(1,5·10^7 + 360) < 2^-18.
     * Se conserva el margen de KP2_COTA de 1e-7 a cada lado del umbral (tlim = umbral - 1e-7). */
    kp2_v n0, n1, hi0, hi1, lo0, lo1;
    kp2_m signo = ok;
    kp3_factor(x, tr->tr_k[0], tr->tr_off[0], r, &n0, &hi0, &lo0, &ok, &signo);
    kp3_factor(y, tr->tr_k[1], tr->tr_off[1], r, &n1, &hi1, &lo1, &ok, &signo);
    kp2_m impar = (KP2_PARIDAD(n0, n1) & 1LL) != 0LL;
    kp2_m no = (hi0 * hi1 < tr->tlim) | (signo & impar & (tr->tsgn ? -1LL : 0LL));
    kp2_m si = signo & ~impar & (lo0 * lo1 > tr->tlim + 2.0e-7);
    return ok & (si | (no & 1LL));
}

KP2_ATR static void kp3_decidir(const kp2_plan *p, const kp2_plan *tr, uint64_t n, int m, const double *cu,
                               const double *cv, int8_t *dec) {
    double s = p->dyx ? 1.0 : -1.0;
    if (!n || !(p->k2 == 2.0 * s && p->rad >= 4.0 && fabs(tr->tr_k[0]) <= 1e7 && fabs(tr->tr_k[1]) <= 1e7)) {
        memset(dec, 0, (size_t)m);
        return;
    }
    const double pasos = (double)(n - 1) * 0.72;
    const double pares = n >= 2 ? (double)(n / 2 - 1) * 0.72 : 0.0;
    for (int i = 0; i < m; i += KP2_L) {
        int nl = m - i < KP2_L ? m - i : KP2_L;
        kp2_v u = kp3_leer(cu + i, nl), v = kp3_leer(cv + i, nl);
        kp2_m ok = (KP3_ABS(u) <= 1.0) & (KP3_ABS(v) <= 2.0);
        u = KP3_ELIGE(ok, u, KP3_V(0.0));
        v = KP3_ELIGE(ok, v, KP3_V(0.0)) * s;
        /* El fijo solo requiere |c|<=3/4. Para Re(c)<-3/4 se resuelve en su lugar a-a²=c+1
         * con el MISMO cálculo. La suma v+1 es exacta por Sterbenz en [-2,-3/4). */
        kp2_m par = (v < -0.75) & (n >= 2 ? -1LL : 0LL);
        kp2_v vueltas = KP3_V(pasos);
        if (KP2_ALGUNO(par)) {
            v = KP3_ELIGE(par, v + 1.0, v);
            vueltas = KP3_ELIGE(par, KP3_V(pares), vueltas);
        }
        /* El disco de radio b=2^-32 se aplica en sí mismo y contrae: 2^-38+b(sqrt(0,967)+2b)<b.
         * Hay un fijo en él y l²<=l2+2^-27<(60/61)² (incluido el redondeo de l2). */
        kp2_v x, y, l2;
        ok &= kp3_candidato(u, v, &x, &y, &l2);
        ok &= l2 < 0.967;
        if (KP2_ALGUNO(par)) {
            kp2_v lpar = 16.0 * (v * v + u * u);
            l2 = KP3_ELIGE(par, lpar, l2);
            ok &= l2 < 0.967;
        }
        if (!KP2_ALGUNO(ok)) { memset(dec + i, 0, (size_t)nl); continue; }
        /* d0<=1-l². L<= (1-d0/4)², luego -log2(L)>=0,72·d0·(1+d0/8) por la serie de -ln(1-x)
         * y ln(2)<25/36. El margen 2^-26 cubre el redondeo del exponente. 1,5·A(rc²)<7,13 si
         * l2<0,95 y <11 en el resto; 1,725·A(rc²)<13 en periodo 2. Se absorbe el error de kp3_potencia. */
        kp2_v d0 = 1.0 - l2 - 0x1p-26;
        kp2_v e = (d0 + 0.125 * d0 * d0) * vueltas;
        kp2_v escala = KP3_ELIGE((l2 < 0.95) & ~par, KP3_V(8.0), KP3_V(16.0));
        kp2_v r = kp3_potencia(escala, e, ok) + KP3_ELIGE(par, KP3_V(0x1p-24), KP3_V(0x1p-27));
        kp2_m res0;
        if (!KP2_ALGUNO(par)) res0 = kp3_producto(tr, x, y * s, r, ok);
        else {
            kp2_v xp = KP3_ELIGE(par, -x, x), yp = KP3_ELIGE(par, -y, y);
            kp2_m dp = kp3_producto(tr, xp, yp * s, r, ok & (~par | (r < 0.125)));
            kp2_m dq = kp3_producto(tr, x, (y - 1.0) * s, r, ok & par & (r < 0.125));
            kp2_m primera = (n & 1) ? dq : dp;
            kp2_m dos = (primera & (primera < 0LL)) | ((dp == 1LL) & (dq == 1LL) & 1LL);
            res0 = (par & dos) | (~par & dp);
        }
        kp3_escribir(dec + i, nl, res0);
    }
}

/* Segunda prueba, desde el estado real de una vuelta. No supone que el estado ya sea el punto fijo.
 * a es el candidato calculado (no el fijo exacto), w=z-a, lambda=2a, l=|lambda|, q<=(1-l²)/2.
 * w'=lambda·w+w²+e con |e|<=E=2^-37, por el residuo y KP2_ERR(3). D>=|w|, D>=2^-20, q>=2^-10.
 * En la entrada de la trampa (n=0) basta D<7q/8: D(l+D)+E<D.
 *
 * Con n vueltas aún por dar, si l>=0,9, D²<=q/6 y |B|D<=1/8 con B=1/(lambda(lambda-1)), se usa
 * H(w)=w/(1+B·w). En esta coordenada se cancela el término cuadrático. Para v=lambda·w+w²,
 *     H(v)=H(w)·(lambda-w²/(lambda(1+B·v))).
 * Si T=|H(w)|<=8D/7 (cierto al empezar), |w|<=7T/6<=4D/3<0,18, |B·v|<0,2 y |B|E<2^-19.
 * Luego T'<=T(l+2T²)+2E; el factor k=l+2(8D/7)²<=1-q/2 y 2E<=(1-k)F, F=2^-25.
 * Así el límite 8D/7 se conserva, y con R=max(0,T-F) se tiene R'<=(mu+3R²)R, mu=l+6F², por
 * 2(R+F)²<=3R²+6F². Como (1+t)²(1-2t)<=1 para t>=0, para U=1/R² vale U'>=U/mu²-6/mu³.
 * De ahí R_j<=mu^j R_0/sqrt(1-6R_0²/(mu(1-mu²)))<=2 mu^j R_0, pues la fracción es <3/4.
 * R=0 se conserva. Finalmente |w_j|<=8D·mu^j/3+2^-24. El margen al bajar q cubre también 6F²,
 * de modo que mu<=1-q. En ambas pruebas |z|<1 y rad>=4. Solo interesa el disco desde j=n. */
#define kp3_revisar KP2_(kp3_revisar)
KP2_ATR static void kp3_revisar(const kp2_plan *p, const kp2_plan *tr, uint64_t n, int m, const double *cu,
                               const double *cv, const double *ix, const double *iy, int8_t *dec) {
    double s = p->dyx ? 1.0 : -1.0;
    if (!(p->k2 == 2.0 * s && p->rad >= 4.0 && fabs(tr->tr_k[0]) <= 1e7 && fabs(tr->tr_k[1]) <= 1e7)) {
        memset(dec, 0, (size_t)m);
        return;
    }
    const double pasos = (double)n * 1.44;
    for (int i = 0; i < m; i += KP2_L) {
        int nl = m - i < KP2_L ? m - i : KP2_L;
        kp2_v u = kp3_leer(cu + i, nl), v = kp3_leer(cv + i, nl) * s;
        kp2_m ok = (KP3_ABS(u) <= 1.0) & (KP3_ABS(v) <= 1.0);
        u = KP3_ELIGE(ok, u, KP3_V(0.0));
        v = KP3_ELIGE(ok, v, KP3_V(0.0));
        kp2_v x, y, l2;
        ok &= kp3_candidato(u, v, &x, &y, &l2);
        kp2_v q = 0.5 * (1.0 - l2) - 0x1p-26;
        ok &= q >= 0x1p-10;
        if (!KP2_ALGUNO(ok)) { memset(dec + i, 0, (size_t)nl); continue; }
        /* En los estados del plan se cumple |X|,|Y|<1e6. El factor 1+2^-40 cubre las restas y
         * el cálculo de la norma. El término independiente pone un suelo a D. */
        kp2_v dx = kp3_leer(ix + i, nl) - x, dy = kp3_leer(iy + i, nl) * s - y;
        kp2_v dd = (dx * dx + dy * dy) * (1.0 + 0x1p-40) + 0x1p-40;
        kp2_v r = KP3_RAIZ(dd);
        if (!n) {
            ok &= r < 0.874 * q;
        } else {
            kp2_v a = 1.0 - 2.0 * y, b = 2.0 * x;
            ok &= (l2 > 0.811) & (6.01 * dd < q) & (65.0 * dd < l2 * (a * a + b * b));
            /* -log2(1-q) >= 1,44 q(1+q/2); 3>8/3 cubre el redondeo de la interpolación. */
            r = 3.0 * r * kp3_potencia(KP3_V(1.0), (q + 0.5 * q * q) * pasos, ok) + 0x1p-24;
        }
        kp3_escribir(dec + i, nl, kp3_producto(tr, x, y * s, r, ok));
    }
}
#undef kp3_revisar
#include "funciones/kripta_ps_cuadratica_fijo.inc"
#undef kp3_potencia
#undef kp3_candidato
#undef kp3_escribir
#undef kp3_leer
#undef kp3_producto
#undef KP3_V
#undef KP3_ELIGE
#undef KP3_ABS
#undef KP3_RAIZ
