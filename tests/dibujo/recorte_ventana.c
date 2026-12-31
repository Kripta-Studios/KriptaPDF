/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de un recorte curvo que en una ventana no se ve entero (Kripta Studios; src/dibujo/kripta_lienzo_recortes.inc, ISO 32000-1, 8.5.4).
 * Lo que se ve de él son lados rectos, y la curva, que queda fuera, se resume en su cuerda: parece un rectángulo de ejes sin serlo.
 * Dentro, sombreados y formularios con una imagen, que se pintan sin pasar por la lista, uno tras otro, con y sin un q entre el
 * recorte y ellos, y con un recorte dentro de otro. Con 1, 2, 4 y 8 hilos sale lo mismo, también al repetir, y como el trozo de la
 * página entera. */
#include "bp_internal.h"
#include "prueba.h"

#define CUENTA(v) ((int)(sizeof(v) / sizeof((v)[0])))
enum { PT = 600, ESCALA = 3, LADO = PT * ESCALA, X = 60 * ESCALA, Y = 180 * ESCALA, ANCHO = 480 * ESCALA, ALTO = 240 * ESCALA, VUELTAS = 2 };

/* Por arriba, por abajo, por los dos lados o por un costado, la curva cae fuera de la ventana. */
static const char *const curvos[] = {
    "80.3 100.2 m 500.6 100.2 l 500.6 520 l 500.6 590 80.3 590 80.3 520 c h",
    "80.3 480.7 m 80.3 80 l 80.3 10 500.6 10 500.6 80 c 500.6 480.7 l h",
    "90.4 80 m 90.4 10 480.7 10 480.7 80 c 480.7 520 l 480.7 590 90.4 590 90.4 520 c h",
    "300.4 230.6 m 560 230.6 l 599 230.6 599 360.3 560 360.3 c 300.4 360.3 l h",
};
static const char *const dentro[] = {"150.3 90 m 150.3 20 420.8 20 420.8 90 c 420.8 530 l 420.8 580 150.3 580 150.3 530 c h W n\n",
                                     "120.5 210.5 300.2 160.3 re W n\n", "q\n", "",
                                     "q\nq\n150.3 90 m 150.3 20 420.8 20 420.8 90 c 420.8 530 l 420.8 580 150.3 580 150.3 530 c h W n\n"};
static const char *const pinta[] = {"/S sh\n", "/S sh\n/T sh\n", "/F Do\n/T sh\n/F Do\n", "/S sh\n0.2 0.7 0.3 rg 200 250 90 60 re f\n/T sh\n/F Do\n"};
enum { PAGINAS = CUENTA(dentro) * CUENTA(pinta) };

static void pagina(texto *t, int k) {
    const char *d = dentro[k % CUENTA(dentro)], *p = pinta[k / CUENTA(dentro)], *c = curvos[(k + k / CUENTA(dentro)) % CUENTA(curvos)];
    poner(t, "0.9 0.9 0.6 rg 0 0 600 600 re f\n0 0 0.5 rg 100 240 30 30 re f\n");
    for (int i = 0; i < VUELTAS; i++) {
        poner(t, "q\n%s W n\n%sq\n1 0 0 1 %d 0 cm\n%sQ\n", c, d, i, p);
        poner(t, "%s", p);
        for (const char *q = d; *q == 'q'; q += 2) poner(t, "Q\n%s", p);
        poner(t, "Q\n");
    }
}

static void ventana(bp_doc *d, int pag, int hilos, uint8_t *px) {
    bp_render_opts o;
    memset(&o, 0, sizeof(o));
    o.num_threads = hilos;
    o.use_viewport = 1;
    o.vx0 = (double)X / LADO;
    o.vx1 = (double)(X + ANCHO) / LADO;
    o.vy0 = (double)Y / LADO;
    o.vy1 = (double)(Y + ALTO) / LADO;
    COMPROBAR(bp_render_page(d, pag, ANCHO, ALTO, &o, px) == 0, "no dibuja la ventana de la página %d con %d hilos", pag + 1, hilos);
}

int main(void) {
    pdf p = {0};
    const int r = 3 + 2 * PAGINAS;
    pdf_arbol(&p, PAGINAS, 3, 2);
    for (int i = 0; i < PAGINAS; i++) {
        texto t = {0};
        pagina(&t, i);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << /Shading << /S %d 0 R "
                       "/T %d 0 R >> /XObject << /F %d 0 R >> >> >>", PT, PT, 4 + 2 * i, r, r + 1, r + 2);
        pdf_flujo(&p, t.b, t.n, "%s", "");
        free(t.b);
    }
    static const char *const ejes[2] = {"[80 100 500 480] /Extend [true true]", "[500 100 80 300] /Extend [true false]"};
    static const char *const colores[2] = {"/C0 [0.9 0.1 0.1] /C1 [0.1 0.2 0.9]", "/C0 [0.1 0.6 0.3] /C1 [0.9 0.8 0.1]"};
    for (int i = 0; i < 2; i++)
        pdf_objeto(&p, "<< /ShadingType 2 /ColorSpace /DeviceRGB /Coords %s /Function << /FunctionType 2 /Domain [0 1] %s /N 1 >> >>",
                   ejes[i], colores[i]);
    static const char hoja[] = "q 500 40 -30 300 70.5 140.5 cm /I Do Q";
    pdf_flujo(&p, hoja, sizeof(hoja) - 1, "/Type /XObject /Subtype /Form /BBox [0 0 600 600] /Resources << /XObject << /I %d 0 R >> >>", r + 3);
    uint8_t img[3 * 16 * 12];
    for (int i = 0; i < CUENTA(img); i++) img[i] = (uint8_t)(40 + 53 * i % 200);
    pdf_flujo(&p, img, sizeof(img), "/Type /XObject /Subtype /Image /Width 16 /Height 12 /BitsPerComponent 8 /ColorSpace /DeviceRGB");
    pdf_acabar(&p);
    static uint8_t entera[LADO * LADO * 4], una[ANCHO * ALTO * 4], otra[ANCHO * ALTO * 4];
    bp_doc *d = pdf_abrir(&p);
    int distintas = 0, lejos = 0;
    for (int i = 0; i < PAGINAS; i++) {
        ventana(d, i, 1, una);
        for (int k = 1; k <= 4; k++) {
            const int h = k < 4 ? 1 << k : 8;
            ventana(d, i, h, otra);
            const bool igual = memcmp(una, otra, sizeof(una)) == 0;
            distintas += !igual;
            COMPROBAR(igual, "página %d: la ventana con %d hilos no sale como con 1", i + 1, h);
        }
        dibujar(d, i, LADO, LADO, 8, entera);
        int mayor = 0;
        for (int y = 0; y < ALTO; y++) {
            const uint8_t *a = entera + ((size_t)(Y + y) * LADO + X) * 4, *b = una + (size_t)y * ANCHO * 4;
            for (int k = 0; k < ANCHO * 4; k++) mayor = abs(a[k] - b[k]) > mayor ? abs(a[k] - b[k]) : mayor;
        }
        lejos += mayor > 3;
        COMPROBAR(mayor <= 3, "página %d: la ventana se aparta %d niveles de la página", i + 1, mayor);
    }
    printf("%d páginas, %d ventanas distintas entre hilos y %d de la página\n", PAGINAS, distintas, lejos);
    bp_close(d);
    pdf_liberar(&p);
    return resultado("recorte_ventana");
}
