/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de cómo se leen las texturas de un grupo que funde formularios (Kripta Studios; BP_FORM_HOLGURA_DENSA en bp_render.c y
 * bp_tex_reduccion en bp_rast.c). La página tiene que parecerse a sí misma dibujada a ocho veces el lado y promediada:
 *  - con hojas de rayas giradas unos 20 y 30 grados, a 45 y rectas: con pocos texels por muestra salen borrosas, y con más y una
 *    sola toma por muestra, dentelladas;
 *  - con 30 hijos distintos, que con las texturas densas no caben en los topes y dejarían al grupo sin sobremuestrear.
 * Todas, igual con 1 que con 8 hilos y por mitades que entera; y con muchos grupos, una ventana es igual que la página. Y los
 * grupos no gastan antes, por llevar más texels, los presupuestos de la página ni los del documento: el color heredado, el
 * knockout y el texto de sus hojas salen, y lo de detrás también; los guiones finos no dependen de los hilos. Sale con 0 si va bien. */
#include "prueba.h"

#include <math.h>

enum { LADO = 240, FINO = 8, MAX_HIJOS = 30 };

typedef struct caso {
    const char *que, *grupo;
    double paso, ancho, tope;
    bool trazo;
    int hijos, lado;
    double giro; /* del contenido dentro de su hoja */
} caso;

/* Rayas de ancho w cada paso, en una hoja de 1000 x 1000. */
static void rayas(texto *t, double paso, double w, bool trazo, int color, double giro) {
    poner(t, "0.%d 0.2 0.7 rg 0.%d 0.2 0.7 RG %g w ", color, color, w);
    const double c = cos(giro), s = sin(giro);
    poner(t, "%.6f %.6f %.6f %.6f %.4f %.4f cm ", c, s, -s, c, 500.0 - 500.0 * c + 500.0 * s, 500.0 - 500.0 * s - 500.0 * c);
    for (double x = 20.0; x < 980.0; x += paso) {
        if (trazo) poner(t, "%g 20 m %g 980 l S ", x, x + 15.0);
        else poner(t, "%g 20 %g 960 re f ", x, w);
    }
}

/* Página: el grupo, objeto 5, que coloca las hojas, del 6 en adelante. */
static void hacer(pdf *p, const caso *c) {
    static const char formulario[] = "/Type /XObject /Subtype /Form /BBox [0 0 1000 1000] /Group << /S /Transparency /I true"
                                     " /CS /DeviceRGB >>";
    texto g = {0}, r = {0};
    if (c->grupo) poner(&g, "%s", c->grupo);
    for (int i = 0; i < c->hijos; i++) {
        poner(&r, "/H%d %d 0 R ", i, 6 + i);
        if (c->grupo) continue;
        const double a = 0.3 + 0.01 * i, s = 0.72;
        poner(&g, "q /M gs %.6f %.6f %.6f %.6f %d %d cm /H%d Do Q ", s * cos(a), s * sin(a), -s * sin(a), s * cos(a),
              200 + 37 * (i % 9), 5 + 23 * (i % 7), i);
    }
    pdf_arbol(p, 1, 3, 1);
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /XObject << /G 5 0 R >> >> >>",
               c->lado, c->lado);
    texto pag = {0};
    poner(&pag, "%g 0 0 %g 0 0 cm /G Do", c->lado / 1000.0, c->lado / 1000.0);
    pdf_contenido(p, pag.b);
    pdf_flujo(p, g.b, strlen(g.b), "%s /Resources << /XObject << %s >> /ExtGState << /M << /BM /Multiply >> /D << /BM /Difference >>"
              " >> >>", formulario, r.b);
    for (int i = 0; i < c->hijos; i++) {
        texto h = {0};
        rayas(&h, c->paso, c->ancho, c->trazo, 1 + i % 9, c->giro);
        pdf_flujo(p, h.b, strlen(h.b), "%s /Resources << >>", formulario);
        free(h.b);
    }
    pdf_acabar(p);
    free(pag.b);
    free(g.b);
    free(r.b);
}

static uint8_t *memoria(size_t n) {
    uint8_t *m = (uint8_t *)malloc(n);
    if (!m) exit(2);
    return m;
}

