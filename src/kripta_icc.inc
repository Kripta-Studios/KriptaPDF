/* SPDX-License-Identifier: AGPL-3.0-only */
/* Perfiles ICC de un espacio ICCBased (ISO 32000-1, 8.6.5.5). Kripta Studios, 2026-12-24. Incluido por kripta_cal.c.
 *
 * Se leen los de matriz (RGB, con rXYZ, gXYZ, bXYZ y una curva por canal) y los de gris (con kTRC), que son los que un
 * lector pasa a la pantalla con la misma cuenta que CalRGB y CalGray: curva, matriz al espacio de conexión (XYZ con
 * blanco D50) y de ahí a sRGB (ICC.1:2010, 8.3 a 8.5, F.2 y F.3). El perfil manda sobre /Alternate. Los que dan los
 * mismos colores que sRGB, que son casi todos, no cuentan: su espacio sigue siendo el del dispositivo, con sus vías
 * rápidas. Tampoco los que llevan tablas (A2B0), los de otro espacio de conexión y los que no se entienden.
 *
 * Cada perfil se lee una vez por documento y se guarda por el número de su objeto, valga o no. */

/* ICC_FLUJO: bytes de un perfil en el fichero; uno mayor lleva tablas. ICC_TOPE: los de las curvas de un documento; de
 * ahí en adelante, sin perfil. */
enum { ICC_CUBOS = 64, ICC_FLUJO = 1 << 18, ICC_TOPE = 64 << 20 };

typedef struct icc_perfil {
    struct icc_perfil *sig;
    int obj;
    kripta_cal cal; /* !hay: el del dispositivo */
    float curva[];  /* una de CAL_CURVA + 2 por canal, o una para los tres si son iguales */
} icc_perfil;

