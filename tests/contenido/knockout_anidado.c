/* SPDX-License-Identifier: AGPL-3.0-only */
/* Grupos dentro de un grupo knockout (Kripta Studios; src/contenido/kripta_grupos.inc, bp_ko_debajo y bp_ko_silueta_empezar; ISO 32000-1, 11.4.6 y 11.4.8). El
 * de dentro se funde con el fondo inicial del knockout, no con lo que este lleva pintado, y quita lo que tapa en todo lo que ocupa,
 * también donde es translúcido. Primero, casos con su color a mano; después, árboles de grupos al azar (/I, /K, /ca y Multiply) contra las
 * fórmulas de la norma. Todo, igual con 1, 4 y 8 hilos, y cada
 * ventana como ese trozo de la página. */
#include <math.h>
#include "prueba.h"

enum { PX = 200 };
static uint8_t uno[PX * PX * 4], otro[PX * PX * 4];

/* Las cuatro ventanas de la página, cada una como ese trozo de uno. */
static void ventanas(bp_doc *d, const char *que, int k) {
    enum { V = PX / 2 };
    for (int v = 0; v < 4; v++) {
        const int x0 = v % 2 * V, y0 = v / 2 * V;
        bp_render_opts o = {0};
        o.bg_rgba = 0xFFFFFFFFu;
        o.use_viewport = 1;
        o.vx0 = .5 * (v % 2);
        o.vx1 = o.vx0 + .5;
        o.vy0 = .5 * (v / 2);
        o.vy1 = o.vy0 + .5;
        int peor = bp_render_page(d, 0, V, V, &o, otro) ? 255 : 0;
        for (int y = 0; y < V; y++) {
            for (int i = 0; i < 4 * V; i++) {
                const int m = abs(otro[4 * V * y + i] - uno[4 * (PX * (y0 + y) + x0) + i]);
                if (m > peor) peor = m;
            }
        }
        COMPROBAR(peor <= 2, "%s %d, ventana %d: a %d niveles de la página", que, k, v, peor);
    }
}

/* Dibuja la página 1 de p con varios hilos y por ventanas; en uno queda el dibujo. */
static void pintar(pdf *p, const char *que, int k) {
    for (int h = 1; h <= 8; h = h == 1 ? 4 : 2 * h) {
        bp_doc *d = pdf_abrir(p);
        dibujar(d, 0, PX, PX, h, h == 1 ? uno : otro);
        COMPROBAR(h == 1 || memcmp(uno, otro, sizeof(uno)) == 0, "%s %d: con %d hilos no sale lo mismo", que, k, h);
        if (h == 1) ventanas(d, que, k);
        bp_close(d);
    }
}

static void mirar(const char *que, int k, int x, int y, const double c[3], double margen) {
    const uint8_t *v = uno + 4 * (y * PX + x);
    const double d = fmax(fabs(v[0] - 255 * c[0]), fmax(fabs(v[1] - 255 * c[1]), fabs(v[2] - 255 * c[2])));
    COMPROBAR(d <= margen, "%s %d, píxel (%d, %d): sale (%d, %d, %d) y toca (%.0f, %.0f, %.0f)", que, k, x, y, v[0], v[1], v[2], 255 * c[0], 255 * c[1], 255 * c[2]);
}

/* La página es F; el knockout pinta D en toda ella y luego el formulario /B, que ocupa de 20 a 80 y es E. */
static const double F[3] = {.9, .8, .4}, D[3] = {.2, .6, .8}, E[3] = {.6, .3, .9};
#define RECTO " .6 .3 .9 rg 20 20 60 60 re f "
#define GRUPO "/Group << /S /Transparency >>"
typedef struct caso {
    const char *fuera, *antes, *grupo, *dentro; /* /Group del knockout; lo de delante de /B Do; /Group de /B y su contenido */
    double sobre_d, tinta; /* sale sobre_d D, y en lo demás F con E encima, con esta opacidad; tinta < 0: E por F */
} caso;
static const caso casos[] = {
    {"/K true", "", GRUPO, "/M5 gs" RECTO, 0, .5},
    {"/K true", "", GRUPO, "/Mu gs" RECTO, 0, -1},
    {"/K true /I true", "", GRUPO, "/M5 gs" RECTO, 0, .5},
    {"/K true /I true", "", GRUPO, "/Mu gs" RECTO, 0, 1}, /* sobre nada */
    {"/K true", "", "/Group << /S /Transparency /I true >>", "/Mu gs" RECTO, 0, 1},
    {"/K true", "", "/Group << /S /Transparency /K true >>", "0 1 0 rg 0 0 100 100 re 20 20 60 60 re f* /M5 gs" RECTO, 0, .5},
    {"/K true", "", GRUPO, "/M0 gs" RECTO, 0, 0},
    {"/K true", "", GRUPO, "q 60 0 0 60 20 20 cm /Im Do Q", 0, .5},
    {"/K true", "", GRUPO, "/Su gs" RECTO, 0, .5},
    {"/K true", "", GRUPO, "/C Do", 0, .5}, /* otro grupo más adentro */
    {"/K true", "/M5 gs ", GRUPO, "/M5 gs" RECTO, 0, .25},
    {"/K true", "/Su gs ", GRUPO, "/M5 gs" RECTO, 0, .25},
    {"/K true", "", GRUPO, "/Fo gs" RECTO, .5, 1}, /* /AIS true: el alfa es forma */
    {"/K true", "", GRUPO, "/Fs gs /C Do", .5, .5}, /* y la máscara, del grupo de más adentro */
    {"/K true", "", "", "/M5 gs" RECTO, 0, .5}, /* sin ser un grupo */
    {"/K true", "20 20 60 60 re W n ", GRUPO, "/M5 gs .6 .3 .9 rg 0 0 100 100 re f", 0, .5},
    /* degradados de un solo color: con los dos /Extend, y sin ellos o con /BBox, que no lo cubren todo */
    {"/K true", "", GRUPO, "20 20 60 60 re W n /M5 gs /Ax sh", 0, .5},
    {"/K true", "", GRUPO, "20 20 60 60 re W n /M5 gs /Ra sh", 0, .5},
    {"/K true", "", GRUPO, "/M5 gs /Ac sh", 0, .5},
    {"/K true", "", GRUPO, "/M5 gs /Rc sh", 0, .5},
    {"/K true", "", GRUPO, "/M5 gs /Ab sh", 0, .5},
    {"/K true", "", GRUPO, "/Fo gs 20 20 60 60 re W n /Ax sh", .5, 1},
};
#define COLOR "/ColorSpace /DeviceRGB /Function << /FunctionType 2 /Domain [0 1] /N 1 /C0 [.6 .3 .9] /C1 [.6 .3 .9] >>"
#define DEGRADADOS "/Shading << /Ax << /ShadingType 2 /Coords [30 0 70 0] /Extend [true true] " COLOR " >> /Ac << /ShadingType 2 /Coords [20 0 80 0] " COLOR " >> " \
    "/Ab << /ShadingType 2 /Coords [30 0 70 0] /Extend [true true] /BBox [20 20 80 80] " COLOR " >> " \
    "/Ra << /ShadingType 3 /Coords [50 50 0 50 50 20] /Extend [true true] " COLOR " >> /Rc << /ShadingType 3 /Coords [50 50 0 50 50 30] " COLOR " >> >> "
