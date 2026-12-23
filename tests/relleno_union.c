/* SPDX-License-Identifier: AGPL-3.0-only */
/* Unión no nula y coberturas finas (ISO 32000-1, 8.5.3.3). Cada píxel interior contiene
 * 128 tiras de 1/256 px, repetidas bajo un único relleno al 50 % de opacidad. Las tiras
 * ocupan media celda: su contribución es 1/4 aunque se repitan. Se comprueba también la cuenta
 * de vueltas en subcolumnas donde el redondeo invierte los dos lados de una banda. */
#include "bp_rast.c"

#ifdef KRIPTA_KR_LS
enum { W = 19, H = 11 };

/* Un intervalo de bits inicia y acaba en cualquier posición de la palabra, también cuando
 * se solapa con una marca anterior o falta espacio para otra palabra completa al final. */
static int intervalos(void) {
    for (unsigned a = 0; a < 128; a++) {
        for (unsigned b = a; b <= 320; b++) {
            uint64_t bits[6] = {0};
            ku_reves vuelta = {0};
            ku_marcar((uint8_t *)bits, 70, 77, &vuelta);
            ku_marcar((uint8_t *)bits, a, b, &vuelta);
            if (vuelta.n) return 1;
            for (unsigned i = 0; i < 384; i++) {
                const unsigned dentro = (i >= 70 && i < 77) || (i >= a && i < b);
                if ((bits[i >> 6] >> (i & 63) & 1u) != dentro) return 1;
            }
        }
    }
    return 0;
}

/* Entre 125 y 126 dos vueltas de ida y dos de vuelta se anulan. En las otras columnas
 * de signo opuesto prevalece una de las direcciones. La consulta afecta a varias teselas. */
static int cruzados(void) {
    enum { WS = 5120 };
    uint64_t bits[WS / 64 + 1] = {0};
    kr_bloque b = {0};
    kr_tramo m = {0};
    int peso[KR_BLQ] = {2, 1, 2, 3, 1};
    const int extremos[][2] = {{117, 130}, {123, 122}, {126, 125}, {128, 127}, {4972, 4971}};
    kr_ctx c = {.w = WS / 256, .ws = WS, .T = 4, .ls = 8, .nblq = 1, .blq = &b, .tm = &m, .pesos = peso,
                .fin = {1, 1, 1}, .npar = {5, 0, 0}};
    ku_reves v = {0};
    for (int i = 0; i < 5; i++) {
        b.xa[i] = (float)extremos[i][0];
        b.xb[i] = (float)extremos[i][1];
        b.tb[i] = 4;
        ku_marcar((uint8_t *)bits, (uint32_t)extremos[i][0], (uint32_t)extremos[i][1], &v);
    }
    kr_medir(&c, 0);
    if (v.n != 4 || v.v[0].a != 122 || v.v[3].b != 4972) return 1;
    for (int i = 0; i < v.n; i++) ku_corregir(&c, (uint8_t *)bits, 1, v.v[i]);
    ku_reves muchos = {0};
    for (int i = 0; i < KU_INVERSIONES; i++) ku_marcar((uint8_t *)bits, 123, 122, &muchos);
    ku_marcar((uint8_t *)bits, 4972, 4971, &muchos);
    if (muchos.n != KU_INVERSIONES || muchos.v[muchos.n - 1].b != 4972) return 1;
    ku_corregir(&c, (uint8_t *)bits, 1, muchos.v[muchos.n - 1]);
    for (unsigned i = 0; i < WS; i++) {
        const unsigned dentro = (i >= 117 && i < 130 && i != 125) || i == 4971;
        if ((bits[i >> 6] >> (i & 63) & 1u) != dentro) return 1;
    }
    return 0;
}

/* Los dos lados comparten un vértice. Con pendientes iguales se anulan y con pendientes
 * consecutivas en doble precisión su orden es inequívoco, aunque sus abscisas redondeadas
 * coincidan en todas las subfilas de la banda. */
static int vertice(void) {
    kr_arista a = {.x0 = 8, .y0 = 0.125, .dx = 0.5, .u = 0, .v = 8};
    kr_arista b = a;
    b.v = 12;
    ku_tarea t = {0};
    kr_par p[2];
    kr_trozo tr = {.p = p};
    if (!ku_banda(&tr, &t, &a, &b, 0, 8, 256) || tr.n || t.sentido) return 1;
    b.dx = nextafter(a.dx, 1.0);
    if (!ku_banda(&tr, &t, &a, &b, 0, 8, 256) || tr.n != 1 || t.sentido != 1) return 1;
    if (ku_banda(&tr, &t, &b, &a, 0, 8, 256)) return 1;
    return 0;
}

