/* SPDX-License-Identifier: AGPL-3.0-only */
/* Unión no nula y coberturas finas (ISO 32000-1, 8.5.3.3). Cada píxel interior contiene
 * 128 tiras de 1/256 px, repetidas bajo un único relleno al 50 % de opacidad. Las tiras
 * ocupan media celda: su contribución es 1/4 aunque se repitan. Un haz de tiras mucho más finas
 * que una subcolumna, oblicuas y casi horizontales, se compara con el área que cubre. */
#include "dibujo/bp_rast.c"
#include "nivel.h"

#ifdef KRIPTA_KR_LS
enum { W = 19, H = 11, NSUB = KU_NSUB_MIN };
static const double PASO = 1.0 / NSUB, CUPO = 8589934592.0;

/* Un intervalo de bits inicia y acaba en cualquier posición de la palabra, también cuando
 * se solapa con una marca anterior o falta espacio para otra palabra completa al final. */
static atomic_int apartadas;
static int intervalos(void) {
    for (unsigned a = 0; a < 128; a++) {
        for (unsigned b = a; b <= 320; b++) {
            uint64_t bits[6] = {0};
            ku_marcar((uint8_t *)bits, 70, 77);
            ku_marcar((uint8_t *)bits, a, b);
            ku_marcar((uint8_t *)bits, b, a > 0 ? a - 1 : 0);    /* invertido: vacío */
            for (unsigned i = 0; i < 384; i++) {
                const unsigned dentro = (i >= 70 && i < 77) || (i >= a && i < b);
                if ((bits[i >> 6] >> (i & 63) & 1u) != dentro) return 1;
            }
        }
    }
    return 0;
}

/* Los dos lados comparten un vértice. Con pendientes iguales, o que solo difieren en el redondeo, la banda no
 * cuenta en ningún sentido. Con pendientes distintas su orden es inequívoco. */
static int vertice(void) {
    kr_arista a = {.x0 = 8, .y0 = 0.5 * PASO, .dx = 0.5, .u = 0, .v = 8};
    kr_arista b = a;
    b.v = 12;
    ku_tarea t = {.resto.total = &apartadas, .gordos.total = &apartadas};
    kr_par p[2];
    kr_trozo tr = {.p = p};
    const kr_ctx c = {.w = W, .T = H * NSUB, .ls = 8, .ws = W << 8, .nsub = NSUB, .paso = PASO};
    if (!ku_banda(&c, &tr, &t, &a, &b, 0, 8) || tr.n || t.sentido) return 1;
    b.dx = nextafter(a.dx, 1.0);
    if (!ku_banda(&c, &tr, &t, &a, &b, 0, 8) || !ku_banda(&c, &tr, &t, &b, &a, 0, 8) || tr.n || t.sentido) return 1;
    b.dx = a.dx + 1e-3;
    if (!ku_banda(&c, &tr, &t, &a, &b, 0, 8) || tr.n != 1 || t.sentido != 1) return 1;
    if (ku_banda(&c, &tr, &t, &b, &a, 0, 8)) return 1;
    return 0;
}

/* Si se mezclan las orientaciones, se cruzan los dos lados o se pierde la monotonía, el lazo
 * no da bandas: se aparta entero (kripta_relleno_resto.inc). */