enum { CASOS = sizeof(casos) / sizeof(casos[0]) };

static void un_caso(int k) {
    const caso *c = &casos[k];
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R /Resources << /XObject << /A 6 0 R >> >> >>");
    pdf_contenido(&p, ".9 .8 .4 rg 0 0 100 100 re f /A Do");
    pdf_objeto(&p, "<< " DEGRADADOS "/XObject << /B 7 0 R /C 8 0 R /Im 9 0 R >> /ExtGState << /M5 << /ca .5 /AIS false >> /M0 << /ca 0 >> /Mu << /BM /Multiply >> "
                   "/Fo << /ca .5 /AIS true >> /Fs << /AIS true /SMask << /S /Luminosity /G 11 0 R >> >> /Su << /SMask << /S /Luminosity /G 11 0 R >> >> >> >>");
    texto t = {0};
    poner(&t, ".2 .6 .8 rg 0 0 100 100 re f %s/B Do", c->antes);
    pdf_flujo(&p, t.b, t.n, "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Group << /S /Transparency %s >> /Resources 5 0 R", c->fuera);
    free(t.b);
    pdf_flujo(&p, c->dentro, strlen(c->dentro), "/Type /XObject /Subtype /Form /BBox [0 0 100 100] %s /Resources 5 0 R", c->grupo);
    const char *mas = "/M5 gs" RECTO, *luz = ".5 g 0 0 100 100 re f";
    pdf_flujo(&p, mas, strlen(mas), "/Type /XObject /Subtype /Form /BBox [0 0 100 100] " GRUPO " /Resources 5 0 R");
    pdf_flujo(&p, "\x99\x4d\xe6", 3, "/Type /XObject /Subtype /Image /Width 1 /Height 1 /BitsPerComponent 8 /ColorSpace /DeviceRGB /SMask 10 0 R");
    pdf_flujo(&p, "\x80", 1, "/Type /XObject /Subtype /Image /Width 1 /Height 1 /BitsPerComponent 8 /ColorSpace /DeviceGray");
    pdf_flujo(&p, luz, strlen(luz), "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Group << /S /Transparency /I true /CS /DeviceGray >> /Resources << >>");
    pdf_acabar(&p);
    pintar(&p, "caso", k);
    pdf_liberar(&p);
    double toca[3];
    for (int i = 0; i < 3; i++) {
        toca[i] = c->tinta < 0 ? F[i] * E[i] : c->sobre_d * D[i] + (1 - c->sobre_d) * ((1 - c->tinta) * F[i] + c->tinta * E[i]);
    }
    mirar("caso", k, PX / 2, PX / 2, toca, 2);
    if (k != 5) mirar("caso", k, PX / 10, PX / 10, D, 2); /* fuera de /B sigue lo de antes */
}

/* Árboles al azar en una cuadrícula de 8 x 8. */
enum { CELDAS = 8, GRUPOS = 6, HIJOS = 4, AZAR = 150 };
typedef struct pieza { int caja[4], grupo; double c[3], ca; bool mult; } pieza; /* grupo < 0: un rectángulo */
typedef struct grupo { bool aislado, knockout; int n; pieza h[HIJOS]; } grupo;
static grupo arbol[GRUPOS];
static int grupos;

static uint32_t semilla = 28122026u;
static int azar(int n) {
    semilla = semilla * 1664525u + 1013904223u;
    return (int)((semilla >> 8) % (uint32_t)n);
}

static void llenar(int g, int prof) {
    grupo *const a = &arbol[g];
    a->aislado = azar(3) == 0;
    a->knockout = g == 0 || azar(3) == 0;
    a->n = 2 + azar(HIJOS - 1);
    for (int i = 0; i < a->n; i++) {
        pieza *q = &a->h[i];
        for (int e = 0; e < 2; e++) {
            q->caja[e] = azar(CELDAS - 2);
            q->caja[e + 2] = q->caja[e] + 2 + azar(CELDAS - 1 - q->caja[e]);
        }
        for (int e = 0; e < 3; e++) q->c[e] = azar(11) / 10.0;
        q->ca = azar(2) ? 1.0 : azar(11) / 10.0;
        q->mult = azar(4) == 0;
        q->grupo = -1;
        if (grupos < GRUPOS && prof < 4 && (azar(2) || (g == 0 && i == 1))) {
            q->grupo = grupos++;
            llenar(q->grupo, prof + 1);
        }
    }
}

