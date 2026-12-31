/* SPDX-License-Identifier: AGPL-3.0-only */
/* La primera escritura de una celda grande usa la misma preparación de memoria que
 * la de la página. Solo la celda supera los 2 MiB en las llamadas que cuenta esta prueba. */
#include "kripta_profile.h"
#define _POSIX_C_SOURCE 200809L
#include "bp_internal.h"
#include "prueba.h"

static int grandes;
static void contar(void *p, size_t n) {
    if (p && n >= 2u * 1024u * 1024u) __atomic_add_fetch(&grandes, 1, __ATOMIC_RELAXED);
    bp_memoria_partir(p, n);
}
#define bp_memoria_partir contar
#include "contenido/bp_render.c"
#undef bp_memoria_partir

int main(void) {
    enum { LADO = 480 };
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R"
                   " /Resources << /Pattern << /P 5 0 R >> >> >>", LADO, LADO);
    pdf_contenido(&p, "/Pattern cs /P scn 0 0 480 480 re f");
    const char celda[] = "/G gs 0 .4 .8 rg 0 0 160 160 re f 1 .2 .3 rg 51 24 72 120 re f";
    pdf_flujo(&p, celda, sizeof(celda) - 1, "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1"
              " /BBox [0 0 160 160] /XStep 165.75 /YStep 162.25 /Resources << /ExtGState << /G << /ca .75 >> >> >>");
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    static uint8_t ref[LADO * LADO * 4], buf[LADO * LADO * 4];
    dibujar(d, 0, LADO, LADO, 8, ref);
    COMPROBAR(grandes == 1, "celdas grandes preparadas para varios hilos, %d", grandes);
    for (int h = 1; h <= 4; h *= 2) {
        dibujar(d, 0, LADO, LADO, h, buf);
        COMPROBAR(memcmp(ref, buf, sizeof(buf)) == 0, "mosaico distinto con %d hilos", h);
    }
    comprobar_ventanas(d, 0, LADO, 80);
    bp_close(d);
    pdf_liberar(&p);
    return resultado("mosaico_memoria_celda");
}
