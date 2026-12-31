/* SPDX-License-Identifier: AGPL-3.0-only */
/* Lectura adelantada de un contenido largo (Kripta Studios, 2026-12-30). Lo incluye bp_render.c antes del lector por trozos.
 *
 * Otro hilo trocea el contenido en órdenes que solo llevan números y las deja en tiradas, cada una con el byte en que empieza. El
 * intérprete las usa si llega justo a ese byte sin operandos pendientes; si no, lee él. Desde un mismo byte y sin operandos, lo que se lee
 * depende solo de los bytes que siguen, así que da igual cómo dio el otro hilo con ese sitio, y las cuentas no cambian ni de orden.
 * Lo que no son números y una orden corta (nombres, cadenas, listas, comentarios, números raros) corta la tirada. */

typedef struct bp_la_orden {
    uint32_t fin; /* el byte que sigue al operador, desde la base */
    uint32_t op;  /* como en bp_t3_prog: en los 8 bits altos, cuántos números lleva */
} bp_la_orden;
typedef struct bp_la_tirada {
    uint32_t ini, orden, num, n; /* su primer byte, orden y número, y cuántas órdenes */
} bp_la_tirada;
typedef struct bp_la {
    double *num;
    bp_la_orden *orden;
    bp_la_tirada *tirada;
    size_t cap; /* bytes de contenido para los que está hecha */
    uint32_t n_tirada;
} bp_la;

#define BP_LA_NUMEROS 16u /* los que lleva una orden como mucho */
#define BP_LA_CORTA 4u    /* una tirada de menos órdenes no compensa */

static void bp_la_liberar(bp_la *l) {
    free(l->num);
    free(l->orden);
    free(l->tirada);
    memset(l, 0, sizeof(*l));
}

/* Sitio para leer n bytes: un número cada cuatro, una orden cada ocho y una tirada cada 64. Lo que pase de ahí no se adelanta. Sin memoria
 * tampoco: lo lee el intérprete, y no falta nada (por eso no cuenta en bp_faltas). */
static bool bp_la_reservar(bp_la *l, size_t n) {
    l->n_tirada = 0;
    if (l->cap >= n) return true;
    bp_la_liberar(l);
    l->num = (double *)(malloc)((n / 4u + 64u) * sizeof(double));
    l->orden = (bp_la_orden *)(malloc)((n / 8u + 64u) * sizeof(bp_la_orden));
    l->tirada = (bp_la_tirada *)(malloc)((n / 64u + 64u) * sizeof(bp_la_tirada));
    if (!l->num || !l->orden || !l->tirada) {
        bp_la_liberar(l);
        return false;
    }
    l->cap = n;
    return true;
}

/* El operador que sigue a los suyos mirando los bytes (bp_next_op_is_ET_cr) o que no se acaba en él (BI) no va en una tirada. */
static inline bool bp_la_vale(uint32_t op) {
    return op != ((uint32_t)'T' | ((uint32_t)'j' << 8)) && op != ((uint32_t)'T' | ((uint32_t)'J' << 8)) && op != (uint32_t)'\'' &&
           op != (uint32_t)'"' && op != ((uint32_t)'B' | ((uint32_t)'I' << 8)) && op != ((uint32_t)'I' | ((uint32_t)'D' << 8)) &&
           op != ((uint32_t)'E' | ((uint32_t)'I' << 8));
}

