/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba del relleno y trazo de un mismo objeto con transparencia (Kripta Studios; ISO 32000-1, 11.7.4.4): B, B*, b, b* y
 * el texto con Tr 2 y 6. En cada página de 100 x 100, sobre un fondo B, un cuadrado de (30, 30) a (70, 70), o el punto de
 * Helvetica a un tamaño en que es casi ese cuadrado, se rellena con F y se traza con S a 20 de grosor. Se miran cuatro
 * puntos: el solape (la mitad interior del trazo), el interior, la mitad exterior del trazo y el fondo. Los colores que
 * se esperan salen de las fórmulas de la norma (función sobre): en el solape, el trazo sobre el fondo, sin el relleno.
 * Con las variantes de opacidad, modo de fusión, máscara suave, recorte, patrón, grupos aislados, no aislados y knockout,
 * /AIS y glifos Type3. Cada página, igual con 1 y con 8 hilos, también con más de 16 MiB de contenido, que se lee por trozos,
 * y por ventanas igual que entera.
 * Aparte, el presupuesto: una página que lo agota no cuelga, sale igual con 1 y con 8 hilos y no cambia lo que se
 * dibuja después con los mismos formularios; y una con muchos formularios en la que se acaba a la mitad sale igual con 1, 2,
 * 3 y 8 hilos, en un documento nuevo y en uno usado. Y una máscara suave con otro grupo knockout dentro de un grupo
 * knockout. Sale con 0 si todo va bien. */
#include <math.h>

#include "prueba.h"

enum { LADO = 100 };

typedef struct color {
    double r, v, a;
} color;
static const color B = {0.8, 0.6, 0.4}, F = {0.1, 0.3, 0.9}, S = {0.5, 1.0, 0.25};

#define FONDO "0.8 0.6 0.4 rg 0 0 100 100 re f 0.1 0.3 0.9 rg 0.5 1 0.25 RG 20 w "
#define CAJA "30 30 40 40 re "
#define ABIERTA "30 30 m 70 30 l 70 70 l 30 70 l "
#define PUNTO(tr) "BT /H 400 Tf " tr " Tr -6 30 Td (.) Tj ET "

/* c con opacidad q sobre el fondo opaco b; con mult, en Multiply. */
static color sobre(color b, color c, double q, bool mult) {
    if (mult) c = (color){c.r * b.r, c.v * b.v, c.a * b.a};
    return (color){b.r + q * (c.r - b.r), b.v + q * (c.v - b.v), b.a + q * (c.a - b.a)};
}

typedef struct caso {
    const char *nombre, *contenido;
    double f, s;  /* opacidad del relleno y del trazo en la página, con la máscara y el alfa del grupo */
    bool mult;    /* en Multiply */
    bool tapado;  /* el trazo no cuenta: queda el relleno entero */
    bool ais;     /* con /AIS true el alfa es forma (11.6.4.3): el trazo deja ver el relleno */
} caso;

/* /A: ca 0,5 y CA 0,25. /I: los dos 0,5. /M: Multiply. /MA: Multiply y /A. /K: máscara suave de luminancia 0,5. /KA: esa y
 * /A. /Z: CA 0. */
