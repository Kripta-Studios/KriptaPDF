/* SPDX-License-Identifier: AGPL-3.0-only */
/* Números con un menos dentro, como 0.00-408 o 30-5 (Kripta Studios; bp_numero_resto): valen lo de antes del menos, como en MuPDF y
 * PDFium, y no se pierde la orden. Cada página se dibuja escrita así y con el número bien, y salen iguales: en la página, larga y
 * corta, en un formulario, en un mosaico, en el texto y en vectores. Con una letra detrás siguen sin ser números. */
#include "prueba.h"

enum { LADO = 400, BYTES = LADO * LADO * 4 };

/* c, con % por cada número: el de verdad (raro = false) o ese con un menos y algo más detrás. */
static texto escribir(const char *c, bool raro) {
    static const char *const cola[] = {"-40839895", "-5", "-", "-0", "-.5", "-2-3", "-1.25", "--7"};
    texto t = {0};
    int k = 0;
    for (; *c; c++) {
        if (*c != '%') anadir(&t, c, 1);
        else if (raro) poner(&t, "%s", cola[k++ % 8]);
    }
    return t;
}

/* Tres páginas: con las órdenes en la página, en un formulario y en un mosaico. */
static void hacer(pdf *p, const char *ordenes, int veces, bool raro) {
    const texto una = escribir(ordenes, raro);
    texto c = {0};
    for (int i = 0; i < veces; i++) poner(&c, "q 1 0 0 1 %d %d%s cm %s Q\n", i % 7, i % 5, raro ? "-3" : "", una.b);
    static const char recursos[] = "/Resources << /Font << /F << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> >> >>";
    pdf_arbol(p, 3, 3, 1);
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 400 400] /Contents 6 0 R %s >>", recursos);
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 400 400] /Contents 8 0 R /Resources << /XObject << /X 7 0 R >> >> >>");
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 400 400] /Contents 10 0 R /Resources << /Pattern << /P 9 0 R >> >> >>");
    pdf_flujo(p, c.b, c.n, "%s", "");
    pdf_flujo(p, c.b, c.n, "/Type /XObject /Subtype /Form /BBox [0 0 400 400] %s", recursos);
    pdf_contenido(p, "/X Do");
    pdf_flujo(p, c.b, c.n, "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 190 190] /XStep 190 /YStep 190 %s", recursos);
    pdf_contenido(p, "/Pattern cs /P scn 5 5 390 390 re f");
    pdf_acabar(p);
    free(una.b);
    free(c.b);
}

static void comparar(const char *que, const char *ordenes, int veces) {
    static uint8_t bien[BYTES], mal[BYTES], vacia[BYTES];
    memset(vacia, 255, BYTES);
    pdf a = {0}, b = {0};
    hacer(&a, ordenes, veces, false);
    hacer(&b, ordenes, veces, true);
    for (int pagina = 0; pagina < 3; pagina++) {
        bp_doc *d = pdf_abrir(&a);
        dibujar(d, pagina, LADO, LADO, 1, bien);
        bp_close(d);
        d = pdf_abrir(&b);
        dibujar_hilos(d, pagina, LADO, mal);
        bp_close(d);
        COMPROBAR(memcmp(bien, vacia, BYTES) != 0, "%s x %d, página %d: no se ve nada", que, veces, pagina + 1);
        COMPROBAR(memcmp(bien, mal, BYTES) == 0, "%s x %d, página %d: el número con un menos dentro cambia el dibujo", que, veces, pagina + 1);
    }
    pdf_liberar(&a);
    pdf_liberar(&b);
}

int main(void) {
    static const struct { const char *que, *c; } casos[] = {
        {"cm", "q 1.0 0 0 1.0 27.815748 0.00% cm 1 0 0 rg 0 0 40 30 re f Q q 1 0 0 1 60% 20 cm 0 0 9 9 re f Q"},
        {"m y l", "0 0 1 RG 3 w 20% 100 m 120 130.5% l 90 170 l S"},
        {"c y re", "0 .5 0 rg 30 40% m 60 90 90% 90 120 40 c f 130 20 30% 40 re f"},
        {"color y grosor", ".25% .5 0.75 RG 4.5% w 10 150 m 150 150 l S"},
        {"texto", "BT /F 24% Tf 20 60% Td [(ab)-120% (cd) 80 (e)] TJ ET"},
        {"rayas", "[6% 3] 0 d 2 w 15 30 m 170 160 l S"},
    };
    for (size_t i = 0; i < sizeof(casos) / sizeof(casos[0]); i++) {
        comparar(casos[i].que, casos[i].c, 1);
        comparar(casos[i].que, casos[i].c, 700);
    }

    /* Con otra cosa detrás no es un número: la orden se pierde, como hasta ahora. */
    static uint8_t px[BYTES];
    static const uint8_t rojo[3] = {255, 0, 0}, blanco[3] = {255, 255, 255};
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 400 400] /Contents 4 0 R /Resources << >> >>");
    pdf_contenido(&p, "1 0 0 rg 10 10 50-3 50 re f 100 10 50-3x 50 re f 200 10 50-+3 50 re f");
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, LADO, LADO, 1, px);
    comprobar_punto(px, LADO, 0, 30, 30, rojo, 0);
    comprobar_punto(px, LADO, 0, 120, 30, blanco, 0);
    comprobar_punto(px, LADO, 0, 220, 30, blanco, 0);
    bp_close(d);
    pdf_liberar(&p);
    return resultado("numeros_menos");
}
