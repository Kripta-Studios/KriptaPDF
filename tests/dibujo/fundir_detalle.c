/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los grupos que funden formularios con más detalle del que cabe en un téxel (Kripta Studios;
 * src/contenido/kripta_formulario_momentos.inc). Formularios anidados, cada uno con cuatro copias del siguiente, hasta hojas de menos de un
 * píxel. Lo que tiene que salir se calcula aquí punto a punto: en cada uno se funden las copias que lo tapan (ISO 32000-1, 11.3), y
 * el píxel es la media de sus puntos. Con la media de cada formulario fundida después, el error es de hasta cinco niveles.
 * Además: igual con 1 que con 8 hilos y por mitades que entera, también cuando no caben todos los grupos de la página y los hay fuera de
 * ella; igual la primera vez que las siguientes, con la ventana antes o después y con otra página en medio, también si casi no puede leer sus
 * recursos; colocar uno miles de veces no lo lee otras tantas; un dibujo restado de sí mismo da negro, y lo de detrás sale; y si falla una
 * reserva, o sale igual o se avisa. Sale con 0 si va bien. */
#include "falla_memoria.h"
#include "prueba.h"

#include <math.h>

enum { COPIAS = 4, MAX_NIVELES = 8, PUNTOS = 24 };
enum { NORMAL, MULTIPLICAR, DIFERENCIA, OSCURECER, ACLARAR, LUMINOSIDAD };
static const char *const nombres[] = {"Normal", "Multiply", "Difference", "Darken", "Lighten", "Luminosity"};

typedef struct caso {
    const char *que;
    int modo[COPIAS];
    double alfa[COPIAS];
    int niveles, lado;
    double tope;
    int margen; /* lo que puede cambiar un valor al pedir media página: nada si se compone con la varianza; si no, el redondeo de la ventana */
} caso;

static const double copias[COPIAS][4] = { /* escala, giro y centro */
    {0.52, 0.31, 290, 300}, {0.50, -0.42, 700, 330}, {0.47, 1.20, 330, 690}, {0.55, 0.77, 620, 640}};
static const double tintas[2][3] = {{0.9, 0.2, 0.1}, {0.1, 0.5, 0.95}};

static void matriz(int k, double m[6]) {
    const double *c = copias[k], a = c[0] * cos(c[1]), b = c[0] * sin(c[1]);
    m[0] = a, m[1] = b, m[2] = -b, m[3] = a;
    m[4] = c[2] - 500.0 * (a - b);
    m[5] = c[3] - 500.0 * (a + b);
}

/* Lo que cambia en algunas páginas. guardado: hasta dos objetos, el 100 y el 101, cada uno en un object stream que se infla hasta `infla`
 * bytes; con ellos hay otra página, que pinta con esos dos espacios de color. otro: el contenido de /O, con la hoja en /F. */
typedef struct cambios {
    double alto;
    const char *hoja, *recursos, *guardado[2];
    size_t infla;
    const char *otro;
    double ancho;                /* el de la página, si no es 1000 */
    const char *caja, *pagina;   /* la de la hoja, y más recursos de la página */
    const char *funcion;         /* de dos números a uno, en PostScript, en el último objeto */
} cambios;

/* n bytes, los de c y detrás espacios, con RunLengthDecode. */
static texto con_espacios(const char *c, size_t n) {
    texto t = {0};
    size_t k = strlen(c);
    const uint8_t largo = (uint8_t)(k - 1), repite[2] = {129, ' '}, fin = 128;
    anadir(&t, &largo, 1);
    anadir(&t, c, k);
    for (; k < n; k += 128) anadir(&t, repite, 2);
    anadir(&t, &fin, 1);
    return t;
}

static void entrada(texto *x, int tipo, size_t donde) {
    const uint8_t e[7] = {(uint8_t)tipo, (uint8_t)(donde >> 24), (uint8_t)(donde >> 16), (uint8_t)(donde >> 8), (uint8_t)donde, 0, 0};
    anadir(x, e, sizeof(e));
}

/* Los object streams, la otra página y la tabla de referencias, que con ellos es un flujo. */
static void acabar_guardado(pdf *p, const cambios *q) {
    const int primero = p->n + 1;
    for (int i = 0; i < 2; i++) {
        texto o = {0};
        poner(&o, "%d 0 %s", 100 + i, q->guardado[i]);
        texto t = con_espacios(o.b, q->infla);
        pdf_flujo(p, t.b, t.n, "/Type /ObjStm /N 1 /First 6 /Filter /RunLengthDecode");
        free(o.b);
        free(t.b);
    }
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 1000 1000] /Contents %d 0 R /Resources << /ColorSpace << /A 100 0 R /B 101 0 R >> >> >>",
               primero + 3);
    pdf_contenido(p, "/A cs 1 0 0 sc 100 100 300 300 re f /B cs 0 0 1 sc 500 500 300 300 re f");
    const size_t xref = p->t.n;
    texto x = {0};
    for (int i = 0; i < 102; i++) {
        if (i >= 1 && i <= p->n) entrada(&x, 1, p->pos[i - 1]);
        else if (i == p->n + 1) entrada(&x, 1, xref);
        else if (i >= 100) entrada(&x, 2, (size_t)(primero + i - 100));
        else entrada(&x, 0, 0);
    }
    pdf_flujo(p, x.b, x.n, "/Type /XRef /Size 102 /W [1 4 2] /Root 1 0 R");
    poner(&p->t, "startxref\n%zu\n%%%%EOF\n", xref);
    free(x.b);
}