static const caso casos[] = {
    {"B", FONDO "/A gs " CAJA "B", 0.5, 0.25, false, false, false},
    {"B*", FONDO "/A gs " CAJA "B*", 0.5, 0.25, false, false, false},
    {"b", FONDO "/A gs " ABIERTA "b", 0.5, 0.25, false, false, false},
    {"b*", FONDO "/A gs " ABIERTA "b*", 0.5, 0.25, false, false, false},
    {"Tr 2", FONDO "/A gs " PUNTO("2"), 0.5, 0.25, false, false, false},
    {"Tr 6", FONDO "/A gs " PUNTO("6"), 0.5, 0.25, false, false, false},
    {"la misma opacidad", FONDO "/I gs " CAJA "B", 0.5, 0.5, false, false, false},
    {"Multiply", FONDO "/M gs " CAJA "B", 1.0, 1.0, true, false, false},
    {"Multiply y opacidad", FONDO "/MA gs " CAJA "b*", 0.5, 0.25, true, false, false},
    {"Tr 2 en Multiply", FONDO "/MA gs " PUNTO("2"), 0.5, 0.25, true, false, false},
    {"máscara suave", FONDO "/K gs " CAJA "B", 0.5, 0.5, false, false, false},
    {"máscara suave y opacidad", FONDO "/KA gs " CAJA "B*", 0.25, 0.125, false, false, false},
    {"Tr 2 con máscara suave", FONDO "/KA gs " PUNTO("2"), 0.25, 0.125, false, false, false},
    {"AIS", FONDO "/F gs " CAJA "B", 0.5, 0.25, false, false, true},
    {"AIS y Multiply", FONDO "/F gs /M gs " PUNTO("2"), 0.5, 0.25, true, false, true},
    {"trazo opaco", FONDO CAJA "B", 1.0, 1.0, false, false, false},
    {"trazo con CA 0", FONDO "/Z gs " CAJA "B", 0.5, 0.0, false, true, false},
    {"trazo en Separation /None", FONDO "/A gs /S CS 1 SCN " CAJA "B", 0.5, 0.0, false, true, false},
    {"Tr 2 con el trazo en Separation /None", FONDO "/A gs /S CS 1 SCN " PUNTO("2"), 0.5, 0.0, false, true, false},
    {"con recorte", FONDO "q 22 0 40 100 re W n /A gs " CAJA "B Q", 0.5, 0.25, false, false, false},
    {"con recorte curvo", FONDO "q 50 -40 m 150 -40 150 140 50 140 c -50 140 -50 -40 50 -40 c W n /A gs " CAJA "B Q", 0.5, 0.25,
     false, false, false},
    {"patrón en el trazo", FONDO "/A gs /Pattern CS /P SCN " CAJA "B", 0.5, 0.25, false, false, false},
    {"patrón en el relleno", FONDO "/A gs /Pattern cs /Q scn " CAJA "B", 0.5, 0.25, false, false, false},
    {"formulario", FONDO "/Fa Do", 0.5, 0.25, false, false, false},
    {"grupo aislado", FONDO "/Ga Do", 0.5, 0.25, false, false, false},
    {"grupo a media opacidad", FONDO "/I gs /Ga Do", 0.25, 0.125, false, false, false},
    {"grupo no aislado en Multiply", FONDO "/Gm Do", 0.5, 0.25, true, false, false},
    {"grupo knockout", FONDO "/Gk Do", 0.5, 0.25, false, false, false},
    {"grupo knockout no aislado", FONDO "/Gn Do", 0.5, 0.25, true, false, false},
    {"grupo knockout con Tr 2", FONDO "/Gt Do", 0.5, 0.25, false, false, false},
    {"Type3", FONDO "/A gs BT /T 1 Tf (a) Tj ET", 0.5, 0.25, false, false, false},
};
enum { NCASOS = sizeof(casos) / sizeof(casos[0]), OBJ = 3 + 2 * NCASOS };

static const char RECURSOS[] =
    "/Font << /H << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> /T %d 0 R >>"
    " /ExtGState << /A << /ca 0.5 /CA 0.25 >> /I << /ca 0.5 /CA 0.5 >> /M << /BM /Multiply >>"
    " /MA << /BM /Multiply /ca 0.5 /CA 0.25 >> /K << /SMask << /S /Luminosity /G %d 0 R >> >>"
    " /KA << /ca 0.5 /CA 0.25 /SMask << /S /Luminosity /G %d 0 R >> >> /Z << /ca 0.5 /CA 0 >> /N << /ca 1 /CA 1 >>"
    " /F << /AIS true /ca 0.5 /CA 0.25 >> >> /ColorSpace << /S [/Separation /None /DeviceGray << /FunctionType 2 /Domain [0 1] /C0 [1] /C1 [0] /N 1 >>] >>"
    " /Pattern << /P %d 0 R /Q %d 0 R >>";

/* Los formularios heredan los colores y el grosor de la página. */
#define COLORES "0.1 0.3 0.9 rg 0.5 1 0.25 RG 20 w "
/* Lo que el objeto de un grupo knockout tapa: el grupo no deja verlo. */
#define TAPADO "1 0 0 rg 0 0 1 RG 20 w 30 30 40 40 re B "

