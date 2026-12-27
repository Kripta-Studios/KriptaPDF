/* SPDX-License-Identifier: AGPL-3.0-only */
/* Un mosaico que no se puede leer por falta de memoria no se recuerda como uno que el árbol de bp_mesh_pat.c no representa (Kripta
 * Studios): la primera página falla en una reserva distinta cada vez, y la segunda, ya con memoria, tiene que salir como en un
 * documento que no ha fallado, y sin ningún patrón apuntado. La celda lleva curvas, muchos trazados, un recorte, un formulario y otro
 * mosaico. */
#include "kripta_profile.h"
#include "bp_internal.h"
#include "prueba.h"
#include "falla_memoria.h"

#if FALLA_MEMORIA
enum { LADO = 120 };

static bp_doc *documento(pdf *p) {
    pdf_arbol(p, 2, 3, 2);
    for (int i = 0; i < 2; i++) {
        pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << /Pattern << /P 7 0 R >> >> >>",
                   LADO, LADO, 4 + 2 * i);
        pdf_contenido(p, "/Pattern cs /P scn 3 3 113 111 re f");
    }
    char celda[8000];
    int n = snprintf(celda, sizeof(celda), "0 0 38 38 re W n .2 .5 .9 rg 4 4 m 9 30 25 33 34 6 c h f 1 .3 .1 RG 1.5 w 2 2 9 7 re S ");
    for (int i = 0; i < 90; i++) n += snprintf(celda + n, sizeof(celda) - (size_t)n, "%d %d m %d %d l %d %d l h ", i % 10 * 3, i / 10 * 4, i % 10 * 3 + 2, i / 10 * 4, i % 10 * 3 + 1, i / 10 * 4 + 3);
    n += snprintf(celda + n, sizeof(celda) - (size_t)n, "f /F Do /Pattern cs /Q scn 20 20 11 9 re f");
    pdf_flujo(p, celda, (size_t)n, "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 40 40] /XStep 40.3 /YStep 41.7"
              " /Resources << /XObject << /F 8 0 R >> /Pattern << /Q 9 0 R >> >>");
    static const char forma[] = ".1 .7 .3 rg 1 1 m 12 2 l 7 11 l h f", chica[] = "0 g 0 0 m 2 0 l 1 2 l h f";
    pdf_flujo(p, forma, sizeof(forma) - 1, "/Type /XObject /Subtype /Form /BBox [0 0 20 20] /Matrix [1 0 0 1 12 12]");
    pdf_flujo(p, chica, sizeof(chica) - 1, "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 3 3] /XStep 3 /YStep 3"
              " /Resources << >>");
    pdf_acabar(p);
    return pdf_abrir(p);
}

static int apuntados(const bp_doc *d) {
    int n = 0;
    for (size_t i = 0; i < sizeof(d->pat_rechazados) / sizeof(d->pat_rechazados[0]); i++) n += d->pat_rechazados[i] != 0;
    return n;
}

int main(void) {
    static uint8_t buena[LADO * LADO * 4], im[LADO * LADO * 4];
    pdf p = {0};
    bp_doc *d = documento(&p);
    dibujar(d, 1, LADO, LADO, 1, buena);
    COMPROBAR(apuntados(d) == 0, "el árbol ya no representa este mosaico: la prueba no vale");
    bp_close(d);
    int hechas = 0, mal = 0, recordados = 0;
    for (cual = cuenta = 0; cuenta >= cual; cual++) { /* hasta que esa petición ya no se hace */
        d = pdf_abrir(&p);
        bp_render_opts opc = {0};
        opc.num_threads = 1;
        cuenta = 0;
        activo = 1;
        (void)bp_render_page(d, 0, LADO, LADO, &opc, im);
        activo = 0;
        const int pedidas = cuenta, rec = apuntados(d);
        dibujar(d, 1, LADO, LADO, 1, im);
        const bool otra = memcmp(im, buena, sizeof(im)) != 0;
        bp_close(d);
        hechas++;
        recordados += rec != 0;
        mal += otra;
        if ((rec || otra) && mal + recordados < 12)
            printf("  falla la reserva %d de %d: %d patrones apuntados%s\n", cual, pedidas, rec, otra ? ", y la segunda página cambia" : "");
    }
    pdf_liberar(&p);
    COMPROBAR(hechas > 50 && !mal && !recordados, "%d fallos de memoria: %d con patrones apuntados, %d con otra segunda página", hechas,
              recordados, mal);
    return resultado("mosaico_sin_memoria");
}
#else
int main(void) {
    printf("mosaico_sin_memoria: no se puede probar aquí\n");
    return 0;
}
#endif
