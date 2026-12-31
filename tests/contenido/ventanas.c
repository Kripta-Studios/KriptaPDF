/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de un grupo de transparencia no aislado cuyo contenido son otros formularios que se funden (Kripta Studios; ISO
 * 32000-1, 11.4.8): lo que tiene debajo no decide cómo se muestrea. En la primera página el fondo solo está abajo, y la página
 * entera tiene que salir como sus dos mitades por ventana. Las otras dos llevan el mismo grupo, sin nada debajo y sobre un
 * rectángulo blanco como el papel: con Multiply, el dibujo es el mismo. Más grande ya no se sobremuestrea, y con poca memoria
 * tiene que salir igual: su color y su alfa se dibujan en dos pasadas, con los mismos bordes. Cada una, igual con 1 y con 8
 * hilos. Al final, un recorte y un relleno con la misma figura y, entre los dos, una figura que solo se ve en una esquina: el
 * borde sale igual en las ventanas que no la ven. Sale con 0 si todo va bien. */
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

/* Dentro de un formulario pesado, que se ejecuta en la página, y en la propia página, corta y tan larga que se lee por trozos entre varios hilos: la figura de en medio cierra el lote de recortes, y tiene que
 * cerrarlo también en la ventana que no la ve. Si no, el borde del relleno de detrás se junta con el de su recorte en una y no
 * en la otra. */
static void borde_repetido(void) {
    /* Todas con curva, a la derecha de la ventana: menos de 2 puntos, en el borde de la página, menuda de una sola curva,
     * alta y pegada al borde, fuera de la página y una corriente; y la pegada al borde, con una caja que solo ve la página y con otra que no ve nadie.
     * Al final, la pegada al borde sin curvas: se puede saltar antes de llegar al lote. */
    static const char *const medio[] = {"300 400 m 300.5 400.6 301 400.6 301.4 400 c 301.2 399.5 300.4 399.6 300 400 c f",
                                        "530 400 m 540 410 550 410 565 400 c 565 390 559.5 380 559.5 370 c 558 380 540 390 530 400 c f",
                                        "300 400 m 302 401.5 299.5 401.5 300.3 400 c f",
                                        "559.5 20 m 900 200 900 400 559.5 540 c f",
                                        "570 400 m 580 410 590 410 600 400 c 590 390 580 390 570 400 c f",
                                        "300 400 m 310 410 330 410 340 400 c 330 390 310 390 300 400 c f",
                                        "559.5 20 m 900 200 900 400 559.5 540 c 400 310 5 5 re f",
                                        "559.5 20 m 900 200 900 400 559.5 540 c 900 310 5 5 re f",
                                        "559.5 20 m 900 200 l 900 400 l 559.5 540 l f",
                                        "559.5 20 m 900 200 l 900 400 l 559.5 540 l h q Q f",
                                        "400 310 .6 1 re f*",
                                        "400 310 1 .6 re 450 310 1 .6 re f*",
                                        "559.5 310 5 5 re f*",
                                        "100 40 .6 1 re f*",
                                        "400 310 m 401.5 310 l 401.5 311 l f",
                                        "400 310 m 401 310 l 401 311 l f*"};
    enum { FIGURAS = (int)(sizeof(medio) / sizeof(medio[0])) };
    static uint8_t entera[BYTES], cuarto[BYTES / 4], trozo[BYTES / 4];
    for (int i = 0; i < 3 * FIGURAS; i++) {
        const int donde = i / FIGURAS; /* 0, en el formulario; 1 y 2, en la página */
        pdf doc = {0};
        pdf_arbol(&doc, 1, 3, 1);
        pdf_objeto(&doc, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 560 560] /Contents 4 0 R"
                         " /Resources << /XObject << /F 5 0 R >> >> >>");
        if (donde == 0) pdf_contenido(&doc, "/F Do");
        texto c = {0};
        for (int k = 0; donde != 1 && k < (donde ? 28000 : 1200); k++) poner(&c, "%s%080d%s\n", donde == 2 ? "" : "%", 0, donde == 2 ? " g" : "");
        poner(&c, "q 40.3 300.3 500 200.4 re W n 1 0 0 rg %s 0 0 1 rg 10 520 m", medio[i % FIGURAS]);
        for (int k = 1; k < 40; k++) poner(&c, " %d %d l", 10 + 13 * k, k % 2 ? 530 : 520);
        poner(&c, " 530 280 l 20 280 l h 100 400 5 5 re 120 400 5 5 re f Q\n");
        for (int k = 0; donde == 2 && k < 28000; k++) poner(&c, "%080d g\n", 0); /* que quede en medio */
        if (donde == 2) {
            texto z = zlib_sin_comprimir(c.b, c.n);
            pdf_flujo(&doc, z.b, z.n, "/Filter /FlateDecode");
            free(z.b);
        } else {
            pdf_flujo(&doc, c.b, c.n, donde ? "" : "/Type /XObject /Subtype /Form /BBox [0 -50 560 560]");
        }
        free(c.b);
        pdf_acabar(&doc);
        bp_doc *d = pdf_abrir(&doc);
        dibujar_igual(d, 0, LADO, entera);
        bp_render_opts o;
        memset(&o, 0, sizeof(o));
        o.num_threads = donde == 2 ? 8 : 1;
        o.use_viewport = 1;
        o.vx1 = o.vy1 = 0.5;
        COMPROBAR(bp_render_page(d, 0, LADO / 2, LADO / 2, &o, cuarto) == 0, "bp_render_page(borde %d)", i);
        for (int y = 0; y < LADO / 2; y++) memcpy(trozo + y * LADO * 2, entera + y * LADO * 4, LADO * 2);
        char que[40];
        snprintf(que, sizeof(que), "borde repetido, caso %d", i);
        comparar(trozo, cuarto, sizeof(trozo), 3, que);
        bp_close(d);
        pdf_liberar(&doc);
    }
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
    borde_repetido();
    return resultado("ventanas");
}