/* La distancia media, en niveles, entre la página a su lado en píxeles y la misma a FINO veces más, promediada. */
static double error_medio(const caso *c) {
    const int l = c->lado;
    const size_t bytes = (size_t)l * (size_t)l * 4u;
    uint8_t *a = memoria(bytes), *b = memoria(bytes * FINO * FINO), *m = memoria(bytes / 2);
    pdf p = {0};
    hacer(&p, c);
    bp_doc *d = pdf_abrir(&p);
    dibujar_igual(d, 0, l, a);
    for (int k = 0; k < 2; k++) {
        bp_render_opts o;
        memset(&o, 0, sizeof(o));
        o.num_threads = 1;
        o.use_viewport = 1;
        o.vx1 = 1.0;
        o.vy0 = k * 0.5;
        o.vy1 = o.vy0 + 0.5;
        COMPROBAR(bp_render_page(d, 0, l, l / 2, &o, m) == 0, "%s: bp_render_page(mitad %d)", c->que, k + 1);
        COMPROBAR(memcmp(a + (size_t)k * (bytes / 2), m, bytes / 2) == 0, "%s: la mitad %d no es la de la página entera", c->que, k + 1);
    }
    bp_close(d);
    d = pdf_abrir(&p); /* sin nada en la caché */
    dibujar(d, 0, l * FINO, l * FINO, 8, b);
    bp_close(d);
    pdf_liberar(&p);
    double suma = 0.0;
    for (int y = 0; y < l; y++) {
        for (int x = 0; x < l; x++) {
            for (int k = 0; k < 3; k++) {
                int s = 0;
                for (int j = 0; j < FINO; j++) {
                    for (int i = 0; i < FINO; i++) s += b[4 * ((size_t)(y * FINO + j) * (size_t)l * FINO + (size_t)(x * FINO + i)) + (size_t)k];
                }
                suma += fabs(a[4 * (y * l + x) + k] - (double)s / (FINO * FINO));
            }
        }
    }
    free(a);
    free(b);
    free(m);
    return suma / (3.0 * l * l);
}

/* ng grupos en una cuadrícula, con nh copias cada uno de una hoja de rayas: la última fila en una ventana, que no dibuja las
 * otras, tiene que ser la de la página entera, y todas las filas tienen que ser iguales. */
static void muchos_grupos(void) {
    enum { FILAS = 12, COPIAS = 80 /* menos de 4096 bytes */, PUNTOS = 40, PX = 80, L = FILAS * PX };
    static const char formulario[] = "/Type /XObject /Subtype /Form /BBox [0 0 400 400] /Group << /S /Transparency /I true"
                                     " /CS /DeviceRGB >>";
    texto pag = {0}, xo = {0}, h = {0};
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    for (int i = 0; i < FILAS * FILAS; i++) {
        poner(&xo, "/G%d %d 0 R ", i, 6 + i);
        poner(&pag, "q 0.1 0 0 0.1 %d %d cm /G%d Do Q ", PUNTOS * (i % FILAS), PUNTOS * (i / FILAS), i);
    }
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /XObject << %s >> >> >>",
               FILAS * PUNTOS, FILAS * PUNTOS, xo.b);
    pdf_contenido(&p, pag.b);
    for (int x = 3; x < 98; x += 5) poner(&h, "%d 0 m %d 60 l S ", x, x + 3);
    pdf_flujo(&p, h.b, strlen(h.b), "/Type /XObject /Subtype /Form /BBox [0 0 100 60] /Group << /S /Transparency /I true"
              " /CS /DeviceRGB >> /Resources << >>");
    for (int i = 0; i < FILAS * FILAS; i++) {
        texto g = {0};
        for (int k = 0; k < COPIAS; k++) {
            poner(&g, "q /M gs .75 .27 -.27 .75 %d %d cm /H Do Q ", 30 + 37 * (k % 9), 5 + 31 * (k % 10));
        }
        pdf_flujo(&p, g.b, strlen(g.b), "%s /Resources << /XObject << /H 5 0 R >> /ExtGState << /M << /BM /Difference >> >> >>", formulario);
        free(g.b);
    }
    pdf_acabar(&p);
    uint8_t *a = memoria((size_t)L * L * 4u), *m = memoria((size_t)L * PX * 4u);
    bp_doc *d = pdf_abrir(&p);
    dibujar_igual(d, 0, L, a);
    bp_close(d);
    d = pdf_abrir(&p);
    bp_render_opts o;
    memset(&o, 0, sizeof(o));
    o.num_threads = 1;
    o.use_viewport = 1;
    o.vx1 = 1.0;
    o.vy0 = 0.0;
    o.vy1 = 1.0 / FILAS;
    COMPROBAR(bp_render_page(d, 0, L, PX, &o, m) == 0, "muchos grupos: bp_render_page(ventana)");
    COMPROBAR(memcmp(a, m, (size_t)L * PX * 4u) == 0, "muchos grupos: la ventana no es la página entera");
    int distintas = 0;
    for (int f = 1; f < FILAS; f++) distintas += memcmp(a, a + (size_t)f * PX * L * 4u, (size_t)L * PX * 4u) != 0;
    COMPROBAR(distintas == 0, "muchos grupos: %d filas no son como la primera", distintas);
    bp_close(d);
    pdf_liberar(&p);
    free(a);
    free(m);
    free(pag.b);
    free(xo.b);
    free(h.b);
}

