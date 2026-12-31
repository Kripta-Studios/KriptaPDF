/* SPDX-License-Identifier: AGPL-3.0-only */
/* B2 (Kripta Studios, 2026-12-19): periodo de los rellenos con patrón de mosaico que van por la media exacta por
 * área (kripta_patron_media_area.inc). Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie). src/patrones/bp_mesh_pat.c lo incluye
 * solo con KRIPTA_B2, justo antes de bp_pat_worker.
 *   Si los dos vectores de la red del mosaico del nodo de partida son, en el dispositivo, traslaciones enteras
 * de píxeles en los ejes (P, 0) y (0, Q), el color de cada píxel se repite con periodo P x Q (salvo una deriva
 * total < BP_B2_PER_DERIVA px). Se calcula un solo periodo, por trozos de filas y a demanda de los hilos que
 * pintan (bp_b2_trozo), y los demás píxeles lo copian, cada uno con su máscara y su alfa. Con B1, el periodo
 * opaco también se guarda en RGBA8 (con la conversión de la página) para las franjas que el relleno tapa
 * enteras (kripta_lienzo_franjas.inc, bp_b2_franja_directa). Es una condición geométrica del relleno, no del fichero.
 * Los píxeles del borde del relleno (no enteros dentro del rectángulo) se calculan uno a uno (bp_pa_pintar). */
#ifndef BP_B2_INC
#define BP_B2_INC

#include <pthread.h>

/* Periodo: lado máximo y deriva total admitida (en píxeles) entre el periodo y su copia más lejana. */
#define BP_B2_PER_MAX 4096
#define BP_B2_PER_DERIVA 1e-7

/* Periodo perezoso: P x Q píxeles en trozos de BP_B2_TROZO filas. Cada trozo lo calcula el primer
 * hilo que lo necesita (estado 0 -> 1 con CAS); los que lo necesitan mientras tanto van calculando otros
 * y, si no queda ninguno, esperan a que ese hilo lo marque hecho. Así el periodo se reparte entre los
 * hilos que pintan, sin un reparto aparte. */
#define BP_B2_TROZO 2

typedef struct bp_b2_per bp_b2_per;
struct bp_b2_per {
    float *f;        /* P x Q x (r, g, b, cobertura) */
    uint8_t *b8;     /* P x Q RGBA8: conv8(r, g, b, 1), si conv8 */
    float *covmin;   /* por trozo */
    int *estado;     /* por trozo: 0 libre, 1 calculando, 2 hecho, 3 hecho sin b8 */
    int P, Q, px0, py0;
    int ax0, ax1, ay0, ay1; /* píxeles enteros dentro del relleno */
    int ntrozos;
    pthread_mutex_t mu;     /* al acabar un trozo y al esperarlo */
    pthread_cond_t hecho;
    int esperan;
    void (*conv8)(const float *src, uint8_t *dst, size_t npx); /* bp_b2_conv8 (kripta_lienzo_franjas.inc), o NULL */
};

