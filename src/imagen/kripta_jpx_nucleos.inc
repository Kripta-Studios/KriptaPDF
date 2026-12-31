/* SPDX-License-Identifier: AGPL-3.0-only */
/* Las cuentas del JPEG 2000 sobre filas y columnas enteras: la transformada inversa (anexo F), el cambio de componentes (anexo G)
 * y el paso a muestras (Kripta Studios). Lo incluyen kripta_jpx.c y tests/imagen/jpx_nucleos.c, que las compara con las de la norma. */

/* Sumas que con datos rotos pueden dar la vuelta. */
static inline int32_t kj_mas(int32_t a, int32_t b) { return (int32_t)((uint32_t)a + (uint32_t)b); }
static inline int32_t kj_menos(int32_t a, int32_t b) { return (int32_t)((uint32_t)a - (uint32_t)b); }
/* a * c, con c en 1/65536. Solo quedan los 32 bits bajos: da igual que el desplazamiento no arrastre el signo. */
static inline int32_t kj_por(int32_t a, int32_t c) { return (int32_t)((uint64_t)((int64_t)a * c + 32768) >> 16); }

/* Lo mismo con KJ_V muestras a la vez y |c| < 131072. En ARM, sqrdmulh da (2 a b + 2^31) >> 32 sin pasar por 64 bits: con
 * b = 32768 c es justo kj_por. Como b tiene que caber en 32 bits, lo que c tenga de más se suma aparte: a * (c + 65536)
 * es a * c + a, y ese a sale entero del redondeo. */
#if defined(__aarch64__)
#include <arm_neon.h>
enum { KJ_V = 4 };
typedef uint32x4_t kj_v;
static inline __attribute__((always_inline)) kj_v kj_por_v(kj_v a, int32_t c) {
    const int32_t entero = c >= 65536 ? 1 : c <= -65536 ? -1 : 0;
    const kj_v r = vreinterpretq_u32_s32(vqrdmulhq_n_s32(vreinterpretq_s32_u32(a), (c - entero * 65536) * 32768));
    return entero > 0 ? r + a : entero < 0 ? r - a : r;
}
#else
enum { KJ_V = 1 };
typedef uint32_t kj_v;
static inline __attribute__((always_inline)) kj_v kj_por_v(kj_v a, int32_t c) { return (uint32_t)kj_por((int32_t)a, c); }
#endif
static inline kj_v kj_lee(const int32_t *p) {
    kj_v v;
    memcpy(&v, p, sizeof(v));
    return v;
}
static inline void kj_deja(int32_t *p, kj_v v) { memcpy(p, &v, sizeof(v)); }

/* Las constantes de la 9/7: K = 1,230174105 y 1/K; delta = 0,443506852; gamma = 0,882911075; beta = -0,052980118;
 * alfa = -1,586134342. */
enum { KJ_K = 80621, KJ_K1 = 53274, KJ_DELTA = 29066, KJ_GAMMA = 57862, KJ_BETA = -3472, KJ_ALFA = -103949 };

/* Los pasos de elevación de la 5/3: lo que pasa a valer m entre sus vecinas a y b. */
static inline int32_t kj_53_par(int32_t m, int32_t a, int32_t b) { return kj_menos(m, kj_mas(kj_mas(a, b), 2) >> 2); }
static inline int32_t kj_53_impar(int32_t m, int32_t a, int32_t b) { return kj_mas(m, kj_mas(a, b) >> 1); }

/* paso##_fila: en una fila con las muestras de cada paridad seguidas: las n de m, con las nv (n - 1, n o n + 1) de la otra.
 * par: las de m están en los sitios pares. La extensión simétrica es aquí repetir la primera y la última. */
#define KJ_PASOS(paso) \
    static void paso##_fila(int32_t *restrict m, int n, const int32_t *restrict v, int nv, bool par) { \
        if (par) { \
            const int fin = nv < n ? nv : n; \
            m[0] = paso(m[0], v[0], v[0]); \
            for (int j = 1; j < fin; j++) m[j] = paso(m[j], v[j - 1], v[j]); \
            if (fin < n) m[n - 1] = paso(m[n - 1], v[nv - 1], v[nv - 1]); \
        } else { \
            const int fin = nv - 1 < n ? nv - 1 : n; \
            for (int j = 0; j < fin; j++) m[j] = paso(m[j], v[j], v[j + 1]); \
            if (fin < n) m[n - 1] = paso(m[n - 1], v[nv - 1], v[nv - 1]); \
        } \
    }
KJ_PASOS(kj_53_par)
KJ_PASOS(kj_53_impar)
#undef KJ_PASOS