/* Tres grupos de ocho hojas distintas, que toman su color, rojo, de la página: ninguna sale negra. */
static void color_heredado(void) {
    enum { GRUPOS = 3, HOJAS = 8, L = 1200 };
    static const char grupo[] = "/Group << /S /Transparency /I true /CS /DeviceRGB >>";
    texto xo = {0}, pag = {0};
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    poner(&pag, "1 0 0 rg ");
    for (int g = 0; g < GRUPOS; g++) {
        poner(&xo, "/G%d %d 0 R ", g, 5 + g);
        poner(&pag, "q 1 0 0 1 %d 0 cm /G%d Do Q ", 300 * g, g);
    }
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 1200 1200] /Contents 4 0 R /Resources << /XObject << %s >> >> >>", xo.b);
    pdf_contenido(&p, pag.b);
    for (int g = 0; g < GRUPOS; g++) {
        texto c = {0}, r = {0};
        for (int k = 0; k < HOJAS; k++) {
            poner(&c, "q /M gs .97 .05 -.05 .97 %d %d cm /H%d Do Q ", 20 + 3 * k, 5 + 3 * k, k);
            poner(&r, "/H%d %d 0 R ", k, 5 + GRUPOS + g * HOJAS + k);
        }
        pdf_flujo(&p, c.b, strlen(c.b), "/Type /XObject /Subtype /Form /BBox [0 0 300 300] %s /Resources << /XObject << %s >>"
                  " /ExtGState << /M << /BM /Multiply >> >> >>", grupo, r.b);
        free(c.b);
        free(r.b);
    }
    for (int i = 0; i < GRUPOS * HOJAS; i++) {
        char h[64];
        snprintf(h, sizeof(h), "%d %d 190 190 re f", 10 + i % HOJAS, 10 + i % HOJAS);
        pdf_flujo(&p, h, strlen(h), "/Type /XObject /Subtype /Form /BBox [0 0 250 250] %s /Resources << >>", grupo);
    }
    pdf_acabar(&p);
    uint8_t *a = memoria((size_t)L * L * 4u);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, L, L, 4, a);
    int negros = 0, rojos = 0;
    for (size_t i = 0; i < (size_t)L * L; i++) {
        negros += a[4u * i] < 100;
        rojos += a[4u * i] > 200 && a[4u * i + 1u] < 50;
    }
    COMPROBAR(negros == 0 && rojos > 100000, "color heredado: %d píxeles negros y %d rojos", negros, rojos);
    bp_close(d);
    pdf_liberar(&p);
    free(a);
    free(xo.b);
    free(pag.b);
}

/* Dos hojas distintas con un grupo knockout dentro, o en la celda del patrón que ponen con `sc` o con `scn`: donde se pisan sus
 * dos cuadros solo queda el de encima, azul a medias. */
static void knockout_en_las_hojas(const char *hoja) {
    enum { L = 600 };
    static const char grupo[] = "/Type /XObject /Subtype /Form /BBox [0 0 140 140] /Group << /S /Transparency";
    static const char g[] = "q /M gs .97 .05 -.05 .97 16 20 cm /H0 Do Q q /M gs .97 .05 -.05 .97 164 20 cm /H1 Do Q";
    static const char k[] = "/A gs 1 0 0 rg 10 10 100 100 re f 0 0 1 rg 30 30 100 100 re f";
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 600 600] /Contents 4 0 R /Resources << /XObject << /G 5 0 R >> >> >>");
    pdf_contenido(&p, "/G Do");
    pdf_flujo(&p, g, strlen(g), "/Type /XObject /Subtype /Form /BBox [0 0 600 600] /Group << /S /Transparency /I true /CS /DeviceRGB >>"
              " /Resources << /XObject << /H0 6 0 R /H1 7 0 R >> /ExtGState << /M << /BM /Multiply >> >> >>");
    for (int i = 0; i < 2; i++) {
        pdf_flujo(&p, hoja, strlen(hoja), "%s /I true /CS /DeviceRGB >> /Resources << %s >> /N %d", grupo,
                  strchr(hoja, 'P') ? "/Pattern << /P 9 0 R >>" : "/XObject << /K 8 0 R >>", i);
    }
    pdf_flujo(&p, k, strlen(k), "%s /I false /K true >> /Resources << /ExtGState << /A << /ca .5 /CA .5 >> >> >>", grupo);
    pdf_flujo(&p, "/K Do", 5, "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 140 140] /XStep 140 /YStep 140"
              " /Resources << /XObject << /K 8 0 R >> >>");
    pdf_acabar(&p);
    uint8_t *a = memoria((size_t)L * L * 4u);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, L, L, 4, a);
    for (int i = 0; i < 2; i++) {
        const uint8_t *c = a + 4 * ((600 - 91) * L + 80 + 148 * i);
        COMPROBAR(abs(c[0] - 127) <= 2 && abs(c[1] - 127) <= 2 && c[2] >= 253, "knockout en la hoja %d (%s): %d, %d, %d", i, hoja, c[0], c[1], c[2]);
    }
    bp_close(d);
    pdf_liberar(&p);
    free(a);
}