/* Si nadie ha empezado el trozo t, lo calcula. false si ya lo tiene otro hilo. */
static bool bp_b2_tomar(const bp_pat_job *j, bp_b2_per *pr, int t) {
    int libre = 0;
    if (__atomic_load_n(&pr->estado[t], __ATOMIC_RELAXED) == 0 &&
        __atomic_compare_exchange_n(&pr->estado[t], &libre, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        const int r0 = t * BP_B2_TROZO;
        const int r1 = r0 + BP_B2_TROZO < pr->Q ? r0 + BP_B2_TROZO : pr->Q;
        bp_pa_zona z = {pr->px0, pr->py0 + r0, pr->px0 + pr->P, pr->py0 + r1, NULL, 0,
                        pr->f + (size_t)r0 * (size_t)pr->P * 4u, pr->P, 0};
        bp_pa_colores(j->pa, &z);
        const size_t i0 = (size_t)r0 * (size_t)pr->P, i1 = (size_t)r1 * (size_t)pr->P;
        float cm = 1.0f;
        for (size_t i = i0; i < i1; i++) cm = pr->f[i * 4u + 3u] < cm ? pr->f[i * 4u + 3u] : cm;
        pr->covmin[t] = cm;
        int fin = 3;
        if (pr->conv8) {
            /* Lo que deja bp_pat_write_px opaco: (r, g, b, 1), convertido como la página. */
            float *op = (float *)malloc((i1 - i0) * 4u * sizeof(float));
            if (op) {
                for (size_t i = i0; i < i1; i++) {
                    op[(i - i0) * 4u + 0u] = pr->f[i * 4u + 0u];
                    op[(i - i0) * 4u + 1u] = pr->f[i * 4u + 1u];
                    op[(i - i0) * 4u + 2u] = pr->f[i * 4u + 2u];
                    op[(i - i0) * 4u + 3u] = 1.0f;
                }
                pr->conv8(op, pr->b8 + i0 * 4u, i1 - i0);
                free(op);
                fin = 2;
            }
        }
        pthread_mutex_lock(&pr->mu);
        __atomic_store_n(&pr->estado[t], fin, __ATOMIC_RELEASE);
        if (pr->esperan > 0) pthread_cond_broadcast(&pr->hecho);
        pthread_mutex_unlock(&pr->mu);
        return true;
    }
    return false;
}

/* Deja hecho el trozo t. Si lo está calculando otro hilo, entretanto calcula los que siguen: harán falta todos. */
static void bp_b2_trozo(const bp_pat_job *j, bp_b2_per *pr, int t) {
    if (__atomic_load_n(&pr->estado[t], __ATOMIC_ACQUIRE) >= 2 || bp_b2_tomar(j, pr, t)) return;
    for (int k = 1; k < pr->ntrozos && __atomic_load_n(&pr->estado[t], __ATOMIC_ACQUIRE) < 2; k++) {
        bp_b2_tomar(j, pr, (t + k) % pr->ntrozos);
    }
    if (__atomic_load_n(&pr->estado[t], __ATOMIC_ACQUIRE) >= 2) return;
    /* Sin sched_yield: con la máquina ocupada, en macOS puede tardar en volver lo que un turno entero, 10 ms. */
    pthread_mutex_lock(&pr->mu);
    pr->esperan++;
    while (__atomic_load_n(&pr->estado[t], __ATOMIC_ACQUIRE) < 2) pthread_cond_wait(&pr->hecho, &pr->mu);
    pr->esperan--;
    pthread_mutex_unlock(&pr->mu);
}

/* Fase del periodo de la fila y (0..Q-1). */
static inline int bp_b2_fase_y(const bp_b2_per *pr, int y) {
    int fy = (y - pr->py0) % pr->Q;
    return fy < 0 ? fy + pr->Q : fy;
}

/* Los píxeles enteros dentro del relleno de las filas del trabajo, [ax0, ax1) x [ay0, ay1), copiados del
 * periodo: el píxel (x, y) vale lo mismo que el del periodo en la misma fase. */
static void bp_b2_copiar(const bp_pat_job *j, int ax0, int ax1, int ay0, int ay1) {
    const bool fast_norm = j->bm == BP_BM_NORMAL && !j->surf->premul;
    const bp_b2_per *pr = j->b2;
    const int P = pr->P;
    int fx = (ax0 - pr->px0) % P;
    if (fx < 0) fx += P;
    for (int py = ay0; py < ay1; py++) {
        const int fy = bp_b2_fase_y(pr, py);
        bp_b2_trozo(j, j->b2, fy / BP_B2_TROZO);
        const float *fila = pr->f + (size_t)fy * (size_t)P * 4u;
        int qx = fx;
        for (int px = ax0; px < ax1; px++) {
            bp_pa_escribir(j, px, py, fila + (size_t)qx * 4u, fast_norm);
            if (++qx == P) qx = 0;
        }
    }
}

/* true, con el entero en *n, si v lo es salvo una deriva que, sumada en todas las copias del periodo, no pasa de
 * BP_B2_PER_DERIVA. */
static bool bp_b2_entero(double v, double copias, int *n) {
    const double r = floor(v + 0.5);
    if (fabs(v - r) * copias > BP_B2_PER_DERIVA) return false;
    *n = (int)r;
    return true;
}

static void bp_b2_per_liberar(bp_b2_per *pr) {
    if (!pr) return;
    pthread_cond_destroy(&pr->hecho);
    pthread_mutex_destroy(&pr->mu);
    free(pr->f);
    free(pr->b8);
    free(pr->covmin);
    free(pr->estado);
    free(pr);
}

/* Prepara (sin calcularlo) el periodo del trabajo base, filas del relleno [iy0, iy1). Sin periodo o
 * sin memoria, b2 queda a NULL y cada píxel se calcula. Solo para la media por área sin relleno liso. */
static void bp_b2_periodo(bp_pat_job *j, int iy0, int iy1) {
    j->b2 = NULL;
    if (!j->pa) return;
    int ax0, ax1, ay0, ay1;
    bp_pat_dentro(j, iy0, iy1, &ax0, &ax1, &ay0, &ay1);
    const int W = ax1 - ax0, H = ay1 - ay0;
    if (W <= 0 || H <= 0) return;
    const double det = j->ux * j->vy - j->vx * j->uy;
    if (!(fabs(det) > 0.0) || !isfinite(det)) return;
    const double xs = j->cur_pat->xstep, ys = j->cur_pat->ystep;
    /* Imágenes en el dispositivo de (xstep, 0) y (0, ystep) del patrón. */
    const double ax = j->vy * xs / det, ay = -j->uy * xs / det;
    const double bx = -j->vx * ys / det, by = j->ux * ys / det;
    if (!isfinite(ax) || !isfinite(ay) || !isfinite(bx) || !isfinite(by)) return;
    double px_, qy_, cero_a, cero_b;
    if (fabs(ax) >= fabs(ay)) { px_ = ax; cero_a = ay; qy_ = by; cero_b = bx; }
    else { px_ = bx; cero_a = by; qy_ = ay; cero_b = ax; }
    if (fabs(px_) < 1.0 || fabs(qy_) < 1.0 || fabs(px_) > BP_B2_PER_MAX || fabs(qy_) > BP_B2_PER_MAX) return;
    const double copias = (double)W / fabs(px_) + (double)H / fabs(qy_) + 2.0;
    int P, Q, z1, z2;
    if (!bp_b2_entero(px_, copias, &P) || !bp_b2_entero(qy_, copias, &Q) ||
        !bp_b2_entero(cero_a, copias, &z1) || !bp_b2_entero(cero_b, copias, &z2) || z1 != 0 || z2 != 0) {
        return;
    }
    if (P < 0) P = -P;
    if (Q < 0) Q = -Q;
    if (P > W || Q > H || (size_t)P * (size_t)Q * 4u > (size_t)W * (size_t)H) return;
    bp_b2_per *pr = (bp_b2_per *)calloc(1, sizeof(*pr));
    if (!pr) return;
    pthread_mutex_init(&pr->mu, NULL);
    pthread_cond_init(&pr->hecho, NULL);
    pr->ntrozos = (Q + BP_B2_TROZO - 1) / BP_B2_TROZO;
    pr->f = (float *)malloc((size_t)P * (size_t)Q * 4u * sizeof(float));
    pr->b8 = (uint8_t *)malloc((size_t)P * (size_t)Q * 4u);
    pr->covmin = (float *)malloc((size_t)pr->ntrozos * sizeof(float));
    pr->estado = (int *)calloc((size_t)pr->ntrozos, sizeof(int));
    if (!pr->f || !pr->b8 || !pr->covmin || !pr->estado) {
        bp_b2_per_liberar(pr);
        return;
    }
    pr->P = P; pr->Q = Q;
    pr->px0 = ax0; pr->py0 = ay0;
    pr->ax0 = ax0; pr->ax1 = ax1; pr->ay0 = ay0; pr->ay1 = ay1;
    j->b2 = pr;
}

#endif /* BP_B2_INC */
