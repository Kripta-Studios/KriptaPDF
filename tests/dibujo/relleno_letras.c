/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los rellenos de pocas aristas (src/dibujo/kripta_relleno_letras.inc y src/dibujo/kripta_relleno_turnos.inc). Incluye bp_rast.c. Sale con 0 si todo va bien.
 *  1. Trayectos al azar: letras seguidas y muy pegadas, formas grandes que se cruzan, puntos en rejilla (cortes en la misma x),
 *     fuera por los lados y por arriba; las dos reglas, con recorte y sin él, colores y modos: letras_barrer y alt_barrer (que tiene que
 *     acabar solo muchos de ellos) dejan los mismos bits que scanline_fill_worker con las aristas por filas, de una vez y por franjas.
 *  2. Con cientos de cortes desordenados por subfila, letras_barrer deja filas para scanline_fill_worker, y salen los mismos bits.
 *  3. Lo que pasa de los topes no pinta nada en letras_barrer, y scanline_fill_worker lo pinta igual.
 *  4. aristas_dentro da las mismas aristas, bit a bit, que el camino que recorta, con matrices giradas y figuras de más vértices que un
 *     bloque; y con un vértice fuera, o un NaN, no da ninguna. Tampoco da la que baja menos de 1e-12, aunque cruce una subfila.
 *  7. Con vértices en los mismos bordes de la página, o a su derecha, también salen los mismos bits.
 *  6. bp_ld_relleno_aristas, que las escribe en el sitio de los puntos, da las de build_clipped_edges_band.
 *  5. Una raya fina de lado a lado de una página ancha no cuesta mucho más que por letras_barrer.
 *  7. alt_barrer deja entero, y sin empezar, lo que no es para él: un enredo, letras que se pisan, un anillo fino. Una fila de letras o un
 *     anillo grueso los acaba.
 *  9. Un relleno directo a la salida de 8 bits, sobre un fondo liso, da los bytes que salen de convertir la superficie en float: con
 *     recorte y sin él, por franjas, con letras sueltas, pisadas y enredos; y no toca nada fuera de su caja, que con un recorte puede ser
 *     menor que el relleno. También si va a una parte de una salida más ancha.
 *  8. Un recorte, que no cuenta lo cubierto del todo, deja los píxeles que un relleno cubre a medias o más, y los demás a cero. */
#include "dibujo/bp_rast.c"

#include <stdio.h>
#include <time.h>

enum { W = 83, H = 61 };
static uint32_t semilla = 2463534242u;
static uint32_t azar(void) {
    semilla ^= semilla << 13;
    semilla ^= semilla >> 17;
    semilla ^= semilla << 5;
    return semilla;
}
static double en(double a, double b) { return a + (b - a) * (double)azar() / 4294967296.0; }
static float valor(void) { return (azar() & 3u) ? (float)en(0.0, 1.0) : (float)(azar() & 1u); }

static void poligono(bp_path *p, double cx, double cy, double rx, double ry, int n, bool rejilla) {
    for (int i = 0; i < n; i++) {
        double x = cx + en(-rx, rx), y = cy + en(-ry, ry);
        if (rejilla) {
            x = floor(2.0 * x) * 0.5;
            y = floor(4.0 * y) * 0.25;
        }
        if (i) bp_path_line(p, x, y);
        else bp_path_move(p, x, y);
    }
    bp_path_close(p);
}

static void pintar(const bp_path *p, int orden, bool eo, const uint8_t *rec, bp_surface *s, const float c[4], bp_blend_mode bm, int banda) {
    int ne = 0, y0 = 0, y1 = 0, *izq = NULL;
    bp_edge *e = build_clipped_edges_band(p, bp_mat_identity(), W, H, 0, H, &ne, &y0, &y1, &izq, orden);
    for (int y = y0; y < y1; y += banda) {
        scanline_fill_task t = {e, ne, izq, 0, eo, y, y + banda < y1 ? y + banda : y1, W, s, rec, NULL, c[0], c[1], c[2], c[3], bm,
                                orden == ARISTAS_LETRAS, false, NULL};
        scanline_fill_worker(&t);
    }
    free(e);
    free(izq);
}

