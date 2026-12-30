/* SPDX-License-Identifier: AGPL-3.0-only */
/* Recortes y rellenos con patrón más finos que un píxel (Kripta Studios; bp_rs_barrer_fino). Un recorte de muchas rayas de un cuarto de
 * píxel no dejaba pintar nada, y un mosaico en ellas, tampoco. Lo que se pinta dentro y lo cubre entero tiene que verse como las rayas
 * rellenas (ISO 32000-1, 8.5.4) donde la máscara no pinta nada; donde pinta, cada píxel sigue entero o nada, como los bordes de lo que mide
 * más de un píxel: así dos piezas que se tocan no dejan junta. Igual con cualquier número de hilos, por ventanas, repetida y con cada nivel
 * de instrucciones. */
#include "prueba.h"

enum { LADO = 400, N = 45 };
static uint8_t una[LADO * LADO * 4], otra[LADO * LADO * 4];

typedef enum { VERTICALES, HORIZONTALES, CURVAS, MARCOS, GORDAS, JUSTAS, MEZCLA, CRUCES, FILOS, UNAS, MUCHAS, FORMAS } forma;
static const char *const nombre[FORMAS] = {"verticales", "horizontales", "curvas", "marcos", "gordas", "justas", "mezcla", "cruces", "filos", "unas", "muchas"};

static void trayecto(texto *t, forma f) {
    for (int i = 0; i < N; i++) {
        const double x = 20.01 + 8.03 * i;
        if (f == VERTICALES || (f == MEZCLA && i % 2)) poner(t, "%.2f 20 .25 360 re ", x);
        else if (f == HORIZONTALES) poner(t, "20 %.2f 360 .25 re ", x);
        else if (f == MARCOS) poner(t, "%.2f 20 5 360 re %.2f 20.3 4.4 359.4 re ", x, x + .3);
        else if (f == MUCHAS) for (int k = 0; k < 5; k++) poner(t, "%.2f 20 .25 360 re ", x + 1.6 * k); /* más de las que llevan cobertura */
        else if (f == UNAS) poner(t, "%.2f 20 1 360 re ", x);
        else if (f == FILOS && i % 9 == 0) poner(t, "20 %d.15 360 .12 re ", 40 + 7 * i); /* entre dos subfilas de la máscara: no deja nada vivo */
        else if (f == FILOS) continue;
        else if (f == JUSTAS) poner(t, "%.2f 20.4 1.2 359.3 re ", x);
        else if (f == CRUCES) poner(t, i % 2 ? "%.2f 20 .25 360 re " : "%.2f 100.2 3.3 60.4 re 20 %.2f 360 .25 re ", x, 200.3 + 3.7 * i);
        else if (f == GORDAS || f == MEZCLA) poner(t, "%.2f 20.4 3.3 359.3 re ", x);
        else for (int k = 0; k < 3; k++)
            poner(t, "%.2f 20 m %.2f 140 %.2f 260 %.2f 380 c %.2f 380 l %.2f 260 %.2f 140 %.2f 20 c h ", x + 1.3 * k, x + 1.3 * k + 9, x + 1.3 * k - 9,
                  x + 1.3 * k, x + 1.3 * k + .25, x + 1.3 * k - 8.75, x + 1.3 * k + 9.25, x + 1.3 * k + .25);
    }
}