/* /F es el grupo entero, y /D, sus dos últimos niveles: con tan pocos se dibuja como siempre. */
static void hacer_con(pdf *p, const caso *c, const char *contenido, const cambios *q) {
    static const char formulario[] = "/Type /XObject /Subtype /Form /BBox [0 0 1000 1000] /Group << /S /Transparency /I true"
                                     " /CS /DeviceRGB >>";
    texto g = {0}, e = {0}, h = {0};
    pdf_arbol(p, q->infla ? 2 : 1, 3, 5 + c->niveles);
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %g %.3f] /Contents 4 0 R /Resources << /XObject << /F 5 0 R /D %d 0 R /H %d 0 R /O %d 0 R >> %s >> >>",
               q->ancho > 0.0 ? q->ancho : 1000.0, q->alto, 3 + c->niveles, 5 + c->niveles, 6 + c->niveles, q->pagina ? q->pagina : "");
    pdf_contenido(p, contenido);
    for (int k = 0; k < COPIAS; k++) {
        double m[6];
        matriz(k, m);
        poner(&e, "/G%d << /BM /%s /ca %g /CA %g >> ", k, nombres[c->modo[k]], c->alfa[k], c->alfa[k]);
        poner(&g, "q /G%d gs %.8f %.8f %.8f %.8f %.6f %.6f cm /F Do Q ", k, m[0], m[1], m[2], m[3], m[4], m[5]);
    }
    for (int i = 0; i < c->niveles; i++) {
        pdf_flujo(p, g.b, strlen(g.b), "%s /Resources << /XObject << /F %d 0 R >> /ExtGState << %s >> >>", formulario, 6 + i, e.b);
    }
    poner(&h, "%g %g %g rg 82.13 81.07 836 836 re f %g %g %g rg 302.13 201.07 396 346 re f", tintas[0][0], tintas[0][1], tintas[0][2], tintas[1][0],
          tintas[1][1], tintas[1][2]);
    const char *const hoja = q->hoja ? q->hoja : h.b;
    if (q->caja) pdf_flujo(p, hoja, strlen(hoja), "/Type /XObject /Subtype /Form /BBox %s /Group << /S /Transparency /I true /CS /DeviceRGB >> /Resources << >>", q->caja);
    else pdf_flujo(p, hoja, strlen(hoja), "%s /Resources << %s >>", formulario, q->recursos ? q->recursos : "");
    if (q->otro) pdf_flujo(p, q->otro, strlen(q->otro), "%s /Resources << /XObject << /F %d 0 R >> /ExtGState << %s >> >>", formulario, p->n, e.b);
    if (q->funcion) pdf_flujo(p, q->funcion, strlen(q->funcion), "/FunctionType 4 /Domain [0 16 0 1024] /Range [0 1]");
    if (q->infla) acabar_guardado(p, q);
    else pdf_acabar(p);
    free(g.b);
    free(e.b);
    free(h.b);
}
static void hacer(pdf *p, const caso *c, const char *contenido) { hacer_con(p, c, contenido, &(cambios){.alto = 1000.0}); }

static double luz(const double c[3]) { return 0.30 * c[0] + 0.59 * c[1] + 0.11 * c[2]; }

static void fundir(int modo, const double b[3], const double s[3], double r[3]) {
    if (modo == LUMINOSIDAD) { /* el color del fondo con la luz de la fuente */
        const double d = luz(s) - luz(b);
        for (int i = 0; i < 3; i++) r[i] = b[i] + d;
        const double l = luz(r), n = fmin(r[0], fmin(r[1], r[2])), x = fmax(r[0], fmax(r[1], r[2]));
        for (int i = 0; i < 3 && n < 0.0; i++) r[i] = l + (r[i] - l) * l / (l - n);
        for (int i = 0; i < 3 && x > 1.0; i++) r[i] = l + (r[i] - l) * (1.0 - l) / (x - l);
        return;
    }
    for (int i = 0; i < 3; i++) {
        r[i] = modo == MULTIPLICAR ? b[i] * s[i] : modo == DIFERENCIA ? fabs(b[i] - s[i]) : modo == OSCURECER ? fmin(b[i], s[i])
             : modo == ACLARAR ? fmax(b[i], s[i]) : s[i];
    }
}

/* El color y el alfa del formulario de n niveles en su punto (x, y). */
static double punto(const caso *c, double m[COPIAS][6], int n, double x, double y, double col[3]) {
    double a = 0.0;
    col[0] = col[1] = col[2] = 0.0;
    if (n == 0) {
        if (x < 82.13 || x > 918.13 || y < 81.07 || y > 917.07) return 0.0;
        memcpy(col, tintas[x > 302.13 && x < 698.13 && y > 201.07 && y < 547.07], 3 * sizeof(double));
        return 1.0;
    }
    for (int k = 0; k < COPIAS; k++) {
        const double *q = m[k], e = q[0] * q[0] + q[1] * q[1], dx = x - q[4], dy = y - q[5];
        const double u = (q[0] * dx + q[1] * dy) / e, v = (q[0] * dy - q[1] * dx) / e;
        double s[3], f[3];
        if (u < 0.0 || u > 1000.0 || v < 0.0 || v > 1000.0) continue;
        const double as = punto(c, m, n - 1, u, v, s) * c->alfa[k];
        if (as <= 0.0) continue;
        const double ar = a + as - a * as;
        fundir(c->modo[k], col, s, f);
        for (int i = 0; i < 3; i++) col[i] = (1.0 - as / ar) * col[i] + as / ar * ((1.0 - a) * s[i] + a * f[i]);
        a = ar;
    }
    return a;
}

static uint8_t *memoria(size_t n) {
    uint8_t *m = (uint8_t *)malloc(n);
    if (!m) exit(2);
    return m;
}

/* En cuántos valores difiere de la página a, de lado l, su ventana de w × h píxeles desde (x, y); −1 si no se dibuja. */
static int parte(bp_doc *d, const uint8_t *a, int l, int x, int y, int w, int h, uint8_t *b, int margen, int hilos) {
    bp_render_opts o;
    memset(&o, 0, sizeof(o));
    o.num_threads = hilos;
    o.use_viewport = 1;
    o.vx0 = (double)x / l;
    o.vy0 = (double)y / l;
    o.vx1 = (double)(x + w) / l;
    o.vy1 = (double)(y + h) / l;
    if (bp_render_page(d, 0, w, h, &o, b) != 0) return -1;
    int distintas = 0;
    for (int i = 0; i < 4 * w * h; i++) distintas += abs(a[4 * ((i / (4 * w) + y) * l + x) + i % (4 * w)] - b[i]) > margen;
    return distintas;
}

