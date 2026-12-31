/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las filas sin nada dentro de una franja del lienzo diferido (Kripta Studios; src/dibujo/kripta_lienzo_franjas.inc,
 * bp_ld_tramos_de, bp_ld_franja_lisa y bp_ld_pintar_grupo; ISO 32000-1, 11.4). Una franja son 16 filas. Las filas a las que
 * no llega ninguna operación salen lisas en la página, y en un grupo ni se ponen a cero ni se componen. Tienen que salir los
 * mismos bytes que con 1 hilo, que no usa lienzo diferido.
 *  - Páginas al azar con poco dentro: líneas de texto sueltas, rayas de una fila o menos pegadas al borde de una franja,
 *    puntos, rectángulos y recortes; en la página o en un formulario con /Group, entero o más pequeño que la página, girado,
 *    con alfa o con otro modo de fusión, y con otro grupo dentro. Unas pocas llevan además un trazo, que saca la franja del
 *    camino de las columnas. Una de cada seis, al triple.
 *  - Una fila sí y otra no: rayas de una fila cada dos, a lo ancho, dentro de un grupo con alfa. */
#include "prueba.h"

enum { AZAR = 60, ANCHO = 640, ALTO = 640, GRANDE = 3, FRANJA = 16 };

static uint32_t semilla = 20261227u;
static uint32_t azar(uint32_t n) {
    semilla = semilla * 1664525u + 1013904223u;
    return (semilla >> 8) % n;
}
static double sitio(double a, double b) { return a + (b - a) * azar(100000) / 100000.0; }

/* Una altura pegada al borde de una franja (la página mide un múltiplo de FRANJA y un punto es un píxel), o cualquiera. */
static double altura(void) {
    static const double cerca[] = {-1.0, -0.5, -0.25, 0.0, 0.25, 0.5, 1.0};
    if (azar(3) == 0) return sitio(4, ALTO - 4);
    return FRANJA * (1 + (int)azar(ALTO / FRANJA - 2)) + cerca[azar(7)];
}

static void color(texto *t) {
    static const char *const v[] = {"0", ".5", "1", ".25", ".8"};
    poner(t, "%s %s %s rg %s %s %s RG\n", v[azar(5)], v[azar(5)], v[azar(5)], v[azar(5)], v[azar(5)], v[azar(5)]);
}

/* n cosas sueltas. trazos: alguna puede ser un trazo. dentro: puede colocar el grupo /H. */
static void sueltas(texto *t, int n, bool trazos, bool dentro) {
    for (int k = 0; k < n; k++) {
        const double x = sitio(-20, ANCHO - 60), y = altura();
        color(t);
        switch (azar(dentro ? 9 : 8)) {
        case 0: case 1: /* una línea de texto */
            poner(t, "BT /T %d Tf %.3f %.3f Td (Fila %d de la franja) Tj ET\n", 5 + (int)azar(24), x, y, (int)azar(1000));
            break;
        case 2: /* raya de una fila o menos */
            poner(t, "%.2f %.2f %.2f %.2f re f\n", x, y, sitio(1, ANCHO), 0.25 * (1 + (int)azar(6)));
            break;
        case 3: /* punto */
            poner(t, "%.2f %.2f %.2f %.2f re f\n", x, y, 0.5 + azar(3) / 2.0, 0.5 + azar(3) / 2.0);
            break;
        case 4: /* rectángulo de varias franjas */
            poner(t, "%.2f %.2f %.2f %.2f re f\n", x, y, sitio(2, 200), sitio(2, 90));
            break;
        case 5: /* triángulo */
            poner(t, "%.2f %.2f m %.2f %.2f l %.2f %.2f l f\n", x, y, x + sitio(5, 150), y + sitio(-40, 40), x + sitio(5, 150), y + sitio(-40, 40));
            break;
        case 6: /* recorte, y dentro una raya y un texto */
            if (azar(2)) poner(t, "q %.2f %.2f %.2f %.2f re W n ", x, y - 6, sitio(20, 300), sitio(3, 40));
            else poner(t, "q %.2f %.2f m %.2f %.2f %.2f %.2f %.2f %.2f c h W n ", x, y, x + 120, y, x + 120, y + 60, x, y + 60);
            poner(t, "%.2f %.2f %.2f 1 re f BT /T 9 Tf %.3f %.3f Td (dentro del recorte) Tj ET Q\n", x - 10, y, sitio(30, 400), x, y + 2);
            break;
        case 7: /* un trazo, o un rectángulo más */
            if (trazos && azar(3) == 0) poner(t, "%.2f w %.2f %.2f m %.2f %.2f l S\n", 0.3 + azar(40) / 10.0, x, y, x + sitio(10, 300), y + sitio(-30, 30));
            else poner(t, "%.2f %.2f %.2f %.2f re f\n", x, y, sitio(1, 60), sitio(0.3, 3));
            break;
        default: /* otro grupo dentro */
            poner(t, "q %s%.3f 0 0 %.3f %.2f %.2f cm /H Do Q\n", azar(2) ? "/A gs " : "", 0.4 + azar(8) / 10.0, 0.4 + azar(8) / 10.0, x, sitio(0, ALTO / 2));
            break;
        }
    }
}