/* Un paso de elevación de la 9/7: a m se le quita c por la suma de sus vecinas, u y w. */
static inline __attribute__((always_inline)) void kj_97(int32_t *restrict m, const int32_t *u, const int32_t *w, int n, int32_t c) {
    int j = 0;
    for (; j + KJ_V <= n; j += KJ_V) kj_deja(m + j, kj_lee(m + j) - kj_por_v(kj_lee(u + j) + kj_lee(w + j), c));
    for (; j < n; j++) m[j] = kj_menos(m[j], kj_por(kj_mas(u[j], w[j]), c));
}

static inline __attribute__((always_inline)) void kj_escalar(int32_t *m, int n, int32_t c) {
    int j = 0;
    for (; j + KJ_V <= n; j += KJ_V) kj_deja(m + j, kj_por_v(kj_lee(m + j), c));
    for (; j < n; j++) m[j] = kj_por(m[j], c);
}

/* Como paso##_fila. */
static inline __attribute__((always_inline)) void kj_97_fila(int32_t *restrict m, int n, const int32_t *restrict v, int nv,
                                                             bool par, int32_t c) {
    const int de = par ? 1 : 0, hay = par ? nv : nv - 1, fin = hay < n ? hay : n;
    if (par) kj_97(m, v, v, 1, c);
    if (fin > de) kj_97(m + de, v, v + 1, fin - de, c);
    if (fin < n) kj_97(m + n - 1, v + nv - 1, v + nv - 1, 1, c);
}

/* Síntesis de una fila: b, las nb bajas; a, las na altas; p, la paridad de la primera muestra. Queda en o. */
static void kj_sintesis_fila(int32_t *restrict o, int32_t *restrict b, int nb, int32_t *restrict a, int na, int p, bool rev) {
    if (nb + na == 1) {
        o[0] = p ? a[0] / 2 : b[0];
        return;
    }
    if (rev) {
        kj_53_par_fila(b, nb, a, na, !p);
        kj_53_impar_fila(a, na, b, nb, p);
    } else {
        int32_t algo = 0; /* con las altas a cero, sus dos primeros pasos no cambian nada */
        for (int j = 0; j < na; j++) algo |= a[j];
        kj_escalar(b, nb, KJ_K);
        if (algo) {
            kj_escalar(a, na, KJ_K1);
            kj_97_fila(b, nb, a, na, !p, KJ_DELTA);
        }
        kj_97_fila(a, na, b, nb, p, KJ_GAMMA);
        kj_97_fila(b, nb, a, na, !p, KJ_BETA);
        kj_97_fila(a, na, b, nb, p, KJ_ALFA);
    }
    const int32_t *x = p ? a : b, *y = p ? b : a;
    const int ny = p ? nb : na;
    for (int j = 0; j < ny; j++) {
        o[2 * j] = x[j];
        o[2 * j + 1] = y[j];
    }
    if ((nb + na) & 1) o[2 * ny] = x[ny];
}

/* Síntesis a lo alto, por filas enteras y en orden: cada fila se trae una vez, ya sintetizada a lo ancho, y se da en cuanto está. Los
 * pasos van todos en la misma pasada, cada uno una fila por detrás del anterior: cuando le toca a una fila, a sus vecinas ya les ha
 * llegado el paso de antes y todavía no el de después, así que sale lo mismo que con una pasada por paso. Bastan ocho filas a la
 * vez, y se puede empezar por cualquiera. */
typedef struct kj_ventana {
    int n, p, ancho;     /* filas; paridad de las bajas; muestras por fila, de KJ_BORDE en KJ_BORDE */
    bool rev, cero[8];   /* cero: la fila son ceros, sin escribir */
    int i, y;            /* la fila alta que trae la vuelta siguiente; la próxima que se da */
    int32_t *fila[8];    /* la k, en k % 8 */
    bool (*traer)(void *de, int k, int32_t *o); /* deja en o la fila k; o false, si son ceros, y no toca o */
    void *de;
} kj_ventana;

enum { KJ_BORDE = 16 };

/* sitio: ocho filas de ancho, a cero. */
static void kj_ventana_abrir(kj_ventana *v, int n, int p, bool rev, int ancho, int32_t *sitio, int y) {
    /* Una fila depende de las cuatro de cada lado: empezando un poco antes de y, las primeras salen mal, y no se dan. */
    int i = y - 3;
    if ((i & 1) == p) i--;
    *v = (kj_ventana){.n = n, .p = p, .ancho = ancho, .rev = rev, .i = i < 5 ? 1 - p : i, .y = y};
    for (int k = 0; k < 8; k++) v->fila[k] = sitio + (size_t)k * (size_t)ancho;
}

