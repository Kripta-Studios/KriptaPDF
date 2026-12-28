/* SPDX-License-Identifier: AGPL-3.0-only */
/* Perfiles ICC de un espacio ICCBased (ISO 32000-1, 8.6.5.5). Kripta Studios, 2026-12-24. Incluido por kripta_cal.c.
 *
 * Se leen los de matriz (RGB, con rXYZ, gXYZ, bXYZ y una curva por canal) y los de gris (con kTRC), que son los que un
 * lector pasa a la pantalla con la misma cuenta que CalRGB y CalGray: curva, matriz al espacio de conexión (XYZ con
 * blanco D50) y de ahí a sRGB (ICC.1:2010, 8.3 a 8.5, F.2 y F.3). Y los RGB de tablas (los de impresoras y escáneres, y
 * alguno de sRGB): curvas, tabla de tres entradas y curvas al espacio de conexión, Lab o XYZ (10.10 a 10.12). De ellas, las
 * colorimétricas relativas (A2B1), que son las de la intención por defecto (8.6.5.8), o si faltan las perceptuales (A2B0).
 * Y los de cuatro tintas (imprentas) que dan Lab con tablas lut8 o lut16: de ellos queda una rejilla para la cuenta de kripta_cmyk.h, con
 * el negro del perfil llevado al de la pantalla (la compensación de punto negro, ISO 18619), como en MuPDF y Poppler.
 * El perfil manda sobre /Alternate. Los que dan los mismos colores que sRGB, que son casi todos, no cuentan: su espacio
 * sigue siendo el del dispositivo, con sus vías rápidas. Tampoco los que no se entienden.
 *
 * Cada perfil se lee una vez por documento y se guarda por el número de su objeto, valga o no. De los de tablas se guardan
 * ellas, y cada color se saca de ahí: no hay nada que preparar que cueste más que leerlo. En los de cuatro tintas, lo que cuesta es pasar
 * a Lab los miles de nodos de su rejilla, y una página de texto usa dos o tres colores: se pasan los que pide cada color, y todos a la vez
 * si los va a usar una imagen o un degradado. */

/* ICC_FLUJO e ICC_PERFIL: bytes de un perfil en el fichero y descomprimido; tampoco pasa de ICC_SUELTOS y ICC_VECES por cada uno
 * del fichero, que muchos muy inflados costarían segundos. Lo mismo, lo que se guarda de uno de tablas, sin contar lo de icc_rejilla, que
 * es a lo sumo la mitad más; si no cabe, sin perfil. Y entre
 * todos los de un documento, ICC_TOPE y cuatro veces el fichero: solo llegan los que hacen que miles de perfiles compartan sus bytes. */
enum { ICC_SUELTOS = 1 << 16, ICC_FLUJO = 1 << 20, ICC_PERFIL = 8 << 20, ICC_TOPE = 64 << 20, ICC_VECES = 16, ICC_ETIQUETAS = 100 };

struct kripta_icc_tablas {
    const uint8_t *entra, *nodos, *sale; /* lut8 y lut16: n_entra y n_sale valores por canal */
    int n_entra, n_sale, lado[4], ancho; /* ancho: bytes de cada valor */
    const float *curvas;                 /* «mAB »: A, M y B, de CAL_CURVA + 2 valores por canal; si no, NULL */
    bool hay_m, lab;
    float matriz[12], luz, tinte;        /* lo que multiplica a L y a a y b */
};

/* De dónde salen los nodos de un perfil de cuatro tintas, y cuáles están ya en su rejilla. */
typedef struct icc_rejilla {
    struct kripta_icc_tablas t; /* con los nodos y la salida detrás de `hecho`, y sin la entrada */
    size_t nodos;
    int todos;       /* con __atomic, como hecho: se pone después de los nodos, con doc->icc_mu */
    uint8_t hecho[]; /* uno por nodo */
} icc_rejilla;

typedef struct icc_perfil {
    struct icc_perfil *sig;
    icc_rejilla *rejilla; /* solo con cal.tintas; NULL: están todos los nodos */
    int obj;
    kripta_cal cal; /* !hay: el del dispositivo */
    float curva[];  /* una de CAL_CURVA + 2 por canal, o una para los tres si son iguales; o struct kripta_icc_tablas y lo suyo; o kripta_cmyk_perfil */
} icc_perfil;

struct kripta_icc {
    size_t bytes;
    int n;              /* objetos del documento al leer el primero */
    unsigned falla;     /* la última página (bp_reserva.pagina) a la que le ha faltado memoria para uno: no intenta más. Con doc->icc_mu */
    icc_perfil *todos;  /* en lista: para soltarlos, y para los de un número mayor, que solo da un fichero reparado después */
    icc_perfil *de[];   /* por el número de su objeto */
};