int main(void) {
    pdf p = {0};
    const int paginas = AZAR + 1, tras = 3 + 2 * paginas, fuente = tras + 2 * AZAR + 1;
    pdf_arbol(&p, paginas, 3, 2);
    texto pag[AZAR + 1] = {{0}}, forma[AZAR] = {{0}}, dentro[AZAR] = {{0}}, rayas = {0};
    for (int i = 0; i < AZAR; i++) {
        const bool trazos = i % 5 == 4;
        if (azar(3) == 0) { color(&pag[i]); poner(&pag[i], "%.2f %.2f %.2f %.2f re f\n", sitio(0, 300), altura(), sitio(50, 400), sitio(1, 200)); }
        if (azar(4) == 0) sueltas(&pag[i], 1 + (int)azar(5), trazos, false);
        static const char *const estado[] = {"", "", "/A gs ", "/M gs ", "/A gs /M gs "};
        if (azar(5) == 0) poner(&pag[i], "q %s%.3f %.3f %.3f %.3f %.2f %.2f cm /G Do Q\n", estado[azar(5)], 0.9, sitio(-0.3, 0.3), sitio(-0.3, 0.3), 0.9, sitio(0, 80), sitio(0, 80));
        else if (azar(4) == 0) poner(&pag[i], "q %s1 0 0 1 %d %d cm /G Do Q\n", estado[azar(5)], (int)azar(40) - 20, FRANJA * ((int)azar(5) - 2) + (int)azar(2));
        else poner(&pag[i], "q %s/G Do Q\n", estado[azar(5)]);
        if (azar(3) == 0) sueltas(&pag[i], 1 + (int)azar(4), trazos, false);
        sueltas(&forma[i], 3 + (int)azar(12), trazos, true);
        sueltas(&dentro[i], 1 + (int)azar(4), false, false);
    }
    for (int y = 1; y < ALTO; y += 2) poner(&rayas, ".%d .2 .%d rg %d %d %d 1 re f\n", y % 10, (y / 3) % 10, 8 + y % 7, y, ANCHO - 30);
    poner(&pag[AZAR], "1 1 .8 rg 0 0 %d %d re f /A gs /G Do\n", ANCHO, ALTO);
    for (int i = 0; i < paginas; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << /XObject << /G %d 0 R >> "
                       "/ExtGState << /A << /ca .6 /CA .6 >> /M << /BM /Multiply >> >> /Font << /T %d 0 R >> >> >>",
                   ANCHO, ALTO, 4 + 2 * i, i < AZAR ? tras + 2 * i : fuente - 1, fuente);
        pdf_contenido(&p, pag[i].b);
    }
    for (int i = 0; i < AZAR; i++) {
        const bool chico = azar(4) == 0, grupo = azar(4) != 0;
        pdf_flujo(&p, forma[i].b, forma[i].n, "/Type /XObject /Subtype /Form /BBox [%d %d %d %d] %s/Resources << /XObject << /H %d 0 R >> "
                  "/ExtGState << /A << /ca .5 >> >> /Font << /T %d 0 R >> >>",
                  chico ? 60 : 0, chico ? 50 : 0, chico ? ANCHO - 90 : ANCHO, chico ? ALTO - 70 : ALTO, grupo ? "/Group << /S /Transparency >> " : "", tras + 2 * i + 1, fuente);
        pdf_flujo(&p, dentro[i].b, dentro[i].n, "/Type /XObject /Subtype /Form /BBox [0 0 %d %d] /Group << /S /Transparency >> /Resources << /Font << /T %d 0 R >> >>",
                  ANCHO / 2, ALTO / 2, fuente);
    }
    pdf_flujo(&p, rayas.b, rayas.n, "/Type /XObject /Subtype /Form /BBox [0 0 %d %d] /Group << /S /Transparency >>", ANCHO, ALTO);
    pdf_objeto(&p, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
    pdf_acabar(&p);

    static const int hilos[] = {1, 2, 4, 8};
    const size_t tam = (size_t)GRANDE * ANCHO * GRANDE * ALTO * 4;
    uint8_t *una = (uint8_t *)malloc(tam), *otra = (uint8_t *)malloc(tam);
    if (!una || !otra) return 2;
    for (int k = 0; k < paginas; k++) {
        const int f = k % 6 == 5 ? GRANDE : 1, w = f * ANCHO, h = f * ALTO;
        for (size_t i = 0; i < sizeof(hilos) / sizeof(hilos[0]); i++) {
            bp_doc *d = pdf_abrir(&p);
            memset(i ? otra : una, 1 + (int)i, (size_t)w * h * 4); /* lo que no se escriba, que se vea */
            dibujar(d, k, w, h, hilos[i], i ? otra : una);
            bp_close(d);
            if (i) COMPROBAR(memcmp(una, otra, (size_t)w * h * 4) == 0, "página %d a %d x %d: con %d hilos no sale como con 1", k + 1, w, h, hilos[i]);
        }
    }
    for (int i = 0; i < AZAR + 1; i++) free(pag[i].b);
    for (int i = 0; i < AZAR; i++) { free(forma[i].b); free(dentro[i].b); }
    free(rayas.b);
    free(una);
    free(otra);
    pdf_liberar(&p);
    return resultado("franja_filas");
}