/* Si se mezclan las orientaciones, se cruzan los dos lados o se pierde la monotonía, la
 * descomposición debe ceder a la rejilla de vueltas, sin llegar a pintar. */
static int orientaciones(void) {
    if (vertice()) return 1;
    /* La única subfila pasa por el vértice común. No aporta ningún corte. */
    const bp_pt punta[] = {{2, 0.125}, {4, 0.25}, {3, 0.25}};
    const bp_pt a[] = {{2, 0}, {2, H}, {3, H}, {3, 0}};
    const bp_pt b[] = {{3, 0}, {3, H}, {2, H}, {2, 0}};
    const bp_pt c[] = {{2, 0}, {3, H}, {2, H}, {3, 0}};
    const bp_pt d[] = {{2, 0}, {2, H}, {3, 1}, {4, H}, {4, 0}};
    kr_ctx ctx = {.w = W, .T = H * KR_NSUB, .ls = 8, .ctm = bp_mat_identity()};
    ku_tarea t = {0};
    kr_par p[16];
    kr_trozo tr = {.p = p};
    ku_vertice pila[5];
    int mapa[10];
    if (!ku_contorno(&ctx, &tr, &t, punta, 3, pila, mapa) || tr.n != 0 || t.sentido) return 1;
    if (!ku_contorno(&ctx, &tr, &t, a, 4, pila, mapa) || tr.n != 1) return 1;
    if (ku_contorno(&ctx, &tr, &t, b, 4, pila, mapa)) return 1;
    if (ku_contorno(&ctx, &tr, &t, c, 4, pila, mapa)) return 1;
    if (ku_contorno(&ctx, &tr, &t, d, 5, pila, mapa)) return 1;
    return 0;
}

/* Subtrayectos individuales y la misma geometría unida mediante recorridos de ida y vuelta.
 * Un lado de cada intervalo se divide a veces en dos, en filas distintas del otro lado. */
static void tiras(bp_path *p, int sentido, bool juntas) {
    for (int x = 1; x < W - 1; x++) {
        if (juntas) bp_path_move(p, (double)x, 0.0);
        for (int i = 0; i < 128; i++) {
            const double a = x + (double)(2 * i + (sentido < 0)) / 256.0, b = a + sentido / 256.0;
            if (juntas) bp_path_line(p, a, 0.0);
            else bp_path_move(p, a, 0.0);
            bp_path_line(p, a, H);
            bp_path_line(p, b, H);
            if (i % 3) bp_path_line(p, b, i % (H - 1) + 1);
            bp_path_line(p, b, 0.0);
            if (juntas) {
                bp_path_line(p, a, 0.0);
                bp_path_line(p, (double)x, 0.0);
            } else bp_path_close(p);
        }
        if (juntas) bp_path_close(p);
    }
}

static int comprobar(int sentido, bool juntas, int copias, int hilos) {
    float pix[W * H * 4];
    uint8_t clip[W * H];
    for (int i = 0; i < W * H * 4; i++) pix[i] = 1.0f;
    for (int i = 0; i < W * H; i++) clip[i] = i % 13 != 7;
    bp_surface s = {W, H, pix, false, NULL, 0.0f};
    bp_path p;
    bp_path_init(&p);
    for (int i = 0; i < 3 * copias; i++) tiras(&p, sentido, juntas);
    const bool hecho = kr_rellenar(&p, bp_mat_identity(), false, 0, 0, 0, 0.5f, BP_BM_NORMAL, clip, &s, hilos);
    bp_path_free(&p);
    if (!hecho) return 1;
    for (int i = 0; i < W * H; i++) {
        const float e = i % W > 0 && i % W < W - 1 && clip[i] ? 0.75f : 1.0f;
        for (int k = 0; k < 3; k++) if (pix[4 * i + k] != e) return 1;
        if (pix[4 * i + 3] != 1.0f) return 1;
    }
    return 0;
}
#endif

int main(void) {
#ifdef KRIPTA_KR_LS
    if (intervalos() || cruzados() || orientaciones()) {
        fprintf(stderr, "La unión de intervalos no coincide con sus muestras\n");
        return 1;
    }
    for (int signo = -1; signo <= 1; signo += 2)
        for (int j = 0; j < 2; j++)
            for (int r = 1; r <= 3; r += 2)
                if (comprobar(signo, j != 0, r, r == 1 ? 1 : 8)) {
                    fprintf(stderr, "Cobertura incorrecta (signo %d, juntas %d, copias %d)\n", signo, j, r);
                    return 1;
                }
#endif
    return 0;
}
