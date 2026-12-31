/* SPDX-License-Identifier: AGPL-3.0-only */
/* Lo que se guarda de una ventana para las siguientes (Kripta Studios; kripta_ventana_releido.inc): el contenido inflado, los formularios
 * en los que no hay nada que buscar, las mallas de una máscara y dónde acaban las imágenes en línea. Cada ventana sale igual en un
 * documento recién abierto que en otro que ya ha pintado las demás, en los dos sentidos, con 1 y con 4 hilos, con poca memoria y con
 * varios hilos pidiendo ventanas a la vez; la página no guarda nada, ni cambia con lo guardado. Sale con 0 si va bien. */
#include "bp_internal.h"
#include "prueba.h"

enum { LADO = 240, N = 4, W = LADO / N, BYTES = W * W * 4, A_LA_VEZ = 4 };

static void flujo(pdf *p, const texto *t, const char *dic) {
    texto z = zlib_sin_comprimir(t->b, t->n);
    pdf_flujo(p, z.b, z.n, "%s /Filter /FlateDecode", dic);
    free(z.b);
}

/* Parches de Coons, o triángulos sueltos: coordenadas de 8 bits y un gris; la bandera, de 8. */
static texto malla(int tipo, int cuantos, unsigned azar) {
    texto t = {0};
    for (int k = 0; k < cuantos; k++) {
        for (int v = 0; v < (tipo == 6 ? 1 : 3); v++) {
            const unsigned char bandera = 0;
            anadir(&t, &bandera, 1);
            for (int i = 0; i < (tipo == 6 ? 24 + 4 : 3); i++) {
                azar = azar * 1103515245u + 12345u;
                const unsigned char b = (unsigned char)(azar >> 16);
                anadir(&t, &b, 1);
            }
        }
    }
    return t;
}

/* De 12 x 4 grises, comprimidas de verdad: las de bloques sin comprimir se saben sin inflarlas. En la primera hay un «EI» que es un dato. */
static const char *const IMAGENES[] = {
    "78DA000B00F4FF1080F020454920712040C015C2010D003010843084210C89EFEA963535EE046EE156F2A715EBA60FBC3E133F",
    "78DA158AC10D00301082188CC16E44B7B2D60F846839B249C692F327981AEAA2A7D9ADF8002991165E",
    "78DA1D89311100301083220C6191F8AE68AE030390A4B462E4CE3AD6AE130442C18DFF1F47051A00",
};

