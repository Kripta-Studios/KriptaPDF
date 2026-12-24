/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los object streams grandes, que se inflan solo hasta donde hace falta (Kripta Studios; ISO 32000-1, 7.5.7). Cada
 * página pinta de negro con el /ca de un objeto del mismo flujo: el primero, un número seguido de blancos, uno que está al
 * final del flujo aunque en la cabecera vaya de los primeros, uno dentro del cual empieza otro, y uno lejano. La última los
 * usa todos. Se abre el documento de nuevo para cada página, para que ninguna encuentre el flujo ya leído. Y se
 * repite: con varios hilos, una de cada mil o dos mil salía en blanco. */
#include "prueba.h"

enum { OBJETOS = 4000, LADO = 60, PAGINAS = 6, FLUJO = 3 + 2 * PAGINAS, XREF, PRIMERO = 100, TAMANO = 200, REPETIR = 1200 };
static const int indice[PAGINAS - 1] = {0, 1, 2, 3, 3000};
static const int gris[PAGINAS - 1] = {128, 191, 204, 64, 230}; /* 255 (1 - ca) */

static void entrada(texto *x, int tipo, size_t donde, int cual) {
    const uint8_t e[7] = {(uint8_t)tipo, (uint8_t)(donde >> 24), (uint8_t)(donde >> 16), (uint8_t)(donde >> 8),
                          (uint8_t)donde, (uint8_t)(cual >> 8), (uint8_t)cual};
    anadir(x, e, sizeof(e));
}

static pdf pdf_de_prueba(void) {
    pdf p = {0};
    pdf_arbol(&p, PAGINAS, 3, 2);
    for (int k = 0; k < PAGINAS; k++) {
        texto r = {0}, c = {0};
        for (int i = 0; i < PAGINAS - 1; i++) {
            if (k != i && k != PAGINAS - 1) continue;
            if (i == 1) poner(&r, " /G1 << /ca %d 0 R >>", PRIMERO + 1);
            else poner(&r, " /G%d %d 0 R", i, PRIMERO + i);
            poner(&c, "q /G%d gs %d 0 10 60 re f Q ", i, 10 * i);
        }
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 60 60] /Contents %d 0 R /Resources << /ExtGState <<%s >> >> >>",
                   4 + 2 * k, r.b);
        pdf_contenido(&p, c.b);
        free(r.b);
        free(c.b);
    }
    texto cab = {0}, t = {0};
    size_t pos[OBJETOS];
    for (int i = 0; i < OBJETOS; i++) {
        if (i == 2) continue;
        pos[i] = t.n;
        if (i == 0) poner(&t, "<< /ca .5 >>");
        else if (i == 1) poner(&t, ".25%3000s", "");
        else if (i == 3) poner(&t, "<< %6000s /ca .75 >>", "");
        else if (i == 3000) poner(&t, "<< /ca .1 >>");
        else poner(&t, "<< /Nada %d >> ", i);
        if (i == 4) pos[4] = pos[3] + 10;
    }
    pos[2] = t.n;
    poner(&t, "<< /ca .2 >>");
    for (int i = 0; i < OBJETOS; i++) {
        int num = 900;
        for (int k = 0; k < PAGINAS - 1; k++) num = i == indice[k] ? PRIMERO + k : num;
        poner(&cab, "%d %zu ", num, pos[i]);
    }
    const size_t cabecera = cab.n;
    anadir(&cab, t.b, t.n);
    texto z = zlib_sin_comprimir(cab.b, cab.n);
    pdf_flujo(&p, z.b, z.n, "/Type /ObjStm /N %d /First %zu /Filter /FlateDecode", (int)OBJETOS, cabecera);
    free(z.b);
    free(cab.b);
    free(t.b);
    COMPROBAR(p.n == FLUJO, "el flujo es el objeto %d", p.n);
    texto x = {0};
    const size_t xref = p.t.n;
    for (int i = 0; i < TAMANO; i++) {
        if (i >= 1 && i <= FLUJO) entrada(&x, 1, p.pos[i - 1], 0);
        else if (i == XREF) entrada(&x, 1, xref, 0);
        else if (i >= PRIMERO && i < PRIMERO + PAGINAS - 1) entrada(&x, 2, FLUJO, indice[i - PRIMERO]);
        else entrada(&x, 0, 0, 0);
    }
    pdf_flujo(&p, x.b, x.n, "/Type /XRef /Size %d /W [1 4 2] /Root 1 0 R", (int)TAMANO);
    poner(&p.t, "startxref\n%zu\n%%%%EOF\n", xref);
    free(x.b);
    return p;
}

int main(void) {
    pdf doc = pdf_de_prueba();
    static uint8_t px[LADO * LADO * 4];
    for (int k = 0; k < 2 * PAGINAS + REPETIR && fallos < 20; k++) {
        const int pagina = (k / 2) % PAGINAS;
        bp_doc *d = pdf_abrir(&doc);
        dibujar(d, pagina, LADO, LADO, k % 2 ? 8 : 1, px);
        for (int i = 0; i < PAGINAS - 1; i++) {
            const uint8_t g = pagina == i || pagina == PAGINAS - 1 ? (uint8_t)gris[i] : 255, e[3] = {g, g, g};
            comprobar_punto(px, LADO, pagina, 10 * i + 5, 30, e, 1);
        }
        bp_close(d);
    }
    pdf_liberar(&doc);
    return resultado("objstm_parte");
}
