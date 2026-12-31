/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba del texto que recorta (Tr 4 a 7) por ventanas y por bandas (Kripta Studios; kripta_ventana.inc): suelto, en un grupo, en un
 * grupo dentro de otro, en la celda de un patrón y en una máscara suave. Un grupo o una celda se dibujan en una superficie suya: las
 * letras que lleva el recorte no pueden depender de qué ventana, o qué banda, se pinta, ni de cuánto mida la página. Cada ventana, igual que
 * ese trozo de la página entera: en las esquinas, en medio y cortando el texto, con 1 y con 4 hilos. Una página más pequeña que la celda o
 * la textura, igual que ese trozo de la grande. Y en todas, las letras que recortan un color, las mismas que pintadas con él. Sale con 0 si
 * va bien. */
#include "bp_internal.h"
#include "prueba.h"

/* TOPE: el borde de una letra puede variar unos niveles, según la fuente y el procesador; una letra que falta pasa de 150. */
enum { LADO = 600, TOPE = 20 };

static const struct {
    const char *que, *pagina;
    bool menor; /* con poca memoria, o en una página pequeña, la textura es más pequeña: solo que no falte nada */
} casos[] = {
    {"suelto", "/X Do", false},
    {"en un grupo", "/G Do", false},
    {"en un grupo movido y a otra escala", "q .9 0 0 .9 25 4 cm /G Do Q", false},
    {"en un grupo que se transparenta", "/A gs /G Do", false},
    {"en un grupo dentro de otro", "/D Do", false},
    {"en un grupo aislado y mas pequeno, abajo", "q .9 0 0 .9 85 0 cm /I Do Q", true},
    {"en un grupo aislado y mas pequeno, arriba y reflejado", "q -.9 0 0 .9 285 150 cm /I Do Q", true},
    {"en la celda de un patron", "/Pattern cs /P scn 0 0 300 300 re f", false},
    {"en la celda de un patron girado", "/Pattern cs /Q scn 0 0 300 300 re f", false},
    {"en una mascara suave", "/S gs .8 .2 .1 rg 0 0 300 300 re f", false},
    {"en una mascara de opacidad, en un grupo", "/E Do", false},
};

/* x, y, ancho y alto */
static const int ventanas[][4] = {{0, 0, 200, 200}, {400, 0, 200, 200}, {0, 400, 200, 200}, {400, 400, 200, 200}, /* las esquinas */
                                  {200, 200, 200, 200}, {200, 400, 200, 200}, /* en medio */
                                  {90, 535, 130, 40}, {130, 350, 311, 97}, {0, 180, 600, 180}}; /* cortan letras */

/* En puntos: la página entera, y otras que son un trozo de ella */
static const int hojas[][4] = {{0, 0, 300, 300}, {0, 0, 100, 100}, {85, 0, 185, 90}, {200, 150, 300, 300}, {20, 110, 75, 165}};

/* Con modo 0, las letras se pintan en vez de recortar. */
static bp_doc *documento(pdf *p, const char *pagina, int modo, int memoria, const int hoja[4]) {
    texto t = {0}, c = {0};
    poner(&t, ".9 .5 .1 rg .1 .4 .2 RG 1.5 w BT /F 40 Tf %d Tr 20 20 Td (Kripta 01) Tj 30 95 Td (Studios) Tj -20 95 Td (Ventana) Tj ET"
          " .2 .3 .8 rg 0 0 300 300 re f .9 .9 .1 rg 40 0 30 300 re f", modo);
    if (modo == 0) {
        free(t.b);
        t = (texto){0};
        poner(&t, ".2 .3 .8 rg BT /F 40 Tf 20 20 Td (Kripta 01) Tj 30 95 Td (Studios) Tj -20 95 Td (Ventana) Tj ET");
    }
    poner(&c, ".9 .5 .1 rg .1 .4 .2 RG 1 w BT /F 24 Tf %d Tr 9 12 Td (Celda) Tj 5 60 Td (Kr) Tj ET .2 .3 .8 rg 0 0 100 110 re f", modo);
    if (modo == 0) {
        free(c.b);
        c = (texto){0};
        poner(&c, ".2 .3 .8 rg BT /F 24 Tf 9 12 Td (Celda) Tj 5 60 Td (Kr) Tj ET");
    }
#define RECURSOS "/Resources << /Font << /F 5 0 R >> >>"
#define GRUPO "/Type /XObject /Subtype /Form /BBox [0 0 300 300] /Group << /S /Transparency >> "
#define MASCARA(s) "/ExtGState << /S << /SMask << /Type /Mask /S /" s " /G 7 0 R >> >> /A << /ca .5 >> >>"
    memset(p, 0, sizeof *p);
    pdf_arbol(p, 1, 3, 1);
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [%d %d %d %d] /Contents 4 0 R /Resources << /XObject << /X 6 0 R /G 7 0 R /D 8 0 R"
                  " /E 11 0 R /I 12 0 R >> /Pattern << /P 9 0 R /Q 10 0 R >> " MASCARA("Luminosity") " >> >>", hoja[0], hoja[1], hoja[2], hoja[3]);
    pdf_contenido(p, pagina);
    pdf_objeto(p, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
    pdf_flujo(p, t.b, t.n, "/Type /XObject /Subtype /Form /BBox [0 0 300 300] " RECURSOS);
    pdf_flujo(p, t.b, t.n, GRUPO RECURSOS);
    pdf_flujo(p, "q .9 0 0 .9 9 9 cm /G Do Q", 26, GRUPO "/Resources << /XObject << /G 7 0 R >> >>");
    pdf_flujo(p, c.b, c.n, "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 100 110] /XStep 100 /YStep 110 " RECURSOS);
    pdf_flujo(p, c.b, c.n, "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 100 110] /XStep 100 /YStep 110"
              " /Matrix [.94 .342 -.342 .94 0 0] " RECURSOS);
    pdf_flujo(p, "/S gs .8 .2 .1 rg 0 0 300 300 re f", 34, GRUPO "/Resources << " MASCARA("Alpha") " >>");
    pdf_flujo(p, c.b, c.n, "/Type /XObject /Subtype /Form /BBox [0 0 200 110] /Group << /S /Transparency /I true >> " RECURSOS);
    pdf_acabar(p);
    free(t.b);
    free(c.b);
    bp_doc *d = pdf_abrir(p);
    if (memoria) d->mem_budget_bytes = (size_t)memoria << 20;
    return d;
}

