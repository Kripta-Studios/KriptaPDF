/* SPDX-License-Identifier: AGPL-3.0-only */
/* Formularios unos dentro de otros con más texturas de las que caben en la caché (Kripta Studios; bp_form_hacer_sitio,
 * bp_form_en_uso_llenan). El lienzo diferido tiene en uso las que va a pintar, y no se pueden echar: si llenaran la caché, no se guardaría
 * ninguna más y cada nivel dibujaría otra vez todos los de dentro, el doble de trabajo en cada uno. Cada formulario pinta dos veces el
 * siguiente y, entre las dos, seis más del tamaño de la página. Con 2, 4 y 8 hilos, lo mismo que con 1, byte a byte, y sin dibujar muchas
 * más texturas: se cuentan (bp_doc.form_dibujadas), no se mide el tiempo. */
#include "bp_internal.h"
#include "prueba.h"

enum { LADO = 800, NIVELES = 8, SUELTOS = 6, PRIMERO = 5 };

int main(void) {
    static uint8_t uno[LADO * LADO * 4], varios[LADO * LADO * 4];
    pdf p = {0};
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&p, "<< /Type /Pages /Count 1 /Kids [3 0 R] >>");
    texto t = {0};
    for (int i = 0; i < NIVELES + SUELTOS; i++) poner(&t, "/F%d %d 0 R ", i, PRIMERO + i);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /XObject << %s >> >> >>", LADO, LADO, t.b);
    pdf_contenido(&p, "q /F0 Do Q q 1 0 0 1 5 5 cm /F0 Do Q");
    for (int i = 0; i < NIVELES + SUELTOS; i++) {
        texto c = {0};
        poner(&c, "%.2f .3 .%d rg %d %d 90 70 re f %d %d m %d 700 l 760 %d l h f", i / 20.0, i % 10, 40 * i, 30 * i, 700 - 40 * i, 20 * i, 300 + 20 * i, 60 * i);
        if (i + 1 < NIVELES) {
            poner(&c, " q 1 0 0 1 3 0 cm /F%d Do Q", i + 1);
            for (int k = 0; k < SUELTOS; k++) poner(&c, " /F%d Do", NIVELES + k);
            poner(&c, " q 1 0 0 1 0 3 cm /F%d Do Q", i + 1);
        }
        pdf_flujo(&p, c.b, c.n, "/Type /XObject /Subtype /Form /BBox [0 0 %d %d] /Resources << /XObject << %s >> >>", LADO, LADO, t.b);
        free(c.b);
    }
    free(t.b);
    pdf_acabar(&p);
    unsigned con_uno = 0;
    for (int hilos = 1; hilos <= 8; hilos *= 2) {
        bp_doc *d = pdf_abrir(&p);
        for (int vez = 1; vez <= 2; vez++) {
            const unsigned antes = __atomic_load_n(&d->form_dibujadas, __ATOMIC_RELAXED);
            dibujar(d, 0, LADO, LADO, hilos, hilos == 1 && vez == 1 ? uno : varios);
            const unsigned n = __atomic_load_n(&d->form_dibujadas, __ATOMIC_RELAXED) - antes;
            if (hilos == 1 && vez == 1) {
                con_uno = n;
                COMPROBAR(n > 0, "con 1 hilo no se ha contado ninguna textura");
                continue;
            }
            int mal = 0;
            for (int i = 0; i < LADO * LADO; i++) mal += memcmp(uno + 4 * i, varios + 4 * i, 4) != 0;
            COMPROBAR(mal == 0, "con %d hilos, dibujo %d: %d píxeles distintos", hilos, vez, mal);
            COMPROBAR(n <= 2 * con_uno, "con %d hilos, dibujo %d: %u texturas dibujadas; con 1 hilo, %u", hilos, vez, n, con_uno);
        }
        bp_close(d);
    }
    pdf_liberar(&p);
    return resultado("formularios_en_uso");
}