/* Tres grupos con el mismo texto, cada uno con sus ocho hojas: tienen que salir iguales, sin que a los últimos les falte. */
static void texto_en_las_hojas(void) {
    enum { GRUPOS = 3, HOJAS = 8, RENGLONES = 100, L = 1200, PX = 300 };
    static const char grupo[] = "/Group << /S /Transparency /I true /CS /DeviceRGB >>";
    texto xo = {0}, pag = {0}, h = {0};
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    for (int g = 0; g < GRUPOS; g++) {
        poner(&xo, "/G%d %d 0 R ", g, 5 + g);
        poner(&pag, "q 1 0 0 1 %d 0 cm /G%d Do Q ", PX * g, g);
    }
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 1200 1200] /Contents 4 0 R /Resources << /XObject << %s >> >> >>", xo.b);
    pdf_contenido(&p, pag.b);
    for (int g = 0; g < GRUPOS; g++) {
        texto c = {0}, r = {0};
        for (int k = 0; k < HOJAS; k++) {
            poner(&c, "q /M gs .998 .06 -.06 .998 %d %d cm /H%d Do Q ", 20 + 3 * k, 8 + 4 * k, k);
            poner(&r, "/H%d %d 0 R ", k, 5 + GRUPOS + g * HOJAS + k);
        }
        pdf_flujo(&p, c.b, strlen(c.b), "/Type /XObject /Subtype /Form /BBox [0 0 300 300] %s /Resources << /XObject << %s >>"
                  " /ExtGState << /M << /BM /Multiply /ca .8 >> >> >>", grupo, r.b);
        free(c.b);
        free(r.b);
    }
    poner(&h, ".3 .4 .5 rg BT /F 9 Tf ");
    for (int i = 0; i < RENGLONES; i++) {
        const double t = 1.07 * (i - 0.5 * RENGLONES);
        poner(&h, ".7071 .7071 -.7071 .7071 %.2f %.2f Tm (PAGADO PAGADO PAGADO PAGADO %d) Tj ", 60 - t, 60 + t, i);
    }
    poner(&h, "ET");
    for (int i = 0; i < GRUPOS * HOJAS; i++) {
        pdf_flujo(&p, h.b, strlen(h.b), "/Type /XObject /Subtype /Form /BBox [0 0 250 250] %s /N %d"
                  " /Resources << /Font << /F << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> >> >>", grupo, i);
    }
    pdf_acabar(&p);
    uint8_t *a = memoria((size_t)L * L * 4u);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, L, L, 4, a);
    int tinta[GRUPOS] = {0}, distintos = 0;
    for (int y = L - PX; y < L; y++) {
        for (int x = 0; x < GRUPOS * PX; x++) {
            const uint8_t *q = a + 4 * (y * L + x);
            tinta[x / PX] += q[0] < 128;
            distintos += memcmp(q, a + 4 * (y * L + x % PX), 4) != 0;
        }
    }
    COMPROBAR(tinta[0] > 5000 && distintos == 0, "texto en las hojas: %d, %d y %d píxeles de tinta, y %d distintos", tinta[0],
              tinta[1], tinta[2], distintos);
    bp_close(d);
    pdf_liberar(&p);
    free(a);
    free(xo.b);
    free(pag.b);
    free(h.b);
}

