/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de lo que se guarda de cada letra aplanada para no volver a mirar sus puntos (src/fuentes/kripta_fuentes.c). Incluye ese
 * fichero. Con letras al azar, con huecos, contornos sueltos, planos y del revés, puestas en cadenas:
 *  1. kf_poner deja el mismo trayecto, bit a bit, que bp_path_move, bp_path_line y bp_path_close.
 *  2. Lo que se cobra con el resumen (la parte entera del coste) es lo que sale de recorrer la cadena, también con cadenas de
 *     rectángulos cuyo coste es casi un entero y con letras que acaban en un punto suelto.
 *  3. Si el resumen dice que lo que gira al revés son huecos, contorno a contorno no sale otra cosa.
 *  4. Tampoco con letras de dos contornos de igual área y sentidos contrarios, uno en la caja del otro: el signo del conjunto lo da el
 *     redondeo de cada posición.
 * Sale con 0 si todo va bien. */
#include "fuentes/kripta_fuentes.c"

#include <stdio.h>

static uint32_t semilla = 2463534242u;
static uint32_t azar(void) {
    semilla ^= semilla << 13;
    semilla ^= semilla >> 17;
    semilla ^= semilla << 5;
    return semilla;
}
static double en(double a, double b) { return a + (b - a) * (double)azar() / 4294967296.0; }

/* Un contorno de n lados alrededor de (cx, cy); con giro -1, en sentido contrario. */
static void contorno(bp_path *p, double cx, double cy, double r, int n, int giro, bool cierra) {
    for (int i = 0; i < n; i++) {
        const double a = giro * 6.283185307179586 * (i + en(-0.3, 0.3)) / n, l = r * en(0.8, 1.0);
        if (i) bp_path_line(p, cx + l * cos(a), cy + l * sin(a));
        else bp_path_move(p, cx + l * cos(a), cy + l * sin(a));
    }
    if (cierra) bp_path_close(p);
}

/* La letra con los contornos de p. */
static kf_plano *plano_de(const bp_path *p) {
    kf_plano *e = (kf_plano *)calloc(1, sizeof(*e) + (size_t)p->pt_len * sizeof(bp_pt) + (size_t)p->sub_len * sizeof(uint32_t));
    if (!e) exit(2);
    e->n_pts = p->pt_len;
    e->n_subs = p->sub_len;
    e->pts = (bp_pt *)(e + 1);
    e->subs = (uint32_t *)(e->pts + p->pt_len);
    memcpy(e->pts, p->pts, (size_t)p->pt_len * sizeof(bp_pt));
    for (int i = 0; i < p->sub_len; i++) e->subs[i] = p->subs[i].count_closed;
    e->res = kf_resumen_de(p);
    return e;
}

/* Una letra: contornos con hueco o sin él; a veces, uno plano, un punto suelto o uno del revés que no está en ninguno. */
static kf_plano *letra(void) {
    bp_path p;
    bp_path_init(&p);
    const int n = 1 + (int)(azar() % 3u), giro = azar() % 4u ? 1 : -1;
    for (int i = 0; i < n; i++) {
        const double x = en(0.0, 8.0), y = en(-3.0, 9.0), r = en(1.0, 4.0);
        contorno(&p, x, y, r, 3 + (int)(azar() % 40u), giro, azar() % 8u != 0);
        if (azar() % 2u) contorno(&p, x, y, 0.3 * r, 3 + (int)(azar() % 9u), -giro, true);
        if (azar() % 16u == 0) contorno(&p, x + 3.0, y, r, 5, -giro, true);
        if (azar() % 16u == 0) {
            bp_path_move(&p, x, y);
            bp_path_line(&p, x + r, y + r);
            bp_path_line(&p, x, y);
        }
    }
    if (azar() % 8u == 0) bp_path_move(&p, en(0.0, 9.0), en(0.0, 9.0));
    kf_plano *const e = plano_de(&p);
    bp_path_free(&p);
    return e;
}

static void poner_despacio(const kf_plano *e, double tx, double ty, bp_path *p) {
    const bp_pt *q = e->pts;
    for (int s = 0; s < e->n_subs; s++) {
        const int n = (int)(e->subs[s] & 0x7FFFFFFFu);
        bp_path_move(p, q[0].x + tx, q[0].y + ty);
        for (int k = 1; k < n; k++) bp_path_line(p, q[k].x + tx, q[k].y + ty);
        if (e->subs[s] & BP_SUB_CLOSED_BIT) bp_path_close(p);
        q += n;
    }
}