/* La fila k, para leerla o cambiarla. */
static int32_t *kj_ventana_fila(kj_ventana *v, int k) {
    if (v->cero[k & 7]) memset(v->fila[k & 7], 0, (size_t)v->ancho * sizeof(int32_t));
    v->cero[k & 7] = false;
    return v->fila[k & 7];
}

/* Un paso de elevación en la fila i, si está, con extensión simétrica. c: el de la 9/7; en la 5/3, 1 en las bajas y 0 en las altas. */
static void kj_ventana_paso(kj_ventana *v, int i, int32_t c) {
    if (i < 0 || i >= v->n) return;
    int32_t *restrict m = kj_ventana_fila(v, i);
    const int32_t *a = kj_ventana_fila(v, i > 0 ? i - 1 : 1), *b = kj_ventana_fila(v, i + 1 < v->n ? i + 1 : v->n - 2);
    if (!v->rev) {
        kj_97(m, a, b, v->ancho, c);
    } else {
        for (int j = 0; j < v->ancho; j++) m[j] = c ? kj_53_par(m[j], a[j], b[j]) : kj_53_impar(m[j], a[j], b[j]);
    }
}

/* Los pasos que tocan al traer la fila alta i, lejos de los bordes: f son las filas i - 5 a i. altas: si no, la i y la i - 2 son
 * ceros, y no se leen. */
static void kj_97_vuelta(int32_t *const f[6], int n, bool altas) {
    int32_t *restrict f0 = f[0], *restrict f1 = f[1], *restrict f2 = f[2], *restrict f3 = f[3], *restrict f4 = f[4], *restrict f5 = f[5];
    for (int j = 0; j < n; j += KJ_V) {
        kj_v a = kj_por_v(kj_lee(f4 + j), KJ_K), b = {0};
        if (altas) {
            const kj_v alta = kj_por_v(kj_lee(f5 + j), KJ_K1);
            b = kj_lee(f3 + j);
            a -= kj_por_v(b + alta, KJ_DELTA);
            kj_deja(f5 + j, alta);
        }
        const kj_v baja = kj_lee(f2 + j), sube = kj_lee(f1 + j);
        b -= kj_por_v(baja + a, KJ_GAMMA);
        const kj_v e = baja - kj_por_v(sube + b, KJ_BETA);
        kj_deja(f4 + j, a);
        kj_deja(f3 + j, b);
        kj_deja(f2 + j, e);
        kj_deja(f1 + j, sube - kj_por_v(kj_lee(f0 + j) + e, KJ_ALFA));
    }
}

/* Lo mismo en la 5/3, con las filas i - 3 a i. */
static void kj_53_vuelta(int32_t *const f[4], int n) {
    int32_t *restrict f0 = f[0], *restrict f1 = f[1], *restrict f2 = f[2], *restrict f3 = f[3];
    for (int j = 0; j < n; j++) {
        const int32_t baja = kj_53_par(f2[j], f1[j], f3[j]);
        f1[j] = kj_53_impar(f1[j], f0[j], baja);
        f2[j] = baja;
    }
}

static void kj_ventana_vuelta(kj_ventana *v) {
    const int i = v->i, n = v->n;
    v->i += 2;
    for (int k = i - 1; k <= i; k++)
        if (k >= 0 && k < n) v->cero[k & 7] = !v->traer(v->de, k, v->fila[k & 7]);
    if (i >= 5 && i < n) {
        const bool altas = v->rev || !v->cero[i & 7] || !v->cero[(i - 2) & 7];
        int32_t *f[6];
        for (int k = 0; k < 6; k++) {
            if (altas || (k != 3 && k != 5)) f[k] = kj_ventana_fila(v, i - 5 + k);
            else f[k] = v->fila[(i - 5 + k) & 7];
        }
        if (!altas) v->cero[(i - 2) & 7] = false; /* la escribe la vuelta */
        if (v->rev) kj_53_vuelta(f + 2, v->ancho);
        else kj_97_vuelta(f, v->ancho, altas);
    } else if (v->rev) {
        kj_ventana_paso(v, i - 1, 1);
        kj_ventana_paso(v, i - 2, 0);
    } else {
        if (i > 0 && i <= n) kj_escalar(kj_ventana_fila(v, i - 1), v->ancho, KJ_K);
        if (i < n) kj_escalar(kj_ventana_fila(v, i), v->ancho, KJ_K1);
        kj_ventana_paso(v, i - 1, KJ_DELTA);
        kj_ventana_paso(v, i - 2, KJ_GAMMA);
        kj_ventana_paso(v, i - 3, KJ_BETA);
        kj_ventana_paso(v, i - 4, KJ_ALFA);
    }
}