/* El grupo g en la celda (x, y), sobre el fondo c0 con alfa a0 (11.4.8): su color, su alfa y su forma, sin el fondo. */
static void norma(int g, int x, int y, const double c0[3], double a0, double c[3], double *alfa, double *forma) {
    const grupo *a = &arbol[g];
    double cd[3] = {c0[0], c0[1], c0[2]}, a_ini = a->aislado ? 0.0 : a0, ai = a_ini, ag = 0.0, fg = 0.0;
    for (int i = 0; i < a->n; i++) {
        const pieza *q = &a->h[i];
        const double ab = a->knockout ? a_ini : ai, agb = a->knockout ? 0.0 : ag;
        double cb[3], cs[3] = {q->c[0], q->c[1], q->c[2]}, fs, as;
        for (int e = 0; e < 3; e++) cb[e] = a->knockout ? c0[e] : cd[e];
        if (q->grupo >= 0) norma(q->grupo, x, y, cb, ab, cs, &as, &fs);
        else fs = as = x >= q->caja[0] && x < q->caja[2] && y >= q->caja[1] && y < q->caja[3];
        as *= q->ca;
        fg += fs * (1.0 - fg);
        ag = (1.0 - fs) * ag + (fs - as) * agb + as;
        const double sig = a_ini + ag * (1.0 - a_ini);
        for (int e = 0; e < 3 && sig > 1e-9; e++) {
            const double mezcla = q->mult ? cb[e] * cs[e] : cs[e];
            cd[e] = ((1.0 - fs) * ai * cd[e] + (fs - as) * ab * cb[e] + as * ((1.0 - ab) * cs[e] + ab * mezcla)) / sig;
        }
        ai = sig;
    }
    for (int e = 0; e < 3; e++) c[e] = ag > 1e-9 ? cd[e] + (cd[e] - c0[e]) * (a_ini / ag - a_ini) : 0.0;
    *alfa = ag;
    *forma = fg;
}

/* En toda la página, muchos no caben en el presupuesto (kripta_grupos_cota.inc), y entonces solo tienen que salir igual con cualquier número de hilos y por
 * ventanas. En un trozo de ella, en medio, caben todos: ahí, la norma. */
static void al_azar(int k, bool grande) {
    const int lado = grande ? 200 : 48, desde = (PX - lado) / 2; /* en píxeles */
    if (grande) {
        grupos = 1;
        llenar(0, 0);
    }
    const int por = k % 3; /* 1: dentro de un grupo no aislado, que no cambia nada; 2: de uno aislado */
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 80 80] /Contents 4 0 R /Resources << /XObject << /G0 5 0 R /P %d 0 R >> >> >>", 5 + grupos);
    texto c = {0};
    poner(&c, ".9 .8 .4 rg 0 0 80 80 re f %s 0 0 %s %s cm /%s Do", grande ? "1" : ".24", grande ? "1 0" : ".24 30.4", grande ? "0" : "30.4", por ? "P" : "G0");
    pdf_contenido(&p, c.b);
    free(c.b);
    for (int g = 0; g < grupos; g++) {
        const grupo *a = &arbol[g];
        texto t = {0}, gs = {0}, xo = {0};
        poner(&xo, " ");
        for (int i = 0; i < a->n; i++) {
            const pieza *q = &a->h[i];
            poner(&gs, "/E%d << /ca %.1f /BM /%s >> ", i, q->ca, q->mult ? "Multiply" : "Normal");
            poner(&t, "/E%d gs ", i);
            if (q->grupo >= 0) {
                poner(&xo, "/G%d %d 0 R ", q->grupo, 5 + q->grupo);
                poner(&t, "/G%d Do\n", q->grupo);
            } else {
                poner(&t, "%.1f %.1f %.1f rg %d %d %d %d re f\n", q->c[0], q->c[1], q->c[2], 10 * q->caja[0], 10 * q->caja[1],
                      10 * (q->caja[2] - q->caja[0]), 10 * (q->caja[3] - q->caja[1]));
            }
        }
        pdf_flujo(&p, t.b, t.n, "/Type /XObject /Subtype /Form /BBox [0 0 80 80] /Group << /S /Transparency /I %s /K %s >> /Resources << /ExtGState << %s>> /XObject <<%s>> >>",
                  a->aislado ? "true" : "false", a->knockout ? "true" : "false", gs.b, xo.b);
        free(t.b);
        free(gs.b);
        free(xo.b);
    }
    pdf_flujo(&p, "/G0 Do", 6, "/Type /XObject /Subtype /Form /BBox [0 0 80 80] /Group << /S /Transparency /I %s >> /Resources << /XObject << /G0 5 0 R >> >>", por == 2 ? "true" : "false");
    pdf_acabar(&p);
    pintar(&p, grande ? "azar" : "azar en pequeño", k);
    pdf_liberar(&p);
    if (grande) return;
    for (int y = 0; y < CELDAS; y++) {
        for (int x = 0; x < CELDAS; x++) {
            double c[3], alfa, forma;
            norma(0, x, y, F, por == 2 ? 0.0 : 1.0, c, &alfa, &forma);
            for (int e = 0; e < 3; e++) c[e] = (1.0 - alfa) * F[e] + alfa * c[e];
            mirar("azar", k, desde + (2 * x + 1) * lado / (2 * CELDAS), PX - 1 - desde - (2 * y + 1) * lado / (2 * CELDAS), c, 4);
        }
    }
}

/* Lo que cuesta la forma no se lo quita a lo demás de la página: tras un knockout de n grupos con imágenes translúcidas en su mitad izquierda, un
 * formulario sin /Resources que funde, en la derecha, sale como si el knockout no estuviera. */
