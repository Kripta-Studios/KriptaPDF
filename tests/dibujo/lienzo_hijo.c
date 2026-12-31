/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba del lienzo de un formulario (lienzo hijo) con trazos y texto (Kripta Studios; src/dibujo/kripta_lienzo.inc, bp_ld_meter_linea;
 * ISO 32000-1, 8.10). Dentro de un formulario, un trazo o un relleno con trazo vaciaban su lienzo, y desde ahí todo su texto se
 * rellenaba letra a letra en un hilo. Ahora el hijo los guarda en su lista.
 *  - Páginas al azar: un formulario, con /Group o sin él, a veces girado o más pequeño que la página, con trazos gruesos y con
 *    guiones, rellenos con trazo, rellenos, recortes, texto corto y largo y otro formulario dentro; antes y después, pintura de
 *    la página. Con 2, 4 y 8 hilos tienen que salir los mismos bytes que con 1, que no usa lienzo diferido.
 *  - Coste: el mismo contenido, que alterna cientos de veces un rectángulo con trazo grueso y una línea de texto, dentro de un
 *    formulario no puede tardar mucho más que puesto en la página (con un solo núcleo tardan lo mismo y no dice nada), y sale igual.
 *  - Límite conocido: lo mismo con un color que es 127,5 en 8 bits puede salir a 1 nivel (abajo, en su sitio). */
#include "prueba.h"
#include <time.h>

enum { AZAR = 48, ANCHO = 700, ALTO = 640, PASOS = 60, GRANDE = 3, VECES = 300, LADO_COSTE = 2000 };

static uint32_t semilla = 20261226u;
static uint32_t azar(uint32_t n) {
    semilla = semilla * 1664525u + 1013904223u;
    return (semilla >> 8) % n;
}
static double sitio(double a, double b) {
    const double x = a + (b - a) * azar(100000) / 100000.0;
    return azar(3) == 0 ? (double)(int)x + 0.5 : x;
}

/* Reloj, no CPU: lo que se pierde es el reparto entre hilos, y en un hilo el trabajo es el mismo o menos. */
static double reloj(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + 1e-9 * (double)t.tv_nsec;
}

static const char LINEA[] = "El veloz murcielago hindu comia feliz cardillo y kiwi; la ciguena tocaba el saxofon detras del palenque de paja";

static void color(texto *t) {
    static const char *const v[] = {"0", ".5", "1", ".25", ".8"};
    poner(t, "%s %s %s rg %s %s %s RG\n", v[azar(5)], v[azar(5)], v[azar(5)], v[azar(5)], v[azar(5)], v[azar(5)]);
}

/* Lo de dentro de un formulario: pasos al azar. dentro: puede colocar el formulario /H. */
static void pasos(texto *t, int n, bool dentro) {
    for (int k = 0; k < n; k++) {
        const double x = sitio(-30, ANCHO - 40), y = sitio(-30, ALTO - 40);
        color(t);
        switch (azar(dentro ? 12 : 10)) {
        case 0: /* trazo grueso */
            poner(t, "%.2f w %d J %d j %.2f %.2f m %.2f %.2f l %.2f %.2f l S\n", 1.5 + azar(90) / 10.0, (int)azar(3), (int)azar(3), x, y,
                  sitio(0, ANCHO), sitio(0, ALTO), sitio(0, ANCHO), sitio(0, ALTO));
            break;
        case 1: /* relleno con trazo */
            poner(t, "%.2f w %.2f %.2f %.2f %.2f re %s\n", 0.3 + azar(60) / 10.0, x, y, sitio(2, 300), sitio(2, 200), azar(2) ? "B" : "b*");
            break;
        case 2: /* trazo con guiones o con curva */
            if (azar(2)) poner(t, "[%d %d] %d d ", 1 + (int)azar(9), 1 + (int)azar(7), (int)azar(5));
            poner(t, "%.2f w %.2f %.2f m %.2f %.2f %.2f %.2f %.2f %.2f c S [] 0 d\n", 0.2 + azar(50) / 10.0, x, y, sitio(0, ANCHO), sitio(0, ALTO),
                  sitio(0, ANCHO), sitio(0, ALTO), sitio(0, ANCHO), sitio(0, ALTO));
            break;
        case 3: /* relleno */
            poner(t, "%.2f %.2f %.2f %.2f re f\n", x, y, sitio(1, 400), sitio(1, 300));
            break;
        case 4: /* polígono */
            poner(t, "%.2f %.2f m %.2f %.2f l %.2f %.2f l %s\n", x, y, sitio(0, ANCHO), sitio(0, ALTO), sitio(0, ANCHO), sitio(0, ALTO), azar(2) ? "f" : "f*");
            break;
        case 5: case 6: /* texto corto */
            poner(t, "BT %d Tr /T %d Tf %.3f %.3f Td (Hijo %d) Tj ET\n", azar(6) == 0 ? 1 + (int)azar(2) : 0, 6 + (int)azar(50), x, y, (int)azar(1000));
            break;
        case 7: case 8: /* líneas largas: muchos puntos de contorno */
            poner(t, "BT /T %d Tf %d TL %.3f %.3f Td ", 3 + (int)azar(7), 4 + (int)azar(8), sitio(-20, 60), y);
            for (int i = 1 + (int)azar(4); i > 0; i--) poner(t, "(%s) ' ", LINEA);
            poner(t, "ET\n");
            break;
        case 9: /* recorte recto o con una curva, y algo dentro */
            if (azar(3)) poner(t, "q %.2f %.2f %.2f %.2f re W n ", x, y, sitio(20, 400), sitio(20, 300));
            else poner(t, "q %.2f %.2f m %.2f %.2f %.2f %.2f %.2f %.2f c h W n ", x, y, x + 200, y, x + 200, y + 200, x, y + 200);
            poner(t, "%.2f %.2f %.2f %.2f re f BT /T %d Tf %.3f %.3f Td (%s) Tj ET 2 w %.2f %.2f m %.2f %.2f l S Q\n", x - 20, y - 20, sitio(30, 300),
                  sitio(30, 300), 4 + (int)azar(20), x, y + 10, LINEA, x, y, sitio(0, ANCHO), sitio(0, ALTO));
            break;
        default: /* otro formulario dentro */
            poner(t, "q %.3f 0 0 %.3f %.2f %.2f cm /H Do Q\n", 0.3 + azar(15) / 10.0, 0.3 + azar(15) / 10.0, x, y);
            break;
        }
    }
}

