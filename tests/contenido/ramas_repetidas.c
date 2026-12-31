/* SPDX-License-Identifier: AGPL-3.0-only */
/* Ramas del árbol de páginas que repiten millones de veces la siguiente (Kripta Studios): comprimidas caben en unos cientos de KB, y
 * cada una que se lee son decenas de MB. Una lista enorme se lee; varias, unas dentro de otras, no, y lo demás sigue igual. */
#include "prueba.h"

enum { MILLON = 1 << 20, DE_MAS = MILLON + 1000 };

/* Dos páginas, la 3 y la 4. La primera cuelga de `niveles` ramas, y cada una lleva delante `veces` la rama vacía 5. */
static bp_doc *arbol(pdf *p, int niveles, int veces) {
    texto vacias = {0};
    for (int i = 0; i < veces; i++) anadir(&vacias, "5 0 R ", 6);
    pdf_objeto(p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(p, "<< /Type /Pages /Count 2 /MediaBox [0 0 90 90] /Kids [%s%d 0 R 4 0 R] >>", vacias.b ? vacias.b : "", niveles > 1 ? 6 : 3);
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R >>");
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R >>");
    pdf_objeto(p, "<< /Type /Pages /Parent 2 0 R /Count 0 /Kids [] >>");
    for (int i = 1; i < niveles; i++) {
        pdf_objeto(p, "<< /Type /Pages /Parent %d 0 R /Count 1 /Kids [%s%d 0 R] >>", i > 1 ? 4 + i : 2, vacias.b ? vacias.b : "",
                   i + 1 < niveles ? 6 + i : 3);
    }
    pdf_acabar(p);
    free(vacias.b);
    return pdf_abrir(p);
}

static void probar(int niveles, int veces, bool primera) {
    pdf p = {0};
    bp_doc *d = arbol(&p, niveles, veces);
    bp_page_box c;
    COMPROBAR(bp_page_count(d) == 2, "%d niveles de %d: %d páginas", niveles, veces, bp_page_count(d));
    COMPROBAR((bp_page_info(d, 0, &c) == 0) == primera, "%d niveles de %d: la primera", niveles, veces);
    COMPROBAR(bp_page_info(d, 1, &c) == 0 && c.x1 == 90, "%d niveles de %d: la segunda", niveles, veces);
    bp_close(d);
    pdf_liberar(&p);
}

int main(void) {
    probar(12, 0, true);
    probar(1, DE_MAS, true);
    probar(3, MILLON / 4, true);
    probar(3, MILLON / 2, false);
    probar(4, DE_MAS, false);
    return resultado("ramas_repetidas");
}
