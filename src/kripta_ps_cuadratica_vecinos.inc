/* SPDX-License-Identifier: AGPL-3.0-only */
/* Repaso de los puntos dudosos de un sombreado de KP3_DIRECTO (Kripta Studios, 2026-12-25; kp3_horizonte). Lo incluye
 * kripta_ps_cuadratica_directa.inc.
 *
 * Con dos cuentas de un punto (kp3_esperado) hay que suponer cómo se reparten las demás. Con más no hace falta suponer nada:
 * se repite el punto desde las entradas que lo rodean, (u·(1 + iε), v·(1 + jε)) con i y j entre -2 y 2, que es lo que se
 * llevan entre sí dos maneras de hacer la cuenta de la entrada en doble precisión. Cada componente del color es la media de
 * la mitad central de sus valores ordenados. Se aleja de media de los colores posibles casi tan poco como su mediana, que es
 * lo que menos se puede, con la mitad de cuentas; y si más de tres cuartas partes de las entradas dan el mismo color, sale
 * ese y no una mezcla. Si las cuentas se llevan KP3_CERCA o menos, se pinta la de en medio, sin mezclar. Las copias llegan
 * hasta KP3_DUDA_TOPE vueltas: una cortada antes no dice si su punto es del interior, y junto a él hay muchas que sí.
 *
 * Los puntos ya están pintados con las dos primeras cuentas. Se repasan todos o ninguno, y con las mismas entradas en todo
 * el sombreado: las que caben en KP3_REPASO vueltas por punto pintado, si cada una da tantas como la segunda cuenta. Así un
 * sombreado que se ve poco no gasta más de lo suyo. Lo que se pinta no depende de los hilos ni del reparto. */

#define KP3_COPIAS 23           /* cuentas nuevas por punto, como mucho */
#define KP3_COPIAS_MIN 4        /* con menos, casi lo mismo que con las dos primeras */
#define KP3_REPASO 512          /* vueltas por punto pintado, como mucho */

typedef struct kp3_repaso {
    kp3_plan *P;
    kp3_dudoso *d;
    int n, por_tarea, copias;
} kp3_repaso;

/* Las entradas nuevas, en épsilons y por orden de distancia; la (0, 0) y la (1, 1) son las de n0 y n1. */
static const int8_t kp3_corro[KP3_COPIAS][2] = {
    {1, 0}, {-1, 0}, {0, 1}, {0, -1}, {-1, -1}, {1, -1}, {-1, 1}, {2, 0}, {-2, 0}, {0, 2}, {0, -2}, {2, 1},
    {-2, -1}, {1, -2}, {-1, 2}, {2, -1}, {-2, 1}, {1, 2}, {-1, -2}, {2, 2}, {-2, -2}, {2, -2}, {-2, 2}};

/* Ordena los n valores de v y da la media de su mitad central. */
static float kp3_centro(int n, float *v) {
    for (int i = 1; i < n; i++) {
        const float x = v[i];
        int k = i;
        for (; k > 0 && v[k - 1] > x; k--) v[k] = v[k - 1];
        v[k] = x;
    }
    const float a = 0.25f * (float)n, b = 0.75f * (float)n;
    float suma = 0.0f;
    for (int i = 0; i < n; i++) {
        const float i0 = (float)i > a ? (float)i : a, i1 = (float)(i + 1) < b ? (float)(i + 1) : b;
        if (i1 > i0) suma += (i1 - i0) * v[i];
    }
    return suma / (b - a);
}

static void kp3_repasar(void *arg, int tarea) {
    const kp3_repaso *r = (const kp3_repaso *)arg;
    kp3_plan *P = r->P;
    const sh_type1_ctx *sh = P->sh;
    const kp2_plan *p = &P->c[0].p;
    const bool fast_opaque = (sh->alpha == 1.0f && sh->bm == BP_BM_NORMAL);
    const kp3_dudoso *d = r->d + (size_t)tarea * (size_t)r->por_tarea;
    const int quedan = r->n - tarea * r->por_tarea, m = quedan < r->por_tarea ? quedan : r->por_tarea, copias = r->copias;
    kp3_lote *B = kp3_tomar(P);
    for (int i = 0, k = 0; i < m; i++) {
        for (int j = 0; j < copias; j++, k++) {
            B->v[0][k] = P->x0;
            B->v[1][k] = P->y0;
            B->v[2][k] = kp3_mover(P, p->cu, d[i].t[0], kp3_corro[j][0]);
            B->v[3][k] = kp3_mover(P, p->cv, d[i].t[1], kp3_corro[j][1]);
            B->lista[k] = k;
        }
    }
    const uint32_t tope = kp3_tope(P);
    uint64_t hechas = 0;
    kp3_tandas(P, B, m * copias, &hechas, tope);
    for (int i = 0; i < m; i++, d++) {
        float v[4][KP3_COPIAS + 2];
        uint32_t menor = UINT32_MAX, mayor = 0;
        int n = 0;
        for (int j = -2; j < copias; j++) {
            const uint32_t c = j == -2 ? d->n0 : j == -1 ? d->n1 : B->cuenta[i * copias + j];
            if (j > -2 && c == tope && tope < P->total) continue;   /* se ha parado antes: no dice nada */
            const kp3_color q = kp3_de_cuenta(P, c);
            v[0][n] = q.r; v[1][n] = q.g; v[2][n] = q.b; v[3][n++] = (float)c;
            menor = c < menor ? c : menor;
            mayor = c > mayor ? c : mayor;
        }
        if (2 * n < copias + 2) continue;
        kp3_color c;
        if (mayor - menor <= KP3_CERCA) {
            kp3_centro(n, v[3]);
            c = kp3_de_cuenta(P, (uint64_t)v[3][n / 2]);
        } else {
            c = (kp3_color){kp3_centro(n, v[0]), kp3_centro(n, v[1]), kp3_centro(n, v[2]), 1};
        }
        memcpy(&sh->surf->rgba[(size_t)d->idx * 4], d->antes, sizeof(d->antes));
        sh_write_pixel(sh->surf, d->idx, c.r, c.g, c.b, d->mask, fast_opaque, sh->alpha, sh->bm);
    }
    kp3_devolver(P, B);
}

/* Repasa los puntos apartados con nt hilos. */
static void kp3_repasar_pagina(kp3_plan *P, int nt) {
    if (P->n_dudosos == 0 || P->n_dudosos > KP3_REPASO_MAX || P->sin_repaso) return;
    const uint64_t copias = P->puntos * KP3_REPASO / (P->dudosas + 1);
    if (copias < KP3_COPIAS_MIN) return;
    kp3_repaso r = {P, (kp3_dudoso *)malloc((size_t)P->n_dudosos * sizeof(kp3_dudoso)), 0, 0, KP3_COPIAS};
    if (!r.d) return;
    if (copias < KP3_COPIAS) r.copias = (int)copias;
    r.por_tarea = KP3_LOTE / r.copias;
    for (const kp3_dudosos *L = P->dudosos; L; L = L->sig) {
        memcpy(r.d + r.n, L->d, (size_t)L->n * sizeof(kp3_dudoso));
        r.n += L->n;
    }
    const int tareas = (r.n + r.por_tarea - 1) / r.por_tarea;
    if (nt <= 1 || tareas < 2) for (int k = 0; k < tareas; k++) kp3_repasar(&r, k);
    else bp_p_repartir(kp3_repasar, &r, tareas, nt);
    free(r.d);
}
