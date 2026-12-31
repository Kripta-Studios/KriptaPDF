/* SPDX-License-Identifier: AGPL-3.0-only */
/* Un grupo del tamaño de la página que empieza por un formulario dentro de un recorte (Kripta Studios; src/dibujo/kripta_lienzo_recortes.inc,
 * bp_ld_mano_empezar): el formulario se pinta aparte y la lista del grupo, aún sin nada, sigue abierta. Si se cerrara, todo lo de detrás
 * se pintaría en un hilo sobre una superficie del tamaño de la página. Los mismos bytes con 1 hilo, que no lleva lista, y con más. */
#include "prueba.h"

extern unsigned bp_ld_vaciados_hijos; /* kripta_lienzo.inc: veces que se vacía la lista de un grupo */

enum { ANCHO = 900, ALTO = 1200, CASOS = 4 };
static uint8_t uno[ANCHO * ALTO * 4], otra[ANCHO * ALTO * 4];

int main(void) {
    static const char *const nombres[CASOS] = {"con el recorte de la página", "con otro recorte", "translúcido", "el formulario, al final"};
    pdf p = {0};
    pdf_arbol(&p, CASOS, 3, 3);
    for (int k = 0; k < CASOS; k++) {
        static const char formulario[] = "q .8 .2 .1 rg 3 3 60 40 re f 0 0 1 RG 2 w 5 5 m 50 90 l 90 20 l S Q\n";
        texto t = {0};
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << /XObject << /G %d 0 R >> "
                       "/ExtGState << /A << /ca .5 >> >> >> >>", ANCHO, ALTO, 4 + 3 * k, 5 + 3 * k);
        pdf_contenido(&p, k == 2 ? "/A gs /G Do" : "/G Do");
        if (k < 3) poner(&t, "q %s re W* n q .97 0 0 1.01 267 834 cm /F Do Q Q\n", k == 1 ? "250 800 90 120.5" : "0 0 900 1200");
        for (int i = 0; i < 400; i++) {
            poner(&t, "q 0 0 900 1200 re W* n .%d .3 .%d rg BT /T 11 Tf %d %d Td (grupo %d) Tj ET Q\n", 1 + i % 9, 1 + i % 7, 20 + 105 * (i % 8), 1150 - 22 * (i / 8), i);
        }
        if (k == 3) poner(&t, "q 0 0 900 1200 re W* n q .97 0 0 1.01 267 834 cm /F Do Q Q\n");
        pdf_flujo(&p, t.b, t.n, "/Type /XObject /Subtype /Form /BBox [0 0 %d %d] /Group << /S /Transparency >> "
                                "/Resources << /Font << /T %d 0 R >> /XObject << /F %d 0 R >> >>", ANCHO, ALTO, 3 + 3 * CASOS, 4 + 3 * CASOS);
        free(t.b);
        if (k == CASOS - 1) {
            pdf_objeto(&p, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
            pdf_flujo(&p, formulario, strlen(formulario), "/Type /XObject /Subtype /Form /BBox [0 0 95 95] /Matrix [.9 0 0 .8 0 0]");
        }
    }
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    for (int k = 0; k < CASOS; k++) {
        dibujar(d, k, ANCHO, ALTO, 1, uno);
        for (int hilos = 2; hilos <= 8; hilos *= 2) {
            const unsigned antes = bp_ld_vaciados_hijos;
            dibujar(d, k, ANCHO, ALTO, hilos, otra);
            COMPROBAR(memcmp(uno, otra, sizeof(uno)) == 0, "%s: distinta con %d hilos", nombres[k], hilos);
            COMPROBAR(bp_ld_vaciados_hijos == antes, "%s, %d hilos: la lista del grupo se vacía %u veces", nombres[k], hilos, bp_ld_vaciados_hijos - antes);
        }
    }
    bp_close(d);
    pdf_liberar(&p);
    return resultado("grupo_primero");
}