/* ¿Hay algún contorno que gira al revés que el conjunto, que corta la caja de uno de los demás y que no está dentro de la de
 * ninguno? Mirando todos con todos. */
static bool del_reves(const bp_path *p) {
    double total = 0.0;

    bp_kf_resumen *c = (bp_kf_resumen *)calloc((size_t)p->sub_len + 1u, sizeof(*c));
    if (!c) exit(2);
    for (int s = 0; s < p->sub_len; s++) {
        const bp_pt *q = p->pts + p->subs[s].start;
        c[s] = kf_resumen_nada;
        for (int k = 0; k < BP_SUB_COUNT(&p->subs[s]); k++) {
            c[s].x0 = fmin(c[s].x0, q[k].x);
            c[s].y0 = fmin(c[s].y0, q[k].y);
            c[s].x1 = fmax(c[s].x1, q[k].x);
            c[s].y1 = fmax(c[s].y1, q[k].y);
            if (k) c[s].area += (q[k - 1].x - q[0].x) * (q[k].y - q[0].y) - (q[k].x - q[0].x) * (q[k - 1].y - q[0].y);
        }
        total += c[s].area;
    }
    bool hay = false;
    for (int s = 0; s < p->sub_len && !hay; s++) {
        bool hueco = false, pisa = false;
        if (c[s].area == 0.0 || (c[s].area > 0.0) == (total > 0.0)) continue;
        for (int j = 0; j < p->sub_len; j++) {
            if (c[j].area * c[s].area >= 0.0) continue;
            hueco = hueco || (c[s].x0 >= c[j].x0 && c[s].x1 <= c[j].x1 && c[s].y0 >= c[j].y0 && c[s].y1 <= c[j].y1);
            pisa = pisa || (c[s].x0 < c[j].x1 && c[s].x1 > c[j].x0 && c[s].y0 < c[j].y1 && c[s].y1 > c[j].y0);
        }
        hay = pisa && !hueco;
    }
    free(c);
    return hay;
}

/* Un rombo y un rectángulo de igual área, a escala: devuelve cuántas veces el resumen acierta sin mirar los puntos. */
static int iguales(int *mal, int *reves) {
    static const bp_pt q[8] = {{0, 500}, {500, 1000}, {1000, 500}, {500, 0}, {100, 125}, {900, 125}, {900, 750}, {100, 750}};
    int limpias = 0;
    for (int c = 0; c < 20000; c++) {
        const double k = en(1e-4, 0.5), ancho = azar() % 2u ? 1.0 : en(0.5, 1.5); /* con otro ancho, las áreas ya no son iguales */
        bp_path p, a;
        bp_path_init(&p);
        bp_path_init(&a);
        for (int i = 0; i < 8; i++) {
            const double x = k * (i < 4 ? q[i].x : 500.0 + ancho * (q[i].x - 500.0)), y = k * q[i].y;
            if (i % 4) bp_path_line(&p, x, y);
            else bp_path_move(&p, x, y);
            if (i % 4 == 3) bp_path_close(&p);
        }
        const bp_kf_resumen g = kf_resumen_de(&p);
        bp_kf_resumen r = kf_resumen_nada;
        const double lejos = azar() % 4u ? 600.0 : 1e9;
        for (int n = 1 + (int)(azar() % 4u); n > 0; n--) {
            const double tx = en(-lejos, lejos), ty = en(-lejos, lejos);
            for (int i = 0; i < 8; i++) {
                if (i % 4) bp_path_line(&a, p.pts[i].x + tx, p.pts[i].y + ty);
                else bp_path_move(&a, p.pts[i].x + tx, p.pts[i].y + ty);
                if (i % 4 == 3) bp_path_close(&a);
            }
            kf_resumir(&r, &g, tx, ty);
        }
        const bool limpia = bp_kf_solo_huecos(&r, &a), hay = del_reves(&a);
        limpias += limpia;
        *reves += hay;
        if (limpia && hay) {
            printf("dos contornos iguales, %d: hay uno del reves que no es un hueco\n", c);
            ++*mal;
        }
        bp_path_free(&p);
        bp_path_free(&a);
    }
    return limpias;
}