static void cuentas(int n) {
    static uint8_t solo[PX * PX * 4];
    for (int con = 0; con < 2; con++) {
        pdf p = {0};
        pdf_arbol(&p, 1, 3, 1);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R /Resources 5 0 R >>");
        pdf_contenido(&p, con ? ".9 .8 .4 rg 0 0 100 100 re f /A Do /H Do" : ".9 .8 .4 rg 0 0 100 100 re f /H Do");
        pdf_objeto(&p, "<< /XObject << /A 6 0 R /B 7 0 R /H 8 0 R /Im 9 0 R >> /ExtGState << /M5 << /ca .5 >> /Mu << /BM /Multiply >> >> >>");
        texto t = {0};
        for (int i = 0; i < n; i++) poner(&t, "/B Do ");
        pdf_flujo(&p, t.b, t.n, "/Type /XObject /Subtype /Form /BBox [0 0 49 100] /Group << /S /Transparency /K true >> /Resources 5 0 R");
        free(t.b);
        const char *b = "q 9 0 0 9 5 5 cm /Im Do Q q 9 0 0 9 15 5 cm /Im Do Q q 9 0 0 9 25 5 cm /Im Do Q q 9 0 0 9 35 5 cm /Im Do Q", *h = "/Mu gs .2 .6 .8 rg 55 10 30 80 re f .9 .5 .7 rg 60 20 35 60 re f";
        pdf_flujo(&p, b, strlen(b), "/Type /XObject /Subtype /Form /BBox [0 0 100 100] " GRUPO " /Resources 5 0 R");
        pdf_flujo(&p, h, strlen(h), "/Type /XObject /Subtype /Form /BBox [0 0 100 100]");
        pdf_flujo(&p, "\x99\x4d\xe6", 3, "/Type /XObject /Subtype /Image /Width 1 /Height 1 /BitsPerComponent 8 /ColorSpace /DeviceRGB /SMask 10 0 R");
        pdf_flujo(&p, "\x80", 1, "/Type /XObject /Subtype /Image /Width 1 /Height 1 /BitsPerComponent 8 /ColorSpace /DeviceGray");
        pdf_acabar(&p);
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, 0, PX, PX, 1, con ? uno : solo);
        bp_close(d);
        pdf_liberar(&p);
    }
    int malos = 0;
    for (int y = 0; y < PX; y++) malos += memcmp(uno + 4 * (y * PX + PX / 2), solo + 4 * (y * PX + PX / 2), 2 * PX) != 0;
    COMPROBAR(malos == 0, "tras un knockout de %d grupos, el formulario que hereda sus recursos cambia en %d filas", n, malos);
}

/* Tampoco de lo que tiene su propio tope: 25.000 imágenes en línea en un formulario translúcido que tapa algo caben, y las que la página
 * pinta detrás salen. */
static void lineas(void) {
    pdf p = {0};
    texto t = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R /Resources 5 0 R >>");
    pdf_contenido(&p, "/A Do q 20 0 0 80 60 10 cm BI /W 1 /H 1 /BPC 8 /CS /RGB /F /AHx ID 994de6> EI Q");
    pdf_objeto(&p, "<< /XObject << /A 6 0 R /B 7 0 R >> /ExtGState << /M5 << /ca .5 >> >> >>");
    const char *a = ".2 .6 .8 rg 0 0 50 100 re f /B Do";
    pdf_flujo(&p, a, strlen(a), "/Type /XObject /Subtype /Form /BBox [0 0 50 100] /Group << /S /Transparency /K true >> /Resources 5 0 R");
    poner(&t, "/M5 gs ");
    for (int i = 0; i < 25000; i++) poner(&t, "q 1 0 0 1 %d %d cm BI /W 1 /H 1 /BPC 8 /CS /G /F /AHx ID 80> EI Q ", i % 40, i / 40 % 90);
    pdf_flujo(&p, t.b, t.n, "/Type /XObject /Subtype /Form /BBox [0 0 50 100] " GRUPO " /Resources 5 0 R");
    free(t.b);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    for (int h = 1; h <= 8; h *= 8) {
        dibujar(d, 0, PX, PX, h, uno);
        mirar("tras 25.000 imágenes en línea, con hilos", h, 7 * PX / 10, PX / 2, E, 1);
    }
    bp_close(d);
    pdf_liberar(&p);
}

/* Ni de los formularios girados que van directos, 256 en una página: con 200 en el translúcido, los de detrás salen como con 20. */
static void hojas(void) {
    for (int con = 0; con < 2; con++) {
        pdf p = {0};
        texto t = {0};
        pdf_arbol(&p, 1, 3, 1);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R /Resources 5 0 R >>");
        pdf_contenido(&p, "/A Do q .966 .259 -.259 .966 60 10 cm /L Do Q q .966 .259 -.259 .966 60 55 cm /L Do Q");
        pdf_objeto(&p, "<< /XObject << /A 6 0 R /B 7 0 R /X 8 0 R /L 9 0 R >> /ExtGState << /M5 << /ca .5 >> >> >>");
        const char *a = ".2 .6 .8 rg 0 0 48 100 re f /B Do", *x = "0 i 4 4 32 22 re f BT ET", *l = "0 0 0 RG .3 w 2 1 m 6 29 l S 9 1 m 13 29 l S 17 1 m 21 29 l S 25 1 m 29 29 l S";
        pdf_flujo(&p, a, strlen(a), "/Type /XObject /Subtype /Form /BBox [0 0 48 100] /Group << /S /Transparency /K true /I true >> /Resources 5 0 R");
        poner(&t, "/M5 gs ");
        for (int i = 0; i < (con ? 200 : 20); i++) poner(&t, ".%d .3 .6 rg q .966 .259 -.259 .966 %d %d cm /X Do Q ", i % 8 + 1, 8 + i % 5, i % 60);
        pdf_flujo(&p, t.b, t.n, "/Type /XObject /Subtype /Form /BBox [0 0 48 100] /Resources 5 0 R");
        free(t.b);
        pdf_flujo(&p, x, strlen(x), "/Type /XObject /Subtype /Form /BBox [0 0 40 30] /Resources << >>");
        pdf_flujo(&p, l, strlen(l), "/Type /XObject /Subtype /Form /BBox [0 0 40 30] /Resources << >>");
        pdf_acabar(&p);
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, 0, PX, PX, 1, con ? uno : otro);
        bp_close(d);
        pdf_liberar(&p);
    }
    int malos = 0;
    for (int y = 0; y < PX; y++) malos += memcmp(uno + 4 * (y * PX + PX / 2), otro + 4 * (y * PX + PX / 2), 2 * PX) != 0;
    COMPROBAR(malos == 0, "tras un knockout con 200 formularios girados, los de detrás cambian en %d filas", malos);
}