/* La diferencia media, en niveles, entre la página y sus puntos. */
static double error_medio(const caso *c) {
    const int l = c->lado;
    const size_t bytes = (size_t)l * (size_t)l * 4u;
    uint8_t *a = memoria(bytes), *mitad = memoria(bytes / 2);
    pdf p = {0};
    hacer(&p, c, "/F Do");
    bp_doc *d = pdf_abrir(&p);
    dibujar_igual(d, 0, l, a);
    bp_close(d);
    d = pdf_abrir(&p);
    for (int k = 0; k < 3; k++) { /* la mitad de arriba, la de abajo y la de la derecha */
        const int x = k == 2 ? l / 2 : 0, y = k == 1 ? l / 2 : 0;
        const int distintas = parte(d, a, l, x, y, l - x, k == 2 ? l : l / 2, mitad, c->margen, 1);
        COMPROBAR(distintas == 0, "%s: la mitad %d no es la de la página entera en %d valores", c->que, k + 1, distintas);
    }
    bp_close(d);
    pdf_liberar(&p);
    double m[COPIAS][6], suma = 0.0;
    for (int k = 0; k < COPIAS; k++) matriz(k, m[k]);
    uint32_t azar = 12345u;
    int n = 0;
    for (int i = 0; i < 1500; i++) { /* píxeles repartidos por la página */
        const int x = (i * 7919) % l, y = (i * 104729 / l) % l;
        double t[3] = {0.0, 0.0, 0.0};
        for (int j = 0; j < PUNTOS * PUNTOS; j++) {
            double r[2], col[3];
            for (int k = 0; k < 2; k++) {
                azar = azar * 1664525u + 1013904223u;
                r[k] = (azar >> 8) / 16777216.0;
            }
            const double al = punto(c, m, c->niveles, (x + (j % PUNTOS + r[0]) / PUNTOS) * 1000.0 / l,
                                    1000.0 - (y + (j / PUNTOS + r[1]) / PUNTOS) * 1000.0 / l, col);
            for (int k = 0; k < 3; k++) t[k] += col[k] * al + 1.0 - al;
        }
        for (int k = 0; k < 3; k++) suma += fabs(a[4 * (y * l + x) + k] - 255.0 * t[k] / (PUNTOS * PUNTOS));
        n += 3;
    }
    free(a);
    free(mitad);
    return suma / n;
}

/* Un dibujo menos él mismo, con el detalle por debajo del píxel: tiene que dar negro. Cada caso falta a una sola de las cosas que se piden
 * para tomar dos copias por independientes; el último las cumple todas, y solo lo ve la prueba con puntos. El dibujo es un motivo en (x, y),
 * de rayas o de anillos de doce lados; va dos veces, una dentro de otra, en X, con otra copia que
 * apenas se nota, y la página resta X de X. El tope es lo que da la media de cada formulario, sin contar lo que varía, y algo más. */
typedef struct resta {
    const char *que;
    int vueltas;            /* rayas o anillos */
    bool anillos, otro;     /* otro: la segunda X es otro formulario, girado al revés */
    double x, y, ancho, alto, escala, giro, corrido;
    double tope;
} resta;

/* Escala, giro alrededor de (x, y) y corrido hacia arriba. */
static void poner_matriz(texto *t, double x, double y, double escala, double giro, double corrido) {
    const double a = escala * cos(giro), b = escala * sin(giro);
    poner(t, "%.9f %.9f %.9f %.9f %.6f %.6f cm ", a, b, -b, a, x - a * x + b * y, y - b * x - a * y + corrido);
}
static void poner_x(pdf *p, const char *f, const resta *r, double giro, int debajo) {
    texto g = {0};
    poner(&g, "q ");
    poner_matriz(&g, r->x, r->y, 0.9, giro, 0.0);
    poner(&g, "/H Do Q q /G gs ");
    poner_matriz(&g, r->x, r->y, 1.0, giro, 0.0);
    poner(&g, "0.35 0.29 -0.29 0.35 420 80 cm /H Do Q");
    pdf_flujo(p, g.b, strlen(g.b), "%s /Resources << /XObject << /H %d 0 R >> /ExtGState << /G << /BM /Darken /ca 0.01 >> >> >>", f, debajo);
    free(g.b);
}
static void hacer_resta(pdf *p, const resta *r) {
    static const char f[] = "/Type /XObject /Subtype /Form /BBox [0 0 1000 1000] /Group << /S /Transparency /I true /CS /DeviceRGB >>";
    texto g = {0}, h = {0};
    pdf_arbol(p, 1, 3, 1);
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 1000 1000] /Contents 4 0 R /Resources << /XObject << /F 5 0 R >> >> >>");
    pdf_contenido(p, "q .8 0 0 .8 102.13 101.07 cm /F Do Q 0 0 1 rg 12.13 11.07 80 80 re f");
    poner(&g, "q ");
    poner_matriz(&g, r->x, r->y, r->escala, 0.0, 0.0);
    poner(&g, "/A Do Q q /G gs ");
    poner_matriz(&g, r->x, r->y, r->escala, r->giro, r->corrido);
    poner(&g, "/B Do Q");
    pdf_flujo(p, g.b, strlen(g.b), "%s /Resources << /XObject << /A 6 0 R /B %d 0 R >> /ExtGState << /G << /BM /Difference >> >> >>", f, r->otro ? 7 : 6);
    poner_x(p, f, r, 0.0, 8);
    poner_x(p, f, r, -r->giro, 8);
    poner_x(p, f, r, 0.0, 9);
    poner(&h, "0 g 0 0 1000 1000 re f ");
    for (int i = 0; i < r->vueltas; i++) {
        if (r->anillos) {
            const double l = r->ancho * (r->vueltas - i) / r->vueltas;
            for (int k = 0; k < 12; k++) poner(&h, "%.6f %.6f %c ", r->x + l * cos(k * M_PI / 6), r->y + l * sin(k * M_PI / 6), k ? 'l' : 'm');
            poner(&h, "%d g f ", !(i & 1));
        } else {
            poner(&h, "1 g %.6f %.6f %.6f %.6f re f ", r->x - r->ancho + 2.0 * r->ancho * i / r->vueltas, r->y - r->alto, r->ancho / r->vueltas, 2.0 * r->alto);
        }
    }
    pdf_flujo(p, h.b, strlen(h.b), "%s /Resources << >>", f);
    pdf_acabar(p);
    free(g.b);
    free(h.b);
}
static double probar_resta(const resta *r) {
    enum { L = 160 };
    static uint8_t a[L * L * 4];
    pdf p = {0};
    hacer_resta(&p, r);
    bp_doc *d = pdf_abrir(&p);
    dibujar_igual(d, 0, L, a);
    bp_close(d);
    pdf_liberar(&p);
    double m = 0.0;
    int n = 0;
    const double x = (102.13 + 0.8 * r->x) * L / 1000.0, y = L - (101.07 + 0.8 * r->y) * L / 1000.0, w = 0.4 * r->ancho * L / 1000.0, h = 0.4 * r->alto * L / 1000.0;
    for (int i = (int)(y - h); i < y + h; i++) {
        for (int j = (int)(x - w); j < x + w; j++, n++) m += a[4 * (i * L + j)];
    }
    m /= n;
    COMPROBAR(m < r->tope, "%s: %.2f niveles, y tiene que ser casi negro", r->que, m);
    COMPROBAR(a[4 * (152 * L + 8)] == 0 && a[4 * (152 * L + 8) + 2] == 255, "%s: falta el cuadrado de detrás", r->que);
    return m;
}

