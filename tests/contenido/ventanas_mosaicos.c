/* SPDX-License-Identifier: AGPL-3.0-only */
/* El árbol de un mosaico, guardado de una ventana para las siguientes (Kripta Studios; kripta_patron_arbol_ventana.inc). Cada ventana sale
 * igual en un documento recién abierto que en otro que ya ha pintado las demás, en los dos sentidos, con 1 y con 4 hilos, con poca
 * memoria y con varios hilos pidiendo ventanas a la vez; la página no guarda nada, ni cambia con lo guardado. Sale con 0 si va bien. */
#include "bp_internal.h"
#include "prueba.h"

enum { LADO = 240, N = 4, W = LADO / N, BYTES = W * W * 4, A_LA_VEZ = 4 };

static void flujo(pdf *p, const texto *t, const char *dic) {
    texto z = zlib_sin_comprimir(t->b, t->n);
    pdf_flujo(p, z.b, z.n, "%s /Filter /FlateDecode", dic);
    free(z.b);
}

/* /P, tres niveles con huecos, un giro y una curva; /Q, incoloro; /R, una celda grande, con /P dentro. */
static bp_doc *documento(pdf *p, int memoria) {
    texto c = {0}, f = {0};
    memset(p, 0, sizeof *p);
    pdf_objeto(p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(p, "<< /Type /Pages /Count 1 /Kids [3 0 R] >>");
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 256 256] /Contents 4 0 R /Resources << /ColorSpace << /I [/Pattern /DeviceRGB] >>"
                  " /Pattern << /P 5 0 R /Q 8 0 R /R 9 0 R >> >> >>");
    for (int k = 0; k < 12; k++) {
        poner(&c, "/Pattern cs /%c scn %d %d m %d %d l %d %d l f ", "PR"[k & 1], k * 53 % 200, k * 97 % 200, k * 53 % 200 + 90, k * 97 % 200 + 9,
              k * 53 % 200 + 30, k * 97 % 200 + 80);
        poner(&c, "/I cs .%d .2 .%d /Q scn %d %d 70 50 re f ", k % 3 + 1, 9 - k % 2, k * 31 % 200, k * 67 % 200);
        if (k % 4 == 3) poner(&c, "q .3 .1 -.1 .3 %d 9 cm /Pattern cs /P scn 0 0 400 400 re f Q ", k * 9);
    }
    flujo(p, &c, "");
#define CELDA(paso, m, tinta, res) "/Type /Pattern /PatternType 1 /TilingType 1 /PaintType " tinta " /BBox [0 0 " paso " " paso "] /XStep " paso " /YStep " paso \
    " /Matrix [" m "] /Resources << " res " >>"
    poner(&f, "%s", "/Pattern cs /A scn 2 2 30 18 re f 1 24 m 20 24 38 30 30 38 c 1 38 l f .9 .3 .2 rg 25 20 9 7 re f");
    flujo(p, &f, CELDA("40", ".8 .1 -.1 .8 3 5", "1", "/Pattern << /A 6 0 R >>"));
    f.n = 0;
    poner(&f, "%s", "/Pattern cs /B scn 1 1 9 5 re f 3 8 m 11 8 l 7 11 l f 0 .4 .8 rg 0 6 2 6 re f");
    flujo(p, &f, CELDA("12", ".9 0 0 .9 1 1", "1", "/Pattern << /B 7 0 R >>"));
    f.n = 0;
    poner(&f, "%s", ".1 .6 .3 rg 0 0 2 3 re f .9 .8 .1 rg 2 1 m 4 1 l 3 4 l f");
    flujo(p, &f, CELDA("4", ".7 .2 -.2 .7 0 0", "1", ""));
    f.n = 0;
    poner(&f, "%s", "1 1 5 3 re f 6 6 m 9 6 l 7 9 l f");
    flujo(p, &f, CELDA("10", "1 0 0 1 2 2", "2", ""));
    f.n = 0;
    poner(&f, "%s", ".95 .9 .8 rg 0 0 90 90 re f /Pattern cs /P scn 9 9 60 44 re f 20 60 m 80 60 l 50 85 l f");
    flujo(p, &f, CELDA("90", "1 .2 -.2 1 0 0", "1", "/Pattern << /P 5 0 R >>"));
    free(c.b);
    free(f.b);
    pdf_acabar(p);
    bp_doc *d = pdf_abrir(p);
    if (memoria) d->mem_budget_bytes = (size_t)memoria << 20;
    return d;
}