/* Ni de los glifos Type3 dentro de otro, 4.096 en cada texto: el knockout va en un glifo, con 2.500 o con 20 de otra fuente. */
static void tipo3(void) {
    for (int con = 0; con < 2; con++) {
        pdf p = {0};
        texto t = {0};
        pdf_arbol(&p, 1, 3, 1);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R /Resources 5 0 R >>");
        pdf_contenido(&p, "BT /T 100 Tf (a) Tj ET");
        pdf_objeto(&p, "<< /XObject << /A 6 0 R /B 7 0 R >> /Font << /T 8 0 R /U 9 0 R >> /ExtGState << /M5 << /ca .5 >> >> >>");
        const char *a = ".2 .6 .8 rg 0 0 48 100 re f /B Do", *g = "0 0 d0 /A Do 0 g BT /U 100 Tf 1 0 0 1 60 20 Tm (a) Tj 1 0 0 1 60 60 Tm (a) Tj ET", *u = "0 0 d0 0 0 30 20 re f";
        pdf_flujo(&p, a, strlen(a), "/Type /XObject /Subtype /Form /BBox [0 0 48 100] /Group << /S /Transparency /K true /I true >> /Resources 5 0 R");
        poner(&t, "/M5 gs BT /U 10 Tf ");
        for (int i = 0; i < (con ? 2500 : 20); i++) poner(&t, "1 0 0 1 %d %d Tm (a) Tj ", 4 + i % 40, 4 + i / 40);
        poner(&t, "ET");
        pdf_flujo(&p, t.b, t.n, "/Type /XObject /Subtype /Form /BBox [0 0 48 100] /Resources 5 0 R");
        free(t.b);
        for (int k = 0; k < 2; k++)
            pdf_objeto(&p, "<< /Type /Font /Subtype /Type3 /FontBBox [0 0 100 100] /FontMatrix [.01 0 0 .01 0 0] /CharProcs << /a %d 0 R >> /Encoding << /Type /Encoding "
                           "/Differences [97 /a] >> /FirstChar 97 /LastChar 97 /Widths [0] /Resources 5 0 R >>", 10 + k);
        pdf_flujo(&p, g, strlen(g), "%s", "");
        pdf_flujo(&p, u, strlen(u), "%s", "");
        pdf_acabar(&p);
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, 0, PX, PX, 1, con ? uno : otro);
        bp_close(d);
        pdf_liberar(&p);
    }
    int malos = 0, tinta = 0;
    for (int y = 0; y < PX; y++) {
        malos += memcmp(uno + 4 * (y * PX + PX / 2), otro + 4 * (y * PX + PX / 2), 2 * PX) != 0;
        tinta += otro[4 * (y * PX + PX * 3 / 4)] < 128;
    }
    COMPROBAR(malos == 0 && tinta > PX / 4, "tras un knockout con 2.500 glifos Type3 dentro de otro, los de detrás cambian en %d filas (%d con tinta)", malos, tinta);
}

/* Con un cm entre el rectángulo y lo que lo pinta, que la norma no permite, se dibuja con la matriz de ese momento: con objetos opacos que no se
 * pisan, el knockout da lo mismo que el grupo sin /K. */
static void con_cm(void) {
    static const char *const pinta[] = {"S", "s", "B", "b*", "f*", "20 20 m 40 25 l 30 45 l f"}, *const cm[] = {"1 0 0 1 35 30", ".5 0 0 .5 40 45", ".8 .3 -.3 .8 45 20"};
    for (int k = 0; k < 18; k++) {
        for (int con = 0; con < 2; con++) {
            pdf p = {0};
            texto t = {0};
            pdf_arbol(&p, 1, 3, 1);
            pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R /Resources << /XObject << /A 5 0 R >> >> >>");
            pdf_contenido(&p, ".9 .8 .4 rg 0 0 100 100 re f /A Do");
            poner(&t, "q 4 w .9 .2 .1 rg .1 .3 .9 RG 15 15 30 25 re %s cm %s Q .2 .7 .3 rg 0 0 5 100 re f", cm[k % 3], pinta[k / 3]);
            pdf_flujo(&p, t.b, t.n, "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Group << /S /Transparency /I true /K %s >>", con ? "true" : "false");
            free(t.b);
            pdf_acabar(&p);
            bp_doc *d = pdf_abrir(&p);
            dibujar(d, 0, PX, PX, 1, con ? uno : otro);
            bp_close(d);
            pdf_liberar(&p);
        }
        int peor = 0;
        for (int i = 0; i < PX * PX * 4; i++) peor = abs(uno[i] - otro[i]) > peor ? abs(uno[i] - otro[i]) : peor;
        COMPROBAR(peor <= 2, "re, %s cm y %s en un knockout: a %d niveles de sin /K", cm[k % 3], pinta[k / 3], peor);
    }
}

/* Un formulario opaco cuyos recursos nombran un /ca .5 que nadie usa: su forma es su alfa, también en los bordes de un recorte curvo y a otra
 * escala, y el knockout da lo mismo que el grupo sin /K. Con uno que sí lo usa, encima de otro del mismo color, el borde no deja ver el fondo. */
static void bordes(void) {
    enum { L = 1000, N = L * L * 4 };
    uint8_t *lado[2] = {(uint8_t *)malloc(N), (uint8_t *)malloc(N)};
    for (int usa = 0; usa < 2; usa++) {
        for (int con = 0; con < 2; con++) {
            pdf p = {0};
            const char *a = usa ? ".9 .1 .1 rg 0 0 100 100 re f /B Do" : ".7 .1 .5 rg 0 0 100 30 re f q .45 0 0 .45 5 10 cm /B Do Q .1 .8 .7 rg 10 15 30 20 re f q .45 0 0 .45 5 10 cm /B Do Q q .3 0 0 .3 20 15 cm /B Do Q";
            const char *b = usa ? "q 10 30 m 35 5 65 5 90 30 c 65 60 35 60 10 30 c W n .9 .1 .1 rg 0 0 100 100 re f Q /M5 gs 0 0 1 rg 45 25 10 10 re f"
                                : "q 10 30 m 35 5 65 5 90 30 c 65 60 35 60 10 30 c W n .8 .7 .6 rg 0 0 100 100 re f Q";
            const char *b1 = usa ? b : "/C Do", *rec = usa ? "/Resources 5 0 R" : "";
            if (usa && !con) continue;
            pdf_arbol(&p, 1, 3, 1);
            pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R /Resources 5 0 R >>");
            pdf_contenido(&p, "/A Do");
            pdf_objeto(&p, "<< /XObject << /A 6 0 R /B 7 0 R /C 8 0 R >> /ExtGState << /M5 << /ca .5 >> >> >>");
            pdf_flujo(&p, a, strlen(a), "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Group << /S /Transparency /K %s /I true >> /Resources 5 0 R", con ? "true" : "false");
            pdf_flujo(&p, b1, strlen(b1), "/Type /XObject /Subtype /Form /BBox [0 0 %d 70] /Group << /S /Transparency /I true >> %s", usa ? 100 : 98, rec);
            pdf_flujo(&p, b, strlen(b), "/Type /XObject /Subtype /Form /BBox [0 0 98 70] /Group << /S /Transparency /I false >>");
            pdf_acabar(&p);
            bp_doc *d = pdf_abrir(&p);
            dibujar(d, 0, L, L, 1, lado[con]);
            bp_close(d);
            pdf_liberar(&p);
        }
        int malos = 0, peor = 0;
        for (int i = 0; i < N; i++) {
            const int x = i / 4 % L, y = L - 1 - i / 4 / L;
            if (usa && x > 440 && x < 560 && y > 240 && y < 360) continue; /* lo translúcido */
            const int e = usa ? abs(lado[1][i] - (i % 4 == 0 ? 230 : i % 4 == 3 ? 255 : 26)) : abs(lado[1][i] - lado[0][i]);
            malos += e > 0;
            peor = e > peor ? e : peor;
        }
        COMPROBAR(peor <= 2, "bordes de un recorte curvo en un knockout, %s /ca: %d distintos, %d niveles", usa ? "con" : "sin usar", malos, peor);
    }
    free(lado[0]);
    free(lado[1]);
}