/* Con una reserva que falla, cada vez otra: sale lo de siempre, o se dice. */
static void probar_memoria(const caso *c) {
#if FALLA_MEMORIA
    enum { L = 96 };
    static uint8_t a[L * L * 4], b[L * L * 4];
    pdf p = {0};
    bp_render_opts o;
    hacer(&p, c, "/F Do");
    memset(&o, 0, sizeof(o));
    for (int hilos = 1; hilos < 5; hilos += 3) {
        o.num_threads = hilos;
        int son = 1, paso = 1;
        for (int k = -1; k < son; k += k < 0 ? 1 : paso) {
            bp_doc *d = pdf_abrir(&p);
            uint8_t *const m = k < 0 ? a : b;
            cual = k;
            cuenta = 0;
            activo = 1;
            const int r = bp_render_page(d, 0, L, L, &o, m);
            const bool dicho = r != 0 || bp_render_incomplete();
            activo = 0;
            bp_close(d);
            if (k < 0) {
                son = cuenta;
                paso = son / 60 + 1;
                COMPROBAR(!dicho, "%s: aviso sin que falle nada", c->que);
            } else {
                COMPROBAR(dicho || memcmp(a, b, sizeof(a)) == 0, "%s: falla la reserva %d con %d hilos, sale otra cosa y no se dice", c->que, k, hilos);
            }
        }
    }
    pdf_liberar(&p);
#else
    (void)c;
#endif
}

/* Páginas con muchos grupos, y con más de los que caben: o se componen todos con la varianza o ninguno, igual con cualquier número de hilos y en
 * cualquier ventana. Con dos o más hilos y 512 × 512 píxeles la página se empieza dos veces; con menos, o en una ventana pequeña, una. */
static void probar_reparto(void) {
    static const caso c = {"reparto", {NORMAL, DIFERENCIA, DIFERENCIA, DIFERENCIA}, {0.9, 0.9, 0.9, 0.9}, 7, 0, 0, 0};
    static const char *const que[] = {"fuera y dentro", "dentro y fuera", "uno que no vale, fuera, y dentro", "a otras escalas, fuera, y dentro", "más de los que caben"};
    static const int lados[] = {500, 520, 1040};
    uint8_t *a = memoria(1040 * 1040 * 4), *b = memoria(1040 * 1040 * 4), *s[3];
    for (int v = 0; v < 3; v++) s[v] = memoria(1040 * 1040 * 4);
    for (int k = 0; k < 5; k++) {
        const int son = k == 4 ? 16 : 3;
        const bool siempre = k == 2 || k == 4;
        texto t = {0};
        pdf p = {0}, r = {0};
        for (int i = 0; i < son + 2; i++) { /* tantos dentro y 2 fuera */
            const int j = k == 1 ? i : i - 2;
            if (j >= 0 && j < son) poner(&t, "q .24 0 0 .24 %d %d cm /F Do Q ", (son == 3 ? j + 1 : j % 4) * 250, son == 3 ? j * 300 : j / 4 * 250);
            else if (k == 3) for (int e = 0; e < 2; e++) poner(&t, "q .1%d 0 0 .1 4000 0 cm /F Do Q ", 2 * i + e);
            else poner(&t, "q .24 0 0 .24 4000 0 cm /%c Do Q ", k == 2 ? 'D' : 'F');
        }
        hacer(&p, &c, t.b);
        if (siempre) { /* sin ninguno, la página y cada ventana son justo las de siempre: las de r, que fuera lleva /O, con grupos dentro */
            poner(&t, "q 1 0 0 1 4000 0 cm /O Do Q");
            hacer_con(&r, &c, t.b, &(cambios){.alto = 1000.0, .otro = "0 0 1000 1000 re W n /F Do"});
        }
        for (int i = 0; i < 3; i++) {
            const int l = lados[i], w[3] = {l / 2, l, l * 2 / 5};
            bp_render_opts o;
            memset(&o, 0, sizeof(o));
            for (int hilos = 1; hilos <= 8; hilos *= 2) {
                bp_doc *d = pdf_abrir(&p);
                o.num_threads = hilos;
                COMPROBAR(bp_render_page(d, 0, l, l, &o, hilos == 1 ? a : b) == 0, "%s: bp_render_page(%d)", que[k], l);
                COMPROBAR(hilos == 1 || memcmp(a, b, (size_t)l * (size_t)l * 4u) == 0, "%s: a %d píxeles cambia con %d hilos", que[k], l, hilos);
                bp_doc *e = siempre ? pdf_abrir(&r) : NULL;
                if (e) {
                    COMPROBAR(bp_render_page(e, 0, l, l, &o, b) == 0, "%s: bp_render_page(%d) de la otra", que[k], l);
                    COMPROBAR(memcmp(a, b, (size_t)l * (size_t)l * 4u) == 0, "%s: a %d píxeles y con %d hilos no sale como siempre", que[k], l, hilos);
                }
                for (int v = 0; v < 3; v++) { /* la mitad derecha, la de abajo y un trozo: como la página, salvo el redondeo, y justo la misma con
                                                 cualquier número de hilos y sin haber pintado antes la página */
                    const int h = v == 0 ? l : v == 1 ? l / 2 : w[2], x = v == 1 ? 0 : l - w[v], y = v == 0 ? 0 : l - h;
                    const size_t bytes = (size_t)w[v] * (size_t)h * 4u;
                    int n = parte(d, a, l, x, y, w[v], h, b, 3, hilos);
                    COMPROBAR(n >= 0 && (e || n == 0), "%s: a %d píxeles y con %d hilos, la ventana %d cambia en %d valores", que[k], l, hilos, v + 1, n);
                    if (hilos == 1) memcpy(s[v], b, bytes);
                    COMPROBAR(memcmp(s[v], b, bytes) == 0, "%s: a %d píxeles, la ventana %d cambia con %d hilos", que[k], l, v + 1, hilos);
                    if (e) {
                        n = parte(e, a, l, x, y, w[v], h, b, 3, hilos);
                        COMPROBAR(n >= 0 && memcmp(s[v], b, bytes) == 0, "%s: a %d píxeles y con %d hilos, la ventana %d no sale como siempre", que[k], l, hilos, v + 1);
                    }
                    if (i == 2) continue;
                    bp_doc *otro = pdf_abrir(&p);
                    n = parte(otro, a, l, x, y, w[v], h, b, 3, hilos);
                    COMPROBAR(n >= 0 && memcmp(s[v], b, bytes) == 0, "%s: a %d píxeles y con %d hilos, la ventana %d sale otra si va primero", que[k], l, hilos, v + 1);
                    if (v == 2) {
                        COMPROBAR(bp_render_page(otro, 0, l, l, &o, b) == 0, "%s: bp_render_page(%d) tras la ventana", que[k], l);
                        COMPROBAR(memcmp(a, b, (size_t)l * (size_t)l * 4u) == 0, "%s: a %d píxeles y con %d hilos, cambia tras la ventana", que[k], l, hilos);
                    }
                    bp_close(otro);
                }
                if (e) bp_close(e);
                bp_close(d);
            }
        }
        pdf_liberar(&p);
        if (siempre) pdf_liberar(&r);
        free(t.b);
    }
    for (int v = 0; v < 3; v++) free(s[v]);
    free(a);
    free(b);
}