struct kripta_icc {
    icc_perfil *cubo[ICC_CUBOS];
    size_t bytes;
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

/* El perfil d para un espacio de n componentes; las curvas quedan en curva, y *distintas dice cuántas son. */
static bool icc_leer(const uint8_t *d, size_t largo, int n, float *curva, int *distintas, kripta_cal *cal) {
    size_t l;
    if (largo < 132 || memcmp(d + 36, "acsp", 4) != 0 || memcmp(d + 16, n == 1 ? "GRAY" : "RGB ", 4) != 0 ||
        memcmp(d + 20, "XYZ ", 4) != 0 || icc_etiqueta(d, largo, "A2B0", &l)) return false;
    cal->gris = n == 1;
    if (n == 1) {
        const uint8_t *e = icc_etiqueta(d, largo, "kTRC", &l);
        *distintas = 1;
        return e && icc_curva(e, l, curva);
    }
    static const char *const color[3] = {"rXYZ", "gXYZ", "bXYZ"}, *const trc[3] = {"rTRC", "gTRC", "bTRC"};
    static const double a_rgb[3][3] = {{3.1338561, -1.6168667, -0.4906146}, {-0.9787684, 1.9161415, 0.0334540},
                                       {0.0719453, -0.2289914, 1.4052427}}; /* de XYZ con blanco D50 */
    const uint8_t *e[3];
    size_t le[3];
    for (int c = 0; c < 3; c++) {
        const uint8_t *x = icc_etiqueta(d, largo, color[c], &l);
        e[c] = icc_etiqueta(d, largo, trc[c], &le[c]);
        if (!x || l < 20 || !e[c]) return false;
        for (int i = 0; i < 3; i++)
            cal->m[i][c] = (float)(a_rgb[i][0] * icc_fijo(x + 8) + a_rgb[i][1] * icc_fijo(x + 12) + a_rgb[i][2] * icc_fijo(x + 16));
    }
    const bool una = le[0] == le[1] && le[0] == le[2] && memcmp(e[0], e[1], le[0]) == 0 && memcmp(e[0], e[2], le[0]) == 0;
    *distintas = una ? 1 : 3;
    for (int c = 0; c < *distintas; c++)
        if (!icc_curva(e[c], le[c], curva + c * (CAL_CURVA + 2))) return false;
    return true;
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

/* Lee el perfil del flujo s y lo guarda. Con doc->icc_mu. */
static const icc_perfil *icc_nuevo(bp_doc *doc, bp_arena *arena, const bp_val *s, int n) {
    struct kripta_icc *t = doc->icc;
    if (!t) t = (struct kripta_icc *)calloc(1, sizeof(*t));
    float *curva = (float *)malloc(3u * (CAL_CURVA + 2) * sizeof(float));
    icc_perfil *p = NULL;
    if (t && curva) {
        kripta_cal cal;
        memset(&cal, 0, sizeof(cal));
        size_t largo = 0;
        int distintas = 1;
        uint8_t *d = t->bytes < ICC_TOPE && s->u.stream.data_len <= ICC_FLUJO ? bp_decode_stream(doc, arena, s, &largo) : NULL;
        if (d && icc_leer(d, largo, n, curva, &distintas, &cal)) {
            for (int c = 0; c < 3; c++) cal.curva[c] = curva + (distintas == 3 ? c : 0) * (CAL_CURVA + 2);
            cal.hay = !icc_es_srgb(&cal);
        }
        free(d);
        const size_t lc = cal.hay ? (size_t)distintas * (CAL_CURVA + 2) * sizeof(float) : 0;
        p = (icc_perfil *)malloc(sizeof(*p) + lc);
        if (p) {
            memcpy(p->curva, curva, lc);
            for (int c = 0; c < 3; c++) cal.curva[c] = cal.hay ? p->curva + (distintas == 3 ? c : 0) * (CAL_CURVA + 2) : NULL;
            p->cal = cal;
            p->obj = s->u.stream.obj_num;
            t->bytes += sizeof(*p) + lc;
            icc_perfil **cubo = &t->cubo[(unsigned)p->obj % ICC_CUBOS];
            p->sig = *cubo;
            __atomic_store_n(cubo, p, __ATOMIC_RELEASE);
        }
    }
    free(curva);
    __atomic_store_n(&doc->icc, t, __ATOMIC_RELEASE);
    return p;
}

static const icc_perfil *icc_buscar(const struct kripta_icc *t, int obj) {
    const icc_perfil *p = t ? __atomic_load_n(&t->cubo[(unsigned)obj % ICC_CUBOS], __ATOMIC_ACQUIRE) : NULL;
    while (p && p->obj != obj) p = p->sig;
    return p;
}

const kripta_cal *kripta_icc_cal(bp_doc *doc, bp_arena *arena, const bp_val *cs) {
    if (!cs || cs->type != BP_VAL_ARRAY || cs->u.arr.len < 2) return NULL;
    const bp_val *s = cs->u.arr.items[1];
    if (s && s->type == BP_VAL_REF) { /* ya leído: sin volver a traer el flujo, que se quedaría en la arena en cada scn */
        const icc_perfil *ya = icc_buscar(__atomic_load_n(&doc->icc, __ATOMIC_ACQUIRE), s->u.ref.num);
        if (ya) return ya->cal.hay ? &ya->cal : NULL;
    }
    s = bp_resolve(doc, arena, cs->u.arr.items[1]);
    if (!s || s->type != BP_VAL_STREAM || s->u.stream.obj_num <= 0) return NULL;
    const int n = (int)bp_val_int(bp_dict_get_resolved(doc, arena, s->u.stream.dict, "N"), 3);
    if (n != 1 && n != 3) return NULL;
    const icc_perfil *p = icc_buscar(__atomic_load_n(&doc->icc, __ATOMIC_ACQUIRE), s->u.stream.obj_num);
    if (!p) {
        pthread_mutex_lock(&doc->icc_mu);
        p = icc_buscar(doc->icc, s->u.stream.obj_num);
        if (!p) p = icc_nuevo(doc, arena, s, n);
        pthread_mutex_unlock(&doc->icc_mu);
    }
    return p && p->cal.hay ? &p->cal : NULL;
}

void kripta_icc_liberar(struct kripta_icc *t) {
    for (int i = 0; t && i < ICC_CUBOS; i++) {
        for (icc_perfil *p = t->cubo[i], *sig; p; p = sig) {
            sig = p->sig;
            free(p);
        }
    }
    free(t);
}
