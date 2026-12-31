/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba del periodo de los rellenos con patrón (src/patrones/kripta_patron_periodo.inc; Kripta Studios). Incluye bp_mesh_pat.c. Con
 * un trozo a medias en un hilo, otro que lo necesita calcula entretanto todos los demás en vez de quedarse parado; y lo que
 * sale es lo mismo que sin periodo. */
#include "patrones/bp_mesh_pat.c"

#include <time.h>

#include "prueba.h"

#if defined(KRIPTA_B2)
enum { PASO = 24, LADO = 5 * PASO };

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cambia = PTHREAD_COND_INITIALIZER;
static int empezados, acabados, trozos; /* conversiones */
static bool a_tiempo = true;

/* La conversión de la página. La del primer trozo no acaba hasta que han acabado las demás o pasan diez segundos. */
static void convertir(const float *src, uint8_t *dst, size_t npx) {
    for (size_t i = 0; i < 4 * npx; i++) dst[i] = (uint8_t)(src[i] * 255.0f + 0.5f);
    struct timespec tope;
    timespec_get(&tope, TIME_UTC);
    tope.tv_sec += 10;
    pthread_mutex_lock(&mu);
    if (empezados++ == 0) {
        pthread_cond_broadcast(&cambia);
        while (acabados < trozos - 1 && a_tiempo) a_tiempo = pthread_cond_timedwait(&cambia, &mu, &tope) == 0;
    }
    acabados++;
    pthread_cond_broadcast(&cambia);
    pthread_mutex_unlock(&mu);
}

static void *pedir(void *arg) {
    const bp_pat_job *j = (const bp_pat_job *)arg;
    bp_b2_trozo(j, j->b2, 0);
    return NULL;
}

int main(void) {
    bp_arena arena;
    bp_arena_init(&arena, 0);
    bp_pat_op ops[3];
    memset(ops, 0, sizeof(ops));
    const double r[3][4] = {{0.0, 0.0, PASO, PASO}, {2.3, 3.1, 11.7, 9.4}, {8.2, 6.6, 20.9, 21.3}};
    for (int i = 0; i < 3; i++) {
        ops[i].kind = BP_PAT_OP_RECT_FILL;
        ops[i].x0 = r[i][0]; ops[i].y0 = r[i][1]; ops[i].x1 = r[i][2]; ops[i].y1 = r[i][3];
        ops[i].rgb[i] = 0.9f;
    }
    bp_pat_node p;
    memset(&p, 0, sizeof(p));
    p.bx1 = p.by1 = p.cell_x1 = p.cell_y1 = p.xstep = p.ystep = PASO;
    p.inv_xstep = p.inv_ystep = 1.0 / PASO;
    p.matrix = p.inv_matrix = bp_mat_identity();
    p.has_inv = p.all_rects = p.ops_within_cell = true;
    p.ops = ops;
    p.n_ops = 3;
    bp_pa_preparar(&p, &arena);

    bp_surface surf = {LADO, LADO, NULL, false, NULL, 0.0f};
    bp_pat_job j;
    memset(&j, 0, sizeof(j));
    j.ix1 = j.y1 = LADO;
    j.rx1 = j.ry1 = LADO;
    j.cur_pat = &p;
    j.ux = j.vy = j.alpha = 1.0;
    j.surf = &surf;
    j.pa = bp_pa_planear(&j, &(bp_pa_todo){0, 0, LADO, LADO, LADO * LADO, 2.0 * LADO}, BP_PA_CELDA);
    bp_b2_periodo(&j, 0, LADO);
    COMPROBAR(j.pa && j.b2, "el relleno no tiene periodo");
    if (!j.pa || !j.b2) return resultado("patron_periodo");
    COMPROBAR(j.b2->P == PASO && j.b2->Q == PASO, "periodo de %d x %d", j.b2->P, j.b2->Q);
    j.b2->conv8 = convertir;
    trozos = j.b2->ntrozos;

    pthread_t uno, otro;
    if (pthread_create(&uno, NULL, pedir, &j) != 0) return 2;
    pthread_mutex_lock(&mu);
    while (empezados == 0) pthread_cond_wait(&cambia, &mu);
    pthread_mutex_unlock(&mu);
    if (pthread_create(&otro, NULL, pedir, &j) != 0) return 2;
    pthread_join(uno, NULL);
    pthread_join(otro, NULL);
    COMPROBAR(a_tiempo, "con un trozo a medias, el otro hilo solo ha calculado %d de los %d que faltaban", acabados - 1,
              trozos - 1);

    static float directo[PASO * PASO * 4];
    bp_pa_zona z = {0, 0, PASO, PASO, NULL, 0, directo, PASO, 0};
    bp_pa_colores(j.pa, &z);
    for (int t = 0; t < trozos; t++) bp_b2_trozo(&j, j.b2, t);
    COMPROBAR(memcmp(directo, j.b2->f, sizeof(directo)) == 0, "el periodo no es lo que sale sin él");

    bp_b2_per_liberar(j.b2);
    bp_pa_plan_liberar(j.pa);
    bp_arena_free(&arena);
    return resultado("patron_periodo");
}
#else
int main(void) {
    return resultado("patron_periodo");
}
#endif