/* Dos grupos que comparten una hoja de rellenos, y el primero lleva además otra de guiones muy finos. */
static void guiones_en_las_hojas(void) {
    enum { L = 1200 };
    static const char *const grupos[2] = {
        "q /M gs .287 .089 -.089 .287 20 10 cm /H0 Do Q q /M gs .294 .06 -.06 .294 40 40 cm /H1 Do Q",
        "q /M gs .287 .089 -.089 .287 20 10 cm /H0 Do Q q /M gs .287 .089 -.089 .287 45 40 cm /H0 Do Q"};
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 1200 1200] /Contents 4 0 R /Resources << /XObject << /G0 5 0 R"
                   " /G1 6 0 R >> >> >>");
    pdf_contenido(&p, "q 1 0 0 1 10 10 cm /G0 Do Q q 1 0 0 1 120 120 cm /G1 Do Q");
    for (int g = 0; g < 2; g++) {
        pdf_flujo(&p, grupos[g], strlen(grupos[g]), "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Group << /S /Transparency"
                  " /I true /CS /DeviceRGB >> /Resources << /XObject << /H0 7 0 R /H1 8 0 R >> /ExtGState << /M << /BM /Multiply"
                  " /ca .8 /CA .8 >> >> >>");
    }
    for (int k = 0; k < 2; k++) {
        texto h = {0};
        poner(&h, k ? "1 .5 0 rg " : "1 0 0 rg ");
        for (int x = 4; x < 90; x += 7) poner(&h, "%d 5 m %d 95 l %d 95 l %d 5 l h ", x, x + 7, x + 9, x + 2);
        poner(&h, k ? "f 0 0 1 RG 3 w [.3 .3] 0 d " : "f 0 0 0 RG 2 w 5 50 m 95 55 l S");
        for (int y = 5; k && y < 92; y += 9) poner(&h, "5 %d m 95 %d l ", y, y + 3);
        if (k) poner(&h, "S");
        pdf_flujo(&p, h.b, strlen(h.b), "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << >>");
        free(h.b);
    }
    pdf_acabar(&p);
    uint8_t *a[2];
    for (int k = 0; k < 2; k++) { /* sin nada en la caché */
        a[k] = memoria((size_t)L * L * 4u);
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, 0, L, L, k ? 8 : 1, a[k]);
        bp_close(d);
    }
    COMPROBAR(memcmp(a[0], a[1], (size_t)L * L * 4u) == 0, "guiones en las hojas: distinto con 1 y con 8 hilos");
    pdf_liberar(&p);
    free(a[0]);
    free(a[1]);
}

/* Diez grupos de ocho hojas que ponen su color y pintan un formulario que lo hereda: ninguno sale negro. */
static void color_heredado_dentro(void) {
    enum { GRUPOS = 10, HOJAS = 8, L = 1200, N = 5 + GRUPOS + GRUPOS * HOJAS };
    static const char formulario[] = "/Type /XObject /Subtype /Form /BBox [0 0 300 300] /Group << /S /Transparency /I true"
                                     " /CS /DeviceRGB >>";
    texto xo = {0}, pag = {0}, h = {0};
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    for (int g = 0; g < GRUPOS; g++) {
        poner(&xo, "/G%d %d 0 R ", g, 5 + g);
        poner(&pag, "q .56 0 0 .56 %d %d cm /G%d Do Q ", 170 * (g % 7), 170 * (g / 7), g);
    }
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 1200 1200] /Contents 4 0 R /Resources << /XObject << %s >> >> >>", xo.b);
    pdf_contenido(&p, pag.b);
    for (int g = 0; g < GRUPOS; g++) {
        texto c = {0}, r = {0};
        for (int k = 0; k < HOJAS; k++) {
            poner(&c, "q /M gs .97 .05 -.05 .97 %d %d cm /H%d Do Q ", 20 + 3 * k, 5 + 3 * k, k);
            poner(&r, "/H%d %d 0 R ", k, 5 + GRUPOS + g * HOJAS + k);
        }
        pdf_flujo(&p, c.b, strlen(c.b), "%s /Resources << /XObject << %s >> /ExtGState << /M << /BM /Multiply >> >> >>", formulario, r.b);
        free(c.b);
        free(r.b);
    }
    for (int i = 0; i < GRUPOS * HOJAS; i++) {
        char d[64];
        snprintf(d, sizeof(d), "1 0.%03d 0 rg /N Do", i); /* cada una, con su textura */
        pdf_flujo(&p, d, strlen(d), "%s /Resources << /XObject << /N %d 0 R >> >>", formulario, N);
    }
    for (int i = 0; i < 40; i++) poner(&h, "%d %d 190 190 re f ", 5 + i, 5 + i);
    pdf_flujo(&p, h.b, strlen(h.b), "%s /Resources << >>", formulario);
    pdf_acabar(&p);
    uint8_t *a = memoria((size_t)L * L * 4u);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, L, L, 4, a);
    int negros = 0, rojos = 0;
    for (size_t i = 0; i < (size_t)L * L; i++) {
        negros += a[4u * i] < 100;
        rojos += a[4u * i] > 200 && a[4u * i + 1u] < 50;
    }
    COMPROBAR(negros == 0 && rojos > 100000, "color heredado dentro: %d píxeles negros y %d rojos", negros, rojos);
    bp_close(d);
    pdf_liberar(&p);
    free(a);
    free(xo.b);
    free(pag.b);
    free(h.b);
}

