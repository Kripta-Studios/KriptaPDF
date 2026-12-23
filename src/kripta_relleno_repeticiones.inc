/* SPDX-License-Identifier: AGPL-3.0-only */
/* Parejas de aristas repetidas. La misma abscisa, el mismo paso y las mismas subfilas de los dos
 * lados dan los mismos cortes en toda la banda. En lugar de recalcularlos, se suman y restan tantas
 * vueltas como copias: también si cambia el sentido de otra pieza o si el relleno es par-impar.
 * Se agrupan bloques vecinos tras ordenarlos, con una tabla pequeña por tarea. Si la tabla no encuentra
 * una repetición, si falta memoria o si el relleno de los últimos bloques de cada peso anula el ahorro,
 * se dejan las parejas que había. El número de vueltas es siempre el mismo. */
#define KR_GRUPO 64
#define KR_PESOS 128
#define KR_VECINAS (KR_GRUPO * KR_BLQ)

_Static_assert(KR_VECINAS <= UINT16_MAX && (KR_VECINAS & (KR_VECINAS - 1)) == 0,
               "el grupo de parejas debe ser una potencia de dos que quepa en los índices");

static inline unsigned kr_clave_par(const kr_bloque *b, int i) {
    uint32_t x, y;
    memcpy(&x, &b->xa[i], sizeof(x));
    memcpy(&y, &b->xb[i], sizeof(y));
    return ((x ^ (y * 0x9E3779B9u)) * 0x85EBCA77u) >> (32 - __builtin_ctz(KR_VECINAS * 2));
}

static inline bool kr_misma(const kr_bloque *a, int i, const kr_bloque *b, int j) {
    return a->xa[i] == b->xa[j] && a->da[i] == b->da[j] &&
           a->xb[i] == b->xb[j] && a->db[i] == b->db[j] &&
           a->ta[i] == b->ta[j] && a->tb[i] == b->tb[j];
}

static void kr_agrupar(void *arg, int g) {
    kr_ctx *c = (kr_ctx *)arg;
    const int inicio = g * KR_GRUPO;
    const int nblq = c->fin[KR_DOS] - inicio < KR_GRUPO ? c->fin[KR_DOS] - inicio : KR_GRUPO;
    kr_bloque *b = c->blq + inicio;
    kr_tramo *tm = c->tm + inicio;
    int n = 0;
    for (int j = 0; j < nblq; j++) {
        tm[j].peso = 1;
        tm[j].cuantos = kr_llenas(c, inicio + j, KR_DOS);
        n += tm[j].cuantos;
    }
    if (nblq < 2) return;
    struct kr_indices {
        uint16_t tabla[KR_VECINAS * 2], indice[KR_VECINAS];
        uint8_t peso[KR_VECINAS];
    } *d = (struct kr_indices *)calloc(1, sizeof(*d));
    if (!d) return;
    uint16_t *tabla = d->tabla, *indice = d->indice;
    uint8_t *peso = d->peso;
    int cuenta[KR_PESOS] = {0};
    for (int i = 0; i < n; i++) {
        const kr_bloque *a = b + i / KR_BLQ;
        const int q = i % KR_BLQ;
        unsigned k = kr_clave_par(a, q);
        int j = -1;
        for (int r = 0; r < 8 && tabla[k]; r++) {
            const int z = tabla[k] - 1;
            if (peso[z] < KR_PESOS - 1 && kr_misma(a, q, b + z / KR_BLQ, z % KR_BLQ)) { j = z; break; }
            k = (k + 1) & (2 * KR_VECINAS - 1);
        }
        if (j >= 0) {
            indice[i] = (uint16_t)j;
            cuenta[peso[j]]--;
            cuenta[++peso[j]]++;
        } else {
            indice[i] = (uint16_t)i;
            tabla[k] = (uint16_t)(i + 1);
            peso[i] = 1;
            cuenta[1]++;
        }
    }
    int mayor = 1;
    for (int v = 2; v < KR_PESOS; v++)
        if ((v - 1) * cuenta[v] > (mayor - 1) * cuenta[mayor]) mayor = v;
    /* Solo se juntan las del peso más ventajoso para no dispersar los cortes de un bloque. */
    if (mayor == 1) { free(d); return; }
    const int simples = n - mayor * cuenta[mayor];
    const int primero = (simples + KR_BLQ - 1) / KR_BLQ;
    const int necesarios = primero + (cuenta[mayor] + KR_BLQ - 1) / KR_BLQ;
    if (necesarios >= nblq) { free(d); return; }
    kr_bloque *tmp = (kr_bloque *)malloc((size_t)necesarios * sizeof(*tmp));
    if (!tmp) { free(d); return; }
    for (int j = 0; j < nblq; j++) {
        const int q = j < primero ? simples - j * KR_BLQ : cuenta[mayor] - (j - primero) * KR_BLQ;
        tm[j].peso = j < primero ? 1 : mayor;
        tm[j].cuantos = q <= 0 ? 0 : (q < KR_BLQ ? q : KR_BLQ);
    }
    int solo = 0, grupo = primero * KR_BLQ;
    for (int i = 0; i < n; i++) {
        const bool juntar = peso[indice[i]] == mayor;
        if (juntar && !peso[i]) continue;
        const int pos = juntar ? grupo++ : solo++, q = i % KR_BLQ, t = pos % KR_BLQ;
        kr_bloque *a = &tmp[pos / KR_BLQ];
        const kr_bloque *z = &b[i / KR_BLQ];
        a->xa[t] = z->xa[q]; a->da[t] = z->da[q];
        a->xb[t] = z->xb[q]; a->db[t] = z->db[q];
        a->ta[t] = z->ta[q]; a->tb[t] = z->tb[q];
    }
    memcpy(b, tmp, (size_t)necesarios * sizeof(*tmp));
    free(tmp);
    free(d);
}