/* La página: antes, el trayecto y lo que se hace con él. */
static void dibuja(forma f, const char *antes, const char *despues, uint8_t *px) {
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /Pattern << /P 5 0 R /S << /PatternType 2 "
                   "/Shading 6 0 R >> >> /Shading << /S 6 0 R >> /XObject << /F 7 0 R >> >> >>", LADO, LADO);
    texto t = {0};
    poner(&t, "%s ", antes);
    trayecto(&t, f);
    poner(&t, "%s", despues);
    pdf_contenido(&p, t.b);
    free(t.b);
    static const char celda[] = "0 0 8 8 re f", forma_[] = "0 0 400 400 re f";
    pdf_flujo(&p, celda, sizeof celda - 1, "/PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 8 8] /XStep 8 /YStep 8 /Resources << >>");
    pdf_objeto(&p, "<< /ShadingType 2 /ColorSpace /DeviceGray /Coords [0 0 400 0] /Extend [true true] /Function << /FunctionType 2 /Domain [0 1] "
                   "/C0 [0] /C1 [0] /N 1 >> >>");
    pdf_flujo(&p, forma_, sizeof forma_ - 1, "/Type /XObject /Subtype /Form /BBox [0 0 400 400]");
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar_igual(d, 0, LADO, px);
    for (int hilos = 2; hilos <= 4; hilos *= 2) {
        static uint8_t mas[sizeof(una)];
        dibujar(d, 0, LADO, LADO, hilos, mas);
        COMPROBAR(memcmp(px, mas, sizeof(mas)) == 0, "%s: distinta con %d hilos", nombre[f], hilos);
    }
    if (f != CURVAS) comprobar_ventanas(d, 0, LADO, 37);
    bp_render_opts toda; /* la ventana que es la página entera, también */
    memset(&toda, 0, sizeof(toda));
    toda.num_threads = toda.use_viewport = 1;
    toda.vx1 = toda.vy1 = 1.0;
    static uint8_t entera[sizeof(una)];
    COMPROBAR(bp_render_page(d, 0, LADO, LADO, &toda, entera) == 0 && memcmp(px, entera, sizeof(entera)) == 0, "%s: la ventana entera no es la página", nombre[f]);
    for (int k = 0; k < 9; k++) { /* y por columnas: cada una de 1/8 o de 1/10 de la página */
        static uint8_t trozo[LADO * LADO * 4];
        const int ancho = k < 5 ? 50 : 40, x0 = ancho * (k < 5 ? k : k - 1);
        bp_render_opts o;
        memset(&o, 0, sizeof(o));
        o.num_threads = 1 + k % 3;
        o.use_viewport = 1;
        o.vx0 = (double)x0 / LADO;
        o.vx1 = (double)(x0 + ancho) / LADO;
        o.vy1 = 1.0;
        COMPROBAR(bp_render_page(d, 0, ancho, LADO, &o, trozo) == 0, "%s: ventana %d", nombre[f], k);
        int malas = 0;
        const int tol = f == CURVAS ? 1 : 0; /* mover el origen redondea los bordes oblicuos de otra forma, también al rellenarlos */
        for (int y = 0; y < LADO; y++)
            for (int i = 0; i < 4 * ancho; i++) malas += abs(trozo[4 * y * ancho + i] - px[4 * (y * LADO + x0) + i]) > tol;
        COMPROBAR(malas == 0, "%s, %.12s: la columna %d no es la de la página en %d bytes", nombre[f], despues, x0, malas);
    }
    bp_close(d);
    pdf_liberar(&p);
}

/* La página a ese lado, en n x n ventanas de 1, 2, 4 y 8 hilos, cada una con el documento recién abierto. */
static void en_partes(pdf *p, int lado, int n, const char *que) {
    const int c = lado / n;
    uint8_t *px = (uint8_t *)malloc((size_t)lado * (size_t)lado * 4u), *trozo = (uint8_t *)malloc((size_t)c * (size_t)c * 4u);
    if (!px || !trozo) exit(2);
    bp_doc *d = pdf_abrir(p);
    dibujar(d, 0, lado, lado, 1, px);
    bp_close(d);
    int malas = 0;
    for (int k = 0; k < 4 * n * n; k++) {
        const int x0 = k / 4 % n * c, y0 = k / 4 / n * c;
        bp_render_opts o;
        memset(&o, 0, sizeof(o));
        o.num_threads = 1 << k % 4;
        o.use_viewport = 1;
        o.vx0 = (double)x0 / lado;
        o.vx1 = (double)(x0 + c) / lado;
        o.vy0 = (double)y0 / lado;
        o.vy1 = (double)(y0 + c) / lado;
        d = pdf_abrir(p);
        COMPROBAR(bp_render_page(d, 0, c, c, &o, trozo) == 0, "%.20s: ventana %d", que, k);
        bp_close(d);
        for (int y = 0; y < c; y++) malas += memcmp(trozo + (size_t)y * (size_t)c * 4u, px + ((size_t)(y0 + y) * (size_t)lado + (size_t)x0) * 4u, (size_t)c * 4u) != 0;
    }
    COMPROBAR(malas == 0, "%.20s a %d: %d filas de las ventanas no son las de la página", que, lado, malas);
    free(px);
    free(trozo);
}