/* Siete glifos Type3 que pintan cada uno un grupo de ocho hojas de rellenos grandes, y debajo renglones de texto normal, que
 * gastan de lo mismo: tienen que salir todos iguales. */
static void texto_tras_type3(void) {
    enum { GLIFOS = 7, HOJAS = 8, RELLENOS = 50, RENGLONES = 28, L = 1200 };
    static const char formulario[] = "/Type /XObject /Subtype /Form /BBox [0 0 300 300] /Group << /S /Transparency /I true"
                                     " /CS /DeviceRGB >>";
    texto xo = {0}, pag = {0}, cp = {0}, h = {0};
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    for (int g = 0; g < GLIFOS; g++) {
        poner(&xo, "/G%d %d 0 R ", g, 6 + g);
        poner(&cp, "/g%d %d 0 R ", g, 6 + GLIFOS + GLIFOS * HOJAS + g);
        poner(&pag, "BT /T 56 Tf %d 500 Td (%c) Tj ET ", 170 * g, 'a' + g);
    }
    poner(&pag, "0 g BT /F 14 Tf 16 TL 20 480 Td ");
    for (int i = 0; i < RENGLONES; i++) poner(&pag, "(El veloz murcielago hindu comia feliz cardillo y kiwi. El veloz murcielago) Tj T* ");
    poner(&pag, "ET");
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 1200 1200] /Contents 4 0 R /Resources << /Font << /T 5 0 R /F"
                   " << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> >> >> >>");
    pdf_contenido(&p, pag.b);
    pdf_objeto(&p, "<< /Type /Font /Subtype /Type3 /FontBBox [0 0 300 300] /FontMatrix [.01 0 0 .01 0 0] /FirstChar 97 /LastChar 103"
                   " /Widths [300 300 300 300 300 300 300] /Encoding << /Type /Encoding /Differences [97 /g0 /g1 /g2 /g3 /g4 /g5 /g6] >>"
                   " /CharProcs << %s >> /Resources << /XObject << %s >> >> >>", cp.b, xo.b);
    for (int g = 0; g < GLIFOS; g++) {
        texto c = {0}, r = {0};
        for (int k = 0; k < HOJAS; k++) {
            poner(&c, "q /M gs .97 .05 -.05 .97 %d %d cm /H%d Do Q ", 20 + 3 * k, 8 + 4 * k, k);
            poner(&r, "/H%d %d 0 R ", k, 6 + GLIFOS + g * HOJAS + k);
        }
        pdf_flujo(&p, c.b, strlen(c.b), "%s /Resources << /XObject << %s >> /ExtGState << /M << /BM /Multiply >> >> >>", formulario, r.b);
        free(c.b);
        free(r.b);
    }
    for (int i = 0; i < RELLENOS; i++) {
        const int a = 3 * i + 4, b = 244 - 3 * i;
        poner(&h, ".9 .%d .8 rg %d 2 m 248 %d l %d 248 l 2 %d l h f ", 1 + i % 9, a, a, b, b);
    }
    for (int i = 0; i < GLIFOS * HOJAS; i++) pdf_flujo(&p, h.b, strlen(h.b), "%s /Resources << >> /N %d", formulario, i);
    for (int g = 0; g < GLIFOS; g++) {
        char d[32];
        snprintf(d, sizeof(d), "300 0 d0 /G%d Do", g);
        pdf_flujo(&p, d, strlen(d), " ");
    }
    pdf_acabar(&p);
    uint8_t *a = memoria((size_t)L * L * 4u);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, L, L, 4, a);
    int tinta[RENGLONES] = {0}, bien = 0;
    for (int i = 0; i < RENGLONES; i++) {
        for (int y = L - 480 - 12 + 16 * i; y < L - 480 + 4 + 16 * i; y++) {
            for (int x = 0; x < L; x++) tinta[i] += a[4 * (y * L + x)] < 128;
        }
        bien += tinta[i] > 500 && tinta[i] == tinta[0];
    }
    COMPROBAR(bien == RENGLONES, "texto tras los glifos Type3: %d renglones de %d", bien, RENGLONES);
    bp_close(d);
    pdf_liberar(&p);
    free(a);
    free(xo.b);
    free(pag.b);
    free(cp.b);
    free(h.b);
}

