/* SPDX-License-Identifier: AGPL-3.0-only */
/* Lo que dice la estructura del documento (ISO 32000-1, 7.3.7, 7.5.6, 7.5.8.4 y 7.7.3.4): null es como no estar, cientos de
 * actualizaciones seguidas, archivos híbridos y lo que hereda la primera página de un árbol de más de 4096. */
#include "prueba.h"

enum { LADO = 100, PAGINAS = 4200, OBJETOS = PAGINAS + 40 };
static const uint8_t ROJO[3] = {255, 0, 0}, VERDE[3] = {0, 255, 0}, BLANCO[3] = {255, 255, 255};

static void comprobar_pagina(bp_doc *d, const char *que, double ancho, double alto, int giro) {
    bp_page_box c = {0};
    COMPROBAR(bp_page_info(d, 0, &c) == 0, "%s: bp_page_info", que);
    COMPROBAR(c.x1 - c.x0 == ancho && c.y1 - c.y0 == alto && c.rotate == giro, "%s: %g x %g, giro %d; se esperaba %g x %g, giro %d",
              que, c.x1 - c.x0, c.y1 - c.y0, c.rotate, ancho, alto, giro);
}

/* Una entrada null, directa o por referencia, no tapa lo heredado. */
static void nulos(void) {
    pdf p = {0};
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&p, "<< /Type /Pages /Count 1 /Kids [3 0 R] /MediaBox [0 0 100 100] /Rotate 180 "
                   "/Resources << /ExtGState << /G << /ca 0 >> >> >> >>");
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox null /Rotate 5 0 R /Resources null /CropBox null /Contents 4 0 R >>");
    pdf_contenido(&p, "1 0 0 rg 0 0 50 100 re f /G gs 0 1 0 rg 50 0 50 100 re f");
    pdf_objeto(&p, "null");
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    comprobar_pagina(d, "null", 100, 100, 180);
    static uint8_t px[LADO * LADO * 4];
    dibujar_igual(d, 0, LADO, px);
    comprobar_punto(px, LADO, 0, 75, 50, ROJO, 0);
    comprobar_punto(px, LADO, 0, 25, 50, BLANCO, 0);
    bp_close(d);
    pdf_liberar(&p);
}

/* n actualizaciones que no cambian nada: la primera sección, la única que tiene el contenido, está al final de la cadena.
 * Con ciclo, su /Prev vuelve a la última. */
static void actualizaciones(int n, bool ciclo) {
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R >>");
    pdf_contenido(&p, "1 0 0 rg 0 0 100 100 re f");
    size_t antes = p.t.n;
    poner(&p.t, "xref\n0 5\n0000000000 65535 f \n");
    for (int i = 0; i < 4; i++) poner(&p.t, "%010zu 00000 n \n", p.pos[i]);
    const size_t hueco = p.t.n + strlen("trailer\n<< /Size 6 /Root 1 0 R ");
    poner(&p.t, "trailer\n<< /Size 6 /Root 1 0 R                  >>\n");
    for (int i = 0; i < n; i++) {
        const size_t obj = p.t.n;
        poner(&p.t, "5 0 obj\n(%d)\nendobj\n", i);
        const size_t x = p.t.n;
        poner(&p.t, "xref\n5 1\n%010zu 00000 n \n", obj);
        if (i == n - 1) { /* todo menos el contenido: sin él, el documento se abre y la página sale en blanco */
            poner(&p.t, "1 3\n");
            for (int k = 0; k < 3; k++) poner(&p.t, "%010zu 00000 n \n", p.pos[k]);
        }
        poner(&p.t, "trailer\n<< /Size 6 /Root 1 0 R /Prev %zu >>\n", antes);
        antes = x;
    }
    poner(&p.t, "startxref\n%zu\n%%%%EOF\n", antes);
    if (ciclo) {
        char prev[32];
        const int k = snprintf(prev, sizeof(prev), "/Prev %zu", antes);
        memcpy(p.t.b + hueco, prev, (size_t)k);
    }
    bp_doc *d = pdf_abrir(&p);
    comprobar_pagina(d, "actualizaciones", 100, 100, 0);
    static uint8_t px[LADO * LADO * 4];
    dibujar_igual(d, 0, LADO, px);
    comprobar_punto(px, LADO, 0, 50, 50, ROJO, 0);
    bp_close(d);
    pdf_liberar(&p);
}

/* Los objetos 5 y 6 solo están en el /XRefStm de la primera sección, y su tabla los da por libres. La actualización, con su
 * propia tabla, libera el 5: ese ya no está; el 6, sí. */