/* El relleno de t por un solo camino; cuántas filas deja. */
static int por(int (*barrer)(const scanline_fill_task *), const bp_path *p, bool eo, const uint8_t *rec, bp_surface *s, const float c[4],
               bp_blend_mode bm) {
    int ne = 0, y0 = 0, y1 = 0, *izq = NULL;
    bp_edge *e = build_clipped_edges_band(p, bp_mat_identity(), W, H, 0, H, &ne, &y0, &y1, &izq, ARISTAS_LETRAS);
    const int faltan = y1 - barrer(&(scanline_fill_task){e, ne, izq, 0, eo, y0, y1, W, s, rec, NULL, c[0], c[1], c[2], c[3], bm, true, false, NULL});
    free(e);
    free(izq);
    return faltan;
}

/* 0 si las aristas de p salen iguales por aristas_dentro y por el camino que recorta (que se fuerza dejando fuera la última fila). */
static int aristas_distintas(const bp_path *p, bp_mat m, int *hechas) {
    bp_edge corto[1024];
    double y[2];
    int ne = 0, y0 = 0, y1 = 0, *izq = NULL;
    const int n = aristas_dentro(p, m, W, H, corto, y);
    bp_edge *largo = build_clipped_edges_band(p, m, W, H, 0, H - 1, &ne, &y0, &y1, &izq, ARISTAS_LETRAS);
    int mal = n < 0 || n != ne || izq != NULL;
    for (int i = 0; i < n && !mal; i++) {
        uint32_t u[4], v[4];
        memcpy(u, &corto[i], sizeof(u));
        memcpy(v, &largo[i], sizeof(v));
        /* en una arista vertical, el signo de la pendiente no cambia ningún corte */
        mal = u[0] != v[0] || u[1] != v[1] || u[2] != v[2] || (u[3] != v[3] && ((u[3] | v[3]) & 0x7fffffffu) != 0);
        *hechas += 1;
    }
    free(largo);
    free(izq);
    return mal;
}

/* 0 si el relleno guardado para el lienzo acaba con las aristas y las filas de siempre. */
static int guardado_distinto(const bp_path *p, bp_mat m, int *juntos, int *por_filas) {
    int ne = 0, y0 = 0, y1 = 0, a0 = 0, a1 = 0, x0, x1, *izq = NULL;
    bool nada = false;
    bp_ld_relleno *f = bp_ld_relleno_preparar(p, m, false, 0.0f, 0.0f, 0.0f, 1.0f, BP_BM_NORMAL, W, H, 8, &x0, &x1, &nada, NULL);
    if (!f) return 0;
    bp_edge *e = build_clipped_edges_band(p, m, W, H, 0, H, &ne, &y0, &y1, &izq, ARISTAS_LETRAS);
    *juntos += f->junto;
    bp_ld_relleno_aristas(f, &a0, &a1);
    int mal = f->ne != ne || (ne > 0 && (a0 != y0 || a1 != y1 || (f->trayecto && memcmp(f->edges, e, (size_t)ne * sizeof(*e)) != 0)));
    *por_filas += f->junto && ne > 0 && !f->trayecto; /* un enredo: las mismas aristas, en otro orden */
    /* y las mismas filas pintadas de una vez que por franjas de 1 a 9 */
    static float de_una[W * H * 4], franjas[W * H * 4];
    for (int i = 0; i < W * H * 4; i++) de_una[i] = franjas[i] = 1.0f;
    bp_surface su = {W, H, de_una, false, NULL, 0.0f}, sf = {W, H, franjas, false, NULL, 0.0f};
    scanline_fill_task t = {e, ne, izq, 0, false, y0, y1, W, &su, NULL, NULL, 0.0f, 0.0f, 0.0f, 1.0f, BP_BM_NORMAL, true, false, NULL};
    if (ne > 0 || izq) scanline_fill_worker(&t);
    for (int y = 0, alto = 1 + (int)(azar() % 9u); y < H; y += alto) bp_ld_relleno_filas(f, &sf, NULL, y, y + alto < H ? y + alto : H);
    mal |= memcmp(de_una, franjas, sizeof(de_una)) != 0;
    bp_ld_relleno_liberar(f);
    free(e);
    free(izq);
    return mal;
}

