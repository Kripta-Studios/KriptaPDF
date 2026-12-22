/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los Form XObject y los grupos de transparencia (Kripta Studios; ISO 32000-1, 8.10 y 11.6.6). Páginas de
 * 700 x 700 puntos dibujadas a 700 píxeles:
 *  1. Un contenido envuelto en un formulario del tamaño de la página da los mismos bytes que sin envolver.
 *  2. Un formulario se recorta a su /BBox: grande y girado, no a la caja que la rodea; sin girar, sin pasarse un píxel.
 *  3. Formularios de unos pocos píxeles, con fusión y máscara suave, dentro de otro grande.
 *  4. Cadenas de 20 formularios donde cada uno dibuja seis veces el siguiente, a su tamaño, algo menor, girado o mayor
 *     que la caché, y una máscara suave que se usa a sí misma: terminan (sin texturas serían 6^20 dibujos).
 *  5. Un grupo que funde dos veces las mismas rayas de medio píxel con Difference: se funden y después se promedian.
 *  6. Un formulario con un giro casi nulo se pinta entero.
 *  7. Un formulario sin /Resources, que toma los de cada página, y otros en sitios casi iguales: cada página sale igual
 *     sola que después de las demás, en cualquier orden.
 * Todas, iguales con 1 y con 8 hilos. Sale con 0 si todo va bien. */
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kret_pdf_engine.h"

enum { LADO = 700, OBJETOS = 64, NIVELES = 20 };

typedef struct pdf {
    char b[65536];
    size_t n, off[OBJETOS];
    int k; /* objetos escritos: el siguiente es el k + 1 */
} pdf;

static int fallos = 0;
#define COMPROBAR(c, ...) do { if (!(c)) { fprintf(stderr, "FALLO: " __VA_ARGS__); fputc('\n', stderr); fallos++; } } while (0)

static void pon(pdf *p, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    p->n += (size_t)vsnprintf(p->b + p->n, sizeof(p->b) - p->n, fmt, ap);
    va_end(ap);
}

static void flujo(pdf *p, const char *dic, const char *contenido) {
    p->off[p->k++] = p->n;
    pon(p, "%d 0 obj\n<< %s /Length %zu >>\nstream\n%s\nendstream\nendobj\n", p->k, dic, strlen(contenido), contenido);
}

