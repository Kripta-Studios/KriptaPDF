/* SPDX-License-Identifier: AGPL-3.0-only */
/* Punto actual detrás de un rectángulo que no se ve (Kripta Studios): el intérprete no añade al trazado los que quedan fuera, pero
 * `l`, `c`, `v` e `y` siguen desde ellos y `h` no cierra lo de antes. Cada ventana de la página ha de salir como en la página
 * entera, y como si el punto se diera con `m`. Con el contenido entero y por trozos. Sale con 0 si todo va bien. */
#include "prueba.h"
#include "contenido/bp_render.c"

enum { L = 16, N = 6, W = N * L, H = 16 };

/* Cada trazado, con | donde va el punto actual, y ese punto. Todos tienen un rectángulo en x = 88..92 y siguen a la izquierda. */
#define T "0 0 m 1 0 l 1 .5 l h " /* con un `m` detrás, pasa a la ruta */
static const struct { const char *trazado, *punto; } casos[] = {
    {"88 1 2 1 re | 8 1 l 8 2 l h f", "88 1 m"},
    {"1 1 1 1 re 88 3 2 1 re | 60 4 30 3 6 3 c 6 4 l h f", "88 3 m"},       /* con otra en el lote */
    {T "1 5 m 2 5 l 2 6 l h 92 7 -2 -1 re | 9 5 l 8 6 l h f", "92 7 m"},     /* con algo en la ruta */
    {"88 7 m 90 7 l 90 8 l 88 8 l h | 40 7 9 8 v 9 7 l h f*", "88 7 m"},
    {"88 10 m 90 10 l 90 9 l 88 9 l h | 40 9 9 9 y 9 10 l f", "88 10 m"},
    {"1 9 1 1 re 88 9 2 1 re h | 8 11 l 2 10 l h f", "88 9 m"},              /* tras `h` */
    {"88 13 2 1 re 88 14 1 1 re | 9 15.2 l 8 15.7 l b*", "88 14 m"},         /* dos seguidas */
    /* El punto es el primero de la caja, aunque no sea su esquina de abajo a la izquierda, vaya al lote o a la ruta. */
    {"92 3 -26 2 re | 8 3 l 8 6 l h f", "92 3 m"},
    {"1 1 1 1 re h 92 3 -26 2 re | 8 3 l 8 6 l h f", "92 3 m"},
    {"92 10 m 92 12 l 66 12 l 66 10 l h | 8 10 l 8 13 l h f", "92 10 m"},
    {"1 1 1 1 re 80 10 m 92 10 l 92 12 l 66 12 l 66 10 l h .5 w | 8 10 8 11 8 13 c h f", "80 10 m"}, /* en mitad de un lado */
    {"92 3 -26 2 re h | 8 3 l 8 6 l h f", "92 3 m"},
    {"q 40 w 30 -70 2 1 re | 8 4 l 8 9 l h f Q", "30 -70 m"},                /* el lote no la guarda */
    {"q 40 w 1 1 1 1 re 300 3 1 1 re 30 -70 2 1 re | 8 4 l 8 9 l h f Q", "30 -70 m"}, /* ni con otra, tras una que no se ve */
    {"q 1 1 1 1 re 92 3 m 1 0 0 1 0 1 cm 92 5 l 66 5 l 66 3 l h | 8 3 l 8 6 l h f Q", "92 3 m"}, /* a la ruta: otra matriz */
    {"q 1 J 6 w 88 5 2 2 re 20 8 m h S Q", ""},                              /* el `h` es del `m` */
    /* Ni `h` ni `s` ni `b` cierran lo de antes. */
    {T "3 11 m 6 11 l 6 13 l 88 11 2 1 re h S", ""},
    {T "11 1 m 14 1 l 14 3 l 88 11 2 1 re s", ""},
    {"1 1 .5 .5 re 88 5 1 1 re | 11 5 l 14 7 l 88 11 2 1 re b", "88 5 m"},
    /* No se sigue desde ella detrás de un `m`, aunque quite otro, de una caja que sí se ve ni de otro trazado. */
    {T "9 13 m 88 11 1 1 re 3 13 m | 3 15 l 5 15 l h f", ""},
    {T "2 1 m 3 1 l 88 11 1 1 re 6 13 m | 6 15 l 8 15 l h f", ""},
    {"88 11 2 1 re 10 13 m 13 13 l 13 15 l h | 7 14 l 8 15 l h B", ""},
    {"88 11 2 1 re 11 9 m 14 9 l 14 10 l 11 10 l h f", ""},
    {"88 11 2 1 re 0 15 .5 .5 re f | 10 11 l 13 11 l 13 13 l S", ""},
};