/* CPU de un camino con una raya de un píxel en diagonal, el mínimo de cinco. */
static double raya(int (*barrer)(const scanline_fill_task *), bp_surface *s) {
    double menos = 1e9;
    bp_path p;
    bp_path_init(&p);
    bp_path_move(&p, 10.0, 10.0);
    bp_path_line(&p, 11.0, 10.0);
    bp_path_line(&p, s->w - 10.0, s->h - 10.0);
    bp_path_line(&p, s->w - 11.0, s->h - 10.0);
    bp_path_close(&p);
    for (int i = 0; i < 5; i++) {
        int ne = 0, y0 = 0, y1 = 0, *izq = NULL;
        bp_edge *e = build_clipped_edges_band(&p, bp_mat_identity(), s->w, s->h, 0, s->h, &ne, &y0, &y1, &izq, ARISTAS_LETRAS);
        const scanline_fill_task t = {e, ne, izq, 0, false, y0, y1, s->w, s, NULL, NULL, 0.0f, 0.0f, 0.0f, 1.0f, BP_BM_NORMAL, true, false, NULL};
        const clock_t antes = clock();
        const int hasta = barrer(&t);
        const double ms = 1e3 * (double)(clock() - antes) / CLOCKS_PER_SEC;
        menos = hasta != y1 ? 1e9 : ms < menos ? ms : menos;
        free(e);
        free(izq);
    }
    bp_path_free(&p);
    return menos;
}

/* Como scanline_fill_worker hasta que hace falta el barrido general. */
static int los_dos(const scanline_fill_task *t) {
    scanline_fill_task u = *t;
    u.band_y0 = alt_barrer(t);
    return u.band_y0 < t->band_y1 ? letras_barrer(&u) : u.band_y0;
}

static void anillo(bp_path *p, double x, double y, double radio, int sentido) {
    for (int i = 0; i < 24; i++) {
        const double q = sentido * i * 0.2617993877991494;
        if (i) bp_path_line(p, x + radio * cos(q), y + radio * sin(q));
        else bp_path_move(p, x + radio, y);
    }
    bp_path_close(p);
}

/* Figuras en que alt_barrer hace algo distinto de lo que le toca: 1 si acaba, 0 si no empieza. */
static int mal_repartidos(void) {
    static const int toca[5] = {0, 0, 0, 1, 1};
    enum { L = 700 };
    int mal = 0;
    bp_surface s = {L, L, (float *)calloc((size_t)L * L * 4u, sizeof(float)), false, NULL, 0.0f};
    if (!s.rgba) return 5;
    for (int caso = 0; caso < 5; caso++) {
        bp_path p;
        bp_path_init(&p);
        if (caso == 0) poligono(&p, 0.5 * L, 0.5 * L, 0.45 * L, 0.45 * L, 300, false);
        for (int i = 0; caso == 1 && i < 300; i++) anillo(&p, en(30.0, L - 30.0), en(30.0, L - 30.0), 20.0, 1);
        for (int i = 0; caso == 3 && i < 20; i++) {
            anillo(&p, 25.0 + 33.0 * i, 0.5 * L + 0.3, 15.0, 1);
            anillo(&p, 25.0 + 33.0 * i, 0.5 * L + 0.3, 10.0, -1);
        }
        if (caso == 2 || caso == 4) {
            anillo(&p, 0.5 * L, 0.5 * L, 0.45 * L, 1);
            anillo(&p, 0.5 * L, 0.5 * L, caso == 2 ? 0.45 * L - 1.0 : 0.3 * L, -1);
        }
        int ne = 0, y0 = 0, y1 = 0, *izq = NULL;
        bp_edge *e = build_clipped_edges_band(&p, bp_mat_identity(), L, L, 0, L, &ne, &y0, &y1, &izq, ARISTAS_LETRAS);
        const scanline_fill_task t = {e, ne, izq, 0, false, y0, y1, L, &s, NULL, NULL, 0.0f, 0.0f, 0.0f, 1.0f, BP_BM_NORMAL, true, false, NULL};
        mal += y0 >= y1 || alt_barrer(&t) != (toca[caso] ? y1 : y0);
        free(e);
        free(izq);
        bp_path_free(&p);
    }
    free(s.rgba);
    return mal;
}