/* Dibuja la página de p a L píxeles en a, con 1, 4 y 8 hilos (iguales), y devuelve a cuántos niveles queda de ella la peor de sus cuatro ventanas; en b, la página hecha con ellas. */
static int por_partes(const pdf *p, const char *que, int L, uint8_t *a, uint8_t *b) {
    const int V = L / 2;
    uint8_t *const una = (uint8_t *)malloc((size_t)V * (size_t)V * 4u);
    int peor = 0;
    bp_doc *d = pdf_abrir(p);
    dibujar(d, 0, L, L, 1, a);
    for (int h = 4; h <= 8; h *= 2) {
        dibujar(d, 0, L, L, h, b);
        COMPROBAR(memcmp(a, b, (size_t)L * (size_t)L * 4u) == 0, "%s a %d px: con %d hilos no sale lo mismo", que, L, h);
    }
    for (int v = 0; v < 4; v++) {
        bp_render_opts o = {0};
        o.bg_rgba = 0xFFFFFFFFu;
        o.use_viewport = 1;
        o.vx0 = .5 * (v % 2);
        o.vx1 = o.vx0 + .5;
        o.vy0 = .5 * (v / 2);
        o.vy1 = o.vy0 + .5;
        if (bp_render_page(d, 0, V, V, &o, una)) peor = 255;
        for (int i = 0; i < V * V * 4; i++) {
            const int en = 4 * ((v / 2 * V + i / 4 / V) * L + v % 2 * V + i / 4 % V) + i % 4, m = abs(una[i] - a[en]);
            b[en] = una[i];
            if (m > peor) peor = m;
        }
    }
    free(una);
    bp_close(d);
    return peor;
}

/* Un formulario girado con una imagen de máscara suave, con recorte curvo o sin él, dos veces en un knockout sobre un rectángulo opaco. Si los bordes
 * de su forma no son los de su dibujo, asoma el fondo, que es blanco: dentro del rectángulo todo lo que se pinta es más oscuro. */
static void repetido(void) {
    enum { MAX = 600 };
    /* El tercero no gira: con 2 y 1 de desplazamiento, un borde de la imagen caía a 300 px justo en el centro de una columna de píxeles (262,5), y a qué
     * lado va lo decide el último bit, que no tiene por qué ser el mismo en la página y en su ventana. */
    static const char *const gira[] = {"-.9 .3 .3 .9 85 -10", ".96 .28 -.28 .96 10 -10", ".95 0 0 1.05 2.13 1.07"};
    static const int lados[] = {250, 300, 510, MAX};
    uint8_t *const a = (uint8_t *)malloc(MAX * MAX * 4), *const b = (uint8_t *)malloc(MAX * MAX * 4);
    for (int k = 0; k < 6; k++) {
        pdf p = {0};
        texto t = {0};
        pdf_arbol(&p, 1, 3, 1);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R /Resources 5 0 R >>");
        pdf_contenido(&p, "/A Do");
        pdf_objeto(&p, "<< /XObject << /A 6 0 R /B 7 0 R /Im 8 0 R >> >>");
        poner(&t, "0 0 .4 rg 5 5 90 90 re f q %s cm /B Do Q .65 .58 .15 rg 45 10 13 39 re f q 1 0 0 1 0 22 cm %s cm /B Do Q", gira[k % 3], gira[k % 3]);
        pdf_flujo(&p, t.b, t.n, "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Group << /S /Transparency /K true /I true >> /Resources 5 0 R");
        free(t.b);
        const char *f = k < 3 ? "10 30 m 90 30 90 50 10 50 c h W n q 80 0 0 35 10 20 cm /Im Do Q" : "q 80 0 0 35 10 20 cm /Im Do Q";
        pdf_flujo(&p, f, strlen(f), "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Group << /S /Transparency /I true >> /Resources 5 0 R");
        pdf_flujo(&p, "\x99\x4d\x66", 3, "/Type /XObject /Subtype /Image /Width 1 /Height 1 /BitsPerComponent 8 /ColorSpace /DeviceRGB /SMask 9 0 R");
        pdf_flujo(&p, "\xff", 1, "/Type /XObject /Subtype /Image /Width 1 /Height 1 /BitsPerComponent 8 /ColorSpace /DeviceGray");
        pdf_acabar(&p);
        for (int j = 0; j < 4; j++) {
            const int L = lados[j];
            const int salto = por_partes(&p, "imagen con máscara en un knockout", L, a, b);
            COMPROBAR(salto <= 24, "imagen con máscara en un knockout, caso %d a %d px: ventana a %d niveles de la página", k, L, salto);
            for (int q = 0; q < 2; q++) {
                int malos = 0, peor = 0;
                for (int i = 0; i < L * L * 4; i += 4) {
                    const int x = i / 4 % L, y = i / 4 / L, e = (q ? b : a)[i + 1] - 148; /* el verde del color más claro */
                    if (x < L * 6 / 100 || x > L * 94 / 100 || y < L * 6 / 100 || y > L * 94 / 100) continue;
                    malos += e > 12;
                    peor = e > peor ? e : peor;
                }
                COMPROBAR(malos == 0, "imagen con máscara en un knockout, caso %d a %d px, %s: asoma el fondo en %d píxeles, hasta %d niveles", k, L, q ? "por ventanas" : "la página", malos, peor);
            }
        }
        pdf_liberar(&p);
    }
    free(a);
    free(b);
}