/* Lee [a, z) de base. limpio: a es el principio del contenido; si no, se empieza detrás de la primera orden que aparezca. */
static void bp_la_leer(bp_la *l, const uint8_t *base, size_t a, size_t z, bool limpio) {
    static const double p10[16] = {1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15};
    static const uint64_t e10[16] = {1ULL, 10ULL, 100ULL, 1000ULL, 10000ULL, 100000ULL, 1000000ULL, 10000000ULL, 100000000ULL,
                                     1000000000ULL, 10000000000ULL, 100000000000ULL, 1000000000000ULL, 10000000000000ULL,
                                     100000000000000ULL, 1000000000000000ULL};
    if (z - a <= 128u || z > UINT32_MAX) return;
    const uint8_t *p = base + a, *const lim = base + z - 64u;
    const uint32_t max_num = (uint32_t)(l->cap / 4u), max_orden = (uint32_t)(l->cap / 8u), max_tirada = (uint32_t)(l->cap / 64u);
    uint32_t n_num = 0, n_orden = 0, k = 0;
    bp_la_tirada t = {0, 0, 0, 0};
    bool abierta = false;
    if (!limpio) while (p < lim && !(bp_cc[*p] & BP_CC_WS)) p++;
#define BP_LA_CERRAR()                                                  \
    do {                                                                \
        if (abierta && t.n >= BP_LA_CORTA && l->n_tirada < max_tirada) { \
            l->tirada[l->n_tirada++] = t;                               \
        } else if (abierta) {                                           \
            n_num = t.num;                                              \
            n_orden = t.orden;                                          \
        }                                                               \
        abierta = false;                                                \
    } while (0)
    const uint8_t *desde = NULL; /* donde empieza la orden en curso */
    for (;;) {
        while (p < lim && (bp_cc[*p] & BP_CC_WS)) p++;
        if (p >= lim) break;
        const uint8_t c = *p;
        if (limpio && k == 0) desde = p;
        if (bp_cc[c] & BP_CC_NUM0) { /* las cuentas del intérprete, una por una */
            const uint8_t *q = p;
            bool neg = false;
            if (*q == '-') {
                neg = true;
                q++;
            } else if (*q == '+') {
                q++;
            }
            const uint8_t *istart = q;
            uint64_t ent = 0, frac = 0;
            while ((unsigned)(*q - '0') < 10u && q < istart + 19) ent = ent * 10u + (uint64_t)(*q++ - '0');
            const size_t ni = (size_t)(q - istart);
            size_t nf = 0;
            bool va = ni <= 15u;
            double v = (double)ent;
            if (va && *q == '.') {
                const uint8_t *f = ++q;
                while ((unsigned)(*q - '0') < 10u && q < f + 19) frac = frac * 10u + (uint64_t)(*q++ - '0');
                nf = (size_t)(q - f);
                va = ni + nf <= 15u;
                if (va) v = (double)(ent * e10[nf] + frac) / p10[nf];
            }
            va = va && ni + nf > 0 && (bp_cc[*q] & BP_CC_STOP);
            if (va && limpio && k < BP_LA_NUMEROS && n_num + k < max_num) {
                l->num[n_num + k++] = neg ? -v : v;
                p = q;
                continue;
            }
            BP_LA_CERRAR();
            limpio = false;
            k = 0;
            while (p < lim && !(bp_cc[*p] & BP_CC_STOP)) p++;
            continue;
        }
        if (!(bp_cc[c] & BP_CC_DELIM)) {
            uint32_t op = c;
            int n = 1;
            while (n < 4 && !(bp_cc[p[n]] & BP_CC_STOP)) {
                if (n < 3) op |= (uint32_t)p[n] << (8 * n);
                n++;
            }
            if (n > 3) { /* true, false y null son operandos */
                BP_LA_CERRAR();
                limpio = false;
                k = 0;
                while (p < lim && !(bp_cc[*p] & BP_CC_STOP)) p++;
                continue;
            }
            p += n;
            if (limpio && bp_la_vale(op) && n_orden < max_orden) {
                if (!abierta) {
                    t = (bp_la_tirada){(uint32_t)(desde - base), n_orden, n_num, 0};
                    abierta = true;
                }
                l->orden[n_orden++] = (bp_la_orden){(uint32_t)(p - base), op | k << 24};
                n_num += k;
                t.n++;
            } else {
                BP_LA_CERRAR();
            }
            limpio = true;
            k = 0;
            continue;
        }
        BP_LA_CERRAR();
        limpio = false;
        k = 0;
        p++;
        if (c == '/') {
            while (p < lim && !(bp_cc[*p] & BP_CC_STOP)) p++;
        } else if (c == '%') {
            while (p < lim && *p != '\n' && *p != '\r') p++;
        } else if (c == '(') {
            for (int hondo = 1; p < lim && hondo > 0; p++) {
                if (*p == '\\') p++;
                else hondo += (*p == '(') - (*p == ')');
            }
        }
    }
    BP_LA_CERRAR();
#undef BP_LA_CERRAR
}