static uint32_t icc_u32(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static double icc_fijo(const uint8_t *p) {
    return (double)(int32_t)icc_u32(p) / 65536.0;
}

/* Los datos de una etiqueta del perfil d (de n bytes, ya con su cabecera), y cuántos son; NULL si no está o no cabe. */
static const uint8_t *icc_etiqueta(const uint8_t *d, size_t n, const char *firma, size_t *largo) {
    const uint32_t k = icc_u32(d + 128);
    for (uint32_t i = 0; i < k && 132u + 12u * ((size_t)i + 1u) <= n; i++) {
        const uint8_t *e = d + 132 + 12 * (size_t)i;
        if (memcmp(e, firma, 4) != 0) continue;
        const size_t de = icc_u32(e + 4), l = icc_u32(e + 8);
        if (de > n || l > n - de || l < 8) return NULL;
        *largo = l;
        return d + de;
    }
    return NULL;
}

/* Una curva «curv» o «para», en CAL_CURVA tramos iguales. */
static bool icc_curva(const uint8_t *e, size_t l, float *t) {
    double p[7] = {1.0, 1.0, 0.0, 0.0, 0.0, 0.0, 0.0}; /* g a b c d e f */
    const uint8_t *tabla = NULL;
    uint32_t n = 0;
    int tipo = 0;
    if (l < 12) return false;
    if (memcmp(e, "curv", 4) == 0) {
        n = icc_u32(e + 8);
        if (n > (l - 12) / 2) return false;
        if (n == 1) p[0] = (e[12] * 256 + e[13]) / 256.0;
        else if (n > 1) tabla = e + 12;
    } else if (memcmp(e, "para", 4) == 0) {
        static const int cuantos[5] = {1, 3, 4, 5, 7};
        tipo = e[8] * 256 + e[9];
        if (tipo > 4 || l < 12u + 4u * (size_t)cuantos[tipo]) return false;
        for (int i = 0; i < cuantos[tipo]; i++) p[i] = icc_fijo(e + 12 + 4 * i);
    } else {
        return false;
    }
    if (!(p[0] > 0.0)) return false;
    const double g = p[0], a = p[1], b = p[2];
    for (int i = 0; i <= CAL_CURVA; i++) {
        const double x = (double)i / CAL_CURVA;
        double y;
        if (tabla) {
            const double s = x * (n - 1);
            const uint32_t j = s < n - 1 ? (uint32_t)s : n - 2;
            const double u = tabla[2 * j] * 256 + tabla[2 * j + 1], v = tabla[2 * j + 2] * 256 + tabla[2 * j + 3];
            y = (u + (v - u) * (s - j)) / 65535.0;
        } else {
            const double z = a * x + b, w = pow(z > 0.0 ? z : 0.0, g);
            if (tipo == 0) y = w;
            else if (tipo == 1) y = z >= 0.0 ? w : 0.0;
            else if (tipo == 2) y = z >= 0.0 ? w + p[3] : p[3];
            else if (tipo == 3) y = x >= p[4] ? w : p[3] * x;
            else y = x >= p[4] ? w + p[5] : p[3] * x + p[6];
        }
        t[i] = (float)bp_clampd(y, 0.0, 1.0);
    }
    t[CAL_CURVA + 1] = t[CAL_CURVA];
    return true;
}

static const double icc_a_rgb[3][3] = {{3.1338561, -1.6168667, -0.4906146}, {-0.9787684, 1.9161415, 0.0334540},
                                       {0.0719453, -0.2289914, 1.4052427}}; /* de XYZ con blanco D50 */

/* Tres curvas seguidas, cada una en un múltiplo de 4 bytes, de las que quedan l en e. */
static bool icc_tres(const uint8_t *e, size_t l, float *t) {
    static const int cuantos[5] = {1, 3, 4, 5, 7};
    for (int c = 0; c < 3; c++) {
        if (!icc_curva(e, l, t + c * (CAL_CURVA + 2))) return false;
        size_t es = e[0] == 'c' ? 12 + 2 * (size_t)icc_u32(e + 8) : 12 + 4 * (size_t)cuantos[e[8] * 256 + e[9]];
        es = (es + 3) & ~(size_t)3;
        if (es > l) {
            if (c < 2) return false;
            es = l;
        }
        e += es;
        l -= es;
    }
    return true;
}

/* Una etiqueta lut8 o lut16 (10.10 y 10.11) de l bytes, de ni entradas, 3 o 4, y no salidas: curvas, tabla y curvas. */
static bool icc_lut_leer(const uint8_t *e, size_t l, int ni, int no, struct kripta_icc_tablas *t) {
    memset(t, 0, sizeof(*t));
    if (l < 52 || e[8] != ni || e[9] != no || (memcmp(e, "mft1", 4) != 0 && memcmp(e, "mft2", 4) != 0)) return false;
    t->ancho = e[3] == '1' ? 1 : 2;
    const size_t cab = t->ancho == 1 ? 48 : 52, g = e[10];
    if (g < 2) return false;
    t->n_entra = t->ancho == 1 ? 256 : e[48] * 256 + e[49];
    t->n_sale = t->ancho == 1 ? 256 : e[50] * 256 + e[51];
    if (t->n_entra < 2 || t->n_sale < 2) return false;
    const size_t entra = (size_t)ni * (size_t)t->n_entra, sale = (size_t)no * (size_t)t->n_sale;
    size_t nodos = (size_t)no;
    for (int i = 0; i < ni; i++) {
        t->lado[i] = (int)g;
        if (__builtin_mul_overflow(nodos, g, &nodos) || nodos > l) return false;
    }
    if ((entra + nodos + sale) * (size_t)t->ancho > l - cab) return false;
    t->entra = e + cab;
    t->nodos = t->entra + entra * (size_t)t->ancho;
    t->sale = t->nodos + nodos * (size_t)t->ancho;
    return true;
}

/* Las tablas de un perfil de tres entradas, de su etiqueta e, de l bytes: curvas, tabla y, en las «mAB », matriz y más curvas.
 * curvas: sitio para 9. */
static bool icc_tablas_leer(const uint8_t *e, size_t l, float *curvas, struct kripta_icc_tablas *t) {
    if (icc_lut_leer(e, l, 3, 3, t)) return true;
    memset(t, 0, sizeof(*t));
    if (l < 32 || e[8] != 3 || e[9] != 3 || memcmp(e, "mAB ", 4) != 0) return false;
    const size_t b = icc_u32(e + 12), m = icc_u32(e + 16), cm = icc_u32(e + 20), n = icc_u32(e + 24), a = icc_u32(e + 28);
    t->curvas = curvas;
    if (!b || b > l || !icc_tres(e + b, l - b, curvas + 6 * (CAL_CURVA + 2))) return false;
    t->hay_m = m != 0 && cm != 0;
    if (t->hay_m) {
        if (m > l || l - m < 48 || cm > l || !icc_tres(e + cm, l - cm, curvas + 3 * (CAL_CURVA + 2))) return false;
        for (int i = 0; i < 12; i++) t->matriz[i] = (float)icc_fijo(e + m + 4 * (size_t)i);
    }
    if (a != 0 && n != 0) {
        if (a > l || !icc_tres(e + a, l - a, curvas) || n > l || l - n < 20) return false;
        size_t valores = 3;
        for (int i = 0; i < 3; i++) {
            t->lado[i] = e[n + (size_t)i];
            if (t->lado[i] < 2) return false;
            valores *= (size_t)t->lado[i];
        }
        t->ancho = e[n + 16];
        if ((t->ancho != 1 && t->ancho != 2) || valores * (size_t)t->ancho > l - n - 20) return false;
        t->nodos = e + n + 20;
    }
    return true;
}

static inline float icc_valor(const uint8_t *p, size_t i, int ancho) {
    return ancho == 1 ? (float)p[i] / 255.0f : (float)(p[2 * i] << 8 | p[2 * i + 1]) / 65535.0f;
}

static inline float icc_tramo(const uint8_t *t, int n, int ancho, float x) {
    const float s = bp_clampf(x, 0.0f, 1.0f) * (float)(n - 1);
    const int j = s < (float)(n - 1) ? (int)s : n - 2;
    const float a = icc_valor(t, (size_t)j, ancho);
    return a + (icc_valor(t, (size_t)j + 1, ancho) - a) * (s - (float)j);
}

/* El color rgb, de 0 a 1, en el RGB lineal de la pantalla, sin recortar. */
static void icc_tablas_lineal(const struct kripta_icc_tablas *t, const float rgb[3], float lineal[3]) {
    enum { UNA = CAL_CURVA + 2 };
    float v[3] = {rgb[0], rgb[1], rgb[2]};
    if (t->nodos) {
        size_t base = 0;
        float f[3], w[3] = {0.0f, 0.0f, 0.0f};
        const size_t salto[3] = {3 * (size_t)t->lado[1] * (size_t)t->lado[2], 3 * (size_t)t->lado[2], 3};
        for (int i = 0; i < 3; i++) {
            const float x = t->curvas ? kripta_cal_leer_tabla(t->curvas + i * UNA, CAL_CURVA, v[i])
                                      : icc_tramo(t->entra + (size_t)i * (size_t)t->n_entra * (size_t)t->ancho, t->n_entra, t->ancho, v[i]);
            const float s = x * (float)(t->lado[i] - 1);
            const int j = s < (float)(t->lado[i] - 1) ? (int)s : t->lado[i] - 2;
            f[i] = s - (float)j;
            base += (size_t)j * salto[i];
        }
        for (int k = 0; k < 8; k++) {
            const float p = (k & 1 ? f[0] : 1.0f - f[0]) * (k & 2 ? f[1] : 1.0f - f[1]) * (k & 4 ? f[2] : 1.0f - f[2]);
            const size_t en = base + (k & 1 ? salto[0] : 0) + (k & 2 ? salto[1] : 0) + (k & 4 ? salto[2] : 0);
            for (int q = 0; q < 3; q++) w[q] += p * icc_valor(t->nodos, en + (size_t)q, t->ancho);
        }
        memcpy(v, w, sizeof(w));
    }
    if (t->hay_m) {
        float w[3];
        for (int i = 0; i < 3; i++) w[i] = kripta_cal_leer_tabla(t->curvas + (3 + i) * UNA, CAL_CURVA, v[i]);
        for (int i = 0; i < 3; i++)
            v[i] = t->matriz[3 * i] * w[0] + t->matriz[3 * i + 1] * w[1] + t->matriz[3 * i + 2] * w[2] + t->matriz[9 + i];
    }
    for (int i = 0; i < 3; i++)
        v[i] = t->curvas ? kripta_cal_leer_tabla(t->curvas + (6 + i) * UNA, CAL_CURVA, v[i])
                         : icc_tramo(t->sale + (size_t)i * (size_t)t->n_sale * (size_t)t->ancho, t->n_sale, t->ancho, v[i]);
    if (t->lab) {
        static const float d50[3] = {0.9642f, 1.0f, 0.8249f};
        const float y = (t->luz * v[0] + 16.0f) / 116.0f;
        const float g[3] = {y + (t->tinte * v[1] - 128.0f) / 500.0f, y, y - (t->tinte * v[2] - 128.0f) / 200.0f};
        for (int q = 0; q < 3; q++)
            v[q] = d50[q] * (g[q] > 6.0f / 29.0f ? g[q] * g[q] * g[q] : (g[q] - 4.0f / 29.0f) * (108.0f / 841.0f));
    } else {
        for (int q = 0; q < 3; q++) v[q] *= 65535.0f / 32768.0f;
    }
    for (int q = 0; q < 3; q++)
        lineal[q] = (float)icc_a_rgb[q][0] * v[0] + (float)icc_a_rgb[q][1] * v[1] + (float)icc_a_rgb[q][2] * v[2];
}

/* El perfil RGB d, si lleva tablas que se entienden, listo para guardar, de `bytes`; NULL si no, o si ocupa más de tope. Si es que faltó
 * memoria, `bytes` son los que pedía, que no pasan de tope; en otro caso, son 0 o pasan. */
static icc_perfil *icc_de_tablas(const uint8_t *d, size_t largo, size_t tope, size_t *bytes) {
    size_t l;
    const bool lab = memcmp(d + 20, "Lab ", 4) == 0;
    if (!lab && memcmp(d + 20, "XYZ ", 4) != 0) return NULL;
    const uint8_t *e = icc_etiqueta(d, largo, "A2B1", &l);
    if (!e) e = icc_etiqueta(d, largo, "A2B0", &l);
    const size_t las = 9u * (CAL_CURVA + 2) * sizeof(float);
    float *curvas = e ? (float *)calloc(1, las) : NULL;
    if (e && !curvas) *bytes = 1;
    struct kripta_icc_tablas t;
    icc_perfil *p = NULL;
    if (curvas && icc_tablas_leer(e, l, curvas, &t)) {
        t.lab = lab; /* en lut16, 100 es FF00 y el cero de a y b, 8000 (10.10); en las demás, 100 es el máximo y el cero, 128 de 255 */
        t.luz = !t.curvas && t.ancho == 2 ? 100.0f * 65535.0f / 65280.0f : 100.0f;
        t.tinte = !t.curvas && t.ancho == 2 ? 65535.0f / 256.0f : 255.0f;
        const size_t nodos = t.nodos ? 3 * (size_t)t.lado[0] * (size_t)t.lado[1] * (size_t)t.lado[2] : 0;
        const size_t lc = t.curvas ? las : 0, crudo = (nodos + 3 * (size_t)t.n_entra + 3 * (size_t)t.n_sale) * (size_t)t.ancho;
        *bytes = sizeof(*p) + sizeof(t) + lc + crudo;
        p = *bytes <= tope ? (icc_perfil *)malloc(*bytes) : NULL;
        if (p) {
            memset(&p->cal, 0, sizeof(p->cal));
            struct kripta_icc_tablas *q = (struct kripta_icc_tablas *)(void *)p->curva;
            uint8_t *resto = (uint8_t *)(q + 1);
            memcpy(resto, curvas, lc);
            if (t.curvas) t.curvas = (const float *)(const void *)resto;
            if (crudo) memcpy(resto + lc, t.curvas ? t.nodos : t.entra, crudo);
            if (t.nodos) t.nodos = resto + lc + 3 * (size_t)t.n_entra * (size_t)t.ancho;
            t.entra = resto + lc;
            t.sale = resto + lc + (3 * (size_t)t.n_entra + nodos) * (size_t)t.ancho;
            *q = t;
            p->cal.tablas = q;
        }
    }
    free(curvas);
    return p;
}

/* Las cuatro tintas con las que el perfil imprime el negro (Lab 0, 0, 0), de su tabla B2A0, lut8 o lut16. */
static bool icc_tintas_negro(const uint8_t *d, size_t largo, float v[4]) {
    struct kripta_icc_tablas t;
    size_t l;
    const uint8_t *e = icc_etiqueta(d, largo, "B2A0", &l);
    if (!e || !icc_lut_leer(e, l, 3, 4, &t)) return false;
    const float cero = t.ancho == 1 ? 128.0f / 255.0f : 32768.0f / 65535.0f; /* el de a y b */
    size_t base = 0;
    float f[3], w[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    const size_t g = (size_t)t.lado[0], salto[3] = {4 * g * g, 4 * g, 4};
    for (int i = 0; i < 3; i++) {
        const float s = icc_tramo(t.entra + (size_t)i * (size_t)t.n_entra * (size_t)t.ancho, t.n_entra, t.ancho, i ? cero : 0.0f) * (float)(g - 1);
        const size_t j = s < (float)(g - 1) ? (size_t)s : g - 2;
        f[i] = s - (float)j;
        base += j * salto[i];
    }
    for (int k = 0; k < 8; k++) {
        const float p = (k & 1 ? f[0] : 1.0f - f[0]) * (k & 2 ? f[1] : 1.0f - f[1]) * (k & 4 ? f[2] : 1.0f - f[2]);
        const size_t en = base + (k & 1 ? salto[0] : 0) + (k & 2 ? salto[1] : 0) + (k & 4 ? salto[2] : 0);
        for (int q = 0; q < 4; q++) w[q] += p * icc_valor(t.nodos, en + (size_t)q, t.ancho);
    }
    for (int q = 0; q < 4; q++) v[q] = icc_tramo(t.sale + (size_t)q * (size_t)t.n_sale * (size_t)t.ancho, t.n_sale, t.ancho, w[q]);
    return true;
}

/* El nodo i de la rejilla q, de las tablas t. Va aparte: así sale igual, bit a bit, quien quiera que lo pida. */
static __attribute__((noinline)) void icc_nodo(const struct kripta_icc_tablas *t, kripta_cmyk_perfil *q, size_t i) {
    const float luz = t->ancho == 2 ? 100.0f * 65535.0f / 65280.0f : 100.0f, tinte = t->ancho == 2 ? 65535.0f / 256.0f : 255.0f; /* como en icc_de_tablas */
    float v[3];
    for (size_t c = 0; c < 3; c++)
        v[c] = icc_tramo(t->sale + c * (size_t)t->n_sale * (size_t)t->ancho, t->n_sale, t->ancho, icc_valor(t->nodos, 3 * i + c, t->ancho));
    const float y = (luz * v[0] + 16.0f) / 116.0f;
    q->nodos[i][0] = y + (tinte * v[1] - 128.0f) / 500.0f;
    q->nodos[i][1] = y;
    q->nodos[i][2] = y - (tinte * v[2] - 128.0f) / 200.0f;
    q->nodos[i][3] = 0.0f;
}

/* Los 16 nodos de la casilla que empieza en base, en la rejilla. Con doc->icc_mu, salvo que nadie más vea aún el perfil. */
static void icc_casilla(icc_rejilla *r, kripta_cmyk_perfil *q, size_t base) {
    const size_t g = (size_t)q->lado;
    for (size_t k = 0; k < 16; k++) {
        const size_t i = base + (k & 8 ? g * g * g : 0) + (k & 4 ? g * g : 0) + (k & 2 ? g : 0) + (k & 1);
        if (__atomic_load_n(&r->hecho[i], __ATOMIC_RELAXED)) continue;
        icc_nodo(&r->t, q, i);
        __atomic_store_n(&r->hecho[i], 1, __ATOMIC_RELEASE);
    }
}

/* El perfil de cuatro tintas d, listo para guardar, de `bytes`; NULL si no se entiende, o si ocupa más de tope, o como icc_de_tablas. */
static icc_perfil *icc_de_tintas(const uint8_t *d, size_t largo, size_t tope, size_t *bytes) {
    struct kripta_icc_tablas t;
    size_t l;
    if (memcmp(d + 20, "Lab ", 4) != 0) return NULL;
    const uint8_t *e = icc_etiqueta(d, largo, "A2B1", &l);
    if (!e) e = icc_etiqueta(d, largo, "A2B0", &l);
    if (!e || !icc_lut_leer(e, l, 4, 3, &t)) return NULL;
    const size_t g = (size_t)t.lado[0], nodos = g * g * g * g; /* 3 * nodos cabe en el perfil */
    const size_t crudo = (3 * nodos + 3 * (size_t)t.n_sale) * (size_t)t.ancho;
    const size_t suyo = sizeof(icc_perfil) + sizeof(kripta_cmyk_perfil) + nodos * 4u * sizeof(float);
    const size_t en = (suyo + _Alignof(icc_rejilla) - 1) / _Alignof(icc_rejilla) * _Alignof(icc_rejilla);
    /* Si lo que hace falta para dejar los nodos para luego es más de la mitad de lo suyo (pocos nodos, y curvas largas), se pasan ya. */
    const size_t con = en + sizeof(icc_rejilla) + nodos + crudo;
    const bool luego = con - suyo <= suyo / 2;
    *bytes = suyo;
    icc_perfil *p = suyo <= tope ? (icc_perfil *)malloc(luego ? con : suyo) : NULL;
    if (!p) return NULL;
    memset(&p->cal, 0, sizeof(p->cal));
    kripta_cmyk_perfil *q = (kripta_cmyk_perfil *)(void *)p->curva;
    p->cal.tintas = q;
    q->lado = (int)g;
    q->negro = 0.0f;
    icc_rejilla *const r = p->rejilla = luego ? (icc_rejilla *)(void *)((uint8_t *)p + en) : NULL;
    if (r) {
        memset(r, 0, sizeof(*r) + nodos);
        memcpy(r->hecho + nodos, t.nodos, crudo);
        r->t = t;
        r->t.entra = NULL;
        r->t.nodos = r->hecho + nodos;
        r->t.sale = r->t.nodos + (t.sale - t.nodos);
        r->nodos = nodos;
    } else {
        for (size_t i = 0; i < nodos; i++) icc_nodo(&t, q, i);
    }
    for (int i = 0; i < 4; i++)
        for (int v = 0; v < 256; v++)
            q->lugar8[i][v] = icc_tramo(t.entra + (size_t)i * (size_t)t.n_entra * (size_t)t.ancho, t.n_entra, t.ancho, (float)v / 255.0f) * (float)(g - 1);
    /* El negro, a lo sumo de claridad 50; sin la tabla que lo dice, el de las cuatro tintas enteras. */
    float negro[4] = {1.0f, 1.0f, 1.0f, 1.0f}, parte[4], y = 0.0f;
    size_t base = 0;
    icc_tintas_negro(d, largo, negro);
    for (int i = 0; i < 4; i++) {
        const float s = kripta_cmyk_perfil_lugar(q, i, negro[i]);
        const size_t j = s < (float)(g - 1) ? (size_t)s : g - 2;
        parte[i] = s - (float)j;
        base = base * g + j;
    }
    if (r) icc_casilla(r, q, base);
    for (int k = 0; k < 16; k++) {
        float w = 1.0f;
        for (int i = 0; i < 4; i++) w *= k >> (3 - i) & 1 ? parte[i] : 1.0f - parte[i];
        y += w * q->nodos[base + (k & 8 ? g * g * g : 0) + (k & 4 ? g * g : 0) + (k & 2 ? g : 0) + (size_t)(k & 1)][1];
    }
    y = bp_clampf(y, 16.0f / 116.0f, 66.0f / 116.0f);
    q->negro = y > 6.0f / 29.0f ? y * y * y : (y - 4.0f / 29.0f) * (108.0f / 841.0f);
    return p;
}

/* El perfil d, que vale (icc_vale), para un espacio de n componentes; las curvas quedan en curva, y *distintas dice cuántas son. */
static bool icc_leer(const uint8_t *d, size_t largo, int n, float *curva, int *distintas, kripta_cal *cal) {
    size_t l;
    if (memcmp(d + 20, "XYZ ", 4) != 0) return false;
    cal->gris = n == 1;
    if (n == 1) {
        const uint8_t *e = icc_etiqueta(d, largo, "kTRC", &l);
        *distintas = 1;
        return e && icc_curva(e, l, curva);
    }
    static const char *const color[3] = {"rXYZ", "gXYZ", "bXYZ"}, *const trc[3] = {"rTRC", "gTRC", "bTRC"};
    const uint8_t *e[3];
    size_t le[3];
    for (int c = 0; c < 3; c++) {
        const uint8_t *x = icc_etiqueta(d, largo, color[c], &l);
        e[c] = icc_etiqueta(d, largo, trc[c], &le[c]);
        if (!x || l < 20 || !e[c]) return false;
        for (int i = 0; i < 3; i++)
            cal->m[i][c] = (float)(icc_a_rgb[i][0] * icc_fijo(x + 8) + icc_a_rgb[i][1] * icc_fijo(x + 12) +
                                   icc_a_rgb[i][2] * icc_fijo(x + 16));
    }
    const bool una = le[0] == le[1] && le[0] == le[2] && memcmp(e[0], e[1], le[0]) == 0 && memcmp(e[0], e[2], le[0]) == 0;
    *distintas = una ? 1 : 3;
    for (int c = 0; c < *distintas; c++)
        if (!icc_curva(e[c], le[c], curva + c * (CAL_CURVA + 2))) return false;
    return true;
}

static bool icc_con_tablas(const uint8_t *d, size_t largo) {
    size_t l;
    return icc_etiqueta(d, largo, "A2B1", &l) || icc_etiqueta(d, largo, "A2B0", &l);
}

/* Si da los colores de sRGB, a menos de dos niveles de 8 bits: es el espacio de la pantalla. */
static bool icc_es_srgb(const kripta_cal *cal) {
    const int pasos = cal->gris ? 32 : 8;
    for (int i = 0; i <= pasos; i++) {
        for (int j = 0; j <= (cal->gris ? 0 : pasos); j++) {
            for (int k = 0; k <= (cal->gris ? 0 : pasos); k++) {
                const float c[3] = {(float)i / pasos, (float)j / pasos, (float)k / pasos};
                float v[3] = {c[0], c[1], c[2]};
                kripta_cal_rgb(cal, v);
                for (int q = 0; q < (cal->gris ? 1 : 3); q++)
                    if (fabsf(v[q] - c[q]) > 2.0f / 255.0f) return false;
            }
        }
    }
    return true;
}

static bool icc_vale(const uint8_t *d, size_t largo, int n) {
    return largo >= 132 && memcmp(d + 36, "acsp", 4) == 0 && memcmp(d + 16, n == 1 ? "GRAY" : n == 3 ? "RGB " : "CMYK", 4) == 0;
}

/* El principio del perfil de cuatro tintas del flujo s, hasta donde acaban las tablas que se le miran: lo demás, que suele ser más de la
 * mitad y casi no comprime, no se infla. NULL si no se puede, o si algo no cuadra: hay que leerlo entero. Los bytes que da son los mismos.
 * Solo hay uno que leído entero no valdría: el que cabe en lo que dice medir y lleva detrás una cola que ya no; lo que sobra no es suyo. */
static uint8_t *icc_principio(bp_doc *doc, bp_arena *arena, const bp_val *s, size_t cabe, size_t *largo) {
    static const char firmas[3][5] = {"A2B1", "A2B0", "B2A0"};
    bp_inicio *h = bp_inicio_abrir(doc, arena, s, ICC_SUELTOS);
    size_t n = 0, hasta = 0, total = 0, k = 0;
    bool bien = h && bp_inicio_hasta(doc, h, 132);
    if (bien) {
        const uint8_t *d = bp_inicio_datos(h, &n);
        total = icc_u32(d); /* lo que dice que mide */
        k = icc_u32(d + 128);
    }
    bien = bien && total <= cabe && k <= ICC_ETIQUETAS && bp_inicio_hasta(doc, h, 132 + 12 * k);
    const uint8_t *e = bien ? bp_inicio_datos(h, &n) + 132 : NULL;
    for (size_t i = 0; bien && i < k; i++, e += 12) {
        for (int f = 0; f < 3; f++) {
            if (memcmp(e, firmas[f], 4) != 0) continue;
            const size_t de = icc_u32(e + 4), l = icc_u32(e + 8);
            if (l < 8 || de > total || l > total - de) bien = false;
            else if (de + l > hasta) hasta = de + l;
        }
    }
    bien = bien && hasta > 0 && bp_inicio_de_una(doc, h, hasta);
    return bp_inicio_cerrar(doc, h, bien ? largo : NULL);
}

/* Los bytes del perfil del flujo s, de n componentes, con una cuenta aparte que da siempre lo mismo; NULL si no se puede o es muy grande. */
static uint8_t *icc_bytes(bp_doc *doc, bp_arena *arena, const bp_val *s, int n, size_t *largo) {
    if (s->u.stream.data_len > ICC_FLUJO) return NULL;
    const int64_t cabe = ICC_SUELTOS + (int64_t)ICC_VECES * (int64_t)s->u.stream.data_len, de = bp_dec_para(doc, cabe < ICC_PERFIL ? cabe : ICC_PERFIL);
    bp_cuenta aparte = {.dec_pagina = de}, *const fuera = bp_cuenta_abrir(&aparte);
    uint8_t *d = n == 4 ? icc_principio(doc, arena, s, (size_t)(cabe < ICC_PERFIL ? cabe : ICC_PERFIL), largo) : NULL;
    if (!d) d = bp_decode_stream(doc, arena, s, largo);
    bp_cuenta_abrir(fuera);
    aparte.dec_pagina -= de;
    bp_dec_cobrar(doc, &aparte);
    return d;
}

/* Lee el perfil del flujo s y lo guarda. Uno que no vale se guarda también, para no volver a leerlo, pero no si pudo ser por falta de
 * memoria: el documento entero se quedaría sin él. Con doc->icc_mu. */
static const icc_perfil *icc_nuevo(bp_doc *doc, bp_arena *arena, const bp_val *s, int n) {
    struct kripta_icc *t = doc->icc;
    if (!t) {
        const int n_obj = doc->xref_cap > 0 ? doc->xref_cap : 0;
        t = (struct kripta_icc *)calloc(1, sizeof(*t) + (size_t)n_obj * sizeof(t->de[0]));
        if (t) t->n = n_obj;
    }
    float *curva = (float *)malloc(3u * (CAL_CURVA + 2) * sizeof(float));
    const unsigned reservas = bp_reserva_faltas();
    const size_t antes = t ? t->bytes : 0;
    icc_perfil *p = NULL;
    if (t && curva) {
        kripta_cal cal;
        memset(&cal, 0, sizeof(cal));
        size_t largo = 0, bytes = 0;
        int distintas = 1;
        uint8_t *d = icc_bytes(doc, arena, s, n, &largo);
        const bool vale = d && icc_vale(d, largo, n);
        const size_t tope = ICC_TOPE + 4 * doc->data_len, queda = t->bytes < tope ? tope - t->bytes : 0;
        const size_t suyo = ICC_SUELTOS + (size_t)ICC_VECES * s->u.stream.data_len, cabe = suyo < queda ? suyo : queda;
        if (vale && n == 3) p = icc_de_tablas(d, largo, cabe, &bytes);
        if (vale && n == 4) p = icc_de_tintas(d, largo, cabe, &bytes);
        const bool falta = !p && (bp_reserva_faltas() != reservas || bp_cuenta_perdida(doc));
        if (p && n == 4) {
            t->bytes += bytes;
        } else if (p) {
            p->cal.hay = true;
            if (icc_es_srgb(&p->cal)) {
                free(p);
                p = NULL;
            } else {
                t->bytes += bytes;
            }
        } else if (vale && n != 4 && queda > 0 && !icc_con_tablas(d, largo) && icc_leer(d, largo, n, curva, &distintas, &cal)) {
            for (int c = 0; c < 3; c++) cal.curva[c] = curva + (distintas == 3 ? c : 0) * (CAL_CURVA + 2);
            cal.hay = !icc_es_srgb(&cal);
        }
        free(d);
        const size_t lc = cal.hay ? (size_t)distintas * (CAL_CURVA + 2) * sizeof(float) : 0;
        if (!p && !falta && (p = (icc_perfil *)malloc(sizeof(*p) + lc))) {
            memcpy(p->curva, curva, lc);
            for (int c = 0; c < 3; c++) cal.curva[c] = cal.hay ? p->curva + (distintas == 3 ? c : 0) * (CAL_CURVA + 2) : NULL;
            p->cal = cal;
            t->bytes += sizeof(*p) + lc;
        }
        if (p && bp_reserva_faltas() != reservas) { /* puede no ser el suyo: esta página se queda sin él, y la siguiente lo vuelve a leer */
            t->bytes = antes;
            free(p);
            p = NULL;
        }
        if (!p) t->falla = bp_reserva_hilo.pagina;
        if (p) {
            p->obj = s->u.stream.obj_num;
            p->sig = t->todos;
            __atomic_store_n(&t->todos, p, __ATOMIC_RELEASE);
            if (p->obj < t->n) __atomic_store_n(&t->de[p->obj], p, __ATOMIC_RELEASE);
        }
    }
    if (t && !curva) t->falla = bp_reserva_hilo.pagina;
    free(curva);
    __atomic_store_n(&doc->icc, t, __ATOMIC_RELEASE);
    return p;
}

static const icc_perfil *icc_buscar(const struct kripta_icc *t, int obj) {
    if (!t || obj < 0) return NULL;
    if (obj < t->n) return __atomic_load_n(&t->de[obj], __ATOMIC_ACQUIRE);
    const icc_perfil *p = __atomic_load_n(&t->todos, __ATOMIC_ACQUIRE);
    while (p && p->obj != obj) p = p->sig;
    return p;
}

static const icc_perfil *icc_de(bp_doc *doc, bp_arena *arena, const bp_val *cs) {
    if (!cs || cs->type != BP_VAL_ARRAY || cs->u.arr.len < 2) return NULL;
    const bp_val *s = cs->u.arr.items[1];
    if (s && s->type == BP_VAL_REF) { /* ya leído: sin volver a traer el flujo, que se quedaría en la arena en cada scn */
        const icc_perfil *ya = icc_buscar(__atomic_load_n(&doc->icc, __ATOMIC_ACQUIRE), s->u.ref.num);
        if (ya) return ya;
    }
    s = bp_resolve(doc, arena, cs->u.arr.items[1]);
    if (!s || s->type != BP_VAL_STREAM || s->u.stream.obj_num <= 0) return NULL;
    const int n = (int)bp_val_int(bp_dict_get_resolved(doc, arena, s->u.stream.dict, "N"), 3);
    if (n != 1 && n != 3 && n != 4) return NULL;
    const icc_perfil *p = icc_buscar(__atomic_load_n(&doc->icc, __ATOMIC_ACQUIRE), s->u.stream.obj_num);
    if (!p && !bp_dec_agotada(doc)) { /* si lo está, esta página se queda sin él, y las demás lo leerán */
        pthread_mutex_lock(&doc->icc_mu);
        p = icc_buscar(doc->icc, s->u.stream.obj_num);
        if (!p && doc->icc && doc->icc->falla && doc->icc->falla == bp_reserva_hilo.pagina) bp_reserva_falto(); /* lo que se esté haciendo con él, tampoco vale para otra */
        else if (!p) p = icc_nuevo(doc, arena, s, n);
        pthread_mutex_unlock(&doc->icc_mu);
    }
    return p;
}

const kripta_cal *kripta_icc_cal(bp_doc *doc, bp_arena *arena, const bp_val *cs) {
    const icc_perfil *p = icc_de(doc, arena, cs);
    return p && p->cal.hay ? &p->cal : NULL;
}

const kripta_cmyk_perfil *kripta_icc_tintas(bp_doc *doc, bp_arena *arena, const bp_val *cs) {
    const icc_perfil *p = icc_de(doc, arena, cs);
    if (!p || !p->cal.tintas) return NULL;
    icc_rejilla *const r = p->rejilla;
    if (r && !__atomic_load_n(&r->todos, __ATOMIC_ACQUIRE)) {
        pthread_mutex_lock(&doc->icc_mu);
        if (!r->todos) {
            kripta_cmyk_perfil *const q = (kripta_cmyk_perfil *)(void *)p->curva;
            for (size_t i = 0; i < r->nodos; i++)
                if (!__atomic_load_n(&r->hecho[i], __ATOMIC_RELAXED)) icc_nodo(&r->t, q, i); /* los hechos, otro hilo los puede estar leyendo */
            __atomic_store_n(&r->todos, 1, __ATOMIC_RELEASE);
        }
        pthread_mutex_unlock(&doc->icc_mu);
    }
    return p->cal.tintas;
}

/* Deja en la rejilla los nodos que kripta_cmyk_perfil_nodos_rgb va a leer con ese lugar: la misma casilla, del mismo float. */
static __attribute__((noinline)) void icc_color(bp_doc *doc, const icc_perfil *p, const float lugar[4]) {
    icc_rejilla *const r = p->rejilla;
    if (!r || __atomic_load_n(&r->todos, __ATOMIC_ACQUIRE)) return;
    kripta_cmyk_perfil *const q = (kripta_cmyk_perfil *)(void *)p->curva;
    const int lado = q->lado;
    size_t base = 0;
    for (int d = 0; d < 4; d++) base = base * (size_t)lado + (size_t)kripta_cmyk_tope((int)lugar[d] - (lugar[d] >= (float)(lado - 1)), lado - 2);
    const size_t g = (size_t)lado;
    unsigned estan = 1;
    for (size_t k = 0; k < 16; k++)
        estan &= __atomic_load_n(&r->hecho[base + (k & 8 ? g * g * g : 0) + (k & 4 ? g * g : 0) + (k & 2 ? g : 0) + (k & 1)], __ATOMIC_ACQUIRE);
    if (estan) return;
    pthread_mutex_lock(&doc->icc_mu);
    if (!r->todos) icc_casilla(r, q, base);
    pthread_mutex_unlock(&doc->icc_mu);
}

bool kripta_icc_tintas_rgb(bp_doc *doc, bp_arena *arena, const bp_val *cs, const float cmyk[4], float rgb[3]) {
    const icc_perfil *p = icc_de(doc, arena, cs);
    if (!p || !p->cal.tintas) return false;
    if (!cmyk) return true;
    float lugar[4];
    for (int d = 0; d < 4; d++) lugar[d] = kripta_cmyk_perfil_lugar(p->cal.tintas, d, cmyk[d]);
    icc_color(doc, p, lugar);
    kripta_cmyk_perfil_nodos_rgb(p->cal.tintas, lugar, rgb);
    return true;
}

void kripta_icc_liberar(struct kripta_icc *t) {
    for (icc_perfil *p = t ? t->todos : NULL, *sig; p; p = sig) {
        sig = p->sig;
        free(p);
    }
    free(t);
}