static void objetos(pdf *p, const char *recursos) {
    const char *mascara = "0.5 g 0 0 100 100 re f", *glifo = "100 0 d0 " CAJA "B";
    const char *p_trazo = "0.5 1 0.25 rg 0 0 100 100 re f", *p_relleno = "0.1 0.3 0.9 rg 0 0 100 100 re f";
    static const char *const formas[][2] = {
        {"", COLORES "/A gs " CAJA "B"},
        {"/Group << /S /Transparency /I true >>", COLORES "/A gs " CAJA "B"},
        {"/Group << /S /Transparency >>", COLORES "/MA gs " CAJA "B"},
        {"/Group << /S /Transparency /I true /K true >>", TAPADO COLORES "/A gs " CAJA "B"},
        {"/Group << /S /Transparency /K true >>", TAPADO COLORES "/MA gs " CAJA "b*"},
        {"/Group << /S /Transparency /I true /K true >>", TAPADO COLORES "/A gs " PUNTO("2")},
    };
    pdf_flujo(p, mascara, strlen(mascara), "/Type /XObject /Subtype /Form /BBox [0 0 100 100]"
                                           " /Group << /S /Transparency /CS /DeviceGray >>");
    pdf_flujo(p, p_trazo, strlen(p_trazo), "/PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 100 100] /XStep 100"
                                           " /YStep 100 /Resources << >>");
    pdf_flujo(p, p_relleno, strlen(p_relleno), "/PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 100 100] /XStep 100"
                                               " /YStep 100 /Resources << >>");
    pdf_objeto(p, "<< /Type /Font /Subtype /Type3 /FontBBox [0 0 100 100] /FontMatrix [1 0 0 1 0 0] /FirstChar 97 /LastChar 97"
                  " /Widths [100] /Encoding << /Differences [97 /a] >> /CharProcs << /a %d 0 R >> /Resources << >> >>", OBJ + 4);
    pdf_flujo(p, glifo, strlen(glifo), "%s", "");
    for (size_t i = 0; i < sizeof(formas) / sizeof(formas[0]); i++) {
        pdf_flujo(p, formas[i][1], strlen(formas[i][1]), "/Type /XObject /Subtype /Form /BBox [0 0 100 100] %s"
                  " /Resources << %s >>", formas[i][0], recursos);
    }
}

/* El flujo que va delante del contenido de cada página: comentarios. Con largo, más de 16 MiB, para que la página se lea por
 * trozos y se pinte por bandas. */
static void delante(pdf *p, bool largo) {
    texto c = {0};
    for (int k = 0; k < (largo ? 70000 : 1); k++) poner(&c, "%% %0250d\n", k);
    texto z = zlib_sin_comprimir(c.b, c.n);
    pdf_flujo(p, z.b, z.n, "/Filter /FlateDecode");
    free(z.b);
    free(c.b);
}

/* Los casos, uno por página. */
static pdf documento(bool largo) {
    pdf p = {0};
    texto r = {0};
    poner(&r, RECURSOS, OBJ + 3, OBJ, OBJ, OBJ + 1, OBJ + 2);
    pdf_arbol(&p, NCASOS, 3, 2);
    for (int i = 0; i < NCASOS; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents [%d 0 R %d 0 R] /Resources << %s /XObject <<"
                       " /Fa %d 0 R /Ga %d 0 R /Gm %d 0 R /Gk %d 0 R /Gn %d 0 R /Gt %d 0 R >> >> >>",
                   OBJ + 11, 4 + 2 * i, r.b, OBJ + 5, OBJ + 6, OBJ + 7, OBJ + 8, OBJ + 9, OBJ + 10);
        texto z = zlib_sin_comprimir(casos[i].contenido, strlen(casos[i].contenido));
        pdf_flujo(&p, z.b, z.n, "/Filter /FlateDecode");
        free(z.b);
    }
    objetos(&p, r.b);
    delante(&p, largo);
    pdf_acabar(&p);
    free(r.b);
    return p;
}

static void mirar(const uint8_t *px, int e, const caso *c, const char *que, int x, int y, color s) {
    const uint8_t *v = px + ((size_t)((LADO - y) * e) * (size_t)(LADO * e) + (size_t)(x * e)) * 4u;
    const double d = fmax(fabs(v[0] / 255.0 - s.r), fmax(fabs(v[1] / 255.0 - s.v), fabs(v[2] / 255.0 - s.a)));
    COMPROBAR(d <= 2.01 / 255.0, "%s a %d px, %s: (%d, %d, %d), se esperaba (%.0f, %.0f, %.0f)", c->nombre, LADO * e, que, v[0],
              v[1], v[2], 255 * s.r, 255 * s.v, 255 * s.a);
}