/* Lo leído por adelantado de lo que el intérprete tiene delante: varios trozos seguidos, cada uno con su base. */
#define BP_LA_TROZOS 64
typedef struct bp_la_cola {
    const bp_la *l[BP_LA_TROZOS];
    const uint8_t *base[BP_LA_TROZOS];
    int n, i;
    uint32_t t;
} bp_la_cola;

#define BP_LA_NUNCA ((const uint8_t *)UINTPTR_MAX)

/* Dónde empieza la siguiente tirada, de p en adelante. */
static const uint8_t *bp_la_siguiente(bp_la_cola *c, const uint8_t *p) {
    for (; c->i < c->n; c->i++, c->t = 0) {
        const bp_la *l = c->l[c->i];
        for (; c->t < l->n_tirada; c->t++) {
            const uint8_t *q = c->base[c->i] + l->tirada[c->t].ini;
            if (q >= p) return q;
        }
    }
    return BP_LA_NUNCA;
}

typedef struct bp_la_reparto {
    bp_la *l;
    const uint8_t *base;
    size_t n, trozo;
} bp_la_reparto;
static void bp_la_trozo(void *arg, int i) {
    const bp_la_reparto *r = (const bp_la_reparto *)arg;
    const size_t a = (size_t)i * r->trozo, z = a + r->trozo < r->n ? a + r->trozo : r->n;
    if (bp_la_reservar(&r->l[i], z - a)) bp_la_leer(&r->l[i], r->base, a, z, i == 0);
}

/* ¿Compensa adelantar los n bytes de p? Se miran cuatro muestras: con texto, nombres o listas por medio casi nada va en tiradas, y se
 * leería dos veces. */
#define BP_LA_MUESTRA 2048u
static bool bp_la_compensa(const uint8_t *p, size_t n) {
    size_t va = 0;
    for (int i = 0; i < 4; i++) {
        const uint8_t *q = p + (n - BP_LA_MUESTRA - 64u) / 4u * (size_t)i, *const fin = q + BP_LA_MUESTRA;
        const uint8_t *buena = q; /* detrás de la última orden, si de ahí en adelante todo son números */
        bool limpio = false;
        while (q < fin) {
            const uint8_t c = *q;
            if (bp_cc[c] & (BP_CC_WS | BP_CC_NUM0)) {
                q++;
            } else if (bp_cc[c] & BP_CC_DELIM) {
                limpio = false;
                q++;
                if (c == '(') while (q < fin && *q != ')') q++;
                else if (c == '/') while (q < fin && !(bp_cc[*q] & BP_CC_STOP)) q++;
            } else {
                while (q < fin && !(bp_cc[*q] & BP_CC_STOP)) q++;
                if (limpio) va += (size_t)(q - buena);
                limpio = true;
                buena = q;
            }
        }
    }
    return va >= 4u * BP_LA_MUESTRA * 6u / 10u;
}

/* Lee por adelantado los n bytes de s, un contenido entero, con los hilos del grupo, y lo pone en c. Lo que devuelve se suelta con
 * bp_la_soltar; NULL, si no compensa o no hay memoria. */
#define BP_LA_TROZO ((size_t)32768u)
#define BP_LA_MAYOR ((size_t)8 << 20) /* lo leído ocupa más de tres veces el contenido: de ahí en adelante, no */
static bp_la *bp_la_contenido(bp_la_cola *c, const uint8_t *s, size_t n, int hilos) {
    if (hilos < 2 || n < 2u * BP_LA_TROZO || n > BP_LA_MAYOR || !bp_la_compensa(s, n)) return NULL;
    const size_t trozo = n / BP_LA_TROZO < BP_LA_TROZOS ? BP_LA_TROZO : (n + BP_LA_TROZOS - 1u) / BP_LA_TROZOS;
    c->n = (int)((n + trozo - 1u) / trozo);
    c->i = 0;
    c->t = 0;
    bp_la *l = (bp_la *)(calloc)((size_t)c->n, sizeof(bp_la));
    if (!l) return NULL;
    bp_la_reparto r = {l, s, n, trozo};
    bp_p_repartir(bp_la_trozo, &r, c->n, hilos);
    for (int i = 0; i < c->n; i++) {
        c->l[i] = &l[i];
        c->base[i] = s;
    }
    return l;
}

static void bp_la_soltar(bp_la *l, int n) {
    for (int i = 0; l && i < n; i++) bp_la_liberar(&l[i]);
    free(l);
}
