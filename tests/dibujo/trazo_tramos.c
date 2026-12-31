/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los trazos de miles de tramos gruesos con extremos rectos (Kripta Studios; el tope recto de aa_segmento): los
 * centros de píxel que caen justo en el borde de un tramo tienen que quedar del mismo lado con cualquier número de hilos y
 * con cualquier nivel de instrucciones. Los puntos están en múltiplos de 0,5 para que haya muchos. Sale con 0 si va bien. */
#include "prueba.h"

enum { LADO = 1000 };

static uint32_t azar(void) {
    static uint64_t g = 20261225u;
    g ^= g >> 12;
    g ^= g << 25;
    g ^= g >> 27;
    return (uint32_t)((g * 0x2545F4914F6CDD1DULL) >> 32);
}

static void prueba(const char *estado, int tramos) {
    static uint8_t px[LADO * LADO * 4];
    texto c = {0};
    poner(&c, "%s 0.5 0.5 m\n", estado);
    for (int i = 0; i < tramos; i++) {
        const int x = (int)(azar() % (2 * LADO)), y = (int)(azar() % (2 * LADO));
        poner(&c, "%d.%d %d.%d l\n", x / 2, x % 2 * 5, y / 2, y % 2 * 5);
    }
    poner(&c, "S\n");
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << >> >>", LADO, LADO);
    pdf_contenido(&p, c.b);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar_igual(d, 0, LADO, px);
    bp_close(d);
    pdf_liberar(&p);
    free(c.b);
}

int main(void) {
    prueba("3 w 0 J 0 j 0.2 0.4 0.8 RG", 8000);
    prueba("3 w 0 J 0 j [5 5] 0 d", 3000);
    prueba("2.5 w 2 J 2 j", 5000);
    return resultado("trazo_tramos");
}