/* Los píxeles de w x h, de los que cada fila de b empieza en (x0, y0) de la página a, que pasan de tope; en peor, los niveles. */
static int distintos(const uint8_t *a, const uint8_t *b, int x0, int y0, int w, int h, int tope, int *peor) {
    int malos = 0;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            int m = 0;
            for (int c = 0; c < 3; c++) {
                const int e = abs((int)b[4 * (y * w + x) + c] - (int)a[4 * ((y + y0) * LADO + x + x0) + c]);
                if (e > m) m = e;
            }
            if (m > *peor) *peor = m;
            malos += m > tope;
        }
    }
    return malos;
}

/* Los píxeles que no son del color del papel */
static int pintura(const uint8_t *px, int pixeles) {
    int n = 0;
    for (int k = 0; k < pixeles; k++) n += px[4 * k] + px[4 * k + 1] + px[4 * k + 2] < 740;
    return n;
}

int main(void) {
    static uint8_t pagina[LADO * LADO * 4], otra[LADO * LADO * 4];
    for (size_t i = 0; i < sizeof casos / sizeof casos[0]; i++) {
        for (int modo = 4; modo <= 7; modo++) {
            pdf p;
            bp_doc *d = documento(&p, casos[i].pagina, modo, 0, hojas[0]);
            dibujar_hilos(d, 0, LADO, pagina);
            bp_close(d);
            pdf_liberar(&p);
            const int pintados = pintura(pagina, LADO * LADO);
            COMPROBAR(pintados > 1000 && pintados < LADO * LADO / 2, "%s, Tr %d: la pagina tiene %d pixeles pintados", casos[i].que, modo, pintados);
            for (size_t k = 0; k < sizeof hojas / sizeof hojas[0]; k++) {
                const int *h = hojas[k], w = 2 * (h[2] - h[0]), alto = 2 * (h[3] - h[1]);
                int peor = 0;
                d = documento(&p, casos[i].pagina, modo, 0, h);
                dibujar(d, 0, w, alto, 1, otra);
                const int malos = distintos(pagina, otra, 2 * h[0], LADO - 2 * h[3], w, alto, TOPE, &peor), hay = pintura(otra, w * alto);
                COMPROBAR(malos == 0 || casos[i].menor, "%s, Tr %d: %d pixeles de la hoja %zu no son los de la grande, hasta %d niveles", casos[i].que, modo, malos, k, peor);
                bp_close(d);
                pdf_liberar(&p);
                if (modo != 4 && modo != 7) continue;
                d = documento(&p, casos[i].pagina, 0, 0, h);
                dibujar(d, 0, w, alto, 1, otra);
                const int debe = pintura(otra, w * alto);
                COMPROBAR(abs(hay - debe) <= 40 + debe / 10, "%s, Tr %d: en la hoja %zu hay %d pixeles, y pintando las letras, %d", casos[i].que, modo, k, hay, debe);
                bp_close(d);
                pdf_liberar(&p);
            }
            for (int hilos = 1; hilos <= 4; hilos += 3) {
                int malos = 0, peor = 0;
                for (size_t k = 0; k < sizeof ventanas / sizeof ventanas[0]; k++) {
                    const int *v = ventanas[k];
                    d = documento(&p, casos[i].pagina, modo, 0, hojas[0]); /* sin nada guardado de la anterior */
                    bp_render_opts o = {0};
                    o.num_threads = hilos;
                    o.use_viewport = 1;
                    o.vx0 = (double)v[0] / LADO, o.vx1 = (double)(v[0] + v[2]) / LADO;
                    o.vy0 = (double)v[1] / LADO, o.vy1 = (double)(v[1] + v[3]) / LADO;
                    COMPROBAR(bp_render_page(d, 0, v[2], v[3], &o, otra) == 0, "bp_render_page de una ventana");
                    malos += distintos(pagina, otra, v[0], v[1], v[2], v[3], TOPE, &peor);
                    bp_close(d);
                    pdf_liberar(&p);
                }
                COMPROBAR(malos == 0, "%s, Tr %d, %d hilos: %d pixeles de las ventanas no son los de la pagina, hasta %d niveles", casos[i].que, modo,
                          hilos, malos, peor);
                d = documento(&p, casos[i].pagina, modo, 40, hojas[0]); /* MiB: ocho bandas */
                dibujar(d, 0, LADO, LADO, hilos, otra);
                peor = 0;
                malos = distintos(pagina, otra, 0, 0, LADO, LADO, TOPE, &peor);
                if (casos[i].menor) malos = abs(pintura(otra, LADO * LADO) - pintados) > pintados / 10 ? malos : 0;
                COMPROBAR(malos == 0, "%s, Tr %d, %d hilos: con poca memoria cambian %d pixeles, hasta %d niveles", casos[i].que, modo, hilos, malos, peor);
                bp_close(d);
                pdf_liberar(&p);
            }
        }
    }
    return resultado("ventanas_letras");
}
