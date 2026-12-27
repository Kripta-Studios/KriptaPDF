/* SPDX-License-Identifier: AGPL-3.0-only */
/* Páginas de pocos bytes que repiten mucho (Kripta Studios) y no pueden gastar memoria ni lectura sin fin: 20.000 veces un formulario sin
 * /Resources en una página con muchos /ExtGState, y miles de q con un recorte curvo en cada uno, en la página y en
 * formularios que se llaman unos a otros; y miles de veces uno de 1 MiB que pone un modo de fusión, que no se puede descomprimir
 * en cada una: la página llegaría a su tope y no pintaría lo que falta. Se acota el pico de memoria, y lo que se pinta después sale bien. */
#include <sys/resource.h>

#include "prueba.h"

enum { ESTADOS = 64, VECES = 20000, NIVELES = 20, RECORTES = 4000 };
#define RECORTE "q 0 0 m 300 0 400 100 400 400 c 0 400 l W n "

static size_t pico_mb(void) {
    struct rusage r;
    getrusage(RUSAGE_SELF, &r);
#ifdef __APPLE__
    return (size_t)r.ru_maxrss >> 20;
#else
    return (size_t)r.ru_maxrss >> 10;
#endif
}

static bool medir = true;

/* Dibuja la página, que acaba en un cuadro rojo, y mira cuánto ha crecido el pico. Sin medir, la compara en cada nivel. */
static void ver(const char *caso, pdf *p, int lado, size_t tope_mb) {
    pdf_acabar(p);
    bp_doc *d = pdf_abrir(p);
    uint8_t *px = (uint8_t *)malloc((size_t)lado * (size_t)lado * 4u);
    if (!px) exit(2);
    const size_t antes = pico_mb();
    if (medir) dibujar_hilos(d, 0, lado, px);
    else dibujar_igual(d, 0, lado, px);
    const size_t crece = pico_mb() - antes;
    COMPROBAR(!medir || crece <= tope_mb, "%s: %zu MB más", caso, crece);
    const uint8_t *c = px + ((size_t)(lado / 2) * (size_t)lado + (size_t)(lado / 2)) * 4u;
    COMPROBAR(c[0] == 255 && c[1] == 0 && c[2] == 0, "%s: el centro es (%d, %d, %d)", caso, c[0], c[1], c[2]);
    free(px);
    bp_close(d);
    pdf_liberar(p);
}

static texto repetir(const char *s, int n, const char *final) {
    texto t = {0};
    for (int i = 0; i < n; i++) poner(&t, "%s", s);
    poner(&t, "%s", final);
    return t;
}

static void casos(void) {
    pdf p = {0};
    texto r = {0}, c = repetir("/F Do ", VECES, "1 0 0 rg 100 100 200 200 re f");
    for (int i = 0; i < ESTADOS; i++) poner(&r, " /G%d %d 0 R", i, 6 + i);
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 400 400] /Contents 4 0 R /Resources"
                   " << /XObject << /F 5 0 R >> /ExtGState <<%s >> >> >>", r.b);
    pdf_flujo(&p, c.b, c.n, "%s", "");
    pdf_flujo(&p, "0 1 0 rg 0 0 4 4 re f", 21, "/Type /XObject /Subtype /Form /BBox [0 0 400 400]");
    for (int i = 0; i < ESTADOS; i++) pdf_objeto(&p, "<< /Type /ExtGState /BM /Normal /ca 1 >>");
    free(r.b);
    free(c.b);
    ver("formulario sin /Resources", &p, 100, 300);

    p = (pdf){0};
    c = repetir("/F Do ", 2200, "/G Do");
    texto largo = {0};
    hacer_sitio(&largo, 1u << 20);
    memset(largo.b, ' ', 1u << 20);
    largo.n = 1u << 20;
    poner(&largo, "/M gs 0 1 0 rg 0 0 4 4 re f");
    texto z = zlib_sin_comprimir(largo.b, largo.n);
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 400 400] /Contents 4 0 R /Resources"
                   " << /XObject << /F 5 0 R /G 6 0 R >> /ExtGState << /M << /BM /Multiply >> >> >> >>");
    pdf_flujo(&p, c.b, c.n, "%s", "");
    pdf_flujo(&p, z.b, z.n, "/Type /XObject /Subtype /Form /BBox [0 0 4 4] /Filter /FlateDecode");
    pdf_flujo(&p, "1 0 0 rg 100 100 200 200 re f", 29, "/Type /XObject /Subtype /Form /BBox [0 0 400 400]");
    free(largo.b);
    free(z.b);
    free(c.b);
    ver("formulario largo que funde", &p, 100, 300);

    p = (pdf){0};
    c = repetir(RECORTE, RECORTES, "/X Do");
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 400 400] /Contents 4 0 R /Resources << /XObject << /X 5 0 R >> >> >>");
    pdf_contenido(&p, "/X Do");
    for (int i = 0; i < NIVELES; i++) {
        if (i + 1 < NIVELES) {
            pdf_flujo(&p, c.b, c.n, "/Type /XObject /Subtype /Form /BBox [0 0 400 400] /Resources << /XObject << /X %d 0 R >> >>", 6 + i);
        } else {
            pdf_flujo(&p, "1 0 0 rg 100 100 200 200 re f", 29, "/Type /XObject /Subtype /Form /BBox [0 0 400 400] /Resources << >>");
        }
    }
    free(c.b);
    ver("q con recorte en formularios anidados", &p, 100, 400);

    p = (pdf){0};
    c = repetir(RECORTE, RECORTES, "1 0 0 rg 100 100 200 200 re f");
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 400 400] /Contents 4 0 R >>");
    pdf_flujo(&p, c.b, c.n, "%s", "");
    free(c.b);
    ver("q con recorte", &p, 1000, 900);
}

/* Los niveles, después: cada uno abre el documento otra vez, y el pico no baja. */
int main(void) {
    casos();
    medir = false;
    if (PRUEBA_NIVEL > 0) casos();
    return resultado("limites_estado");
}