/* Lo que no pinta la página directamente, y un recorte de varias cajas del que una ventana no ve ninguna: en cada una, lo de la página. */
static void aparte(void) {
    static const char *const pagina[] = {
        "/F Do", "/G Do", ".9 .95 1 rg 0 0 400 400 re f 0 0 0 rg /Pattern cs /C scn 0 0 400 400 re f",
        "0 0 0 rg q 320.78 336.336 18 12 re 364.554 368.616 1 12 re W* n /H Do Q", "0 0 0 rg q 6.4 5.3 .4 24 re 24.2 9.1 18 12 re W n /H Do /S sh Q",
    };
    texto t = {0};
    for (int i = 0; i < 400; i++) poner(&t, "%.4f %.4f 172.655 .2 re ", 28.8468 + .013 * i, 36.0755 + .3333 * i);
    poner(&t, "W n 0 0 400 400 re f");
    for (size_t k = 0; k < sizeof pagina / sizeof *pagina; k++) {
        pdf p = {0};
        pdf_arbol(&p, 1, 3, 1);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /Pattern << /C 5 0 R >> "
                       "/Shading << /S 8 0 R >> /XObject << /F 6 0 R /G 7 0 R /H 9 0 R >> >> >>", LADO, LADO);
        pdf_contenido(&p, pagina[k]);
        pdf_flujo(&p, t.b, strlen(t.b), "/PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 150 150] /XStep 150 /YStep 150 /Matrix [2 0 0 2 0 0] /Resources << >>");
        pdf_flujo(&p, t.b, strlen(t.b), "/Type /XObject /Subtype /Form /BBox [0 0 400 400]");
        pdf_flujo(&p, t.b, strlen(t.b), "/Type /XObject /Subtype /Form /BBox [0 0 400 400] /Group << /S /Transparency /I true >>");
        pdf_objeto(&p, "<< /ShadingType 2 /ColorSpace /DeviceGray /Coords [0 0 400 0] /Extend [true true] /Function << /FunctionType 2 /Domain [0 1] "
                       "/C0 [0] /C1 [1] /N 1 >> >>");
        pdf_flujo(&p, ".7 .1 .4 rg 60 40 280 300 re f", 30, "/Type /XObject /Subtype /Form /BBox [0 0 400 400]");
        pdf_acabar(&p);
        bp_doc *d = pdf_abrir(&p);
        dibujar_igual(d, 0, LADO, una);
        comprobar_ventanas(d, 0, LADO, 37);
        en_partes(&p, LADO, 4, pagina[k]);
        en_partes(&p, 3 * LADO, 2, pagina[k]);
        bp_close(d);
        pdf_liberar(&p);
    }
    free(t.b);
}

/* Cajas finas con el lado izquierdo a tres millonésimas de la mitad de dos dieciseisavos de píxel: el lote les suma 64 antes de redondear, y
 * con eso el float cae al otro lado. Una ventana tiene que llevarlas adonde la página. */
static void casi_empates(void) {
    static const char *const fin[] = {"W n 0 0 200 200 re f", "W* n 0 0 200 200 re f", "f"};
    for (size_t k = 0; k < sizeof fin / sizeof *fin; k++) {
        texto t = {0};
        for (int i = 0; i < 400; i++) poner(&t, "%d.031247 %d %s 5 re ", 2 + 2 * (i % 20), 5 + 8 * (i / 20), i % 5 ? ".218753" : "1.218753");
        poner(&t, "%s", fin[k]);
        pdf p = {0};
        pdf_arbol(&p, 1, 3, 1);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Contents 4 0 R /Resources << >> >>");
        pdf_contenido(&p, t.b);
        pdf_acabar(&p);
        en_partes(&p, 200, 2, fin[k]);
        en_partes(&p, 200, 5, fin[k]);
        pdf_liberar(&p);
        free(t.b);
    }
}

/* Un degradado cortado en tiras que se tocan, una de cada dos de un píxel de alto o de ancho, y repartidas entre tres recortes: por
 * dentro, el mismo degradado sin cortar. */
