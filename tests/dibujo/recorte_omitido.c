/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de un recorte que se repite con el lienzo apartado (Kripta Studios; src/dibujo/kripta_lienzo_aparte.inc, ISO 32000-1, 8.5.4).
 * Un recorte rectangular de fuera, algo pintado, uno que no es un rectángulo recto y, dentro, otra vez el de fuera o el mismo, y un
 * relleno. Repetido no recorta nada más: con 1 hilo no cuenta, y con más, con la página en la lista, tiene que salir lo mismo. */
#include "prueba.h"

#define CUENTA(v) ((int)(sizeof(v) / sizeof((v)[0])))
enum { ANCHO = 701, ALTO = 640 };

static const char *const fuera[] = {"0 0 300 260 re W n\n", "0 0 300 260 re W* n\n", "4.3 3.7 290.4 250.2 re W n\n",
                                    "0 0 300 260 re W n\n1 1 298 258 re W n\n"};
static const char *const antes[] = {"BT /T 24 Tf 20 200 Td (Hola que tal) Tj ET\n", "0 0 1 rg 20 20 200 200 re f\n", "3 w 10 10 m 280 240 l S\n", ""};
static const char *const dentro[] = {"100 130 m 100 200 200 200 200 130 c 200 60 100 60 100 130 c", "60 60 m 240 90 l 130 220 l h",
                                     "80 60 m 220 90 l 190 210 l 50 180 l h"};
static const char *const pinta[] = {"0 0 300 260 re f\n", "/G gs 0 0 300 260 re f\n", "60 50 m 250 100 l 120 230 l h f\n",
                                    "90 100 60 40 re f\n5 w 40 40 m 260 220 l S\n0 0 300 260 re f\n"};
enum { REPITE = 4, PAGINAS = CUENTA(fuera) * CUENTA(antes) * CUENTA(dentro) * CUENTA(pinta) * REPITE };

static void pagina(texto *t, int k) {
    const char *f = fuera[k % CUENTA(fuera)], *a = antes[(k /= CUENTA(fuera)) % CUENTA(antes)];
    const char *d = dentro[(k /= CUENTA(antes)) % CUENTA(dentro)], *p = pinta[(k /= CUENTA(dentro)) % CUENTA(pinta)];
    k /= CUENTA(pinta);
    poner(t, "%s%sq\n%s W n\n1 0 0 rg\n", f, a, d);
    if (k >= 2) poner(t, "%s", p); /* ya con algo en el lote */
    poner(t, "q\n");
    if (k % 2 == 0) poner(t, "%s", f);
    else poner(t, "%s W n\n", d);
    poner(t, "%sQ\nQ\n0 1 0 rg 5 5 20 20 re f\n", p);
}

int main(void) {
    pdf p = {0};
    pdf_arbol(&p, PAGINAS, 4, 2);
    pdf_objeto(&p, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
    for (int i = 0; i < PAGINAS; i++) {
        texto t = {0};
        pagina(&t, i);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 300 260] /Contents %d 0 R /Resources << /Font << /T 3 0 R >> "
                       "/ExtGState << /G << /ca 0.5 >> >> >> >>", 5 + 2 * i);
        pdf_flujo(&p, t.b, t.n, "%s", "");
        free(t.b);
    }
    pdf_acabar(&p);
    static uint8_t una[ANCHO * ALTO * 4], otra[ANCHO * ALTO * 4];
    bp_doc *d = pdf_abrir(&p);
    int distintas = 0;
    for (int i = 0; i < PAGINAS; i++) {
        dibujar(d, i, ANCHO, ALTO, 1, una);
        for (int h = 2; h <= 8; h *= 2) {
            dibujar(d, i, ANCHO, ALTO, h, otra);
            const bool igual = memcmp(una, otra, sizeof(una)) == 0;
            distintas += !igual;
            COMPROBAR(igual, "página %d: con %d hilos no sale como con 1", i + 1, h);
        }
    }
    printf("%d páginas, %d dibujos distintos\n", PAGINAS, distintas);
    bp_close(d);
    pdf_liberar(&p);
    return resultado("recorte_omitido");
}