/* La fila siguiente. Quien la recibe puede cambiarla; vale hasta la próxima llamada. */
static int32_t *kj_ventana_dar(kj_ventana *v) {
    const int y = v->y++, tras = v->rev ? 2 : 4; /* una vuelta deja listas las filas hasta i - tras, que ya no mira nadie */
    if (v->n == 1) {
        v->cero[0] = !v->traer(v->de, 0, v->fila[0]);
        int32_t *f = kj_ventana_fila(v, 0);
        for (int j = 0; v->p && j < v->ancho; j++) f[j] /= 2;
        return f;
    }
    while (v->i - 2 < y + tras && v->i < v->n + tras) kj_ventana_vuelta(v);
    return kj_ventana_fila(v, y);
}

/* De luminancia y diferencias a color: la reversible y la otra (anexo G). */
static void kj_rct(int32_t *restrict a, int32_t *restrict b, int32_t *restrict e, size_t n) {
    for (size_t i = 0; i < n; i++) {
        const int32_t g = kj_menos(a[i], kj_mas(b[i], e[i]) >> 2);
        a[i] = kj_mas(e[i], g);
        e[i] = kj_mas(b[i], g);
        b[i] = g;
    }
}

enum { KJ_R_CR = 91881, KJ_G_CB = 22554, KJ_G_CR = 46802, KJ_B_CB = 116130 }; /* 1,402, 0,344136, 0,714136 y 1,772 */
static void kj_ict(int32_t *restrict a, int32_t *restrict b, int32_t *restrict e, size_t n) {
    size_t i = 0;
    for (; i + KJ_V <= n; i += KJ_V) {
        const kj_v y = kj_lee(a + i), cb = kj_lee(b + i), cr = kj_lee(e + i);
        kj_deja(a + i, y + kj_por_v(cr, KJ_R_CR));
        kj_deja(b + i, y - kj_por_v(cb, KJ_G_CB) - kj_por_v(cr, KJ_G_CR));
        kj_deja(e + i, y + kj_por_v(cb, KJ_B_CB));
    }
    for (; i < n; i++) {
        const int32_t y = a[i], cb = b[i], cr = e[i];
        a[i] = kj_mas(y, kj_por(cr, KJ_R_CR));
        b[i] = kj_menos(kj_menos(y, kj_por(cb, KJ_G_CB)), kj_por(cr, KJ_G_CR));
        e[i] = kj_mas(y, kj_por(cb, KJ_B_CB));
    }
}

/* De n coeficientes con f bits de fracción a muestras de prec bits (24 como mucho): redondea a la más cercana, suma el nivel de
 * continua, recorta y se queda con los 16 bits altos. (a + 2^(f - 1)) >> f es (a >> f) más el último bit que se va, que no
 * puede desbordar. */
static void kj_muestras(uint16_t *restrict o, const int32_t *restrict a, size_t n, int f, int prec) {
    const int32_t medio = (int32_t)1 << (prec - 1), min = -medio, max = medio - 1;
    const int baja = prec > 16 ? prec - 16 : 0, ultimo = f ? f - 1 : 0, uno = f ? 1 : 0;
    for (size_t i = 0; i < n; i++) {
        int32_t v = (a[i] >> f) + (a[i] >> ultimo & uno);
        v = v < min ? min : v > max ? max : v;
        o[i] = (uint16_t)((v + medio) >> baja);
    }
}

/* Las n muestras de 8 bits de nk filas (1, 3 o 4), juntas por píxel. */
static void kj_octetos(uint8_t *restrict o, const uint16_t *const f[4], int nk, size_t n) {
    size_t x = 0;
#if defined(__aarch64__)
    for (; x + 16 <= n; x += 16) {
        uint8x16x4_t v = {{vdupq_n_u8(0), vdupq_n_u8(0), vdupq_n_u8(0), vdupq_n_u8(0)}};
        for (int i = 0; i < nk; i++) v.val[i] = vuzp1q_u8(vreinterpretq_u8_u16(vld1q_u16(f[i] + x)), vreinterpretq_u8_u16(vld1q_u16(f[i] + x + 8)));
        const uint8x16x3_t tres = {{v.val[0], v.val[1], v.val[2]}};
        if (nk == 1) vst1q_u8(o + x, v.val[0]);
        else if (nk == 3) vst3q_u8(o + 3 * x, tres);
        else vst4q_u8(o + 4 * x, v);
    }
#endif
    for (; x < n; x++)
        for (int i = 0; i < nk; i++) o[(size_t)nk * x + (size_t)i] = (uint8_t)f[i][x];
}
