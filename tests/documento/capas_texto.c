/* SPDX-License-Identifier: AGPL-3.0-only */
/* El texto oculto con el que acaba una página puede quedar guardado, con su máscara, hasta después del contenido, cuando se funde el
 * papel o se pintan las anotaciones (Kripta Studios; ISO 32000-1, 8.11.3.2): no se ve, y nadie lee una máscara ya soltada. */
#if defined(__GLIBC__) || defined(__linux__)
#include <malloc.h>
#endif

#include "prueba.h"

#define FONDO "1 0.8 0 rg 0 0 1000 1000 re f "
/* más q de los que caben en la pila del intérprete (BP_MAX_GSTATE) */
#define Q8 "q q q q q q q q "
#define Q56 Q8 Q8 Q8 Q8 Q8 Q8 Q8
#define Q72 Q56 Q8 Q8
#define LETRAS "BT /F 300 Tf 0 0 0.6 rg 50 100 Td (HMHM) Tj 0 300 Td (MHMH) Tj 0 300 Td (HHMM) Tj ET "

int main(void) {
#if defined(M_PERTURB)
    mallopt(M_PERTURB, 0xAA); /* lo que se suelta deja de ser cero; en macOS lo hace MallocScribble */
#endif
    static const char *const contenido[] = {
        FONDO,
        FONDO LETRAS, /* las letras se ven si nada las oculta */
        FONDO "/OC /A BDC " LETRAS "EMC",
        FONDO "/OC /A BDC " LETRAS, /* sin cerrar */
        FONDO "/OC /A BDC " LETRAS "EMC /OC /A BDC " LETRAS "EMC",
        FONDO "q /OC /A BDC " LETRAS "Q " LETRAS "EMC",
        FONDO "/OC /A BDC q " LETRAS "Q EMC",
        FONDO "/OC /A BDC 0 0 900 900 re W n " LETRAS "EMC",
        FONDO "q 0 0 900 900 re W n /OC /A BDC " LETRAS "EMC Q",
        FONDO "/X Do",
        FONDO Q56 "/OC /A BDC " Q8 Q8 LETRAS "EMC",
        FONDO "/OC /A BDC " Q72 LETRAS "EMC",
        FONDO "/OC /A BDC " Q72 "0 0 900 900 re W n " LETRAS "EMC",
        FONDO "/OC /A BDC " Q72 LETRAS,
    };
    enum { LADO = 1000, PAGINAS = sizeof(contenido) / sizeof(contenido[0]), PRIMERA = 7 };
    const size_t bytes = (size_t)LADO * LADO * 4u;
    uint8_t *bien = (uint8_t *)malloc(bytes), *px = (uint8_t *)malloc(bytes);
    if (!bien || !px) return 2;
    for (int anotada = 0; anotada < 2; anotada++) {
        pdf p = {0};
        texto hijas = {0};
        for (int i = 0; i < PAGINAS; i++) poner(&hijas, " %d 0 R", PRIMERA + 2 * i);
        pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R /OCProperties << /OCGs [3 0 R] /D << /OFF [3 0 R] >> >> >>");
        pdf_objeto(&p, "<< /Type /Pages /Count %d /MediaBox [0 0 1000 1000] /Kids [%s ] /Resources << /Properties << /A 3 0 R >> "
                   "/Font << /F 4 0 R >> /XObject << /X 5 0 R >> >> >>", PAGINAS, hijas.b);
        pdf_objeto(&p, "<< /Type /OCG /Name (no) >>");
        pdf_objeto(&p, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica-Bold >>");
        static const char formulario[] = "/OC /A BDC " LETRAS "EMC";
        pdf_flujo(&p, formulario, sizeof(formulario) - 1u, "/Type /XObject /Subtype /Form /BBox [0 0 1000 1000] /Resources << "
                  "/Properties << /A 3 0 R >> /Font << /F 4 0 R >> >>");
        pdf_flujo(&p, "0 0.5 0 rg 0 0 40 40 re f", 25, "/Type /XObject /Subtype /Form /BBox [0 0 40 40]");
        for (int i = 0; i < PAGINAS; i++) {
            pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /Contents %d 0 R %s >>", PRIMERA + 2 * i + 1, anotada
                       ? "/Annots [<< /Type /Annot /Subtype /Stamp /F 4 /Rect [900 900 940 940] /AP << /N 6 0 R >> >>]" : "");
            pdf_contenido(&p, contenido[i]);
        }
        pdf_acabar(&p);
        for (int hilos = 1; hilos <= 8; hilos *= 2) {
            bp_doc *d = pdf_abrir(&p);
            dibujar(d, 0, LADO, LADO, hilos, bien);
            for (int i = 1; i < PAGINAS; i++) {
                dibujar(d, i, LADO, LADO, hilos, px);
                COMPROBAR((memcmp(px, bien, bytes) != 0) == (i == 1), "página %d%s, %d hilos: %s", i + 1,
                          anotada ? " con una anotación" : "", hilos, i == 1 ? "no se ven las letras" : "se ve lo oculto");
            }
            bp_close(d);
        }
        free(hijas.b);
        pdf_liberar(&p);
    }
    free(bien);
    free(px);
    return resultado("capas_texto");
}