static int diferencia(const uint8_t *a, int pa, const uint8_t *b, int pb) {
    int d = 0;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < 4 * L; x++) {
            const int e = abs(a[4 * pa * y + x] - b[4 * pb * y + x]);
            if (e > d) d = e;
        }
    return d;
}

int main(void) {
    enum { C = sizeof(casos) / sizeof(casos[0]), PAGINAS = 4 * C + 2 };
    /* Cada trazado en su página, sin `m` y con él, y lo mismo detrás de más de 4 MiB de órdenes `g`, con lo que el contenido
     * se lee por trozos. Las dos últimas páginas llevan todos los trazados entre esas órdenes: ahí se leen ya fundidos. */
    texto largo = {0}, todos[2] = {{0}, {0}};
    for (int i = 0; i < 70000; i++) poner(&largo, "%63s\n", "0 g");
    const texto z = zlib_sin_comprimir(largo.b, largo.n);
    pdf p = {0};
    pdf_objeto(&p, "<</Type/Catalog/Pages 2 0 R>>"); /* 1 */
    texto hijas = {0};
    for (int i = 0; i < PAGINAS; i++) poner(&hijas, "%d 0 R ", 4 + 2 * i);
    pdf_objeto(&p, "<</Type/Pages/Count %d/Kids[%s]/MediaBox[0 0 %d %d]>>", PAGINAS, hijas.b, W, H); /* 2 */
    pdf_flujo(&p, z.b, z.n, "%s", "/Filter/FlateDecode"); /* 3 */
    for (int i = 0; i < PAGINAS - 2; i++) {
        const char *t = casos[i / 4].trazado, *corte = strchr(t, '|');
        const int antes = corte ? (int)(corte - t) : (int)strlen(t);
        texto c = {0};
        poner(&c, ".5 w %.*s%s%s\n", antes, t, i % 2 ? casos[i / 4].punto : "", corte ? corte + 1 : "");
        pdf_objeto(&p, "<</Type/Page/Parent 2 0 R/Contents[%s%d 0 R]>>", i % 4 / 2 ? "3 0 R " : "", 5 + 2 * i);
        pdf_contenido(&p, c.b);
        if (i % 4 < 2) anadir(&todos[i % 2], c.b, c.n);
        free(c.b);
    }
    for (int m = 0; m < 2; m++) {
        texto c = {0};
        anadir(&c, largo.b, largo.n / 2);
        anadir(&c, "\n", 1);
        anadir(&c, todos[m].b, todos[m].n);
        anadir(&c, largo.b, largo.n);
        const texto zc = zlib_sin_comprimir(c.b, c.n);
        pdf_objeto(&p, "<</Type/Page/Parent 2 0 R/Contents %d 0 R>>", 5 + 2 * (PAGINAS - 2 + m));
        pdf_flujo(&p, zc.b, zc.n, "%s", "/Filter/FlateDecode");
        free(c.b);
        free(zc.b);
        free(todos[m].b);
    }
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    static uint8_t px[2][W * H * 4], v[2][L * H * 4];
    for (int i = 0; i < PAGINAS; i += 2) {
        for (int m = 0; m < 2; m++) dibujar(d, i + m, W, H, 4, px[m]);
        for (int k = 0; k < N; k++) {
            const bp_render_opts o = {.num_threads = 4, .use_viewport = 1, .vx0 = (double)k / N, .vx1 = (double)(k + 1) / N, .vy1 = 1};
            for (int m = 0; m < 2; m++) COMPROBAR(bp_render_page(d, i + m, L, H, &o, v[m]) == 0, "la ventana %d no se dibuja", k);
            const int e = diferencia(v[0], L, px[0] + 4 * k * L, W), f = diferencia(v[0], L, v[1], L);
            const int g = diferencia(px[0] + 4 * k * L, W, px[1] + 4 * k * L, W);
            COMPROBAR(e <= 1 && f <= 1 && g <= 1, "«%s»%s, ventana %d: %d niveles con la página, %d con el punto dado y %d en la página",
                      i < PAGINAS - 2 ? casos[i / 4].trazado : "todos", i % 4 ? " por trozos" : "", k, e, f, g);
        }
    }
    bp_close(d);
    pdf_liberar(&p);
    free(largo.b);
    free(z.b);
    free(hijas.b);
    return resultado("punto_actual_oculto");
}