/* Los recursos de la hoja, en object streams que casi no puede inflar: cuánto cuestan no puede depender de que ya se hayan leído. Se pinta
 * varias veces el mismo documento, con ventanas y con la otra página, que lee los mismos, en medio, y otra vez abierto. */
static void probar_lecturas(void) {
    enum { L = 96 };
    static const char *const que[] = {"colores", "funciones"};
    static const cambios leer[2] = {
        {.hoja = "/A cs .9 .2 .1 sc 82.13 81.07 836 836 re f /B cs .1 .5 .95 sc 302.13 201.07 396 346 re f", .recursos = "/ColorSpace << /A 100 0 R /B 101 0 R >>",
         .guardado = {"/DeviceRGB", "/DeviceRGB"}},
        {.hoja = "q 82.13 81.07 836 836 re W n /A sh Q q 302.13 201.07 396 346 re W n /B sh Q",
         .recursos = "/Shading << /A << /ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 1000 0] /Function 100 0 R >>"
                     " /B << /ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 1000 0] /Function 101 0 R >> >>",
         .guardado = {"<< /FunctionType 2 /N 1 /Domain [0 1] /C0 [.9 .2 .1] /C1 [.9 .3 .1] >>", "<< /FunctionType 2 /N 1 /Domain [0 1] /C0 [.1 .5 .9] /C1 [.1 .6 .9] >>"}}};
    static const size_t infla[2] = {(1u << 20) - 65536u, (1u << 20) - 1024u}; /* le sobra, y justo lo que ya no */
    static const caso c = {"lecturas", {NORMAL, DIFERENCIA, DIFERENCIA, DIFERENCIA}, {0.9, 0.9, 0.9, 0.9}, 4, 0, 0, 0};
    static uint8_t sale[2][L * L * 4], b[L * L * 4], v[2][L * L * 4];
    for (int k = 0; k < 2; k++) {
        for (int i = 0; i < 2; i++) {
            cambios q = leer[k];
            q.alto = 1000.0;
            q.infla = infla[i];
            pdf p = {0};
            hacer_con(&p, &c, "/F Do", &q);
            for (int hilos = 1; hilos <= 8; hilos *= 2) {
                static const char *const ordenes[] = {"PPP", "VPVP", "OPVP"}; /* P, la página; V, su mitad derecha; O, la otra página */
                for (int r = 0; r < 3; r++) {
                    bp_doc *d = pdf_abrir(&p);
                    for (int j = 0; ordenes[r][j]; j++) {
                        const char x = ordenes[r][j];
                        const bool nueva = hilos == 1 && r == (x == 'V') && j == 0;
                        if (x == 'V') {
                            COMPROBAR(parte(d, sale[i], L, L / 2, 0, L / 2, L, b, 3, hilos) == 0, "%s %d: la ventana no es la de la página", que[k], i);
                            if (nueva) memcpy(v[i], b, sizeof(b) / 2);
                            COMPROBAR(memcmp(v[i], b, sizeof(b) / 2) == 0, "%s %d: con %d hilos y en el orden %s, cambia la ventana %d", que[k], i, hilos, ordenes[r], j);
                        } else {
                            dibujar(d, x == 'O', L, L, hilos, b);
                            if (nueva) memcpy(sale[i], b, sizeof(b));
                            COMPROBAR(x == 'O' || memcmp(sale[i], b, sizeof(b)) == 0, "%s %d: con %d hilos y en el orden %s, cambia la página %d", que[k], i, hilos, ordenes[r], j);
                        }
                    }
                    bp_close(d);
                }
            }
            pdf_liberar(&p);
        }
        COMPROBAR(memcmp(sale[0], sale[1], sizeof(b)) != 0, "%s: se esperaba que con uno se fundiera con la varianza y con el otro no", que[k]);
    }
}