/* Cadenas de rectángulos de lados y posiciones con un decimal: su coste es casi un entero. Devuelve en cuántas lo es. */
static int casi_enteros(int *mal) {
    int casi = 0;
    for (int c = 0; c < 20000; c++) {
        bp_path p, a;
        bp_path_init(&p);
        bp_path_init(&a);
        const double an = 0.1 * (double)(10 + azar() % 90u), al = 0.1 * (double)(10 + azar() % 90u);
        bp_path_move(&p, 0.0, 0.0);
        bp_path_line(&p, an, 0.0);
        bp_path_line(&p, an, al);
        bp_path_line(&p, 0.0, al);
        bp_path_close(&p);
        kf_plano *const e = plano_de(&p);
        bp_kf_resumen r = kf_resumen_nada;
        const double x = 0.1 * (double)(azar() % 900u), y = 0.1 * (double)(1000u + azar() % 900u), paso = 0.1 * (double)(azar() % 200u);
        for (int k = 0, n = 1 + (int)(azar() % 3u); k < n; k++) {
            kf_poner(e, x + k * paso, y, &a);
            kf_resumir(&r, &e->res, x + k * paso, y);
        }
        const bp_mat m = {1.0, 0.0, 0.0, azar() % 2u ? -1.0 : 1.0, 0.0, 200.0};
        const double con = bp_kf_coste(m, &a, &r, 0.0, 600, 400), sin = bp_kf_coste(m, &a, NULL, 0.0, 600, 400);
        casi += fabs(sin - nearbyint(sin)) < 1e-9;
        if ((int64_t)con != (int64_t)sin) {
            printf("rectangulos, %d: se cobra %.12f y no %.12f\n", c, con, sin);
            ++*mal;
        }
        free(e);
        bp_path_free(&p);
        bp_path_free(&a);
    }
    return casi;
}

int main(void) {
    enum { LETRAS = 64, CADENAS = 20000, W = 600, H = 400 };
    kf_plano *l[LETRAS];
    int mal = 0, rapidos = 0, huecos = 0, reves = 0;
    for (int i = 0; i < LETRAS; i++) l[i] = letra();
    for (int c = 0; c < CADENAS && mal < 10; c++) {
        bp_path a, b;
        bp_path_init(&a);
        bp_path_init(&b);
        bp_kf_resumen r = kf_resumen_nada;
        double x = en(-20.0, 500.0);
        const double y = en(-10.0, 400.0);
        for (int n = 1 + (int)(azar() % 30u); n > 0; n--, x += en(3.0, 12.0)) {
            const kf_plano *e = l[azar() % LETRAS];
            kf_poner(e, x, y, &a);
            poner_despacio(e, x, y, &b);
            kf_resumir(&r, &e->res, x, y);
        }
        if (a.pt_len != b.pt_len || a.sub_len != b.sub_len || a.cur_x != b.cur_x || a.cur_y != b.cur_y || a.has_cur != b.has_cur ||
            memcmp(a.pts, b.pts, (size_t)a.pt_len * sizeof(bp_pt)) || memcmp(a.subs, b.subs, (size_t)a.sub_len * sizeof(bp_subpath))) {
            printf("cadena %d: kf_poner no deja el mismo trayecto\n", c);
            mal++;
        }
        const bp_mat m = {en(0.5, 1.5), 0.0, 0.0, azar() % 2u ? -1.0 : 1.0, en(-30.0, 30.0), en(-30.0, 430.0)};
        const double margen = azar() % 3u ? 0.0 : 1.5;
        const double con = bp_kf_coste(m, &a, &r, margen, W, H), sin = bp_kf_coste(m, &a, NULL, margen, W, H);
        if ((int64_t)con != (int64_t)sin) {
            printf("cadena %d: cuesta %.6f y no %.6f\n", c, con, sin);
            mal++;
        }
        rapidos += con == sin;
        const bool limpia = bp_kf_solo_huecos(&r, &a), hay = del_reves(&a);
        huecos += limpia;
        reves += hay;
        if (limpia && hay) {
            printf("cadena %d: hay un contorno del reves que no es un hueco\n", c);
            mal++;
        }
        bp_path_free(&a);
        bp_path_free(&b);
    }
    for (int i = 0; i < LETRAS; i++) free(l[i]);
    printf("%d cadenas: %d con el mismo coste, %d solo con huecos, %d con algo del reves\n", CADENAS, rapidos, huecos, reves);
    if (huecos < 100 || reves < 100) mal++;
    int volcados = 0;
    const int limpias = iguales(&mal, &volcados);
    printf("dos contornos iguales: %d solo con huecos, %d con algo del reves\n", limpias, volcados);
    if (limpias < 100 || volcados < 100) mal++;
    const int casi = casi_enteros(&mal);
    printf("rectangulos: %d de 20000 cuestan casi un entero\n", casi);
    if (casi < 100) mal++;
    return mal ? 1 : 0;
}