/* Dos cadenas de diez formularios, más de los que se siguen, agotan lo que la página puede leer de ellos. Detrás, un grupo de ocho
 * hojas que pintan diez veces un formulario sin /Group con opacidad, y seis cuadros que heredan su color: ninguno sale negro. Y
 * otro grupo, de dos hojas de rayas y con un color puesto en la página que no usan, es igual en una ventana sin las cadenas. */
static void tras_formularios_hondos(void) {
    enum { HOJAS = 8, CADENAS = 2, NIVELES = 10, CUADROS = 6, L = 1200, HONDO = 10 + HOJAS };
    static const char formulario[] = "/Type /XObject /Subtype /Form /BBox [0 0 250 250]";
    static const char grupo[] = "/Group << /S /Transparency /I true /CS /DeviceRGB >>";
    static const char gs[] = "/ExtGState << /M << /BM /Multiply /ca .8 /CA .8 >> >>";
    texto pag = {0}, c = {0}, r = {0};
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    poner(&pag, "1 0 0 rg ");
    for (int i = 0; i < CADENAS; i++) poner(&pag, "q 1 0 0 1 %d 1150 cm /D%d Do Q ", 20 + 20 * i, i);
    poner(&pag, "0 g q .56 0 0 .56 20 700 cm /G Do Q 0 0 1 rg q .56 0 0 .56 600 700 cm /W Do Q ");
    for (int i = 0; i < CUADROS; i++) poner(&pag, "q .%d .3 .9 rg 1 0 0 1 %d 300 cm /V Do Q ", 2 + i, 30 + 130 * i);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 1200 1200] /Contents 4 0 R /Resources << /XObject << /G 5 0 R /V 6 0 R"
                   " /W %d 0 R /D0 %d 0 R /D1 %d 0 R >> >> >>", HONDO - 3, HONDO, HONDO + NIVELES);
    pdf_contenido(&p, pag.b);
    for (int k = 0; k < HOJAS; k++) {
        poner(&c, "q /M gs .998 .06 -.06 .998 %d %d cm /H%d Do Q ", 20 + 3 * k, 8 + 4 * k, k);
        poner(&r, "/H%d %d 0 R ", k, 7 + k);
    }
    pdf_flujo(&p, c.b, strlen(c.b), "/Type /XObject /Subtype /Form /BBox [0 0 300 300] %s /Resources << /XObject << %s >> %s >>", grupo, r.b, gs);
    pdf_flujo(&p, "5 5 90 90 re f", 14, "%s /Resources << >>", formulario);
    for (int k = 0; k < HOJAS; k++) {
        texto h = {0};
        poner(&h, "q .%d .5 .7 rg 0 0 %d 250 re f Q ", k, 60 + 20 * k);
        for (int j = 0; j < 10; j++) poner(&h, "q /M gs 1 0 0 1 %d %d cm /C Do Q ", j % 3, j / 3);
        pdf_flujo(&p, h.b, strlen(h.b), "%s %s /Resources << /XObject << /C %d 0 R >> %s >>", formulario, grupo,
                  HONDO + CADENAS * NIVELES, gs);
        free(h.b);
    }
    static const char dos[] = "q /M gs .8 .3 -.3 .8 90 10 cm /R0 Do Q q /M gs .8 -.3 .3 .8 10 80 cm /R1 Do Q";
    pdf_flujo(&p, dos, strlen(dos), "/Type /XObject /Subtype /Form /BBox [0 0 300 300] %s /Resources << /XObject << /R0 %d 0 R /R1 %d 0 R >> %s >>",
              grupo, HONDO - 2, HONDO - 1, gs);
    for (int k = 0; k < 2; k++) {
        texto h = {0};
        rayas(&h, 14.0, 5.0, false, 3 + k, 0.0);
        pdf_flujo(&p, h.b, strlen(h.b), "%s %s /Resources << >>", formulario, grupo);
        free(h.b);
    }
    for (int i = 0; i < CADENAS * NIVELES; i++) {
        if (i % NIVELES < NIVELES - 1) pdf_flujo(&p, "/D Do", 5, "%s /Resources << /XObject << /D %d 0 R >> >>", formulario, HONDO + i + 1);
        else pdf_flujo(&p, "1 1 8 8 re f", 12, "%s /Resources << >>", formulario);
    }
    static const char copia[] = ".9 .8 .5 rg 10 10 180 180 re f .6 .9 .8 rg 60 60 180 180 re f";
    pdf_flujo(&p, copia, strlen(copia), "%s /Resources << >>", formulario);
    pdf_acabar(&p);
    uint8_t *a = memoria((size_t)L * L * 4u), *m = memoria((size_t)L * (L / 2) * 4u);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, L, L, 4, a);
    for (int i = 0; i < CUADROS; i++) {
        const uint8_t *q = a + 4 * ((L - 350) * L + 80 + 130 * i);
        COMPROBAR(abs(q[0] - 51 - 255 * i / 10) <= 1 && q[2] >= 228, "tras formularios hondos: el cuadro %d es (%d, %d, %d)", i, q[0], q[1], q[2]);
    }
    bp_close(d);
    d = pdf_abrir(&p);
    bp_render_opts o;
    memset(&o, 0, sizeof(o));
    o.num_threads = 1;
    o.use_viewport = 1;
    o.vx1 = 1.0;
    o.vy0 = 0.25; /* sin las cadenas */
    o.vy1 = 0.75;
    COMPROBAR(bp_render_page(d, 0, L, L / 2, &o, m) == 0, "tras formularios hondos: bp_render_page(ventana)");
    COMPROBAR(memcmp(a + (size_t)(L / 4) * L * 4u, m, (size_t)L * (L / 2) * 4u) == 0, "tras formularios hondos: la ventana no es la página entera");
    bp_close(d);
    pdf_liberar(&p);
    free(a);
    free(m);
    free(pag.b);
    free(c.b);
    free(r.b);
}