/* Lo que no se compone así sale como si no se hubiera mirado: un ExtGState que no se usa, y que casi agota lo que puede leer la ficha de la
 * hoja, no cambia nada. */
static void probar_ajeno(void) {
    enum { L = 160 };
    static const caso c = {"ajeno", {NORMAL, DIFERENCIA, DIFERENCIA, DIFERENCIA}, {0.9, 0.9, 0.9, 0.9}, 1, 0, 0, 0};
    static uint8_t a[2][L * L * 4];
    for (int i = 0; i < 2; i++) {
        const cambios q = {.alto = 1000.0, .recursos = "/ExtGState << /E 100 0 R >>", .guardado = {"<< /ca 1 >>", "null"}, .infla = (i ? 127 : 120) * 1024};
        pdf p = {0};
        hacer_con(&p, &c, "/F Do", &q);
        bp_doc *d = pdf_abrir(&p);
        dibujar_igual(d, 0, L, a[i]);
        bp_close(d);
        pdf_liberar(&p);
    }
    COMPROBAR(memcmp(a[0], a[1], sizeof(a[0])) == 0, "ajeno: sale otra cosa por un recurso que no se usa");
}

/* Con la página entera cabe justo una muestra menos que con su mitad izquierda, que mide media milésima de píxel menos de ancho: se decide
 * con las medidas de la página. Y con cuatro grupos a la izquierda y uno de los de siempre a la derecha, que casi agota lo suyo, la ventana en
 * que solo está este cuenta también los otros. */
static void probar_ventana(void) {
    static const caso c = {"ventana", {NORMAL, DIFERENCIA, DIFERENCIA, DIFERENCIA}, {0.9, 0.9, 0.9, 0.9}, 4, 0, 0, 0};
    uint8_t *a = memoria(800 * 800 * 4), *b = memoria(800 * 800 * 4);
    for (int i = 0; i < 3; i++) {
        const int w = i < 2 ? 640 : 800, x = i < 2 ? 0 : 200, wv = i < 2 ? 320 : 600;
        texto t = {0}, o = {0};
        for (int k = 0; k < 33; k++) poner(&o, "q /G1 gs .984 0 0 .984 %d %d cm /F Do Q ", k % 6, k / 6);
        for (int k = 0; k < 4; k++) poner(&t, "q .2 0 0 .2 0 %d cm /F Do Q ", 250 * k);
        poner(&t, "q .625 0 0 .625 375 0 cm /O Do Q");
        const cambios q = {.alto = i == 0 ? 1249.999 : i == 1 ? 1250.0 : 1000.0, .otro = i == 2 ? o.b : NULL};
        pdf p = {0};
        hacer_con(&p, &c, i < 2 ? "3.599999 0 0 1 -1300 100 cm /F Do" : t.b, &q);
        for (int primero = 0; primero < 2; primero++) {
            bp_doc *d = pdf_abrir(&p);
            bp_render_opts r;
            memset(&r, 0, sizeof(r));
            r.num_threads = 4;
            r.use_viewport = 1;
            r.vx0 = (double)x / w;
            r.vx1 = (double)(x + wv) / w;
            r.vy1 = 1.0;
            if (primero) COMPROBAR(bp_render_page(d, 0, wv, 800, &r, b) == 0, "ventana %d: bp_render_page", i);
            dibujar(d, 0, w, 800, 4, a);
            if (!primero) COMPROBAR(bp_render_page(d, 0, wv, 800, &r, b) == 0, "ventana %d: bp_render_page", i);
            int peor = 0;
            for (int k = 0; k < 4 * wv * 800; k++) {
                const int e = abs(a[4 * (k / (4 * wv) * w + x) + k % (4 * wv)] - b[k]);
                if (e > peor) peor = e;
            }
            COMPROBAR(peor <= 3, "ventana %d, %s: hasta %d niveles de diferencia con la página", i, primero ? "antes" : "después", peor);
            bp_close(d);
        }
        pdf_liberar(&p);
        free(t.b);
        free(o.b);
    }
    free(a);
    free(b);
}

/* Dos ventanas de una página que no mide un número entero de filas: la misma cuenta da un poco más en una. Dicen lo mismo, y pintan también lo
 * mismo en la última fila, que es media. */
static void probar_medias(void) {
    static const caso c = {"medias", {NORMAL, DIFERENCIA, DIFERENCIA, DIFERENCIA}, {0.9, 0.9, 0.9, 0.9}, 4, 0, 0, 0};
    static const struct { const char *que; double ancho, alto, vx1, filas, y[2]; int w, h[2]; } t[] = {
        {"3.598 0 0 1 -1300 100 cm /F Do", 1000.0, 1250.0, 640.0 / 640.4, 800.5, {0.0, 1.0}, 640, {800, 690}},
        {".32 0 0 .32 0 -160 cm /F Do", 320.0, 641.0, 1.0, 320.5, {0.5, 85.5}, 160, {320, 235}}};
    uint8_t *a[2] = {memoria(640 * 800 * 4), memoria(640 * 800 * 4)};
    for (int i = 0; i < 4; i++) {
        const int j = i / 2, w = t[j].w, baja = (int)(t[j].y[1] - t[j].y[0]);
        const int filas = t[j].h[1] < t[j].h[0] - baja ? t[j].h[1] : t[j].h[0] - baja;
        pdf p = {0};
        hacer_con(&p, &c, t[j].que, &(cambios){.ancho = t[j].ancho, .alto = t[j].alto});
        bp_doc *d = pdf_abrir(&p);
        for (int k = 0; k < 2; k++) {
            const int v = k ^ (i & 1);
            bp_render_opts r;
            memset(&r, 0, sizeof(r));
            r.num_threads = 4;
            r.use_viewport = 1;
            r.vx1 = t[j].vx1;
            r.vy0 = t[j].y[v] / t[j].filas;
            r.vy1 = (t[j].y[v] + t[j].h[v]) / t[j].filas;
            COMPROBAR(bp_render_page(d, 0, w, t[j].h[v], &r, a[v]) == 0, "medias %d: bp_render_page", j);
        }
        int peor = 0;
        for (int k = 0; k < 4 * w * filas; k++) {
            const int e = abs(a[0][k + 4 * w * baja] - a[1][k]);
            if (e > peor) peor = e;
        }
        COMPROBAR(peor <= 3, "medias %d: hasta %d niveles entre las dos ventanas", j, peor);
        bp_close(d);
        pdf_liberar(&p);
    }
    free(a[0]);
    free(a[1]);
}