/* Un knockout de n objetos translúcidos de su tamaño que cabe en el presupuesto de la página: sale entero, también en la ventana que ocupa toda, aunque
 * pase del que tendría una página de ese tamaño. */
static void presupuesto(void) {
    enum { L = 600 };
    static const struct { int n, lado; } hay[] = {{56, 50}, {10, 100}};
    uint8_t *const a = (uint8_t *)malloc(L * L * 4), *const b = (uint8_t *)malloc(L * L * 4);
    for (int k = 0; k < 2; k++) {
        pdf p = {0};
        texto t = {0};
        pdf_arbol(&p, 1, 3, 1);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R /Resources 5 0 R >>");
        pdf_contenido(&p, "/A Do");
        pdf_objeto(&p, "<< /XObject << /A 6 0 R >> /ExtGState << /G << /ca .5 >> >> >>");
        poner(&t, "/G gs");
        for (int i = 0; i < hay[k].n; i++) poner(&t, " %s rg 0 0 %d %d re f", i + 1 < hay[k].n ? "0 0 .4" : "1 0 0", hay[k].lado, hay[k].lado);
        char dic[200];
        snprintf(dic, sizeof(dic), "/Type /XObject /Subtype /Form /BBox [0 0 %d %d] /Group << /S /Transparency /K true /I true >> /Resources 5 0 R", hay[k].lado, hay[k].lado);
        pdf_flujo(&p, t.b, t.n, "%s", dic);
        free(t.b);
        pdf_acabar(&p);
        const int salto = por_partes(&p, "presupuesto", L, a, b), rojo = a[((L * 3 / 4) * L + L / 4) * 4];
        COMPROBAR(salto <= 2, "%d objetos en un knockout de %d: ventana a %d niveles de la página", hay[k].n, hay[k].lado, salto);
        COMPROBAR(rojo > 250, "%d objetos en un knockout de %d: se ven los de debajo (%d)", hay[k].n, hay[k].lado, rojo);
        pdf_liberar(&p);
    }
    free(a);
    free(b);
}

/* El knockout /A, abajo a la izquierda, lleva un grupo translúcido que se funde con el fondo si se pinta con su forma. Eso se decide una vez para toda la
 * página, por lo que cuestan todos sus knockouts: con otros que no caben, o que no se sabe lo que cuestan, no lleva la forma en ninguna parte,
 * tampoco en una ventana que no ve los otros, en la primera que se dibuja del documento ni a otra escala. */
