/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los object streams con un /N que no cabe en su cabecera (Kripta Studios; ISO 32000-1, 7.5.7). Al abrir un
 * fichero de más de 4096 páginas, cada hilo lee varios flujos con la misma memoria: primero salen los de /N cerca de
 * 2^62 y después los de 20 000 objetos de verdad, que escribirían fuera de ella si el /N falso se hubiera dado por
 * bueno. El documento tiene que abrirse. Sale con 0 si todo va bien. */
#include "prueba.h"

enum { FALSOS = 40, LARGOS = 20, OBJETOS = 20000, PAGINAS = 5000 };
enum { FLUJO = 4, XREF = FLUJO + FALSOS + LARGOS, PRIMERO = 200, TAMANO = 1000 }; /* números de objeto */
static const char fichero[] = "kripta_objstm.pdf";

static void entrada(texto *x, int tipo, size_t donde) {
    const uint8_t e[7] = {(uint8_t)tipo, (uint8_t)(donde >> 24), (uint8_t)(donde >> 16), (uint8_t)(donde >> 8),
                          (uint8_t)donde, 0, 0};
    anadir(x, e, sizeof(e));
}

/* Catálogo, /Pages (dice PAGINAS, aunque solo está la primera), la página, los flujos desde FLUJO y la tabla de
 * referencias en XREF. El objeto PRIMERO + i es el primero del flujo i. */
static pdf pdf_de_prueba(void) {
    pdf p = {0};
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&p, "<< /Type /Pages /Count %d /Kids [3 0 R] >>", PAGINAS);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] >>");
    for (int i = 0; i < FALSOS + LARGOS; i++) {
        const bool falso = i < FALSOS;
        texto t = {0};
        poner(&t, "%d 0", PRIMERO + i);
        for (int k = 1; k < (falso ? 4 : OBJETOS); k++) poner(&t, " 900 1");
        poner(&t, " ");
        const size_t cabecera = t.n;
        poner(&t, "<< /A 1 >>");
        pdf_flujo(&p, t.b, t.n, "/Type /ObjStm /N %lld /First %zu",
                  falso ? 4611686018427387908LL : (long long)OBJETOS, cabecera);
        free(t.b);
    }
    texto x = {0};
    const size_t xref = p.t.n;
    for (int i = 0; i < TAMANO; i++) {
        if (i >= 1 && i < XREF) entrada(&x, 1, p.pos[i - 1]);
        else if (i == XREF) entrada(&x, 1, xref);
        else if (i >= PRIMERO && i < PRIMERO + FALSOS + LARGOS) entrada(&x, 2, (size_t)(FLUJO + i - PRIMERO));
        else entrada(&x, 0, 0);
    }
    pdf_flujo(&p, x.b, x.n, "/Type /XRef /Size %d /W [1 4 2] /Root 1 0 R", TAMANO);
    poner(&p.t, "startxref\n%zu\n%%%%EOF\n", xref);
    free(x.b);
    return p;
}

int main(void) {
    pdf doc = pdf_de_prueba();
    FILE *f = fopen(fichero, "wb"); /* los flujos se leen así solo desde un fichero */
    COMPROBAR(f && fwrite(doc.t.b, 1, doc.t.n, f) == doc.t.n, "no se puede escribir %s", fichero);
    if (f) fclose(f);
    for (int vez = 0; vez < 3; vez++) {
        char err[256] = "";
        bp_doc *d = bp_open_file(fichero, err, sizeof(err));
        COMPROBAR(d, "bp_open_file: %s", err);
        if (!d) break;
        COMPROBAR(bp_page_count(d) == PAGINAS, "%d páginas, se esperaban %d", bp_page_count(d), PAGINAS);
        bp_close(d);
    }
    remove(fichero);
    pdf_liberar(&doc);
    return resultado("objstm");
}