/* La hoja empieza con la misma matriz que la ventana, y sus cm no pueden quitarle a la página las suyas: el sombreado, que cambia justo en el
 * centro de un píxel, sale como en ella. El grupo no pinta nada, y la ventana no lo ve. */
static void probar_matrices(void) {
    enum { L = 1024 };
    static const caso c = {"matrices", {NORMAL, DIFERENCIA, DIFERENCIA, DIFERENCIA}, {0.9, 0.9, 0.9, 0.9}, 4, 0, 0, 0};
    const cambios q = {.alto = L, .ancho = L, .caja = "[1 0 1025 1024]",
                       .hoja = "q 2 0 0 1 0 0 cm 2 0 0 1 0 0 cm 2 0 0 1 0 0 cm 2 0 0 1 0 0 cm Q 0 0 0 rg 0 0 0 0 re f",
                       .pagina = "/Shading << /S << /ShadingType 1 /ColorSpace /DeviceGray /Domain [0 16 0 1024] /Function 10 0 R >> >>",
                       .funcion = "{ pop 6 mul 7 lt { 0 } { 1 } ifelse }"}; /* el objeto 10: detrás de cuatro niveles y la hoja */
    uint8_t *a = memoria(L * L * 4), *b = memoria(L * L * 4);
    pdf p = {0};
    hacer_con(&p, &c, "3 0 0 1 0 0 cm q .05 0 0 .15 180 400 cm /F Do Q /S sh", &q);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, L, L, 1, a);
    const int n = parte(d, a, L, 1, 0, 64, L, b, 0, 1);
    COMPROBAR(n == 0, "matrices: la ventana cambia en %d valores", n);
    bp_close(d);
    pdf_liberar(&p);
    free(a);
    free(b);
}

/* Un grupo que puede ir con la varianza y otro que no: van los dos como siempre, y en cualquier orden sale lo mismo. */
static void probar_mezcla(void) {
    enum { L = 160 };
    static const caso c = {"mezcla", {NORMAL, DIFERENCIA, DIFERENCIA, DIFERENCIA}, {0.9, 0.9, 0.9, 0.9}, 5, 0, 0, 0};
    static const char *const que[] = {"q .5 0 0 .5 0 0 cm /F Do Q q .5 0 0 .5 500 500 cm /D Do Q", "q .5 0 0 .5 500 500 cm /D Do Q q .5 0 0 .5 0 0 cm /F Do Q",
                                      "q .5 0 0 .5 0 0 cm /F Do Q", "q .5 0 0 .5 0 0 cm /F Do Q q .5 0 0 .5 500 500 cm /H Do Q",
                                      "q .5 0 0 .5 0 0 cm /F Do Q q .5 0 0 .5 500 500 cm /O Do Q",
                                      "q .5 0 0 .5 0 0 cm /F Do Q q 9 0 0 9 900 900 cm BI /W 1 /H 1 /BPC 8 /CS /G ID x EI Q"}; /* /H es una hoja; /O puede llevar grupos dentro; los datos de una imagen no son órdenes */
    static uint8_t a[6][L * L * 4];
    int distintos[3] = {0, 0, 0};
    for (int i = 0; i < 6; i++) {
        pdf p = {0};
        hacer_con(&p, &c, que[i], &(cambios){.alto = 1000.0, .otro = "0 0 1000 1000 re W n /F Do"});
        bp_doc *d = pdf_abrir(&p);
        dibujar_igual(d, 0, L, a[i]);
        COMPROBAR(!bp_render_incomplete(), "mezcla %d: aviso sin que falte nada", i);
        bp_close(d);
        pdf_liberar(&p);
    }
    COMPROBAR(memcmp(a[0], a[1], sizeof(a[0])) == 0, "mezcla: depende de cuál va primero");
    for (int i = L * L * 2; i < L * L * 4; i++) {
        distintos[0] += i / 4 % L < L / 2 && a[0][i] != a[2][i];
        distintos[1] += i / 4 % L < L / 2 && a[2][i] != a[3][i];
        distintos[2] += i / 4 % L < L / 2 && (a[0][i] != a[4][i] || a[0][i] != a[5][i]);
    }
    COMPROBAR(distintos[0] > 0, "mezcla: se esperaba que solo, el grupo fuera con la varianza");
    COMPROBAR(distintos[1] == 0, "mezcla: una hoja aparte no tenía que cambiarlo");
    COMPROBAR(distintos[2] == 0, "mezcla: con otro formulario que puede llevar grupos dentro, o una imagen en línea, no se esperaba");
}

/* Más grupos de los que caben, que se note al primero o solo al llegar: la página y dos ventanas, justo como si no se pudiera ninguno. Para eso, fuera
 * de la página, /O, que podría llevar grupos dentro. */
static void probar_forzado(void) {
    enum { L = 500 };
    static const caso c = {"forzado", {NORMAL, DIFERENCIA, DIFERENCIA, DIFERENCIA}, {0.9, 0.9, 0.9, 0.9}, 7, 0, 0, 0};
    uint8_t *a = memoria(L * L * 4), *b = memoria(L * L * 4), *nada = (uint8_t *)calloc(L * L, 4);
    if (!nada) exit(2);
    for (int k = 0; k < 3; k++) { /* 2: los que caben, con el primer color de la página */
        pdf p[2] = {{0}, {0}};
        for (int j = 0; j < 2; j++) {
            texto t = {0};
            if (k == 2) poner(&t, "1 0 0 rg ");
            for (int i = 0; i < (k == 2 ? 2 : 16); i++) poner(&t, "q %s 0 0 %s %d %d cm /F Do Q ", k == 1 && !i ? ".02" : ".24", k == 1 && !i ? ".02" : ".24", i % 4 * 250 + (k == 2 ? 500 : 0), i / 4 * 250);
            if (j) poner(&t, "q 1 0 0 1 4000 0 cm /O Do Q");
            hacer_con(&p[j], &c, t.b, &(cambios){.alto = 1000.0, .otro = "0 0 1000 1000 re W n /F Do", .hoja = k < 2 ? NULL : "82 81 836 836 re f 0 1 1 rg 302 201 396 346 re f"});
            free(t.b);
        }
        for (int v = 0; v < 3; v++) { /* la página, su mitad derecha y un trozo pequeño */
            const int w = v == 0 ? L : v == 1 ? L / 2 : L / 4, h = v == 2 ? L / 4 : L;
            bp_doc *d = pdf_abrir(&p[0]), *e = pdf_abrir(&p[1]);
            COMPROBAR(parte(d, nada, L, L - w, L - h, w, h, a, 0, 4) >= 0 && parte(e, nada, L, L - w, L - h, w, h, b, 0, 4) >= 0, "forzado %d %d: no se dibuja", k, v);
            COMPROBAR(memcmp(a, b, (size_t)w * (size_t)h * 4u) == 0, "forzado %d: el trozo %d no sale como siempre", k, v);
            bp_close(d);
            bp_close(e);
        }
        pdf_liberar(&p[0]);
        pdf_liberar(&p[1]);
    }
    free(a);
    free(b);
    free(nada);
}