/* Las cuatro ventanas de medio lado, a la escala de la página px, salen como en ella. */
static void probar_ventanas(bp_doc *d, int pagina, const uint8_t *px) {
    enum { M = LADO / 2 };
    static uint8_t parte[M * M * 4];
    for (int k = 0; k < 4; k++) {
        const int cx = k & 1, cy = k >> 1;
        bp_render_opts o;
        memset(&o, 0, sizeof(o));
        o.num_threads = 2;
        o.use_viewport = 1;
        o.vx0 = cx * 0.5;
        o.vy0 = cy * 0.5;
        o.vx1 = o.vx0 + 0.5;
        o.vy1 = o.vy0 + 0.5;
        COMPROBAR(bp_render_page(d, pagina, M, M, &o, parte) == 0, "%s: la ventana %d", casos[pagina].nombre, k);
        int peor = 0;
        for (int y = 0; y < M; y++) {
            for (int x = 0; x < M * 4; x++) {
                const int dif = abs(parte[y * M * 4 + x] - px[(y + cy * M) * LADO * 4 + cx * M * 4 + x]);
                if (dif > peor) peor = dif;
            }
        }
        COMPROBAR(peor <= 1, "%s: la ventana %d difiere de la página en %d", casos[pagina].nombre, k, peor);
    }
}

static void probar_casos(bool largo) {
    pdf doc = documento(largo);
    bp_doc *d = pdf_abrir(&doc);
    for (int e = 1; e <= 8; e += 7) {
        uint8_t *px = (uint8_t *)malloc((size_t)(LADO * e) * (size_t)(LADO * e) * 4u);
        if (!px) exit(2);
        for (int i = 0; i < NCASOS; i += largo ? SEGUN_SANEADOR(1, 1, 5) : 1) { /* con TSan, uno de cada cinco: cada dibujo lee 16 MiB */
            const caso *c = &casos[i];
            dibujar_igual(d, i, LADO * e, px);
            const color relleno = sobre(B, F, c->f, c->mult), trazo = sobre(B, S, c->s, c->mult);
            const color encima = sobre(B, S, 1.0, c->mult), ais = sobre(relleno, encima, c->s, false);
            mirar(px, e, c, "solape", 36, 50, c->tapado ? relleno : c->ais ? ais : trazo);
            mirar(px, e, c, "interior", 50, 50, relleno);
            mirar(px, e, c, "borde", 24, 50, trazo);
            mirar(px, e, c, "fondo", 10, 50, B);
            if (e == 1 && !largo) probar_ventanas(d, i, px);
        }
        free(px);
    }
    bp_close(d);
    pdf_liberar(&doc);
}

/* Lo que el motor deja sin pintar hasta que un operador lo necesita, y dónde: la lista de dibujo del lienzo (rellenos y
 * texto; con hilos y desde 512 x 512 px), el lote de trazos rectos, el de recortes, la racha de puntos y la de piezas y,
 * con contenido grande, las bandas. K se calcula sobre lo que hay debajo, así que todo tiene que estar ya pintado. Cada
 * página, igual que con un CIERRE delante del objeto, que no pinta nada y obliga a pintarlo. */
#define CIERRE "/V Do n BT /H 1 Tf () Tj ET "
#define DIEZ(x) x x x x x x x x x x
static const struct {
    const char *nombre, *contenido;
} pendientes[] = {
    {"un relleno", "1 0 0 rg 25 40 30 25 re f "},
    {"un relleno curvo", "1 0 0 rg 25 40 m 45 40 60 50 40 65 c h f "},
    {"texto", "1 0 0 rg BT /H 30 Tf 25 40 Td (MMMM) Tj ET "},
    {"trazos rectos", "1 0 0 RG 0.4 w " DIEZ("20 45 m 60 52 l S 20 50 m 60 47 l S 36 20 m 37 80 l S ")},
    {"un recorte y sus rellenos", "q 10 10 m 95 12 l 80 90 l 12 85 l h W n 1 0 0 rg 25 40 m 60 42 l 50 65 l h f "
                                  "20 20 m 90 30 l 60 80 l h W n 0 1 1 rg 25 45 m 60 47 l 50 60 l h f "},
    {"puntos", "1 J 1 0 0 RG 0.1 w " DIEZ("36 50 m 36 50 l S 36.05 50.05 m 36.05 50.05 l S 26 50 m 26 50 l S ")},
    {"piezas", "1 0 0 rg " DIEZ("36 50 0.1 0.1 re f 36.05 50 0.1 0.1 re f 26 50 0.1 0.1 re f 50 50 0.1 0.1 re f ")},
};
static const char *const encima[] = {CAJA "B ", CAJA "B* ", ABIERTA "b ", ABIERTA "b* ", PUNTO("2"), PUNTO("6")};
enum { NPEND = sizeof(pendientes) / sizeof(pendientes[0]), NENC = sizeof(encima) / sizeof(encima[0]) };

