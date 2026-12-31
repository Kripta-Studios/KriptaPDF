/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba del orden de pintado en un formulario de más de 4 MiB comprimidos (Kripta Studios; bp_sitio_ejecutar). Con cuatro hilos o más
 * se lee en paralelo y pinta directamente en la página: un texto largo o un grupo grande no puede quedarse en el lienzo aplazado, o
 * saldría encima de los trazos que van después. */
#include "prueba.h"

enum { LADO = 1100, BYTES = LADO * LADO * 4, RELLENO = 4400000 };
static uint8_t uno[BYTES], varios[BYTES];

static void caso(const char *que, const char *pinta) {
    static const char nada[] = "1 2 m 3 4 l n\n"; /* no pinta: solo ocupa */
    pdf p = {0};
    texto c = {0};
    poner(&c, "%s", pinta);
    while (c.n < RELLENO) anadir(&c, nada, sizeof(nada) - 1);
    texto z = zlib_sin_comprimir(c.b, c.n);
    free(c.b);
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 600 600] /Contents 4 0 R /Resources << /XObject << /F 5 0 R >> >> >>");
    pdf_contenido(&p, "/F Do");
    pdf_flujo(&p, z.b, z.n, "/Type /XObject /Subtype /Form /BBox [0 0 600 600] /Filter /FlateDecode /Resources << /XObject << /G 6 0 R >>"
              " /ExtGState << /A << /ca .6 >> >> /Font << /H << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> >> >>");
    free(z.b);
    const char grupo[] = ".2 .2 .9 rg 20 20 560 560 re f";
    pdf_flujo(&p, grupo, sizeof(grupo) - 1, "/Type /XObject /Subtype /Form /BBox [0 0 600 600] /Group << /S /Transparency /I true >>");
    pdf_acabar(&p);
    for (int hilos = 1; hilos <= 8; hilos *= 2) {
        bp_doc *d = pdf_abrir(&p);
        uint8_t *px = hilos == 1 ? uno : varios;
        dibujar(d, 0, LADO, LADO, hilos, px);
        bp_close(d);
        int n = 0, rojos = 0;
        for (int i = 0; i < BYTES; i += 4) {
            n += memcmp(uno + i, px + i, 4) != 0;
            rojos += px[i] == 255 && px[i + 1] == 0 && px[i + 2] == 0;
        }
        COMPROBAR(n == 0, "%s: %d píxeles distintos con 1 hilo y con %d", que, n, hilos);
        COMPROBAR(rojos > 40000, "%s, con %d hilos: el trazo, que va el último, no está encima (%d píxeles)", que, hilos, rojos);
    }
    pdf_liberar(&p);
}

int main(void) {
    static const char trazo[] = "1 0 0 RG 24 w 2 J 0 100 m 600 500 l 300 20 l S\n";
    texto lineas = {0}, t = {0};
    for (int y = 20; y < 580; y += 40) {
        poner(&lineas, "BT /H 14 Tf 10 %d Td .1 .5 .2 rg (", y);
        for (int k = 0; k < 7; k++) poner(&lineas, "Sg8%%&@ABRSgq");
        poner(&lineas, ") Tj ET\n");
    }
    poner(&t, "%s%s", lineas.b, trazo);
    caso("texto y trazo", t.b);
    free(t.b);
    t = (texto){0};
    poner(&t, "0 0 1 RG 9 w 0 300 m 600 310 l S\n%s%s", lineas.b, trazo);
    caso("trazo, texto y trazo", t.b);
    free(t.b);
    t = (texto){0};
    poner(&t, "q /A gs /G Do Q\n%s", trazo);
    caso("grupo y trazo", t.b);
    free(t.b);
    free(lineas.b);
    return resultado("orden_paralelo");
}