/* El mismo grupo miles de veces fuera de la página: mirarlo otra vez no lo lee otra vez. Se cuentan las reservas, no el tiempo: las pocas de más
 * son las que hacen crecer el contenido, y leerlo cada vez serían 49.500 por lo menos. */
static void probar_repetido(void) {
#if FALLA_MEMORIA
    enum { L = 96 };
    static uint8_t a[L * L * 4];
    static const caso c = {"repetido", {NORMAL, DIFERENCIA, DIFERENCIA, DIFERENCIA}, {0.9, 0.9, 0.9, 0.9}, 5, 0, 0, 0};
    for (int k = 0; k < 2; k++) {
        int son[2];
        for (int i = 0; i < 2; i++) {
            texto t = {0};
            pdf p = {0};
            poner(&t, "1 0 0 1 4000 0 cm ");
            for (int j = 0; j < (i ? 50000 : 500); j++) poner(&t, "/%c Do ", k ? 'D' : 'F');
            hacer(&p, &c, t.b);
            bp_doc *d = pdf_abrir(&p);
            bp_render_opts o;
            memset(&o, 0, sizeof(o));
            o.num_threads = 1;
            cual = -1;
            cuenta = 0;
            activo = 1;
            const int salio = bp_render_page(d, 0, L, L, &o, a);
            activo = 0;
            COMPROBAR(salio == 0, "repetido %d: bp_render_page", k);
            son[i] = cuenta;
            bp_close(d);
            pdf_liberar(&p);
            free(t.b);
        }
        COMPROBAR(son[1] < son[0] + 5000, "repetido %d: con 500 veces hay %d reservas, y con 50.000, %d", k, son[0], son[1]);
    }
#endif
}

int main(int argc, char **argv) {
    static const caso casos[] = {
        {"diferencia", {NORMAL, DIFERENCIA, DIFERENCIA, DIFERENCIA}, {0.9, 0.9, 0.9, 0.9}, 7, 160, 1, 0},
        {"diferencia translúcida", {NORMAL, DIFERENCIA, NORMAL, DIFERENCIA}, {0.8, 0.9, 0.6, 1}, 7, 160, 0.5, 0},
        {"oscurecer y aclarar", {NORMAL, ACLARAR, OSCURECER, ACLARAR}, {1, 1, 1, 0.8}, 7, 160, 1.4, 2},
        {"con multiplicar y luminosidad", {MULTIPLICAR, DIFERENCIA, LUMINOSIDAD, DIFERENCIA}, {0.9, 1, 0.8, 1}, 5, 240, 0.5, 0},
        /* Aquí apenas hay ganancia, y se dibujan como siempre. */
        {"dos niveles", {NORMAL, DIFERENCIA, OSCURECER, DIFERENCIA}, {1, 1, 0.9, 1}, 2, 240, 0.5, 2},
        {"dos niveles, grande", {NORMAL, DIFERENCIA, OSCURECER, DIFERENCIA}, {1, 1, 0.9, 1}, 2, 1400, 0.6, 2},
        {"cinco niveles, grande", {NORMAL, DIFERENCIA, OSCURECER, DIFERENCIA}, {1, 1, 0.9, 1}, 5, 1400, 0.6, 0},
    };
    (void)argv;
    for (size_t i = 0; i < sizeof casos / sizeof casos[0]; i++) {
        const double e = error_medio(&casos[i]);
        if (argc > 1) printf("%s: %.4f\n", casos[i].que, e);
        COMPROBAR(e < casos[i].tope, "%s: error medio %.3f, y el tope es %.3f", casos[i].que, e, casos[i].tope);
    }
    static const resta restas[] = {
        {"otro formulario, girado al revés", 18, true, true, 797, 524, 27, 27, 0.75, 0.2, 0, 12.0},
        {"corrida a lo largo de sus rayas", 25, false, false, 602, 685, 16, 200, 0.7, 0, 40, 22.0},
        {"girada sobre su centro", 30, true, false, 502.13, 501.07, 54, 54, 0.75, M_PI / 6, 0, 15.0},
        {"girada, sin reducirla", 30, true, false, 787, 627, 35, 35, 1, M_PI / 6, 0, 15.0},
        {"girada y reducida", 60, true, false, 330, 380, 300, 300, 0.8, M_PI / 6, 0, 12.0},
    };
    for (size_t i = 0; i < sizeof restas / sizeof restas[0]; i++) {
        const double e = probar_resta(&restas[i]);
        if (argc > 1) printf("%s: %.4f\n", restas[i].que, e);
    }
    probar_reparto();
    probar_lecturas();
    probar_ajeno();
    probar_ventana();
    probar_medias();
    probar_matrices();
    probar_mezcla();
    probar_forzado();
    probar_repetido();
    static const caso falla_una = {"memoria", {NORMAL, DIFERENCIA, DIFERENCIA, DIFERENCIA}, {0.9, 0.9, 0.9, 0.9}, 4, 96, 9, 0};
    probar_memoria(&falla_una);
    return resultado("fundir_detalle");
}