static void probar_pendientes(bool largo) {
    enum { N = 2 * NPEND * NENC, L = 8 * LADO };
    pdf p = {0};
    texto c = {0};
    pdf_arbol(&p, N, 6, 2);
    pdf_objeto(&p, "<< /Font << /H << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> >> /XObject << /V 4 0 R >>"
                   " /ExtGState << /A << /ca 0.5 /CA 0.5 >> /MA << /BM /Multiply /ca 0.5 /CA 0.25 >> >> >>");
    pdf_flujo(&p, " ", 1, "/Type /XObject /Subtype /Form /BBox [0 0 1 1] /Resources << >>");
    delante(&p, largo);
    for (int i = 0; i < N; i++) {
        const int k = i / 2;
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents [5 0 R %d 0 R] /Resources 3 0 R >>",
                   7 + 2 * i);
        c.n = 0;
        poner(&c, "%s%s%s0 J 0.1 0.3 0.9 rg 0.5 1 0.25 RG 20 w %s gs %s", FONDO, pendientes[k / NENC].contenido,
              i & 1 ? CIERRE : "", k % 2 ? "/A" : "/MA", encima[k % NENC]);
        pdf_contenido(&p, c.b);
    }
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    uint8_t *px[2];
    for (int k = 0; k < 2; k++) {
        if (!(px[k] = (uint8_t *)malloc((size_t)L * L * 4u))) exit(2);
    }
    for (int i = 0; i < N; i += 2 * SEGUN_SANEADOR(1, 1, 5)) { /* con TSan, uno de cada cinco pares: salen todos los de pendientes y todos los de encima */
        for (int k = 0; k < 2; k++) dibujar_igual(d, i + k, L, px[k]);
        COMPROBAR(memcmp(px[0], px[1], (size_t)L * L * 4u) == 0, "%s sin pintar y encima %s: distinto de ya pintado%s",
                  pendientes[i / 2 / NENC].nombre, encima[i / 2 % NENC], largo ? ", con contenido grande" : "");
    }
    for (int k = 0; k < 2; k++) free(px[k]);
    bp_close(d);
    pdf_liberar(&p);
    free(c.b);
}

/* Página 0: objetos del tamaño de la página que casi acaban el presupuesto, el formulario T (relleno y trazo, a la
 * mitad para que vaya por su textura) y una rejilla de objetos pequeños en cuyo medio se acaba. Página 1: solo T. */
enum { CAROS = 6080 };

static pdf pdf_presupuesto(void) {
    pdf p = {0};
    texto c = {0};
    poner(&c, FONDO "/A gs ");
    for (int i = 0; i < CAROS; i++) poner(&c, "0 0 100 100 re B ");
    poner(&c, "/N gs " FONDO "q 0.2 0 0 0.2 80 0 cm /T Do Q /A gs 2 w ");
    for (int i = 0; i < 90; i++) poner(&c, "%d %d 4 4 re B ", 3 + i % 10 * 10, 93 - i / 10 * 10);
    pdf_arbol(&p, 2, 3, 2);
    for (int i = 0; i < 2; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R /Resources << /XObject <<"
                       " /T 7 0 R >> /ExtGState << /A << /ca 0.5 /CA 0.25 >> /N << /ca 1 /CA 1 >> >> >> >>", 4 + 2 * i);
        pdf_contenido(&p, i == 0 ? c.b : FONDO "q 0.2 0 0 0.2 80 0 cm /T Do Q");
    }
    const char *t = COLORES "/A gs " CAJA "B";
    pdf_flujo(&p, t, strlen(t), "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << /ExtGState <<"
                                " /A << /ca 0.5 /CA 0.25 >> >> >>");
    free(c.b);
    pdf_acabar(&p);
    return p;
}