static void hibrido(void) {
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents [4 0 R 6 0 R 5 0 R] >>");
    pdf_contenido(&p, "1 0 0 rg 0 0 100 100 re f");
    pdf_contenido(&p, "0 0 1 rg 0 0 100 100 re f");
    pdf_contenido(&p, "0 1 0 rg 0 0 50 100 re f");
    const size_t xs = p.t.n;
    uint8_t e[2][6];
    for (int i = 0; i < 2; i++) {
        const size_t o = p.pos[4 + i];
        const uint8_t v[6] = {1, (uint8_t)(o >> 24), (uint8_t)(o >> 16), (uint8_t)(o >> 8), (uint8_t)o, 0};
        memcpy(e[i], v, sizeof(v));
    }
    poner(&p.t, "7 0 obj\n<< /Type /XRef /Size 8 /W [1 4 1] /Index [5 2] /Root 1 0 R /Length 12 >>\nstream\n");
    anadir(&p.t, e, sizeof(e));
    poner(&p.t, "\nendstream\nendobj\n");
    const size_t x1 = p.t.n;
    poner(&p.t, "xref\n0 7\n0000000005 65535 f \n");
    for (int i = 0; i < 4; i++) poner(&p.t, "%010zu 00000 n \n", p.pos[i]);
    poner(&p.t, "0000000006 65535 f \n0000000000 65535 f \n");
    poner(&p.t, "trailer\n<< /Size 8 /Root 1 0 R /XRefStm %zu >>\n", xs);
    const size_t x2 = p.t.n;
    poner(&p.t, "xref\n0 1\n0000000005 65535 f \n5 1\n0000000000 00001 f \ntrailer\n<< /Size 8 /Root 1 0 R /Prev %zu >>\n", x1);
    poner(&p.t, "startxref\n%zu\n%%%%EOF\n", x2);
    bp_doc *d = pdf_abrir(&p);
    static uint8_t px[LADO * LADO * 4];
    dibujar_igual(d, 0, LADO, px);
    comprobar_punto(px, LADO, 0, 25, 50, VERDE, 0);
    comprobar_punto(px, LADO, 0, 75, 50, ROJO, 0);
    bp_close(d);
    pdf_liberar(&p);
}

/* Un árbol de más de 4096 páginas en un flujo de objetos, con lo heredado y /Kids por referencia. */
static void arbol_grande(void) {
    enum { RAIZ = 2, NODO = 3, CAJA = 4, GIRO = 5, HIJOS = 6, RESTO = 7, PRIMERA = 10 };
    texto cab = {0}, cuerpo = {0}, k = {0};
    pdf p = {0};
    static size_t pos[OBJETOS];
    int orden[OBJETOS], n = 0;
#define EN_FLUJO(num, ...) (pos[n] = cuerpo.n, orden[n++] = (num), poner(&cuerpo, __VA_ARGS__), poner(&cuerpo, "\n"))
    EN_FLUJO(1, "<< /Type /Catalog /Pages 2 0 R >>");
    EN_FLUJO(RAIZ, "<< /Type /Pages /Count %d /Kids [3 0 R 7 0 R] /MediaBox [0 0 7 7] /Rotate 90 >>", PAGINAS);
    EN_FLUJO(NODO, "<< /Type /Pages /Parent 2 0 R /Count 1 /Kids 6 0 R /MediaBox 4 0 R /Rotate 5 0 R >>");
    EN_FLUJO(CAJA, "[0 0 200 300]");
    EN_FLUJO(GIRO, "180");
    EN_FLUJO(HIJOS, "[%d 0 R]", PRIMERA);
    for (int i = 1; i < PAGINAS; i++) poner(&k, " %d 0 R", PRIMERA + i);
    EN_FLUJO(RESTO, "<< /Type /Pages /Parent 2 0 R /Count %d /Kids [%s ] >>", PAGINAS - 1, k.b);
    for (int i = 0; i < PAGINAS; i++) EN_FLUJO(PRIMERA + i, "<< /Type /Page /Parent %d 0 R >>", i ? RESTO : NODO);
#undef EN_FLUJO
    for (int i = 0; i < n; i++) poner(&cab, "%d %zu ", orden[i], pos[i]);
    const size_t primero = cab.n;
    anadir(&cab, cuerpo.b, cuerpo.n);
    poner(&p.t, "%%PDF-1.5\n");
    const size_t flujo = p.t.n;
    poner(&p.t, "8 0 obj\n<< /Type /ObjStm /N %d /First %zu /Length %zu >>\nstream\n", n, primero, cab.n);
    anadir(&p.t, cab.b, cab.n);
    poner(&p.t, "\nendstream\nendobj\n");
    const size_t x = p.t.n;
    const int total = PRIMERA + PAGINAS;
    texto e = {0};
    for (int i = 0; i < total; i++) {
        size_t v = 0;
        uint8_t t = 0;
        int idx = 0;
        if (i == 8 || i == 9) t = 1, v = i == 8 ? flujo : x;
        else if (i > 0) t = 2, v = 8, idx = i < 8 ? i - 1 : i - PRIMERA + 7;
        const uint8_t b[7] = {t, (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v, (uint8_t)(idx >> 8), (uint8_t)idx};
        anadir(&e, b, sizeof(b));
    }
    poner(&p.t, "9 0 obj\n<< /Type /XRef /Size %d /W [1 4 2] /Root 1 0 R /Length %zu >>\nstream\n", total, e.n);
    anadir(&p.t, e.b, e.n);
    poner(&p.t, "\nendstream\nendobj\nstartxref\n%zu\n%%%%EOF\n", x);
    bp_doc *d = pdf_abrir(&p);
    COMPROBAR(bp_page_count(d) == PAGINAS, "árbol grande: %d páginas", bp_page_count(d));
    comprobar_pagina(d, "árbol grande", 200, 300, 180);
    bp_page_box c = {0};
    COMPROBAR(bp_page_info(d, PAGINAS - 1, &c) == 0 && c.x1 == 7 && c.rotate == 90, "árbol grande: la última página, %g y giro %d", c.x1,
              c.rotate);
    bp_close(d);
    pdf_liberar(&p);
    free(cab.b);
    free(cuerpo.b);
    free(k.b);
    free(e.b);
}

int main(void) {
    nulos();
    actualizaciones(3, false);
    actualizaciones(400, false);
    actualizaciones(1, true);
    actualizaciones(400, true);
    hibrido();
    arbol_grande();
    return resultado("estructura");
}