static bp_doc *documento(pdf *p, int memoria) {
    texto c = {0}, f = {0}, m = {0};
    memset(p, 0, sizeof *p);
    pdf_objeto(p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(p, "<< /Type /Pages /Count 1 /Kids [3 0 R] >>");
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 256 256] /Contents 4 0 R /Resources << /XObject << /A 5 0 R /B 6 0 R /C 11 0 R >>"
                  " /Shading << /S 8 0 R /T 9 0 R >> /ExtGState << /M << /SMask << /S /Luminosity /G 7 0 R >> >> /N << /SMask << /S /Luminosity /G 10 0 R >> >> >> >> >>");
    /* las mismas máscaras y los mismos formularios muchas veces, y entre medias imágenes con bytes que parecen su final */
    for (int k = 0; k < 40; k++) {
        poner(&c, "q 1 0 0 1 %d %d cm /%c Do Q q .%d .4 .%d rg /%c gs %d %d 90 70 re f Q ", k * 53 % 230 - 30, k * 97 % 240 - 20, "AB"[k & 1],
              k % 9 + 1, k % 7 + 1, "MN"[k / 3 & 1], k * 31 % 200, k * 67 % 200);
        poner(&c, "q 40 0 0 30 %d %d cm BI /W 12 /H %d /CS /G /BPC 8 /F /Fl ID ", k * 71 % 230, k * 43 % 230, k == 6 ? 9 : 4);
        uint8_t z[80];
        size_t n = de_hex(IMAGENES[k % 3], z, sizeof z);
        if (k == 10) n -= 9; /* cortada */
        anadir(&c, z, n);
        if (k == 4) poner(&c, "%s", " EI x");
        poner(&c, "%s", " EI Q ");
        if (k % 8 == 0) poner(&c, "q %d 9 120 200 re W n /%c sh Q ", k * 5, "ST"[k / 8 & 1]);
    }
    /* en un recorte girado, un formulario con otro que lleva una imagen girada: también donde no se ve decide cómo es el borde */
    poner(&c, "%s", "q .94 .342 -.342 .94 90 5 cm 0 0 140 150 re W n q .2 0 0 .2 5 5 cm /C Do Q .2 .3 .8 rg -9 -9 400 400 re f Q");
    flujo(p, &c, "");
    poner(&f, "%s", ".9 .3 .2 rg 3 3 m 50 9 l 28 55 l f 0 .3 .8 RG 2 w 5 50 m 55 8 l S");
    flujo(p, &f, "/Type /XObject /Subtype /Form /BBox [0 0 60 60] /Resources << >>");
    f.n = 0;
    poner(&f, "%s", "q 1 0 0 1 9 9 cm /A Do Q .2 .7 .3 rg 30 2 20 9 re f");
    flujo(p, &f, "/Type /XObject /Subtype /Form /BBox [0 0 80 80] /Resources << /XObject << /A 5 0 R >> >>");
    f.n = 0;
    poner(&f, "%s", "q 10 10 m 250 30 l 200 250 l 20 200 l h W n /S sh Q /T sh");
    flujo(p, &f, "/Type /XObject /Subtype /Form /BBox [0 0 256 256] /Group << /S /Transparency /CS /DeviceGray >>"
                 " /Resources << /Shading << /S 8 0 R /T 9 0 R >> >>");
#define MALLA(tipo) "/ShadingType " tipo " /ColorSpace /DeviceGray /BitsPerCoordinate 8 /BitsPerComponent 8 /BitsPerFlag 8 /Decode [0 256 0 256 0 1]"
    m = malla(6, 12, 7);
    flujo(p, &m, MALLA("6"));
    free(m.b);
    m = malla(4, 30, 11);
    flujo(p, &m, MALLA("4"));
    free(m.b);
    /* la misma malla y la misma caja, con otro recorte */
    f.n = 0;
    poner(&f, "%s", "q 10 250 m 250 230 l 200 10 l 20 60 l h W n /S sh Q /T sh");
    flujo(p, &f, "/Type /XObject /Subtype /Form /BBox [0 0 256 256] /Group << /S /Transparency /CS /DeviceGray >>"
                 " /Resources << /Shading << /S 8 0 R /T 9 0 R >> >>");
    f.n = 0;
    poner(&f, "%s", "q 160 40 -35 130 90 70 cm BI /W 1 /H 1 /CS /G /BPC 8 /F /AHx ID FF> EI Q");
    flujo(p, &f, "/Type /XObject /Subtype /Form /BBox [0 0 300 300] /Resources << >>");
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
        COMPROBAR(d->releidos == NULL, "la pagina ha guardado algo");
        for (int k = 0; k < 4 * N * N; k++) {
            const int v = k / (N * N) & 1 ? N * N - 1 - k % (N * N) : k % (N * N), hilos = k < 2 * N * N ? 1 : 4;
            COMPROBAR(pintar(d, v, hilos, px) == 0 && memcmp(px, sola[v], BYTES) == 0,
                      "%d MiB, %d hilos: la ventana %d no es la de un documento recien abierto", memorias[m], hilos, v);
        }
        COMPROBAR(d->releidos != NULL || memorias[m] == 16, "las ventanas no han guardado nada"); /* con 16 MiB se suelta al acabar cada una */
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
    return resultado("ventanas_releidas");
}