static void probar_presupuesto(void) {
    static uint8_t sola[2][LADO * LADO * 4], a[LADO * LADO * 4];
    static const caso primero = {"presupuesto", "", 0.5, 0.25, false, false, false};
    pdf doc = pdf_presupuesto();
    for (int p = 0; p < 2; p++) {
        bp_doc *d = pdf_abrir(&doc);
        dibujar_igual(d, p, LADO, sola[p]);
        bp_close(d);
    }
    /* En la esquina de cada objeto se solapan relleno y trazo: el primero, bien; el último, ya sin presupuesto. */
    mirar(sola[0], 1, &primero, "primer objeto", 3, 97, sobre(B, S, 0.25, false));
    mirar(sola[0], 1, &primero, "último objeto", 93, 17, sobre(sobre(B, F, 0.5, false), S, 0.25, false));
    for (int primera = 0; primera < SEGUN_SANEADOR(2, 2, 0); primera++) { /* con TSan no: es con un solo hilo */
        bp_doc *d = pdf_abrir(&doc);
        for (int i = 0; i < 4; i++) {
            const int p = (primera + i) % 2;
            dibujar(d, p, LADO, LADO, 1, a);
            COMPROBAR(memcmp(a, sola[p], sizeof(a)) == 0, "presupuesto: página %d, distinta en el dibujo %d", p, i + 1);
        }
        bp_close(d);
    }
    pdf_liberar(&doc);
}

/* Muchos formularios con relleno y trazo, sueltos y unos dentro de otros, en páginas que solo los colocan: /C gasta casi todo
 * el presupuesto, que se acaba en medio de los demás. Dónde, no depende de los hilos (con varios, los formularios van a la
 * lista del lienzo, que retiene texturas), ni de lo que las páginas anteriores hayan dejado en la caché. */
static void probar_formularios(void) {
    enum { L = 520, SUELTOS = 560, DENTRO = 40, PAGINAS = SEGUN_SANEADOR(2, 2, 1), PRIMERO = 3 + 2 * PAGINAS, COLOCADOS = 1400 };
    static const int hilos[] = {1, 2, 8, 3, 8};
    static uint8_t sola[PAGINAS][L * L * 4], px[L * L * 4];
    pdf p = {0};
    texto c = {0}, r = {0};
    unsigned azar = 7;
#define AZAR(n) ((int)((azar = azar * 1664525u + 1013904223u) >> 8) % (n))
    poner(&r, "/XObject << /C %d 0 R", PRIMERO);
    for (int i = 0; i < SUELTOS + DENTRO; i++) poner(&r, " /F%d %d 0 R", i, PRIMERO + 1 + i);
    poner(&r, " >>");
    pdf_arbol(&p, PAGINAS, 3, 2);
    for (int i = 0; i < PAGINAS; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R /Resources << %s >> >>", 4 + 2 * i, r.b);
        c.n = 0;
        poner(&c, "%s/C Do ", i == 1 ? "0.8 0.6 0.4 rg 0 0 100 100 re f " : "");
        for (int k = 0; k < COLOCADOS; k++) {
            const int x = AZAR(85), y = AZAR(85);
            poner(&c, "q 0.15 0 0 0.15 %d %d cm /F%d Do Q ", x, y, AZAR(SUELTOS + DENTRO));
        }
        pdf_contenido(&p, c.b);
    }
    for (int i = 0; i < 1 + SUELTOS + DENTRO; i++) {
        c.n = r.n = 0;
        if (i > SUELTOS) {
            for (int k = 0; k < 4; k++) {
                const int x = AZAR(50), y = AZAR(50), n = AZAR(SUELTOS);
                poner(&c, "q 0.5 0 0 0.5 %d %d cm /F%d Do Q ", x, y, k);
                poner(&r, "%s/F%d %d 0 R", k ? " " : "/XObject << ", k, PRIMERO + 1 + n);
            }
            poner(&r, " >>");
        } else {
            poner(&r, "/ExtGState << /A << /ca 0.5 /CA 0.25 >> >>");
            const int x = AZAR(50), y = AZAR(50);
            if (i > 0) poner(&c, COLORES "/A gs %d %d 40 40 re B ", x, y);
            for (int k = 0; k < 215 && i == 0; k++) poner(&c, "%s", k ? "0 0 m 100 100 l B " : COLORES "/A gs 1 w ");
        }
        pdf_flujo(&p, c.b, c.n, "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << %s >>", r.b);
    }
#undef AZAR
    pdf_acabar(&p);
    bp_doc *usado = pdf_abrir(&p);
    for (int i = 0; i < 2 * PAGINAS; i++) {
        for (int k = 0; k < (int)(sizeof(hilos) / sizeof(hilos[0])); k += SEGUN_SANEADOR(1, 1, 2)) { /* con TSan, 1, 8 y 8 */
            bp_doc *d = i < PAGINAS ? pdf_abrir(&p) : usado;
            const bool primera = i < PAGINAS && k == 0;
            dibujar(d, i % PAGINAS, L, L, hilos[k], primera ? sola[i] : px);
            if (i < PAGINAS) bp_close(d);
            COMPROBAR(primera || memcmp(px, sola[i % PAGINAS], sizeof(px)) == 0, "formularios: página %d con %d hilos y el documento %s, distinta",
                      i % PAGINAS, hilos[k], i < PAGINAS ? "nuevo" : "usado");
        }
    }
    bp_close(usado);
    pdf_liberar(&p);
    free(c.b);
    free(r.b);
}