static void juntas(void) {
    for (int de_pie = 0; de_pie < 2; de_pie++) {
        texto t[2] = {{0}, {0}};
        poner(&t[0], "30.3 30.3 339.4 339.4 re W n /S sh");
        for (int g = 0; g < 3; g++) {
            poner(&t[1], "q ");
            for (int i = 0; i < 80; i++) {
                const double y = 30.3 + 8.37 * (i / 2) + (i % 2 ? 7.37 : 0), l = i % 2 ? 1.0 : 7.37;
                if (i % 3 != g) continue;
                if (de_pie) poner(&t[1], "%.2f 30.3 %.2f 339.4 re ", y, l);
                else poner(&t[1], "30.3 %.2f 339.4 %.2f re ", y, l);
            }
            poner(&t[1], "W n /S sh Q ");
        }
        for (int k = 0; k < 2; k++) {
            pdf p = {0};
            pdf_arbol(&p, 1, 3, 1);
            pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /Shading << /S 5 0 R >> >> >>", LADO, LADO);
            pdf_contenido(&p, t[k].b);
            pdf_objeto(&p, "<< /ShadingType 2 /ColorSpace /DeviceGray /Coords [0 0 400 0] /Extend [true true] /Function << /FunctionType 2 /Domain [0 1] "
                           "/C0 [.1] /C1 [.4] /N 1 >> >>");
            pdf_acabar(&p);
            bp_doc *d = pdf_abrir(&p);
            dibujar_igual(d, 0, LADO, k ? otra : una);
            if (k) comprobar_ventanas(d, 0, LADO, 37);
            bp_close(d);
            pdf_liberar(&p);
            free(t[k].b);
        }
        int malos = 0;
        for (int y = 40; y < 355; y++) for (int x = 40; x < 355; x++) malos += abs(una[4 * (y * LADO + x)] - otra[4 * (y * LADO + x)]) > 2;
        COMPROBAR(malos == 0, "tiras %s: %d píxeles dejan ver la junta", de_pie ? "de pie" : "tumbadas", malos);
    }
}

int main(void) {
    aparte();
    casi_empates();
    juntas();
    static const char *const dentro[] = {
        "W n 0 0 400 400 re f", "W n /S sh", "W n /F Do", "W n q 400 0 0 400 0 0 cm BI /W 1 /H 1 /CS /G /BPC 8 /F /AHx ID 00> EI Q", "W n 500 w 0 200 m 400 200 l S",
        "/Pattern cs /P scn f", "/Pattern cs /S scn f",
    };
    for (int f = 0; f < FORMAS; f++) {
        dibuja((forma)f, "", f == MARCOS ? "f*" : "f", una);
        for (size_t k = 0; k < sizeof dentro / sizeof *dentro; k++) {
            char orden[128];
            snprintf(orden, sizeof orden, "%s", dentro[k]);
            if (f == MARCOS) { /* con la regla par-impar */
                if (orden[0] == 'W') snprintf(orden, sizeof orden, "W*%s", dentro[k] + 1);
                else strcat(orden, "*");
            }
            dibuja((forma)f, "", orden, otra);
            if (f == MUCHAS) continue; /* van como sin cobertura: basta con que ventanas e hilos den lo mismo */
            long suma = 0, buena = 0, medios = 0, lejos = 0;
            for (int i = 0; i < LADO * LADO; i++) {
                const int a = 255 - otra[4 * i], b = 255 - una[4 * i], x = i % LADO, y = i / LADO;
                suma += a;
                buena += b;
                const bool gorda = f == GORDAS || f == JUSTAS || (f == MEZCLA && (int)((x - 18.01) / 8.03) % 2 == 0);
                if (gorda) medios += !strstr(orden, "/P ") && a != 0 && a != 255; /* el mosaico ya cortaba sus celdas con el filo de arriba y de abajo */
                else if (f != HORIZONTALES && f != CRUCES && f != FILOS && !(f == MARCOS && (y < 21 || y > 378))) lejos += abs(a - b) > 2 && !(f == UNAS && a == (b > 127 ? 255 : 0)); /* a lo alto, el recorte tiene más subfilas */
            }
            COMPROBAR(suma > buena * 9 / 10 && suma < buena * (f == JUSTAS ? 13 : 11) / 10, "%s, %s: tinta %ld, y rellena %ld", nombre[f], orden, suma, buena);
            COMPROBAR(lejos == 0, "%s, %s: %ld píxeles finos no son los del relleno", nombre[f], orden, lejos);
            COMPROBAR(medios == 0, "%s, %s: %ld píxeles a medias en lo grueso", nombre[f], orden, medios);
        }
    }
    return resultado("recorte_finos");
}