static int pintar(bp_doc *d, int v, int hilos, uint8_t *px) {
    bp_render_opts o;
    memset(&o, 0, sizeof o);
    o.num_threads = hilos;
    o.use_viewport = 1;
    o.vx0 = (double)(v % N) / N, o.vx1 = (double)(v % N + 1) / N;
    o.vy0 = (double)(v / N) / N, o.vy1 = (double)(v / N + 1) / N;
    memset(px, 0, BYTES);
    return bp_render_page(d, 0, W, W, &o, px);
}

static uint8_t sola[N * N][BYTES];

typedef struct tarea { bp_doc *d; int orden, malas; } tarea;
static void *pedir(void *a) {
    tarea *const t = (tarea *)a;
    uint8_t px[BYTES];
    for (int k = 0; k < 2 * N * N; k++) {
        const int v = (k * (2 * t->orden + 1) + 5 * t->orden) % (N * N);
        t->malas += pintar(t->d, v, 1, px) != 0 || memcmp(px, sola[v], BYTES) != 0;
    }
    return NULL;
}

int main(void) {
    static uint8_t pagina[LADO * LADO * 4], otra[LADO * LADO * 4], px[BYTES];
    static const int memorias[] = {0, 512, 64, 16}; /* MiB; 0, la que haya */
    for (size_t m = 0; m < sizeof memorias / sizeof memorias[0]; m++) {
        pdf p;
        for (int v = 0; v < N * N; v++) {
            bp_doc *d = documento(&p, memorias[m]);
            COMPROBAR(pintar(d, v, 1, sola[v]) == 0, "la ventana %d", v);
            bp_close(d);
            pdf_liberar(&p);
        }
        bp_doc *d = documento(&p, memorias[m]);
        dibujar(d, 0, LADO, LADO, 1, pagina);
        COMPROBAR(d->arboles == NULL, "la pagina ha guardado algo");
        for (int k = 0; k < 4 * N * N; k++) {
            const int v = k / (N * N) & 1 ? N * N - 1 - k % (N * N) : k % (N * N), hilos = k < 2 * N * N ? 1 : 4;
            COMPROBAR(pintar(d, v, hilos, px) == 0 && memcmp(px, sola[v], BYTES) == 0,
                      "%d MiB, %d hilos: la ventana %d no es la de un documento recien abierto", memorias[m], hilos, v);
        }
        COMPROBAR(d->arboles != NULL || memorias[m] == 16, "las ventanas no han guardado nada"); /* con 16 MiB se suelta al acabar cada una */
        dibujar(d, 0, LADO, LADO, 1, otra);
        COMPROBAR(memcmp(otra, pagina, sizeof otra) == 0, "%d MiB: la pagina cambia tras las ventanas", memorias[m]);
        bp_close(d);
        pdf_liberar(&p);
        d = documento(&p, memorias[m]);
        pthread_t h[A_LA_VEZ];
        tarea t[A_LA_VEZ];
        for (int i = 0; i < A_LA_VEZ; i++) {
            t[i] = (tarea){d, i, 0};
            COMPROBAR(pthread_create(&h[i], NULL, pedir, &t[i]) == 0, "pthread_create");
        }
        for (int i = 0; i < A_LA_VEZ; i++) {
            pthread_join(h[i], NULL);
            COMPROBAR(t[i].malas == 0, "%d MiB: %d ventanas distintas al pedirlas a la vez", memorias[m], t[i].malas);
        }
        bp_close(d);
        pdf_liberar(&p);
    }
    return resultado("ventanas_mosaicos");
}