int main(int argc, char **argv) {
    static const char girado[] = "q /M gs 0.62 0.21 -0.21 0.62 250 60 cm /H0 Do Q q /D gs 0.55 -0.3 0.3 0.55 100 380 cm /H0 Do Q";
    static const char medio[] = "q /M gs 0.44 0.44 -0.44 0.44 480 40 cm /H0 Do Q q /D gs 0.43 -0.43 0.43 0.43 60 480 cm /H0 Do Q";
    static const char igual[] = "q /M gs 0.62 0.21 -0.21 0.62 250 60 cm /H0 Do Q q /D gs 0.55 0.186 -0.186 0.55 330 280 cm /H0 Do Q";
    static const char recto[] = "q /M gs 0.62 0 0 0.62 33 60 cm /H0 Do Q q /D gs 0.61 0 0 0.61 300 341 cm /H0 Do Q";
    static const caso casos[] = {
        {"rellenos cada 25", girado, 25, 10, 0.30, false, 1, LADO, 0.0}, {"rellenos cada 14", girado, 14, 5.6, 0.50, false, 1, LADO, 0.0},
        {"trazos cada 25", girado, 25, 5, 0.26, true, 1, LADO, 0.0},     {"trazos cada 14", girado, 14, 2.8, 0.37, true, 1, LADO, 0.0},
        {"a 45 grados", medio, 14, 5.6, 0.375, false, 1, LADO, 0.0},     {"rectos", recto, 14, 5.6, 1.1, false, 1, LADO, 0.0},
        {"30 hijos", NULL, 50, 5, 0.65, true, MAX_HIJOS, 400, 0.0},
        {"rectos en la página", igual, 50, 20, 0.10, false, 1, LADO, -0.3266},
    };
    (void)argv;
    for (size_t i = 0; i < sizeof casos / sizeof casos[0]; i++) {
        const double e = error_medio(&casos[i]);
        if (argc > 1) printf("%s: %.4f\n", casos[i].que, e);
        COMPROBAR(e < casos[i].tope, "%s: error medio %.3f, y el tope es %.3f", casos[i].que, e, casos[i].tope);
    }
    muchos_grupos();
    color_heredado();
    color_heredado_dentro();
    knockout_en_las_hojas("/K Do");
    knockout_en_las_hojas("/Pattern cs /P sc 0 0 140 140 re f");
    knockout_en_las_hojas("/Pattern cs /P scn 0 0 140 140 re f");
    texto_en_las_hojas();
    guiones_en_las_hojas();
    texto_tras_type3();
    tras_formularios_hondos();
    return resultado("holgura_grupos");
}