/* Catálogo, páginas y página (1 a 3) y su contenido (4); los formularios van detrás, desde el 5. */
static void empezar(pdf *p, const char *recursos, const char *contenido) {
    memset(p, 0, sizeof(*p));
    pon(p, "%%PDF-1.4\n");
    p->off[p->k++] = p->n;
    pon(p, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    p->off[p->k++] = p->n;
    pon(p, "2 0 obj\n<< /Type /Pages /Count 1 /Kids [3 0 R] >>\nendobj\n");
    p->off[p->k++] = p->n;
    pon(p, "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Resources << %s >> /Contents 4 0 R >>\nendobj\n",
        LADO, LADO, recursos);
    flujo(p, "", contenido);
}

static void dibujar(pdf *p, int hilos, uint8_t *px, const char *que) {
    char err[256] = "";
    bp_doc *d = bp_open_memory((const uint8_t *)p->b, p->n, err, sizeof(err));
    COMPROBAR(d != NULL, "%s: bp_open_memory: %s", que, err);
    if (!d) return;
    bp_render_opts o;
    memset(&o, 0, sizeof(o));
    o.num_threads = hilos;
    COMPROBAR(bp_render_page(d, 0, LADO, LADO, &o, px) == 0, "%s: bp_render_page con %d hilos", que, hilos);
    bp_close(d);
}

static void cerrar(pdf *p) {
    size_t xref = p->n;
    pon(p, "xref\n0 %d\n0000000000 65535 f \n", p->k + 1);
    for (int i = 0; i < p->k; i++) pon(p, "%010zu 00000 n \n", p->off[i]);
    pon(p, "trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", p->k + 1, xref);
}

/* Cierra el PDF y lo dibuja en a, con 1 y con 8 hilos. */
static void probar(pdf *p, uint8_t *a, const char *que) {
    static uint8_t b[LADO * LADO * 4];
    cerrar(p);
    dibujar(p, 1, a, que);
    dibujar(p, 8, b, que);
    COMPROBAR(memcmp(a, b, sizeof(b)) == 0, "%s: distinto con 1 y con 8 hilos", que);
}

/* Un documento con el formulario 3, colocado en cada página por paginas[i] y con recursos[i]: cada una, sola y tras las
 * demás, da lo mismo; y son distintas entre sí. */
#define PAGINAS 4
static void probar_orden(const char *formulario, const char *contenido, const char *const recursos[PAGINAS],
                         const char *const paginas[PAGINAS], const char *que) {
    static pdf p;
    static uint8_t sola[PAGINAS][LADO * LADO * 4], a[LADO * LADO * 4];
    memset(&p, 0, sizeof(p));
    pon(&p, "%%PDF-1.7\n");
    p.off[p.k++] = p.n;
    pon(&p, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    p.off[p.k++] = p.n;
    pon(&p, "2 0 obj\n<< /Type /Pages /Count %d /Kids [4 0 R 6 0 R 8 0 R 10 0 R] >>\nendobj\n", PAGINAS);
    flujo(&p, formulario, contenido);
    for (int i = 0; i < PAGINAS; i++) {
        p.off[p.k++] = p.n;
        pon(&p, "%d 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << /XObject << /F 3 0 R >>"
                " %s >> >>\nendobj\n", p.k, LADO, LADO, p.k + 1, recursos[i]);
        flujo(&p, "", paginas[i]);
    }
    cerrar(&p);
    bp_render_opts o;
    memset(&o, 0, sizeof(o));
    for (int orden = 0; orden < 3; orden++) { /* solas, del derecho y del revés */
        bp_doc *d = NULL;
        for (int j = 0; j < PAGINAS; j++) {
            const int i = orden == 2 ? PAGINAS - 1 - j : j;
            if (!d) d = bp_open_memory((const uint8_t *)p.b, p.n, NULL, 0);
            COMPROBAR(d != NULL, "%s: bp_open_memory", que);
            if (!d) return;
            COMPROBAR(bp_render_page(d, i, LADO, LADO, &o, orden ? a : sola[i]) == 0, "%s: página %d", que, i);
            if (orden) COMPROBAR(memcmp(a, sola[i], sizeof(a)) == 0, "%s: la página %d cambia en el orden %d", que, i, orden);
            if (orden == 0 || j == PAGINAS - 1) {
                bp_close(d);
                d = NULL;
            }
        }
    }
    for (int i = 1; i < PAGINAS; i++) COMPROBAR(memcmp(sola[0], sola[i], sizeof(a)) != 0, "%s: la página %d no cambia", que, i);
}

#define FORMULARIO "/Type /XObject /Subtype /Form "
#define GRUPO FORMULARIO "/Group << /S /Transparency >> "
#define ESTADOS "/ExtGState << /G0 << /ca 0.75 /BM /Multiply >> /G1 << /ca 0.8 /BM /Luminosity >> /G2 << /BM /Difference" \
                " /SMask << /S /Luminosity /G 6 0 R >> >> >> "

int main(void) {
    static pdf p;
    static uint8_t a[LADO * LADO * 4], b[LADO * LADO * 4];

    static const char dibujo[] = "0.13 0.57 0.91 rg 40 40 500 300 re f 0.3 w [7 3] 0 d 0.7 0.1 0.33 RG 0 0 m 700 611 l S"
                                 " 0.4 0.2 0.6 rg 100 200 m 650 340 l 300 690 l f";
    empezar(&p, "", dibujo);
    probar(&p, a, "contenido suelto");
    empezar(&p, "/XObject << /F 5 0 R >>", "/F Do");
    flujo(&p, FORMULARIO "/BBox [0 0 700 700]", dibujo);
    probar(&p, b, "contenido envuelto");
    COMPROBAR(memcmp(a, b, sizeof(a)) == 0, "envuelto en un formulario, el dibujo cambia");

    /* El cuadrado de lado 450 girado 45 grados: su centro es rojo; la esquina de la caja que lo rodea, blanca. */
    empezar(&p, "/XObject << /F 5 0 R >>", "0.70711 0.70711 -0.70711 0.70711 350 32 cm /F Do");
    flujo(&p, GRUPO "/BBox [0 0 450 450] /Resources << >>", "1 0 0 rg -900 -900 2700 2700 re f");
    probar(&p, a, "girado");
    const uint8_t *dentro = a + (350 * LADO + 350) * 4, *fuera = a + (60 * LADO + 60) * 4;
    COMPROBAR(dentro[0] == 255 && dentro[1] == 0 && dentro[2] == 0, "girado: falta el dibujo");
    COMPROBAR(fuera[0] == 255 && fuera[1] == 255 && fuera[2] == 255, "girado: pinta fuera de su /BBox");

    static const char *const giros[] = {"0.000000000002", "0.000000001", "0.00000001"};
    for (int i = 0; i < 3; i++) {
        char pagina[96];
        snprintf(pagina, sizeof(pagina), "1 %s -%s 1 250 250 cm /F Do", giros[i], giros[i]);
        empezar(&p, "/XObject << /F 5 0 R >>", pagina);
        flujo(&p, FORMULARIO "/BBox [0 0 200 200] /Resources << >>", "1 0 0 rg 0 0 200 200 re f");
        probar(&p, a, "giro casi nulo");
        int rojos = 0;
        for (int k = 0; k < LADO * LADO; k++) rojos += a[k * 4 + 1] < 128;
        COMPROBAR(rojos == 40000, "giro %s: %d píxeles pintados en lugar de 40000", giros[i], rojos);
    }

    /* Lado 200 y 600, con el contenido saliéndose. */
    for (int k = 1; k <= 3; k += 2) {
        char pagina[64];
        snprintf(pagina, sizeof(pagina), "%d 0 0 %d 60 40 cm /F Do", k, k);
        empezar(&p, "/XObject << /F 5 0 R >>", pagina);
        flujo(&p, FORMULARIO "/BBox [0 0 200 200] /Resources << >>", "1 0 0 rg -50 -50 400 400 re f");
        probar(&p, a, "rebosa");
        int rojos = 0;
        for (int i = 0; i < LADO * LADO; i++) rojos += a[i * 4 + 1] != 255;
        COMPROBAR(rojos == k * k * 40000, "rebosa: %d píxeles pintados en lugar de %d", rojos, k * k * 40000);
    }

    empezar(&p, "/XObject << /F 7 0 R >>", "q 0.6 0 0 0.6 20 30 cm /F Do Q 0.2 0.05 -0.05 0.2 480 480 cm /F Do");
    flujo(&p, GRUPO "/BBox [0 0 700 700] /Resources << >>",
          "0 0.5 0 rg 90 80 500 400 re f 0.4 w 1 0 0 RG 0 0 m 700 700 l 100 690 l S");
    flujo(&p, GRUPO "/BBox [0 0 700 700] /Resources << /Shading << /S << /ShadingType 3 /ColorSpace /DeviceGray"
          " /Coords [350 350 0 350 350 360] /Extend [true true] /Function << /FunctionType 2 /Domain [0 1] /C0 [1] /C1 [0]"
          " /N 1.5 >> >> >> >>", "/S sh");
    flujo(&p, GRUPO "/BBox [0 0 700 700] /Resources << /XObject << /H 5 0 R >> " ESTADOS ">>",
          "q /G0 gs 0.03 0 0 0.03 100 100 cm /H Do Q q /G1 gs 0.05 0.01 -0.01 0.05 200 300 cm /H Do Q"
          " q /G2 gs 0.021 0 0 0.033 400 300 cm /H Do Q q /G2 gs 0.7 0 0 0.7 100 100 cm /H Do Q");
    probar(&p, a, "hojas pequeñas");

    /* Rayas rojas de medio píxel, dos veces en el mismo sitio con Difference: negro donde hay raya, así que cada píxel es
     * gris medio (promediar antes de fundir da rojo: 191, 64, 64; la textura de las rayas las suaviza algo). */
    static char rayas[8192];
    size_t nr = (size_t)snprintf(rayas, sizeof(rayas), "1 0 0 rg ");
    for (int i = 0; i < 200; i++) nr += (size_t)snprintf(rayas + nr, sizeof(rayas) - nr, "%d 0 0.5 200 re ", i);
    snprintf(rayas + nr, sizeof(rayas) - nr, "f");
    for (int giro = 0; giro < 2; giro++) {
        empezar(&p, "/XObject << /F 6 0 R >>", giro ? "0.8 0.6 -0.6 0.8 300 200 cm /F Do" : "1 0 0 1 100 100 cm /F Do");
        flujo(&p, GRUPO "/BBox [0 0 200 200] /Resources << >>", rayas);
        flujo(&p, GRUPO "/BBox [0 0 200 200] /Resources << /XObject << /H 5 0 R >> /ExtGState << /D << /BM /Difference >>"
              " >> >>", "/H Do /D gs /H Do");
        probar(&p, a, "rayas fundidas");
        const int cx = giro ? 320 : 200, cy = giro ? 700 - 340 : 500; /* el centro del grupo */
        double m[3] = {0.0, 0.0, 0.0};
        for (int y = cy - 20; y < cy + 20; y++) {
            for (int x = cx - 20; x < cx + 20; x++) {
                for (int c = 0; c < 3; c++) m[c] += a[(y * LADO + x) * 4 + c] / 1600.0;
            }
        }
        COMPROBAR(fabs((m[0] + m[1]) / 2.0 - 127.5) < 4.0 && m[0] - m[1] < 64.0 && m[1] == m[2],
                  "rayas fundidas (giro %d): %.1f %.1f %.1f en lugar de gris medio", giro, m[0], m[1], m[2]);
    }

    static const char *const pasos[] = {"1 0 0 1 0 0", "0.98 0 0 0.98 3 3", "0.97 0.1 -0.1 0.97 9 5", "1 0 0 1 0 0"};
    static const char *const primero[] = {"1 0 0 1 0 0", "0.99 0 0 0.99 1 1", "0.99 0 0 0.99 1 1", "1.6 0 0 1.6 -99 -99"};
    for (int i = 0; i < 4; i++) {
        char res[512], cont[512] = "", pagina[128];
        for (int j = 0; j < 6; j++) {
            size_t n = strlen(cont);
            snprintf(cont + n, sizeof(cont) - n, "q /G%d gs %s cm /F Do Q ", j % 3, pasos[i]);
        }
        snprintf(pagina, sizeof(pagina), "0 0 1 rg 5 5 9 9 re f %s cm /F Do", primero[i]);
        empezar(&p, "/XObject << /F 26 0 R >>", pagina);
        flujo(&p, GRUPO "/BBox [0 0 700 700] /Resources << >>", "0.2 0.6 0.3 rg 90 80 500 400 re f");
        /* la máscara de /G2 se dibuja con /G2 */
        flujo(&p, GRUPO "/BBox [0 0 700 700] /Resources << /XObject << /H 5 0 R >> " ESTADOS ">>", "/G2 gs /H Do 0.7 g /H Do");
        for (int k = 0; k < NIVELES; k++) {
            snprintf(res, sizeof(res), GRUPO "/BBox [0 0 700 700] /Resources << /XObject << /F %d 0 R >> " ESTADOS ">>",
                     k ? 6 + k : 5);
            flujo(&p, res, cont);
        }
        probar(&p, a, "cadena");
    }
    static const char *const alfas[PAGINAS] = {"/ExtGState << /G << /ca 1 >> >>", "/ExtGState << /G << /ca 0.25 >> >>",
                                               "/ExtGState << /G << /ca 0.5 >> >>", "/ExtGState << /G << /ca 0.75 >> >>"};
    static const char *const mismo[PAGINAS] = {"/F Do", "/F Do", "/F Do", "/F Do"};
    probar_orden(FORMULARIO "/BBox [0 0 96 96]", "/G gs 0 0 1 rg 0 0 96 96 re f", alfas, mismo, "recursos de la página");
    printf("formularios: %s\n", fallos ? "FALLA" : "ok");
    return fallos ? 1 : 0;
}