/* El contenido del coste: VECES veces un rectángulo con trazo grueso, de ese azul, y una línea de texto. */
static void alterna(texto *t, const char *azul) {
    for (int k = 0; k < VECES; k++) {
        const int y = 780 - (k % 95) * 8, x = 20 + (k / 95) % 3 * 4;
        poner(t, ".9 .%d .3 rg 0 0 %s RG 3 w %d %d 300 5 re B 0 g BT /T 6 Tf %d %d Td (%s) Tj ET\n", k % 10, azul, x, y, x + 4, y, LINEA);
    }
}

int main(void) {
    pdf p = {0};
    const int paginas = AZAR + 4, tras = 3 + 2 * paginas, fuente = tras + 2 * AZAR + 2;
    pdf_arbol(&p, paginas, 3, 2);
    texto pag[AZAR + 4] = {{0}}, forma[AZAR] = {{0}}, dentro[AZAR] = {{0}}, coste[2] = {{0}};
    bool grupo[AZAR];
    for (int i = 0; i < AZAR; i++) {
        grupo[i] = azar(3) == 0;
        if (azar(2)) { color(&pag[i]); poner(&pag[i], "%.2f %.2f %.2f %.2f re f\n", sitio(0, 300), sitio(0, 300), sitio(50, 400), sitio(50, 300)); }
        if (azar(4) == 0) poner(&pag[i], "q %.3f %.3f %.3f %.3f %.2f %.2f cm /G Do Q\n", 0.9, sitio(-0.3, 0.3), sitio(-0.3, 0.3), 0.9, sitio(0, 80), sitio(0, 80));
        else poner(&pag[i], "/G Do\n");
        if (azar(2)) poner(&pag[i], "0 g BT /T 7 Tf 9 TL 20 %.2f Td (%s) ' (%s) ' ET 4 w 30 30 m 600 %.2f l S\n", sitio(60, 600), LINEA, LINEA, sitio(30, 600));
        pasos(&forma[i], PASOS, true);
        pasos(&dentro[i], 6, false);
    }
    for (int i = 0; i < 2; i++) { /* en un formulario y en la página, con cada azul */
        alterna(&coste[i], i ? ".5" : ".6");
        poner(&pag[AZAR + 2 * i], "/G Do\n");
        anadir(&pag[AZAR + 2 * i + 1], coste[i].b, coste[i].n);
    }
    for (int i = 0; i < paginas; i++) {
        const bool azarosa = i < AZAR;
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << /XObject << /G %d 0 R >> "
                       "/Font << /T %d 0 R >> >> >>", azarosa ? ANCHO : 595, azarosa ? ALTO : 842, 4 + 2 * i, azarosa ? tras + 2 * i : tras + 2 * AZAR + (i - AZAR) / 2, fuente);
        pdf_contenido(&p, pag[i].b);
    }
    for (int i = 0; i < AZAR; i++) {
        const bool chico = azar(4) == 0;
        pdf_flujo(&p, forma[i].b, forma[i].n, "/Type /XObject /Subtype /Form /BBox [%d %d %d %d] %s/Resources << /XObject << /H %d 0 R >> /Font << /T %d 0 R >> >>",
                  chico ? 60 : 0, chico ? 50 : 0, chico ? ANCHO - 90 : ANCHO, chico ? ALTO - 70 : ALTO, grupo[i] ? "/Group << /S /Transparency >> " : "", tras + 2 * i + 1, fuente);
        pdf_flujo(&p, dentro[i].b, dentro[i].n, "/Type /XObject /Subtype /Form /BBox [0 0 %d %d] /Resources << /Font << /T %d 0 R >> >>", ANCHO / 2, ALTO / 2, fuente);
    }
    for (int i = 0; i < 2; i++)
        pdf_flujo(&p, coste[i].b, coste[i].n, "/Type /XObject /Subtype /Form /BBox [0 0 595 842] /Resources << /Font << /T %d 0 R >> >>", fuente);
    pdf_objeto(&p, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
    pdf_acabar(&p);

    static const int hilos[] = {1, 2, 4, 8};
    const size_t tam = (size_t)LADO_COSTE * (LADO_COSTE * 842 / 595) * 4 + (size_t)GRANDE * ANCHO * GRANDE * ALTO * 4;
    uint8_t *una = (uint8_t *)malloc(tam), *otra = (uint8_t *)malloc(tam);
    if (!una || !otra) return 2;
    for (int k = 0; k < AZAR; k++) {
        const int f = k % 8 == 7 ? GRANDE : 1, w = f * ANCHO, h = f * ALTO; /* una de cada ocho, al triple: más franjas */
        for (size_t i = 0; i < sizeof(hilos) / sizeof(hilos[0]); i++) {
            bp_doc *d = pdf_abrir(&p);
            dibujar(d, k, w, h, hilos[i], i ? otra : una);
            bp_close(d);
            if (i) COMPROBAR(memcmp(una, otra, (size_t)w * h * 4) == 0, "página %d a %d x %d: con %d hilos no sale como con 1", k + 1, w, h, hilos[i]);
        }
    }
    /* El coste: en el formulario (página AZAR) y en la página (AZAR + 1), el mismo dibujo y un trabajo parecido. */
    double t[2] = {1e9, 1e9};
    const int w = LADO_COSTE, h = LADO_COSTE * 842 / 595;
    for (int v = 0; v < 5; v++) {
        for (int c = 0; c < 2; c++) {
            bp_doc *d = pdf_abrir(&p);
            const double t0 = reloj();
            dibujar(d, AZAR + c, w, h, 8, c ? otra : una);
            const double dt = reloj() - t0;
            bp_close(d);
            if (dt < t[c]) t[c] = dt;
        }
    }
    COMPROBAR(memcmp(una, otra, (size_t)w * h * 4) == 0, "coste: el formulario no sale como el mismo contenido en la página");
    COMPROBAR(t[0] <= 1.8 * t[1] + 0.005, "coste: en un formulario %.1f ms; en la página, %.1f", 1000 * t[0], 1000 * t[1]);
    if (getenv("KRIPTA_PRUEBA_VER")) printf("coste: formulario %.1f ms, página %.1f ms\n", 1000 * t[0], 1000 * t[1]);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, AZAR, w, h, 1, otra);
    bp_close(d);
    COMPROBAR(memcmp(una, otra, (size_t)w * h * 4) == 0, "coste: con 8 hilos no sale como con 1");
    /* Un límite conocido del motor, no solo de un formulario con lienzo propio. Bajo varios bordes suavizados el formulario se queda en un
     * alfa de 0,99999, y desde 0,9999 se compone como opaco: se pierde lo poco que aún se vería del fondo, menos de 0,03 niveles. Solo
     * se nota si el color cae casi en medio de dos niveles, y 0,5 es 127,5 justo: con las letras de Liberation, un píxel de estos 5,7
     * millones sale 127 en el formulario y 128 en la página. Aquí se admite un nivel en unos pocos; con los demás colores, ninguno. */
    int peor = 0, distintos = 0;
    for (int c = 0; c < 2; c++) {
        d = pdf_abrir(&p);
        dibujar(d, AZAR + 2 + c, w, h, 8, c ? otra : una);
        bp_close(d);
    }
    for (size_t i = 0; i < (size_t)w * h * 4; i++) {
        const int dif = abs(una[i] - otra[i]);
        distintos += dif != 0;
        if (dif > peor) peor = dif;
    }
    COMPROBAR(peor <= 1 && distintos <= 16, "azul 127,5: el formulario se separa de la página %d niveles, en %d componentes", peor, distintos);
    if (getenv("KRIPTA_PRUEBA_VER")) printf("azul 127,5: %d componentes distintas, %d niveles como mucho\n", distintos, peor);
    for (int i = 0; i < AZAR + 4; i++) free(pag[i].b);
    for (int i = 0; i < AZAR; i++) { free(forma[i].b); free(dentro[i].b); }
    free(coste[0].b);
    free(coste[1].b);
    free(una);
    free(otra);
    pdf_liberar(&p);
    return resultado("lienzo_hijo");
}