/* 1 si el recorte por p no deja lo mismo que manda la cobertura de su relleno, sobre una superficie vacía. */
static int recorte_distinto(const bp_path *p, bool eo, int *dentro) {
    static float f[W * H * 4];
    static uint8_t m[W * H], cob[W * H];
    static const float blanco[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    memset(f, 0, sizeof(f));
    memset(cob, 0, sizeof(cob));
    for (int i = 0; i < W * H; i++) m[i] = (uint8_t)(i % 7 ? 1 + i % 255 : 0);
    bp_surface s = {W, H, f, false, NULL, 0.0f};
    pintar(p, ARISTAS_FILAS, eo, NULL, &s, blanco, BP_BM_NORMAL, H);
    bp_rast_clip_path(p, bp_mat_identity(), eo, m, W, H, 1);
    bp_rast_cobertura(p, bp_mat_identity(), eo, cob, W, H, 1);
    int mal = 0;
    for (int i = 0; i < W * H; i++) {
        const bool medio = f[4 * i + 3] >= 0.5f; /* la opacidad, sobre nada, es la cobertura */
        *dentro += medio;
        mal |= m[i] != (medio && i % 7 ? 1 + i % 255 : 0) || (cob[i] > 127) != medio;
    }
    return mal;
}

/* 1 si el relleno de p directo a 8 bits no da lo mismo que en float y convertido. En hechos, si admite ir directo. */
static int directo_distinto(const bp_path *p, bool eo, const uint8_t *rec, const float fondo[4], const float c[4], int *hechos) {
    static float f[W * H * 4], t[W * H * 4];
    enum { DX = 5, DY = 3, W2 = W + 11 };
    static uint8_t bien[W * H * 4], sale[W * H * 4], ancha[W2 * (H + DY) * 4];
    int x0, x1, y0 = 0, y1 = 0;
    bool nada = false;
    bp_ld_relleno *r = bp_ld_relleno_preparar(p, bp_mat_identity(), eo, c[0], c[1], c[2], c[3], BP_BM_NORMAL, W, H, 8, &x0, &x1, &nada, NULL);
    if (!r) return 0;
    bp_ld_relleno_aristas(r, &y0, &y1);
    if (!bp_ld_relleno_directo(r) || y0 >= y1) {
        bp_ld_relleno_liberar(r);
        return 0;
    }
    *hechos += 1;
    x0 = x0 > 0 ? x0 : 0;
    x1 = x1 < W ? x1 : W;
    int f0 = 0, f1 = H; /* las filas de la caja */
    static uint8_t corto[W * H];
    if (rec && (azar() & 1u)) { /* el recorte solo deja algo en un rectángulo */
        const int a = (int)(azar() % W), b = (int)(azar() % W), g = (int)(azar() % H), h = (int)(azar() % H);
        x0 = x0 > (a < b ? a : b) ? x0 : (a < b ? a : b);
        x1 = x1 < (a < b ? b : a) ? x1 : (a < b ? b : a);
        f0 = g < h ? g : h;
        f1 = g < h ? h : g;
        if (x0 >= x1 || f0 >= f1) { /* una caja vacía no se pinta */
            bp_ld_relleno_liberar(r);
            return 0;
        }
        for (int i = 0; i < W * H; i++) corto[i] = i % W >= x0 && i % W < x1 && i / W >= f0 && i / W < f1 ? rec[i] : 0;
        rec = corto;
    }
    for (int i = 0; i < W * H * 4; i++) {
        f[i] = fondo[i & 3];
        t[i] = 7.0f; /* la tesela trae cualquier cosa */
    }
    bp_surface sf = {W, H, f, false, NULL, 0.0f}, st = {W, H, t, false, NULL, 0.0f};
#define FUERA(i) ((i) / 4 % W < x0 || (i) / 4 % W >= x1 || (i) / 4 / W < f0 || (i) / 4 / W >= f1)
    for (int i = 0; i < W2 * (H + DY) * 4; i++) ancha[i] = (uint8_t)(i * 11);
    for (int y = f0; y < f1; y++) for (int i = x0 * 4; i < x1 * 4; i++) ancha[((y + DY) * W2 + DX) * 4 + i] = bp_canal8(fondo[i & 3]);
    for (int i = 0; i < W * H * 4; i++) sale[i] = FUERA(i) ? (uint8_t)(i * 7) : bp_canal8(f[i]); /* fuera ya hay otra cosa */
    for (int y = 0, alto = 1 + (int)(azar() % 16u); y < H; y += alto) {
        const int fin = y + alto < H ? y + alto : H;
        bp_ld_relleno_filas(r, &sf, rec, y, fin);
        bp_ld_relleno_filas8(r, &st, rec, sale, W, fondo, x0, x1, y > f0 ? y : f0, fin < f1 ? fin : f1);
        bp_ld_relleno_filas8(r, &st, rec, ancha + (DY * W2 + DX) * 4, W2, fondo, x0, x1, y > f0 ? y : f0, fin < f1 ? fin : f1);
    }
    for (int i = 0; i < W * H * 4; i++) bien[i] = FUERA(i) ? (uint8_t)(i * 7) : bp_canal8(f[i]);
    int mal = memcmp(bien, sale, sizeof(bien)) != 0;
    for (int i = 0; i < W2 * (H + DY) * 4; i++) {
        const int x = i / 4 % W2 - DX, y = i / 4 / W2 - DY;
        mal |= ancha[i] != (y >= f0 && y < f1 && x >= x0 && x < x1 ? bien[(y * W + x) * 4 + (i & 3)] : (uint8_t)(i * 11));
    }
    for (int i = 0; i < W * H * 4; i++) mal |= FUERA(i) && t[i] != 7.0f;
    bp_ld_relleno_liberar(r);
    return mal;
}

int main(void) {
    static float a[W * H * 4], b[W * H * 4], d[W * H * 4];
    int solos = 0;
    static uint8_t rec[W * H];
    bp_surface sa = {W, H, a, false, NULL, 0.0f}, sb = {W, H, b, false, NULL, 0.0f}, sd = {W, H, d, false, NULL, 0.0f};
    int malos = 0, tinta = 0, medios = 0;
    for (int n = 0; n < 30000; n++) {
        bp_path p;
        bp_path_init(&p);
        const bool rejilla = (n % 5) == 0;
        const int k = 1 + (int)(azar() % 14u);
        const double alto = en(1.0, 30.0), y = en(-10.0, H + 10.0);
        for (int i = 0; i < k; i++) {
            if (n & 1) poligono(&p, -5.0 + 7.0 * i + en(0.0, 3.0), y, 4.0, 0.5 * alto, 3 + (int)(azar() % 12u), rejilla);
            else poligono(&p, en(-20.0, W + 20.0), en(-20.0, H + 20.0), en(0.1, 60.0), en(0.1, 60.0), 3 + (int)(azar() % 6u), rejilla);
        }
        for (int i = 0; i < W * H * 4; i++) a[i] = b[i] = (n % 3) ? 1.0f : valor();
        for (int i = 0; i < W * H; i++) rec[i] = (azar() & 7u) ? (uint8_t)(1u + azar() % 255u) : 0u;
        const float c[4] = {valor(), valor(), valor(), (n & 4) ? 1.0f : valor()};
        const bp_blend_mode bm = (n % 11) == 0 ? BP_BM_MULTIPLY : BP_BM_NORMAL;
        const uint8_t *r = (n % 4) == 1 ? rec : NULL;
        memcpy(d, a, sizeof(d));
        if (n & 8) {
            if (por(alt_barrer, &p, (n & 2) != 0, r, &sd, c, bm) == 0) solos++;
            else memcpy(d, a, sizeof(d));
        }
        /* si letras_barrer deja filas, por demasiado desordenadas, no hay con qué comparar */
        const bool entero = ((n & 8) && memcmp(d, a, sizeof(d)) != 0) || por(letras_barrer, &p, (n & 2) != 0, r, &sd, c, bm) == 0;
        medios += !entero;
        pintar(&p, ARISTAS_FILAS, (n & 2) != 0, r, &sa, c, bm, H);
        pintar(&p, ARISTAS_LETRAS, (n & 2) != 0, r, &sb, c, bm, (n % 7) ? H : 1 + (int)(azar() % 20u));
        if (memcmp(a, b, sizeof(a)) != 0 || (entero && memcmp(a, d, sizeof(a)) != 0)) malos++;
        for (int i = 0; i < W * H * 4 && c[0] < 1.0f; i += 4) tinta += b[i] == c[0];
        bp_path_free(&p);
    }
    int recortes = 0, dentro = 0;
    for (int n = 0; n < 6000; n++) { /* de uno a siete tramos por fila, algunos fuera de la página */
        bp_path p;
        bp_path_init(&p);
        const int k = 1 + n % 7;
        for (int i = 0; i < k; i++) {
            const double x = (n & 8) ? en(0.0, W) : (i + 0.5) * W / k;
            poligono(&p, x, 0.5 * H, (n & 8) ? 40.0 : 0.6 * W / k, 0.7 * H, 3 + (int)(azar() % 5u), (n % 5) == 0);
        }
        recortes += recorte_distinto(&p, (n & 16) != 0, &dentro);
        bp_path_free(&p);
    }
    int directos = 0, no_directos = 0;
    for (int n = 0; n < 20000; n++) { /* letras sueltas, pisadas, y uno de cada diez con un enredo */
        bp_path p;
        bp_path_init(&p);
        const int k = 1 + (int)(azar() % 8u);
        const double y = en(5.0, H - 5.0), alto = en(2.0, 25.0);
        for (int i = 0; i < k; i++) poligono(&p, 6.0 + 10.0 * i, y, (n & 1) ? 4.5 : 9.0, alto, 3 + (int)(azar() % 9u), (n % 5) == 0);
        if (n % 10 == 0) poligono(&p, 0.5 * W, 0.5 * H, 0.4 * W, 0.4 * H, 60 + (int)(azar() % 200u), false);
        if (n % 4 == 1) for (int i = 0; i < W * H; i++) rec[i] = (azar() & 7u) ? (uint8_t)(1u + azar() % 255u) : 0u;
        const float blanco[4] = {1.0f, 1.0f, 1.0f, 1.0f}, otro[4] = {valor(), valor(), valor(), valor()};
        const float c[4] = {valor(), valor(), valor(), (n & 4) ? 1.0f : valor()};
        no_directos += directo_distinto(&p, (n & 2) != 0, n % 4 == 1 ? rec : NULL, (n % 3) ? blanco : otro, c, &directos);
        bp_path_free(&p);
    }
    int torcidas = 0, hechas = 0, guardados = 0, juntos = 0, por_filas = 0;
    for (int n = 0; n < 4000; n++) {
        const double giro = (n % 3) ? en(-3.2, 3.2) : 0.0, e = en(0.01, 3.0), ladeo = (n & 1) ? en(-0.5, 0.5) : 0.0;
        const bp_mat m = {e * cos(giro), e * sin(giro), e * (ladeo * cos(giro) - sin(giro)), e * (ladeo * sin(giro) + cos(giro)), 0.5 * W, 0.5 * H};
        bp_path p;
        bp_path_init(&p);
        for (int i = 0; i < 1 + n % 4; i++) poligono(&p, 0.0, 0.0, 16.0 / e, 16.0 / e, 2 + (int)(azar() % 250u), (n % 5) == 0);
        torcidas += aristas_distintas(&p, m, &hechas);
        guardados += guardado_distinto(&p, m, &juntos, &por_filas);
        guardados += guardado_distinto(&p, (bp_mat){m.a, m.b, m.c, m.d, m.e + 0.4 * W, m.f}, &juntos, &por_filas); /* a veces se sale */
        double y[2];
        bp_edge cabe[1024];
        const bp_pt antes = p.pts[p.pt_len - 1];
        p.pts[p.pt_len - 1] = (n & 1) ? (bp_pt){NAN, 0.0} : (bp_pt){1e3 / e, 0.0};
        torcidas += aristas_dentro(&p, m, W, H, cabe, y) != -1;
        p.pts[p.pt_len - 1] = antes;
        bp_path_free(&p);
    }
    { /* de (100, y) a (800, y + 5,7e-13), con el medio entre dos floats en y: caen en subfilas distintas y no cuenta */
        const double x[4] = {100.0, 800.0, 800.0, 100.0};
        const double y[4] = {1000.0 - 899.874996185303, 1000.0 - 899.8749961853024, 130.0, 130.0};
        bp_path p;
        bp_path_init(&p);
        for (int i = 0; i < 4; i++) {
            if (i) bp_path_line(&p, x[i], y[i]);
            else bp_path_move(&p, x[i], y[i]);
        }
        bp_path_close(&p);
        bp_edge corto[8];
        double alto[2];
        int ne = 0, y0 = 0, y1 = 0, *izq = NULL;
        const int cortas = aristas_dentro(&p, bp_mat_identity(), 1000.0, 1000.0, corto, alto);
        free(build_clipped_edges_band(&p, bp_mat_identity(), 1000, 1000, 0, 999, &ne, &y0, &y1, &izq, ARISTAS_LETRAS));
        torcidas += cortas != ne || arista_subfila((float)y[0]) == arista_subfila((float)y[1]);
        free(izq);
        bp_path_free(&p);
    }
    bp_surface ancha = {8000, 2000, NULL, false, NULL, 0.0f};
    ancha.rgba = (float *)calloc((size_t)ancha.w * (size_t)ancha.h * 4u, sizeof(float)); /* solo se llega a tocar la raya */
    const double fina_letras = ancha.rgba ? raya(letras_barrer, &ancha) : 0.0, fina = ancha.rgba ? raya(los_dos, &ancha) : 0.0;
    free(ancha.rgba);
    const bool angosta = fina <= 4.0 * fina_letras + 0.2;
    int al_borde = 0;
    for (int n = 0; n < 6000; n++) { /* con vértices justo en los bordes, y con lados enteros fuera por la derecha */
        const double x[16] = {0.0, 1e-7, 1.0, 1.9999998807907104, 2.0, 2.000000238418579, 2.5, 3.0,
                              W - 2.0, W - 1.0, W - 0.00000762939453125, W, W + 0.00000762939453125, W + 0.5, W + 3.0, 4.0 * W};
        const int desde = (n % 3) ? 4 + (int)(azar() % 5u) : 0; /* dos de cada tres, sin tocar la izquierda */
        bp_path p;
        bp_path_init(&p);
        for (int i = 0; i < 1 + n % 5; i++) {
            const double y0 = en(-2.0, H - 3.0), y1 = y0 + en(0.3, 30.0), medio = en(desde ? 8.0 : 0.0, W);
            for (int j = 0; j < 4; j++) {
                const double cx = (j == 1 || (n & 8)) ? x[desde + (int)(azar() % (uint32_t)(16 - desde))] : medio;
                if (j) bp_path_line(&p, cx, j < 2 ? y0 : y1);
                else bp_path_move(&p, cx, y0);
            }
            bp_path_close(&p);
        }
        for (int i = 0; i < W * H * 4; i++) a[i] = b[i] = d[i] = valor();
        const float c[4] = {valor(), valor(), valor(), (n & 4) ? 1.0f : valor()};
        pintar(&p, ARISTAS_FILAS, (n & 2) != 0, NULL, &sa, c, BP_BM_NORMAL, H);
        pintar(&p, ARISTAS_LETRAS, (n & 2) != 0, NULL, &sb, c, BP_BM_NORMAL, (n % 7) ? H : 1 + (int)(azar() % 20u));
        if (memcmp(a, b, sizeof(a)) != 0) malos++;
        if (por(alt_barrer, &p, (n & 2) != 0, NULL, &sd, c, BP_BM_NORMAL) == 0) {
            al_borde++;
            if (memcmp(a, d, sizeof(a)) != 0) malos++;
        }
        bp_path_free(&p);
    }
    int cedidos = 0;
    for (int n = 0; n < 400; n++) { /* letras y, más abajo, un enredo de aristas */
        bp_path p;
        bp_path_init(&p);
        for (int i = 0; i < 8; i++) poligono(&p, 5.0 + 9.0 * i, 12.0, 4.0, 8.0, 5, false);
        poligono(&p, 0.5 * W, 40.0, 0.6 * W, en(3.0, 30.0), 100 + (int)(azar() % 2500u), (n % 5) == 0);
        for (int i = 0; i < W * H * 4; i++) a[i] = b[i] = valor();
        const float c[4] = {valor(), valor(), valor(), (n & 4) ? 1.0f : valor()};
        const int banda = (n % 3) ? H : 1 + (int)(azar() % 20u);
        int ne = 0, y0 = 0, y1 = 0, *izq = NULL;
        bp_edge *e = build_clipped_edges_band(&p, bp_mat_identity(), W, H, 0, H, &ne, &y0, &y1, &izq, ARISTAS_LETRAS);
        const int hasta = letras_barrer(&(scanline_fill_task){e, ne, izq, 0, (n & 2) != 0, y0, y1, W, &sb, NULL, NULL, c[0], c[1], c[2], c[3],
                                                              BP_BM_NORMAL, true, false, NULL});
        cedidos += hasta > y0 && hasta < y1;
        free(e);
        free(izq);
        memcpy(b, a, sizeof(b));
        pintar(&p, ARISTAS_FILAS, (n & 2) != 0, NULL, &sa, c, BP_BM_NORMAL, H);
        pintar(&p, ARISTAS_LETRAS, (n & 2) != 0, NULL, &sb, c, BP_BM_NORMAL, banda);
        if (memcmp(a, b, sizeof(a)) != 0) malos++;
        /* más letras debajo del enredo: lo que alt_barrer no pinta es siempre lo último */
        for (int i = 0; i < 8; i++) poligono(&p, 5.0 + 9.0 * i, 57.0, 3.0, 3.0, 3, false);
        for (int i = 0; i < W * H * 4; i++) a[i] = b[i] = valor();
        pintar(&p, ARISTAS_FILAS, (n & 2) != 0, NULL, &sa, c, BP_BM_NORMAL, H);
        pintar(&p, ARISTAS_LETRAS, (n & 2) != 0, NULL, &sb, c, BP_BM_NORMAL, banda);
        if (memcmp(a, b, sizeof(a)) != 0) malos++;
        bp_path_free(&p);
    }
    /* más aristas que LETRAS_ARISTAS */
    bp_path p;
    bp_path_init(&p);
    for (int i = 0; i < 4000; i++) poligono(&p, en(0.0, W), en(0.0, H), 3.0, 3.0, 3, false);
    const float c[4] = {0.25f, 0.5f, 0.75f, 0.5f};
    for (int i = 0; i < W * H * 4; i++) a[i] = b[i] = 1.0f;
    pintar(&p, ARISTAS_FILAS, false, NULL, &sa, c, BP_BM_NORMAL, H);
    pintar(&p, ARISTAS_LETRAS, false, NULL, &sb, c, BP_BM_NORMAL, 7);
    const bool topes = memcmp(a, b, sizeof(a)) == 0;
    bp_path_free(&p);
    printf("directos a 8 bits: %d de 20000, distintos: %d\n", directos, no_directos);
    printf("por turnos, enteros: %d; aristas: %d, figuras con alguna distinta: %d\n", solos, hechas, torcidas);
    printf("rellenos distintos: %d de 36800; con tinta: %s; a medias: %d de 400; por encima de los topes: %s\n", malos,
           tinta > 100000 ? "bien" : "MAL", cedidos, topes ? "igual" : "DISTINTO");
    printf("con vértices en los bordes, enteros por turnos: %d de 6000\n", al_borde);
    printf("guardados con otras aristas: %d; en un bloque: %d de 8000, y por filas %d\n", guardados, juntos, por_filas);
    const int cambiados = mal_repartidos();
    printf("por el camino que no les toca: %d de 5\n", cambiados);
    printf("recortes distintos: %d de 6000, con %d píxeles dentro\n", recortes, dentro);
    printf("raya fina: %.3f ms, y por letras_barrer %.3f: %s\n", fina, fina_letras, angosta ? "bien" : "MAL");
    return malos || no_directos || directos < 15000 || al_borde < 2000 || recortes || dentro < 1000000 || cambiados || guardados || juntos < 3000 || por_filas < 10 || medios > 30 || torcidas || !angosta || solos < 2500 || hechas < 100000 || !topes || tinta <= 100000 || cedidos < 100;
}
