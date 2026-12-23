/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de un grupo de transparencia no aislado cuyo contenido son otros formularios que se funden (Kripta Studios; ISO
 * 32000-1, 11.4.8): lo que tiene debajo no decide cómo se muestrea. En la primera página el fondo solo está abajo, y la página
 * entera tiene que salir como sus dos mitades por ventana. Las otras dos llevan el mismo grupo, sin nada debajo y sobre un
 * rectángulo blanco como el papel: con Multiply, el dibujo es el mismo. Más grande ya no se sobremuestrea, y con poca memoria
 * tiene que salir igual: su color y su alfa se dibujan en dos pasadas, con los mismos bordes. Cada una, igual con 1 y con 8
 * hilos. Sale con 0 si todo va bien. */
#include "bp_internal.h"
#include "prueba.h"

enum { LADO = 560, GRANDE = 700, NPAG = 3, BYTES = LADO * LADO * 4 };

static pdf pdf_de_prueba(void) {
    static const char *const fondos[NPAG] = {"0 1 0 rg 0 0 560 40 re f", "", "1 g 0 0 560 560 re f"};
    pdf d = {0};
    pdf_arbol(&d, NPAG, 3, 2);
    for (int i = 0; i < NPAG; i++) {
        pdf_objeto(&d, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 560 560] /Contents %d 0 R"
                       " /Resources << /XObject << /G 9 0 R >> >> >>", 4 + 2 * i);
        texto c = {0};
        poner(&c, "%s q 1 0 0 1 16 16 cm /G Do Q", fondos[i]);
        pdf_contenido(&d, c.b);
        free(c.b);
    }
    static const char *const formulario = "/Type /XObject /Subtype /Form /BBox [0 0 100 100]";
    static const char grupo[] = "/M gs /A Do q .7 .7 -.7 .7 50 -20 cm /B Do Q";
    pdf_flujo(&d, grupo, strlen(grupo), "%s /Matrix [4.8 0 0 4.8 0 0] /Group << /S /Transparency >> /Resources <<"
              " /ExtGState << /M << /BM /Multiply >> >> /XObject << /A 10 0 R /B 11 0 R >> >>", formulario);
    static const char a[] = "1 .5 .2 rg 10.3 10.3 60.2 60.7 re f", b[] = ".2 .5 1 rg 20.3 20.3 60.2 60.7 re f";
    pdf_flujo(&d, a, strlen(a), "%s", formulario);
    pdf_flujo(&d, b, strlen(b), "%s", formulario);
    pdf_acabar(&d);
    return d;
}

static void comparar(const uint8_t *a, const uint8_t *b, size_t n, int tol, const char *que) {
    int mayor = 0;
    for (size_t i = 0; i < n; i++) {
        const int e = abs((int)a[i] - (int)b[i]);
        if (e > mayor) mayor = e;
    }
    COMPROBAR(mayor <= tol, "%s: hasta %d niveles de diferencia, y se admiten %d", que, mayor, tol);
}

int main(void) {
    pdf doc = pdf_de_prueba();
    bp_doc *d = pdf_abrir(&doc);
    static uint8_t entera[NPAG][BYTES], mitad[BYTES / 2];
    for (int p = 0; p < NPAG; p++) dibujar_igual(d, p, LADO, entera[p]);
    for (int k = 0; k < 2; k++) {
        bp_render_opts o;
        memset(&o, 0, sizeof(o));
        o.num_threads = 1;
        o.use_viewport = 1;
        o.vx1 = 1.0;
        o.vy0 = k * 0.5;
        o.vy1 = o.vy0 + 0.5;
        COMPROBAR(bp_render_page(d, 0, LADO, LADO / 2, &o, mitad) == 0, "bp_render_page(mitad %d)", k + 1);
        comparar(entera[0] + k * (BYTES / 2), mitad, BYTES / 2, 3, k ? "mitad de abajo" : "mitad de arriba");
    }
    comparar(entera[1], entera[2], BYTES, 1, "sin fondo y sobre blanco");
    static uint8_t mucha[GRANDE * GRANDE * 4], poca[sizeof(mucha)];
    dibujar_igual(d, 0, GRANDE, mucha);
    d->mem_budget_bytes = (size_t)100 << 20;
    dibujar_igual(d, 0, GRANDE, poca);
    comparar(mucha, poca, sizeof(mucha), 1, "con 100 MiB");
    bp_close(d);
    pdf_liberar(&doc);
    return resultado("ventanas");
}