/* Un grupo knockout con /ca y /CA distintos y una máscara suave en la que se pinta otro grupo knockout: cada cadena de un TJ se
 * compone aparte, y después de cada máscara hay que seguir en el grupo de fuera. Igual que con un Tj por cadena. */
static void probar_anidado(void) {
    enum { L = 4 * LADO };
    static uint8_t px[2][L * L * 4];
    static const char *const grupo[2] = {
        COLORES "2 w /X gs BT /H 60 Tf 2 Tr 5 30 Td [(l) 0 (l) 0 (l) 0 (l)] TJ ET",
        COLORES "2 w /X gs BT /H 60 Tf 2 Tr 5 30 Td (l) Tj (l) Tj (l) Tj (l) Tj ET",
    };
    static const char *const dentro = "0.5 g 0 0 100 100 re f 0.75 g 20 0 60 100 re f", *const mascara = "/D Do";
    pdf p = {0};
    pdf_arbol(&p, 2, 3, 2);
    for (int i = 0; i < 2; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R /Resources << /XObject <<"
                       " /G %d 0 R >> >> >>", 4 + 2 * i, 7 + i);
        pdf_contenido(&p, "0.8 0.6 0.4 rg 0 0 100 100 re f /G Do");
    }
    for (int i = 0; i < 2; i++) {
        pdf_flujo(&p, grupo[i], strlen(grupo[i]), "/Type /XObject /Subtype /Form /BBox [0 0 100 100]"
                  " /Group << /S /Transparency /I true /K true >> /Resources << /Font << /H << /Type /Font /Subtype /Type1"
                  " /BaseFont /Helvetica >> >> /ExtGState << /X << /ca 0.5 /CA 0.25 /SMask << /S /Luminosity /G 9 0 R >> >> >> >>");
    }
    pdf_flujo(&p, mascara, strlen(mascara), "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Group << /S /Transparency"
                                            " /CS /DeviceGray >> /Resources << /XObject << /D 10 0 R >> >>");
    pdf_flujo(&p, dentro, strlen(dentro), "/Type /XObject /Subtype /Form /BBox [0 0 100 100]"
                                          " /Group << /S /Transparency /I true /K true >> /Resources << >>");
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    for (int i = 0; i < 2; i++) dibujar_igual(d, i, L, px[i]);
    COMPROBAR(memcmp(px[0], px[1], sizeof(px[0])) == 0, "knockout dentro de la máscara suave: %s", "TJ distinto de varios Tj");
    bp_close(d);
    pdf_liberar(&p);
}

int main(void) {
    probar_casos(false);
    probar_casos(true);
    probar_pendientes(false);
    probar_pendientes(true);
    probar_presupuesto();
    probar_formularios();
    probar_anidado();
    return resultado("relleno_trazo");
}
