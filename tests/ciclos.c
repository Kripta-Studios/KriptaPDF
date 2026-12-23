/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de objetos que se necesitan a sí mismos para leerse (Kripta Studios; ISO 32000-1, 7.3.8 y 7.5.7). El fichero está
 * roto, pero el documento se abre y la página sale verde en vez de llamarse sin fin hasta acabar con la pila:
 *  - el contenido y otro stream se dan uno a otro como /Length;
 *  - el contenido tiene como /Length un objeto de un object stream cuyo /N está en él mismo;
 *  - el mismo, y su /Length también. Sale con 0 si todo va bien. */
#include "prueba.h"

enum { LADO = 32, CONTENIDO = 4, OTRO = 5, XREF = 6, DENTRO = 7, TAMANO = 8 }; /* números de objeto */
#define VERDE "0 1 0 rg 0 0 32 32 re f"

static void entrada(texto *x, int tipo, size_t donde) {
    const uint8_t e[6] = {(uint8_t)tipo, (uint8_t)(donde >> 24), (uint8_t)(donde >> 16), (uint8_t)(donde >> 8),
                          (uint8_t)donde, 0};
    anadir(x, e, sizeof(e));
}

/* El objeto OTRO lleva ese diccionario; el DENTRO es el primero del object stream OTRO. */
static void probar(int caso, int largo, const char *otro) {
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 32 32] /Contents %d 0 R >>", CONTENIDO);
    pdf_objeto(&p, "<< /Length %d 0 R >>\nstream\n" VERDE "\nendstream", largo);
    pdf_objeto(&p, "<< %s >>\nstream\n%d 0 23\nendstream", otro, DENTRO);
    texto x = {0};
    const size_t xref = p.t.n;
    entrada(&x, 0, 0);
    for (int i = 1; i < XREF; i++) entrada(&x, 1, p.pos[i - 1]);
    entrada(&x, 1, xref);
    entrada(&x, 2, OTRO);
    pdf_flujo(&p, x.b, x.n, "/Type /XRef /Size %d /W [1 4 1] /Root 1 0 R", TAMANO);
    poner(&p.t, "startxref\n%zu\n%%%%EOF\n", xref);
    bp_doc *d = pdf_abrir(&p);
    static uint8_t a[LADO * LADO * 4];
    dibujar_igual(d, 0, LADO, a);
    comprobar_punto(a, LADO, caso, 16, 16, (const uint8_t[3]){0, 255, 0}, 0);
    bp_close(d);
    free(x.b);
    pdf_liberar(&p);
}

int main(void) {
    probar(0, OTRO, "/Length 4 0 R");
    probar(1, DENTRO, "/Type /ObjStm /N 7 0 R /First 4 /Length 6");
    probar(2, DENTRO, "/Type /ObjStm /N 7 0 R /First 4 /Length 7 0 R");
    return resultado("ciclos");
}