static int orientaciones(void) {
    if (vertice()) return 1;
    /* La única subfila pasa por el vértice común. No aporta ningún corte. */
    const bp_pt punta[] = {{2, 0.5 * PASO}, {4, PASO}, {3, PASO}};
    const bp_pt a[] = {{2, 0}, {2, H}, {3, H}, {3, 0}};
    const bp_pt b[] = {{3, 0}, {3, H}, {2, H}, {2, 0}};
    const bp_pt c[] = {{2, 0}, {3, H}, {2, H}, {3, 0}};
    const bp_pt d[] = {{2, 0}, {2, H}, {3, 1}, {4, H}, {4, 0}};
    kr_ctx ctx = {.w = W, .T = H * NSUB, .ls = 8, .ws = W << 8, .ctm = bp_mat_identity(), .nsub = NSUB, .paso = PASO};
    ku_tarea t = {.resto.total = &apartadas, .gordos.total = &apartadas};
    kr_par p[16];
    kr_trozo tr = {.p = p};
    ku_vertice pila[5];
    int mapa[10];
    if (!ku_contorno(&ctx, &tr, &t, punta, 3, pila, mapa) || tr.n != 0 || t.sentido) return 1;
    if (!ku_contorno(&ctx, &tr, &t, a, 4, pila, mapa) || tr.n != 1 || t.resto.n) return 1;
    int antes = 0;
    if (!ku_contorno(&ctx, &tr, &t, b, 4, pila, mapa) || tr.n != 1 || t.resto.n <= antes) return 1;
    antes = t.resto.n;
    if (!ku_contorno(&ctx, &tr, &t, c, 4, pila, mapa) || tr.n != 1 || t.resto.n <= antes) return 1;
    antes = t.resto.n;
    if (!ku_contorno(&ctx, &tr, &t, d, 5, pila, mapa) || tr.n != 1 || t.resto.n <= antes) return 1;
    antes = t.resto.n;
    free(t.resto.e);
    free(t.gordos.e);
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

static int comprobar(int sentido, bool juntas, int copias, int nsub, int hilos) {
    float pix[W * H * 4];
    uint8_t clip[W * H];
    for (int i = 0; i < W * H * 4; i++) pix[i] = 1.0f;
    for (int i = 0; i < W * H; i++) clip[i] = i % 13 != 7;
    bp_surface s = {W, H, pix, false, NULL, 0.0f};
    bp_path p;
    bp_path_init(&p);
    for (int i = 0; i < 3 * copias; i++) tiras(&p, sentido, juntas);
    const bool hecho = kr_rellenar(&p, bp_mat_identity(), false, 0, 0, 0, 0.5f, BP_BM_NORMAL, clip, &s, nsub, hilos);
    bp_path_free(&p);
    if (!hecho) return 1;
    for (int i = 0; i < W * H; i++) {
        const float e = i % W > 0 && i % W < W - 1 && clip[i] ? 0.75f : 1.0f;
        for (int k = 0; k < 3; k++) if (pix[4 * i + k] != e) return 1;
        if (pix[4 * i + 3] != 1.0f) return 1;
    }
    return 0;
}

/* Área del trozo del convexo p (n vértices, como mucho 4) que cae en el píxel (x, y). */
static double area_en(const bp_pt *p, int n, int x, int y) {
    bp_pt a[8], b[8];
    memcpy(a, p, (size_t)n * sizeof(*a));
    for (int l = 0; l < 4; l++) {
        const double lim = l == 0 ? x : l == 1 ? x + 1 : l == 2 ? y : y + 1, s = l % 2 ? -1 : 1;
        int m = 0;
        for (int i = 0; i < n; i++) {
            const bp_pt u = a[i], v = a[(i + 1) % n];
            const double du = s * ((l < 2 ? u.x : u.y) - lim), dv = s * ((l < 2 ? v.x : v.y) - lim);
            if (du >= 0) b[m++] = u;
            if ((du < 0) != (dv < 0)) {
                const double t = du / (du - dv);
                b[m++] = (bp_pt){u.x + t * (v.x - u.x), u.y + t * (v.y - u.y)};
            }
        }
        memcpy(a, b, (size_t)m * sizeof(*a));
        n = m;
    }
    double s = 0;
    for (int i = 0; i < n; i++) s += a[i].x * a[(i + 1) % n].y - a[(i + 1) % n].x * a[i].y;
    return 0.5 * fabs(s);
}

/* Tiras paralelas que no se tocan, con huecos y anchos irregulares: la unión cubre la suma de sus
 * áreas. La primera sale de (h[0], h[1]), cada una avanza (h[2], h[3]) y se reparten por (h[4], h[5]). */
static bool haz(const double h[6], double *medio, double *mayor) {
    static float pix[W * H * 4];
    static double area[W * H];
    enum { TIRAS = 6000 };
    bp_path p;
    bp_path_init(&p);
    memset(area, 0, sizeof(area));
    for (int i = 0; i < W * H * 4; i++) pix[i] = 1.0f;
    unsigned azar = 20261223;
    for (int i = 0; i < TIRAS; i++) {
        azar = azar * 1664525u + 1013904223u;
        const double t = (i + 0.4 * (azar >> 8) / 16777216.0) / TIRAS, g = (0.2 + 0.35 * (azar >> 20) / 4096.0) / TIRAS;
        const double x = h[0] + t * h[4], y = h[1] + t * h[5], a = g * h[4], b = g * h[5];
        const bp_pt q[4] = {{x, y}, {x + h[2], y + h[3]}, {x + h[2] + a, y + h[3] + b}, {x + a, y + b}};
        bp_path_move(&p, q[0].x, q[0].y);
        for (int k = 1; k < 4; k++) bp_path_line(&p, q[k].x, q[k].y);
        bp_path_close(&p);
        double x0 = q[0].x, x1 = x0, y0 = q[0].y, y1 = y0;
        for (int k = 1; k < 4; k++) {
            x0 = fmin(x0, q[k].x); x1 = fmax(x1, q[k].x);
            y0 = fmin(y0, q[k].y); y1 = fmax(y1, q[k].y);
        }
        for (int v = y0 > 0 ? (int)y0 : 0; v < H && v < y1; v++)
            for (int u = x0 > 0 ? (int)x0 : 0; u < W && u < x1; u++) area[v * W + u] += area_en(q, 4, u, v);
    }
    bp_surface s = {W, H, pix, false, NULL, 0.0f};
    const kr_ctx c = {.surf = &s, .a = 1.0f, .bm = BP_BM_NORMAL, .path = &p, .ctm = bp_mat_identity(), .w = W, .nsub = KU_NSUB_MAX};
    const bool hecho = ku_barrer(c, H, 4 * TIRAS, 2, 0, H);
    bp_path_free(&p);
    *medio = *mayor = 0;
    for (int i = 0; i < W * H; i++) {
        const double e = fabs(1.0 - pix[4 * i] - area[i]);
        *medio += e / (W * H);
        if (e > *mayor) *mayor = e;
    }
    return hecho;
}

/* Las líneas por fila se eligen con el trazado y la página enteros: ni la traslación de una ventana ni los hilos las cambian. Son las de
 * siempre si el trazado no es bastante denso o si el trabajo no cabe en el cupo, que baja lo que gasta cada uno. */
static int lineas(void) {
    enum { N = 9000 };
    bp_path p, cajas, curva;
    bp_path_init(&p);
    bp_path_init(&cajas);
    bp_path_init(&curva);
    for (int i = 0; i < N; i++) {
        const double x = 1e-3 * i;
        bp_path_move(&p, x, 0);
        bp_path_line(&p, x + 0.5, 1);
        bp_path_line(&p, x + 0.501, 1);
        bp_path_close(&p);
        bp_path_rect(&cajas, x, 0, 1e-4, 1);
    }
    int mal = 0, antes = KU_NSUB_MAX;
    for (double e = 1; e < 1e7; e *= 1.7) {                /* cada vez mayor: nunca sube */
        bp_mat m = {e, 0.1 * e, -0.2 * e, e, 0, 0};
        double cupo = CUPO, otro = CUPO;
        const int n = ku_lineas(&p, m, 0, e, &cupo, 1);
        m.f = 1024;
        mal |= ku_lineas(&p, m, 1024, 1024 + e, &otro, 8) != n || fabs(cupo - otro) > 1e-6 * CUPO;
        mal |= n > antes || (n ? !(cupo < CUPO) : cupo != CUPO) || (e == 1 && n != KU_NSUB_MAX);
        antes = n;
    }
    double cupo = CUPO;
    const bp_mat uno = bp_mat_identity();
    mal |= antes != 0 || bp_rast_lineas(&p, uno, true, 0, 1, 1) != 0;
    mal |= ku_lineas(&p, uno, 0, 2.3, &cupo, 1) != 0 || ku_lineas(&p, uno, 0, 0, &cupo, 1) != 0; /* 9000 agujas de una fila en 2,3 */
    mal |= ku_lineas(&cajas, uno, 0, 1, &cupo, 1) != 0 || cupo != CUPO;                          /* solo rectángulos */
    cajas.faltan_cajas = 3 * N;                                                                   /* los que no se ven cuentan */
    cajas.cajas_alto = 2.0 * 3 * N;
    bp_path_move(&cajas, 0, 0);
    for (int i = 1; i <= KU_SUELTOS; i++) bp_path_line(&cajas, 0.01 * i, i & 1);
    bp_path_close(&cajas);
    mal |= ku_lineas(&cajas, uno, 0, 3, &cupo, 1) != KU_NSUB_MAX;
    cupo = 0.5 * 2 * N * (KU_NSUB_MAX / 2) * 1.01;                                                /* cabe la mitad, y después nada */
    mal |= ku_lineas(&p, uno, 0, 1, &cupo, 1) != KU_NSUB_MAX / 2 || !(cupo >= 0) || ku_lineas(&p, uno, 0, 1, &cupo, 1) != 0;
    cupo = CUPO;
    for (int i = 0; i < N; i++) {
        bp_path_move(&curva, 1e-3 * i, 0);
        bp_path_cubic(&curva, 1e-3 * i, 0.3, 1e-3 * i, 0.6, 1e-3 * i + 0.5, 1, 0.1, NULL);
        bp_path_close(&curva);
    }
    mal |= ku_lineas(&curva, uno, 0, 1, &cupo, 1) != KU_NSUB_MAX;                                /* con curvas */
    /* Que suben y bajen en la página, vistas enteras o desde un lado, donde quedan en su cuerda: cuestan lo mismo. */
    double gasto[2];
    for (int k = 0; k < 2; k++) {
        const bp_vista v = {.ctm = uno, .x0 = k ? 900 : -999, .y0 = -999, .x1 = 999, .y1 = 999, .fila0 = 0, .fila1 = 20};
        bp_path_reset(&curva);
        for (int i = 0; i < N; i++) {
            const double x = 1e-3 * i;
            bp_path_move(&curva, x, 3);
            bp_path_cubic(&curva, x + 5, 90, x + 9, -70, x + 14, 15, 0.1, &v);
            bp_path_cubic(&curva, x + 9.1, -70, x + 5.1, 90, x, 3, 0.1, &v);
            bp_path_close(&curva);
        }
        gasto[k] = 1e12;
        mal |= ku_lineas(&curva, uno, 0, 20, &gasto[k], 1) != KU_NSUB_MAX;
        gasto[k] = 1e12 - gasto[k];
    }
    if (fabs(gasto[0] - gasto[1]) > 1e-3 * gasto[0]) {
        fprintf(stderr, "Con curvas que no se ven, el gasto cambia: %.0f y %.0f\n", gasto[0], gasto[1]);
        mal = 1;
    }
    bp_path_free(&p);
    bp_path_free(&cajas);
    bp_path_free(&curva);
    return mal;
}

/* La mayor diferencia, en niveles, entre una página de tiras dibujada entera y por ventanas. Unas son verticales y tan
 * finas que la rejilla de vueltas no las ve: caen entre los centros de sus subcolumnas. Otras cruzan varias ventanas. Con
 * modo 1 hay además tiras anchas y con modo 2 una del revés, que se salen por la izquierda: lo que se elige por ellas ha
 * de valer también donde no se ven. Con modo 3 las anchas están a la derecha, y a las ventanas de la izquierda el trazado
 * les llega sin ellas. La ventana lleva el error de redondeo de una traslación. */
static double ventanas(int modo, int nsub) {
    enum { L = 64, N = 4, V = L / N, FINAS = 256 * L, CRUZADAS = 1500 };
    static float todo[L * L * 4], pix[V * V * 4];
    bp_path p, izq;
    bp_path_init(&p);
    bp_path_init(&izq);
    unsigned azar = 20261223;
    for (int i = 0; i < FINAS + CRUZADAS + (modo == 1 ? 1500 : modo == 2 ? 1 : modo == 3 ? 64 : 0); i++) {
        double q[3];
        for (int k = 0; k < 3; k++) {
            azar = azar * 1664525u + 1013904223u;
            q[k] = (azar >> 8) / 16777216.0;
        }
        double x = (i + 0.55) / 256, z = x, g = 0.3 / 256;
        if (i >= FINAS + CRUZADAS) {
            x = z = modo == 1 ? 6 * q[0] - 9 : -1;
            g = modo == 1 ? 5 + q[1] : -0.5;
            if (modo == 3) { x = z = L - 20 + 10 * q[0]; g = 5; }
        } else if (i >= FINAS) {
            x = q[0] * (L - 1);
            z = q[1] * (L - 1);
            g = 0.01 * q[2];
        }
        for (int k = 0; k < (i < FINAS + CRUZADAS ? 2 : 1); k++) {
            bp_path *d = k ? &izq : &p;
            bp_path_move(d, x, -3);
            bp_path_line(d, x + g, -3);
            bp_path_line(d, z + g, L + 3);
            bp_path_line(d, z, L + 3);
            bp_path_close(d);
        }
    }
    for (int i = 0; i < L * L * 4; i++) todo[i] = 1.0f;
    bp_surface s = {L, L, todo, false, NULL, 0.0f};
    bp_mat m = bp_mat_identity();
    bp_rast_fill_path_fino(&p, m, false, 0, 0, 0, 1.0f, BP_BM_NORMAL, NULL, &s, nsub, 4);
    double mayor = 0;
    for (int v = 0; v < N * N; v++) {
        const int x0 = v % N * V, y0 = v / N * V;
        for (int i = 0; i < V * V * 4; i++) pix[i] = 1.0f;
        s = (bp_surface){V, V, pix, false, NULL, 0.0f};
        m.e = -x0 + 3e-14 * v;
        m.f = -y0 - 3e-14 * v;
        bp_rast_fill_path_fino(modo == 3 && x0 < L / 2 ? &izq : &p, m, false, 0, 0, 0, 1.0f, BP_BM_NORMAL, NULL, &s, nsub, 4);
        for (int i = 0; i < V * V; i++) {
            const int j = (y0 + i / V) * L + x0 + i % V;
            mayor = fmax(mayor, 255 * fabs(pix[4 * i] - todo[4 * j]));
        }
    }
    bp_path_free(&p);
    bp_path_free(&izq);
    return mayor;
}
static int por_x(const void *a, const void *b) {
    const double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}
/* Agujas por toda la página y, entre ellas, un anillo con el agujero al revés, una estrella que se corta a sí misma, una
 * letra con esquinas hacia dentro y una luna. La cuenta fina corta cada fila por SUB subfilas y, en cada una, junta los
 * tramos con alguna vuelta de todos los lados. suelto: hay además un agujero fuera de las figuras, que resta vueltas a las
 * agujas que toca, y no se puede unir: no ha de pintar nada. */
typedef struct lado { double x0, y0, x1, y1; } lado;
static int con_figuras(bool suelto, double *error) {
    enum { L = 64, AGUJAS = 12000, SUB = 64, LADOS = 3 * AGUJAS + 400 };
    static lado lados[LADOS];
    static double fina[L * L];
    static struct { double x; int d; } v[LADOS];
    static float pix[2][L * L * 4];
    static const double letra[][2] = {{0, 0}, {3, 0}, {3, 1}, {1, 1}, {1, 2}, {3, 2}, {3, 3}, {1, 3}, {1, 4}, {3, 4}, {3, 5}, {0, 5}};
    bp_path p;
    bp_path_init(&p);
    int n = 0;
    unsigned azar = 7;
    for (int f = 0; f < AGUJAS + 5 + suelto; f++) {
        double q[64][2];
        int m = 0;
        if (f < AGUJAS) {
            double z[4];
            for (int k = 0; k < 4; k++) {
                azar = azar * 1664525u + 1013904223u;
                z[k] = (azar >> 8) / 16777216.0;
            }
            const double c = cos(6.283185307179586 * z[0]), s = sin(6.283185307179586 * z[0]), a = 0.0005 + 0.001 * z[3];
            const double x = z[1] * L, y = z[2] * L;
            const double t[3][2] = {{x - 12 * c + a * s, y - 12 * s - a * c}, {x + 12 * c, y + 12 * s}, {x - 12 * c - a * s, y - 12 * s + a * c}};
            for (; m < 3; m++) { q[m][0] = t[m][0]; q[m][1] = t[m][1]; }
        } else if (f < AGUJAS + 2) {                        /* el anillo y su agujero */
            for (; m < 48; m++) {
                const double a = (f == AGUJAS ? m : -m) * 6.283185307179586 / 48, r = f == AGUJAS ? 13.3 : 7.1;
                q[m][0] = 17.2 + r * cos(a);
                q[m][1] = 16.9 + r * sin(a);
            }
        } else if (f == AGUJAS + 2) {                       /* la estrella: el centro da dos vueltas */
            for (; m < 5; m++) {
                q[m][0] = 47.3 + 13 * cos(m * 2.5132741228718345 + 0.3);
                q[m][1] = 16.2 + 13 * sin(m * 2.5132741228718345 + 0.3);
            }
        } else if (f == AGUJAS + 3) {
            for (; m < 12; m++) {
                const double x = 5 * letra[m][0], y = 5 * letra[m][1];
                q[m][0] = 8 + 0.96 * x - 0.28 * y;
                q[m][1] = 35 + 0.28 * x + 0.96 * y;
            }
        } else if (f == AGUJAS + 4) {                       /* la luna: cóncava por un lado */
            for (; m < 40; m++) {
                const double a = (m < 20 ? m : 40 - m) * 0.15 - 1.5;
                q[m][0] = 42 + (m < 20 ? 14 : 8) * cos(a);
                q[m][1] = 48 + 13 * sin(a);
            }
        } else {
            const double t[4][2] = {{28, 28}, {28, 36}, {36, 36}, {36, 28}};
            for (; m < 4; m++) { q[m][0] = t[m][0]; q[m][1] = t[m][1]; }
        }
        for (int k = 0; k < m; k++) {
            const int g = k + 1 == m ? 0 : k + 1;
            if (k) bp_path_line(&p, q[k][0], q[k][1]);
            else bp_path_move(&p, q[k][0], q[k][1]);
            lados[n++] = (lado){q[k][0], q[k][1], q[g][0], q[g][1]};
        }
        bp_path_close(&p);
    }
    memset(fina, 0, sizeof(fina));
    for (int t = 0; !suelto && t < L * SUB; t++) {
        const double y = (t + 0.5) / SUB;
        int m = 0, vueltas = 0;
        for (int i = 0; i < n; i++) {
            const lado *e = &lados[i];
            if ((e->y0 > y) == (e->y1 > y)) continue;
            v[m].x = e->x0 + (y - e->y0) * (e->x1 - e->x0) / (e->y1 - e->y0);
            v[m++].d = e->y1 > e->y0 ? 1 : -1;
        }
        qsort(v, (size_t)m, sizeof(v[0]), por_x);
        for (int i = 0; i + 1 < m; i++) {
            vueltas += v[i].d;
            const double b = fmin(v[i + 1].x, L);
            if (vueltas) for (double a = fmax(v[i].x, 0); a < b; a = floor(a) + 1) fina[t / SUB * L + (int)a] += (fmin(b, floor(a) + 1) - a) / SUB;
        }
    }
    bool hecho[2];
    for (int k = 0; k < 2; k++) {                           /* con uno y con ocho hilos */
        for (int i = 0; i < L * L * 4; i++) pix[k][i] = 1.0f;
        bp_surface s = {L, L, pix[k], false, NULL, 0.0f};
        const kr_ctx c = {.surf = &s, .a = 1.0f, .bm = BP_BM_NORMAL, .path = &p, .ctm = bp_mat_identity(), .w = L, .nsub = KU_NSUB_MAX};
        hecho[k] = ku_barrer(c, L, n, k ? 8 : 1, 0, L);
    }
    bp_path_free(&p);
    if (suelto) {
        for (int k = 0; k < 2; k++)
            for (int i = 0; i < L * L * 4; i++) if (hecho[k] || pix[k][i] != 1.0f) return 1;
        return 0;
    }
    if (!hecho[0] || !hecho[1] || memcmp(pix[0], pix[1], sizeof(pix[0]))) return 1;
    error[0] = error[1] = 0;
    for (int i = 0; i < L * L; i++) {
        const double e = fabs(1.0 - pix[0][4 * i] - fina[i]);
        error[0] += e / (L * L);
        error[1] = fmax(error[1], e);
    }
    return 0;
}
#endif

int main(void) {
#ifdef KRIPTA_KR_LS
    if (lineas()) {
        fprintf(stderr, "Las líneas por fila de la unión no se eligen como deben\n");
        return 1;
    }
    if (intervalos() || orientaciones()) {
        fprintf(stderr, "La unión de intervalos no coincide con sus muestras\n");
        return 1;
    }
    for (int signo = -1; signo <= 1; signo += 2)
        for (int j = 0; j < 2; j++)
            for (int r = 1; r <= 3; r += 2)
                if (comprobar(signo, j != 0, r, r == 1 ? KU_NSUB_MIN : KU_NSUB_MAX, r == 1 ? 1 : 8)) {
                    fprintf(stderr, "Cobertura incorrecta (signo %d, juntas %d, copias %d)\n", signo, j, r);
                    return 1;
                }
    for (int i = 0; i < 7; i++) {                            /* el modo 3, solo con todas: con las de siempre no se cumple */
        const int modo = i % 4, nsub = i < 4 ? KU_NSUB_MAX : KU_NSUB_MIN;
        const double d = ventanas(modo, nsub);
        if (d > 1.0) {
            fprintf(stderr, "Página entera y ventanas (modo %d, %d subfilas): %.2f niveles\n", modo, nsub, d);
            return 1;
        }
    }
    double e[2];
    if (con_figuras(true, e) || con_figuras(false, e) || e[0] > 0.0007 || e[1] > 0.006) {
        fprintf(stderr, "Las figuras entre las agujas no se unen como deben: %.5f %.5f\n", e[0], e[1]);
        return 1;
    }
    const double haces[][6] = {{0.5, -1, 3.7, H + 2, W - 5, 0}, {9.5, -1, -9.1, H + 2, W - 10, 0}, {0, -1, W, 1.3, 0, H}};
    for (int i = 0; i < 3; i++) {
        double medio, mayor;
        const bool hecho = haz(haces[i], &medio, &mayor);
        if (!hecho || medio > 0.002 || mayor > 0.012) {
            fprintf(stderr, "Haz %d: error medio %.5f, máximo %.5f\n", i, medio, mayor);
            return 1;
        }
    }
#endif
    return 0;
}