static void decision(void) {
    enum { L = 400 };
#define K_FORM "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Group << /S /Transparency /K true >> "
    static const struct { const char *que, *pagina, *en_a; int veces; bool forma; } hay[] = {
        {"solo", "", "", 1, true},
        {"otro que cabe", "q .4 0 0 .4 55 55 cm /R Do Q ", "", 1, true},
        {"otro que nadie pinta", "", "", 1, true},
        {"muchos seguidos", "q .4 0 0 .4 55 55 cm /R Do Q ", "", 960, false},
        {"muchos fuera de la página", "q .4 0 0 .4 155 55 cm /R Do Q ", "", 960, true},
        {"en una máscara", "q /Ma gs 1 0 0 rg 60 60 30 30 re f Q ", "", 1, false},
        {"en un patrón", "/Pattern cs /P scn 60 60 30 30 re f ", "", 1, false},
        {"en una letra Type 3", "BT /T 30 Tf 60 60 Td (a) Tj ET ", "", 1, false},
        {"uno que se contiene", "q .4 0 0 .4 55 55 cm /Z Do Q ", "", 1, false},
        {"los recursos de quien lo pinta", "q .4 0 0 .4 55 55 cm /H Do Q ", "", 1, false},
        {"un patrón dentro de lo que hay que repetir", "", "/U Do ", 1, true}, /* la celda se cobra al pintarla */
        {"un grupo que se funde en una máscara", "q /Ma gs 1 0 0 rg 60 60 30 30 re f Q ", "", 1, false},
        {"un grupo que se funde en un patrón", "/Pattern cs /P scn 60 60 30 30 re f ", "", 1, false},
        {"un grupo que se funde en una letra Type 3", "BT /T 30 Tf 60 60 Td (a) Tj ET ", "", 1, false},
        {"un grupo que se funde en la página", "q .2 0 0 .2 70 70 cm /N0 Do Q ", "", 1, true},
        {"grupos pequeños que se recorren muchas veces", "q .02 0 0 .02 70 70 cm /N1 Do Q ", "", 1, false},
    };
    static uint8_t a[L * L * 4], b[L * L * 4];
    for (int k = 0; k < (int)(sizeof(hay) / sizeof(hay[0])); k++) {
        pdf p = {0};
        texto t = {0};
        const int de = k >= 11 && k <= 13 ? k - 6 : k, dentro_de = k == de ? 8 : 16; /* con el knockout, o con el que se funde */
        pdf_arbol(&p, 1, 3, 1);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R /Resources 5 0 R >>");
        poner(&t, ".9 .8 .4 rg 0 0 100 100 re f q .4 0 0 .4 5 5 cm /A Do Q ");
        for (int i = 0; i < hay[k].veces; i++) poner(&t, "%s", hay[k].pagina);
        pdf_contenido(&p, t.b);
        free(t.b);
        /* cada caso, con lo suyo: lo que está en los recursos y no se usa también se mira, si no es un formulario */
        pdf_objeto(&p, "<< /XObject << /A 6 0 R /B 7 0 R /R 8 0 R /Z 10 0 R /H 11 0 R /U 14 0 R /N0 16 0 R /N1 17 0 R >> /ExtGState << /M5 << /ca .5 >> %s >> %s %s >>",
                   de == 5 ? "/Ma << /SMask << /S /Luminosity /G 9 0 R >> >>" : "", de == 6 || k == 10 ? "/Pattern << /P 12 0 R >>" : "", de == 7 ? "/Font << /T 13 0 R >>" : "");
        texto s = {0};
        poner(&s, ".2 .6 .8 rg 0 0 100 100 re f /B Do %s", hay[k].en_a);
        pdf_flujo(&p, s.b, s.n, K_FORM "/Resources << /XObject << /B 7 0 R /U 14 0 R >> >>");
        free(s.b);
        static const char grupo[] = "/M5 gs .6 .3 .9 rg 20 20 60 60 re f", otro_k[] = "1 0 0 rg 0 0 100 100 re f /B Do", dentro[] = "q .2 0 0 .2 0 0 cm /R Do Q 1 g 0 0 100 100 re f";
        pdf_flujo(&p, grupo, strlen(grupo), "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Group << /S /Transparency >> /Resources << /ExtGState << /M5 << /ca .5 >> >> >>");
        pdf_flujo(&p, otro_k, strlen(otro_k), K_FORM "/Resources << /XObject << /B 7 0 R >> >>");
        pdf_flujo(&p, dentro, strlen(dentro), "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Group << /S /Transparency /CS /DeviceGray >> /Resources << /XObject << /R %d 0 R >> >>", dentro_de);
        static const char bucle[] = "0 1 0 rg 0 0 100 100 re f /B Do q .5 0 0 .5 0 0 cm /Z Do Q", hereda[] = "/R Do";
        pdf_flujo(&p, bucle, strlen(bucle), K_FORM "/Resources << /XObject << /B 7 0 R /Z 10 0 R >> >>");
        pdf_flujo(&p, hereda, strlen(hereda), "/Type /XObject /Subtype /Form /BBox [0 0 100 100]");
        static const char celda[] = "q .1 0 0 .1 0 0 cm /R Do Q", trama[] = "/Pattern cs /P scn /M5 gs 10 10 80 10 re f", letra[] = "1000 0 d0 q 10 0 0 10 0 0 cm /R Do Q";
        pdf_flujo(&p, celda, strlen(celda), "/PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 10 10] /XStep 10 /YStep 10 /Resources << /XObject << /R %d 0 R >> >>", de == 6 ? dentro_de : 7);
        pdf_objeto(&p, "<< /Type /Font /Subtype /Type3 /FontBBox [0 0 1000 1000] /FontMatrix [.001 0 0 .001 0 0] /CharProcs << /a 15 0 R >> /Encoding << /Type /Encoding "
                       "/Differences [97 /a] >> /FirstChar 97 /LastChar 97 /Widths [1000] /Resources << /XObject << /R %d 0 R >> >> >>", dentro_de);
        pdf_flujo(&p, trama, strlen(trama), "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Group << /S /Transparency >> /Resources << /Pattern << /P 12 0 R >> /ExtGState << /M5 << /ca .5 >> >> >>");
        pdf_flujo(&p, letra, strlen(letra), "%s", "");
#define FUNDE_FORM "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Group << /S /Transparency >> /Resources << /ExtGState << /X << /BM /Multiply >> >> "
        static const char multiplica[] = "/X gs 1 0 0 rg 0 0 100 100 re f";
        pdf_flujo(&p, multiplica, strlen(multiplica), FUNDE_FORM ">>");
        for (int i = 17; i < 30; i++) pdf_flujo(&p, "/X gs /N Do", 11, FUNDE_FORM "/XObject << /N %d 0 R >> >>", i + 1);
        texto u = {0};
        for (int i = 0; i < 50; i++) poner(&u, "/X gs 1 0 0 rg 0 0 100 100 re f ");
        pdf_flujo(&p, u.b, u.n, FUNDE_FORM ">>");
        free(u.b);
        pdf_acabar(&p);
        double toca[3]; /* con la forma, E a medias sobre F */
        for (int e = 0; e < 3; e++) toca[e] = 255 * (F[e] + E[e]) / 2;
        for (int orden = 0; orden < 3; orden++) { /* la ventana antes que la página, después, y a otra escala */
            const int n = orden == 2 ? 1000 : L, V = n / 2;
            uint8_t *const una = (uint8_t *)malloc((size_t)V * (size_t)V * 4u);
            bp_doc *d = pdf_abrir(&p);
            if (orden) dibujar(d, 0, L, L, 4, b);
            bp_render_opts o = {0};
            o.bg_rgba = 0xFFFFFFFFu;
            o.use_viewport = 1;
            o.vx1 = o.vy1 = 1.0;
            o.vy0 = o.vx1 = .5;
            COMPROBAR(bp_render_page(d, 0, V, V, &o, una) == 0, "%s: no se dibuja la ventana", hay[k].que);
            if (!orden) dibujar(d, 0, L, L, 1, a);
            bp_close(d);
            const int en = 4 * ((L * 3 / 4) * L + L / 4), alla = 4 * ((V / 2) * V + V / 2);
            double lejos = 0;
            for (int e = 0; e < 3; e++) lejos = fmax(lejos, fabs(una[alla + e] - toca[e]));
            COMPROBAR((lejos <= 2) == hay[k].forma, "%s, orden %d: el knockout, %s su forma (a %.0f)", hay[k].que, orden, hay[k].forma ? "sin" : "con", lejos);
            COMPROBAR(abs(una[alla] - a[en]) <= 2 && abs(una[alla + 1] - a[en + 1]) <= 2, "%s, orden %d: la ventana, a %d y %d niveles de la página", hay[k].que, orden,
                      una[alla] - a[en], una[alla + 1] - a[en + 1]);
            COMPROBAR(!orden || memcmp(a, b, sizeof(a)) == 0, "%s: con 4 hilos no sale lo mismo", hay[k].que);
            free(una);
        }
        pdf_liberar(&p);
    }
}

int main(void) {
    repetido();
    presupuesto();
    decision();
    bordes();
    con_cm();
    lineas();
    hojas();
    tipo3();
    for (int n = 25; n <= 800; n *= 2) cuentas(n);
    for (int k = 0; k < CASOS; k++) un_caso(k);
    for (int k = 0; k < 2 * AZAR; k++) al_azar(k / 2, k % 2 == 0);
    return resultado("knockout_anidado");
}
