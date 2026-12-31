/* SPDX-License-Identifier: AGPL-3.0-only */
/* /TK (ISO 32000-1, 9.3.8; Kripta Studios, src/fuentes/kripta_texto_junto.inc): las letras translúcidas de un BT...ET que se pisan se componen como
 * un grupo knockout no aislado. Contra colores calculados a mano, con cuadrados en píxeles enteros; contra ese grupo escrito en el PDF con una
 * letra por BT...ET; con la primera opaca, sin opacidad y con lo que despista a quien busca el ET; y donde no tiene que cambiar nada (/TK false, todo opaco, letras separadas, Type3, letras con un patrón), contra las
 * letras sueltas, byte a byte. Las que no se pisan no vacían la lista de la página. Todo, igual con 1, 2, 4 y 8 hilos, y por ventanas; y con más de 4 MiB de contenido, que con hilos leen otros
 * dos intérpretes, igual de 1 a 8, con cada orden que cabe encontrarse entre dos cadenas. Si falla una reserva la página lo dice o sale bien. */
#include "kripta_profile.h"
#include "bp_internal.h"
#include "cara.h"
#include "falla_memoria.h"

extern unsigned bp_ld_vaciados; /* kripta_lienzo.inc: veces que la lista de la página se pinta antes de acabar */

enum { LADO = 720 /* tres por punto, y bastante para que con hilos la página use su lista */, BYTES = LADO * LADO * 4, LETRAS = 6 };

static uint32_t semilla = 30122026u;
static uint32_t azar(uint32_t n) {
    semilla = semilla * 1664525u + 1013904223u;
    return (semilla >> 8) % n;
}

#define RECURSOS \
    "/Resources << /Font << /H 3 0 R /T 8 0 R /E 4 0 R >> /ExtGState << /F << /TK false >> /V << /TK true >> /A << /ca .5 /CA .5 >> /B << /ca .3 /CA .7 >>" \
    " /O << /ca 1 /CA 1 /BM /Normal >> /M << /BM /Multiply /ca .6 >> /N << /BM /Normal >> /C << /ca 0 /CA 0 >> /K << /CA .5 >> /Y << /ca 0 /CA 1 >> /W << /ca 1 /CA 0 >> /I << /AIS true /ca .5 >> /J << /AIS false >> /S << /SMask << /S /Luminosity /G 6 0 R >> >>" \
    " /Z << /SMask /None >> >> /Properties << /L %d 0 R >> /XObject << /X %d 0 R >> /Shading << /D 7 0 R >> /Pattern << /P 9 0 R >> >>"

static bool con_capa, con_zlib; /* /L es una capa apagada; los contenidos, con FlateDecode */

/* Una página por contenido; el formulario /X de cada una es un grupo knockout no aislado con el contenido que sigue, si no es NULL. */
static void documento(pdf *p, const char *const (*c)[2], int n) {
    memset(p, 0, sizeof *p);
    const int capa = 11 + 3 * n;
    if (con_capa) {
        pdf_objeto(p, "<< /Type /Catalog /Pages 2 0 R /OCProperties << /OCGs [%d 0 R] /D << /OFF [%d 0 R] >> >> >>", capa, capa);
        pdf_objeto(p, "<< /Type /Pages /Count 1 /Kids [10 0 R] >>");
    } else {
        pdf_arbol(p, n, 10, 3);
    }
    pdf_objeto(p, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica-Bold >>");
    pdf_objeto(p, "<< /Type /Font /Subtype /Type3 /FontBBox [0 0 1000 1000] /FontMatrix [.001 0 0 .001 0 0] /FirstChar 97 /LastChar 97"
                  " /Widths [1000] /Encoding << /Type /Encoding /Differences [97 /a] >> /CharProcs << /a 5 0 R >> /Resources << >> >>");
    pdf_contenido(p, "1000 0 0 0 1000 1000 d1 0 0 1000 1000 re f");
    pdf_flujo(p, "/D sh", 5, "/Type /XObject /Subtype /Form /BBox [0 0 240 240] /Group << /S /Transparency /CS /DeviceGray >>"
                             " /Resources << /Shading << /D 7 0 R >> >>");
    pdf_objeto(p, "<< /ShadingType 2 /ColorSpace /DeviceGray /Coords [0 0 240 0] /Extend [true true]"
                  " /Function << /FunctionType 2 /Domain [0 1] /N 1 /C0 [.2] /C1 [1] >> >>");
    pdf_objeto(p, "<< /Type /Font /Subtype /TrueType /BaseFont /Cuadrada /FirstChar 65 /LastChar 65 /Widths [1000]"
                  " /FontDescriptor << /Type /FontDescriptor /FontName /Cuadrada /Flags 32 /FontBBox [0 0 1000 1000] /ItalicAngle 0 /Ascent 1000"
                  " /Descent 0 /CapHeight 1000 /StemV 80 /FontFile2 %d 0 R >> /Encoding /WinAnsiEncoding >>", 10 + 3 * n);
    pdf_flujo(p, ".8 .2 .1 rg 0 0 5 5 re f", 24, "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 10 10] /XStep 10 /YStep 10 /Resources << >>");
    for (int i = 0; i < n; i++) {
        const int num = 10 + 3 * i;
        pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 240 240] /Contents %d 0 R " RECURSOS " >>", num + 1, capa, num + 2);
        if (con_zlib) {
            texto z = zlib_sin_comprimir(c[i][0], strlen(c[i][0]));
            pdf_flujo(p, z.b, z.n, "/Filter /FlateDecode");
            free(z.b);
        } else {
            pdf_contenido(p, c[i][0]);
        }
        const char *g = c[i][1] ? c[i][1] : "";
        pdf_flujo(p, g, strlen(g), "/Type /XObject /Subtype /Form /BBox [0 0 240 240] /Group << /S /Transparency /K true >> " RECURSOS, capa, num + 2);
    }
    static const int caja[1][4][2] = {{{0, 0}, {1000, 0}, {1000, 1000}, {0, 1000}}};
    texto cara = cara_con(caja, 1);
    pdf_flujo(p, cara.b, cara.n, "/Length1 %zu", cara.n);
    free(cara.b);
    pdf_objeto(p, "<< /Type /OCG /Name (L) >>");
    pdf_acabar(p);
}

/* Lo peor que se separan dos dibujos, en niveles. */
static int peor(const uint8_t *a, const uint8_t *b) {
    int m = 0;
    for (int i = 0; i < BYTES; i++) {
        const int d = abs(a[i] - b[i]);
        if (d > m) m = d;
    }
    return m;
}

/* La página, pedida por franjas: a un nivel como mucho, que es lo que un color a medio camino entre dos puede cambiar al redondearse. */
static void por_ventanas(const char *que, bp_doc *d, int pagina, const uint8_t *entera) {
    enum { ALTO = 144 };
    static uint8_t px[LADO * ALTO * 4];
    int m = 0;
    for (int y = 0; y < LADO; y += ALTO) {
        bp_render_opts o;
        memset(&o, 0, sizeof o);
        o.num_threads = 1;
        o.use_viewport = 1;
        o.vx1 = 1.0;
        o.vy0 = (double)y / LADO;
        o.vy1 = (double)(y + ALTO) / LADO;
        COMPROBAR(bp_render_page(d, pagina, LADO, ALTO, &o, px) == 0, "%s, página %d: no dibuja la ventana %d", que, pagina + 1, y);
        for (int i = 0; i < LADO * ALTO * 4; i++) {
            const int k = abs(px[i] - entera[y * LADO * 4 + i]);
            if (k > m) m = k;
        }
    }
    COMPROBAR(m <= 1, "%s, página %d: %d niveles por ventanas", que, pagina + 1, m);
}

/* Las dos páginas de cada pareja, a no más de tol niveles; la primera, igual con más hilos y por ventanas. */
static void parejas(const char *que, const char *const (*c)[2], int n, int tol) {
    static uint8_t a[BYTES], b[BYTES], h[BYTES];
    pdf p;
    documento(&p, c, 2 * n);
    bp_doc *d = pdf_abrir(&p);
    COMPROBAR(d != NULL, "%s: no se abre", que);
    for (int i = 0; d && i < n; i++) {
        dibujar(d, 2 * i, LADO, LADO, 1, a);
        dibujar(d, 2 * i + 1, LADO, LADO, 1, b);
        const int m = peor(a, b);
        COMPROBAR(m <= tol, "%s, pareja %d: %d niveles", que, i, m);
        for (int hilos = 2; hilos <= 8; hilos *= 2) {
            dibujar(d, 2 * i, LADO, LADO, hilos, h);
            COMPROBAR(memcmp(a, h, BYTES) == 0, "%s, pareja %d: no sale igual con %d hilos", que, i, hilos);
        }
        por_ventanas(que, d, 2 * i, a);
    }
    if (d) bp_close(d);
    pdf_liberar(&p);
}

/* 1. Cuadrados en píxeles enteros: manda el último, con su opacidad y su fusión, sobre el fondo de antes del BT. */
static void a_mano(void) {
    enum { N = 12 };
    static texto t[2 * N];
    const char *c[2 * N][2] = {{0}};
    for (int k = 0; k < N; k++) {
        const double f[3] = {.2 + .1 * azar(8), .2 + .1 * azar(8), .2 + .1 * azar(8)};
        texto *const u = &t[2 * k], *const v = u + 1;
        poner(u, "%.4f %.4f %.4f rg 0 0 240 240 re f BT ", f[0], f[1], f[2]);
        poner(v, "%.4f %.4f %.4f rg 0 0 240 240 re f ", f[0], f[1], f[2]);
        for (int i = 0; i < LETRAS; i++) {
            const int lado = 30 + (int)azar(90), x = (int)azar(130), y = (int)azar(130), q = k % 3 == 0 ? 0 : (int)azar(5);
            const double g[3] = {.1 * azar(11), .1 * azar(11), .1 * azar(11)}, ca = q == 0 ? .5 : q == 1 ? .3 : q == 2 ? .6 : q == 3 ? 1.0 : 0.0; /* sin opacidad también quita lo de debajo */
            poner(u, "/N gs /%c gs %.3f %.3f %.3f rg /T %d Tf 1 0 0 1 %d %d Tm (A) Tj ", "ABMOC"[q], g[0], g[1], g[2], lado, x, y);
            for (int j = 0; j < 3; j++) poner(v, "%.5f ", f[j] * (1.0 - ca) + ca * (q == 2 ? g[j] * f[j] : g[j]));
            poner(v, "rg %d %d %d %d re f ", x, y, lado, lado);
        }
        poner(u, "ET");
        c[2 * k][0] = u->b;
        c[2 * k + 1][0] = v->b;
    }
    parejas("a mano", c, N, 1);
    for (int k = 0; k < 2 * N; k++) free(t[k].b), t[k] = (texto){0};
}

/* 2. Letras de verdad: contra un grupo knockout no aislado con una letra por BT. */
static void contra_grupo(void) {
    enum { N = 9 };
    static const char *const antes[N] = {"/A gs", "/B gs 2 Tr 5 w", "/A gs 1 Tr 6 w", "/M gs", "/S gs /A gs", "/A gs 2 Tr 4 w", "/B gs", "/M gs 2 Tr 3 w", "/A gs"};
    static texto t[N][3];
    const char *c[2 * N][2] = {{0}};
    for (int k = 0; k < N; k++) {
        texto *const u = &t[k][0], *const v = &t[k][1], *const g = &t[k][2];
        const char *fondo = ".9 .8 .3 rg 0 0 240 120 re f ";
        const bool suave = k == 4;
        poner(u, "%s%s BT ", fondo, antes[k]);
        poner(v, "%s%s/X Do", fondo, suave ? "/S gs " : "");
        poner(g, "%s ", suave ? "/A gs" : antes[k]);
        for (int i = 0; i < LETRAS; i++) {
            const double s = .2 * azar(6) - .5, x = 5 + azar(140), y = 20 + azar(130);
            const int letra = "ABGKMRSX8"[azar(9)], tam = 60 + (int)azar(60);
            texto l = {0};
            if (k % 2 && i < 2) poner(&l, "%s ", i == 0 ? "/O gs" : antes[k]); /* la primera, opaca */
            poner(&l, ".%d .%d .%d rg .%d .1 .6 RG ", (int)azar(10), (int)azar(10), (int)azar(10), (int)azar(10));
            poner(u, "%s /H %d Tf 1 %.2f %.2f 1 %.2f %.2f Tm (%c) Tj ", l.b, tam, s, -s, x, y, letra);
            poner(g, "%s BT /H %d Tf 1 %.2f %.2f 1 %.2f %.2f Tm (%c) Tj ET ", l.b, tam, s, -s, x, y, letra);
            free(l.b);
        }
        poner(u, "ET");
        c[2 * k][0] = u->b;
        c[2 * k + 1][0] = v->b;
        c[2 * k + 1][1] = g->b;
    }
    parejas("contra el grupo", c, N, 2);
    for (int k = 0; k < N; k++) for (int i = 0; i < 3; i++) free(t[k][i].b), t[k][i] = (texto){0};
}

/* La primera, opaca, y la segunda, translúcida, sobre el fondo; en medio, lo que puede despistar a quien busca dónde acaba el objeto. */
static void opaca_debajo(void) {
    static const char *const medio[] = {
        "/A gs", "% ET\n/A gs", "%ET\r/A gs", "(ET ) zz /A gs", "(a\\) ET (b) ET ) zz /A gs", "(\\\\) zz /A gs", "<< /a (>> ET ) /b << /ET <45> >> >> zz /A gs",
        "/ET zz /A gs", "/ET BMC EMC /A gs", "/Span << /ActualText (ET) >> BDC EMC /A gs", "<4554 ET> zz /A gs", "[(ET ) 5 <45>] zz /A gs", "[ ET ] zz /A gs",
        "[[ ET ] ET ] zz /A gs", "/O gs /N gs /A gs", "/#41 gs", "/nada gs /A gs", "/O /A gs", "1 ET1 /A gs", ") ] } > /A gs", "/A\ngs", "3 Tr 0 Tr /A gs", "/A gs 1 0 0 rg",
        "/V gs /F gs /A gs", "/J gs /A gs", "/I gs /J gs", "/A gs q Q",
    };
    enum { N = sizeof(medio) / sizeof(medio[0]) };
    static texto t[2 * N + 18];
    const char *c[2 * N + 18][2] = {{0}};
    int n = 0;
#define DOS() "1 .2 .1 rg BT /T 100 Tf 1 0 0 1 40 40 Tm (A) Tj %s .1 .3 .8 rg 1 0 0 1 80 70 Tm (A) Tj ET"
#define SOLA "1 .2 .1 rg 40 40 100 100 re f 1 g 80 70 100 100 re f /A gs .1 .3 .8 rg 80 70 100 100 re f"
    for (int k = 0; k + 1 < N; k++) {
        poner(&t[n++], DOS(), medio[k]);
        poner(&t[n++], SOLA);
    }
    poner(&t[n++], DOS(), medio[N - 1]); /* q acaba el objeto: se mezclan */
    poner(&t[n++], "1 .2 .1 rg 40 40 100 100 re f /A gs .1 .3 .8 rg 80 70 100 100 re f");
    /* sin gs dentro: con el trazo translúcido desde antes, basta otro Tr (las esquinas de la letra, fuera de la opaca);
     * y lo que trae Q */
    poner(&t[n++], "/K gs 1 .2 .1 rg .1 .3 .8 RG 12 w BT /T 100 Tf 1 0 0 1 40 40 Tm (A) Tj 1 Tr /T 180 Tf 1 0 0 1 80 20 Tm (A) Tj ET");
    poner(&t[n++], "1 .2 .1 rg 40 40 100 100 re f 1 G 12 w 80 20 180 180 re S /K gs .1 .3 .8 RG 80 20 180 180 re S");
    poner(&t[n++], "/A gs .1 .3 .8 rg q /O gs 1 .2 .1 rg BT /T 100 Tf 1 0 0 1 40 40 Tm (A) Tj Q /T 100 Tf 1 0 0 1 80 70 Tm (A) Tj ET");
    poner(&t[n++], "1 .2 .1 rg 40 40 100 100 re f /A gs .1 .3 .8 rg 80 70 100 100 re f");
    poner(&t[n++], "/I gs 1 .2 .1 rg BT /T 100 Tf 1 0 0 1 40 40 Tm (A) Tj /J gs .1 .3 .8 rg 1 0 0 1 80 70 Tm (A) Tj ET"); /* y con /AIS, un /AIS false */
    poner(&t[n++], "/A gs 1 .2 .1 rg 40 40 100 100 re f 1 g /O gs 80 70 100 100 re f /A gs .1 .3 .8 rg 80 70 100 100 re f");
    /* sin opacidad el relleno, que quita, o el trazo, que con relleno no cuenta: también dentro de la primera cadena, con otra antes o sin ella */
    for (int k = 0; k < 4; k++) {
        const char *const op = k & 1 ? "/Y gs" : "/W gs";
        poner(&t[n], "0 .6 .2 rg .5 0 .5 RG 16 w %s BT %s%s 2 Tr -60 Tc /T 100 Tf 1 0 0 1 60 60 Tm (AAA) Tj ET", k & 2 ? "" : op,
              k & 2 ? "/T 30 Tf 1 0 0 1 5 200 Tm (A) Tj " : "", k & 2 ? op : "");
        poner(&t[n + 1], "0 .6 .2 rg .5 0 .5 RG 16 w %s", k & 2 ? "5 200 30 30 re f " : "");
        for (int i = 0; i < 3; i++) {
            if (k & 1) poner(&t[n + 1], "1 g %d 60 100 100 re f BT /T 100 Tf 1 Tr %d 60 Td (A) Tj ET ", 60 + 40 * i, 60 + 40 * i);
            else poner(&t[n + 1], "%d 60 100 100 re f ", 60 + 40 * i);
        }
        n += 2;
    }
    /* entre las dos, más de lo que cabe en un búfer o en un trozo */
    poner(&t[n], "1 .2 .1 rg BT /T 100 Tf 1 0 0 1 40 40 Tm (A) Tj ");
    for (int k = 0; k < 240000; k++) poner(&t[n], ".%04d .3 .8000 rg \n", (int)azar(10000));
    poner(&t[n++], "/A gs .1 .3 .8 rg 1 0 0 1 80 70 Tm (A) Tj ET");
    poner(&t[n++], SOLA);
    for (int k = 0; k < n; k++) c[k][0] = t[k].b;
    con_zlib = true;
    parejas("opaca debajo", (const char *const (*)[2])c, n / 2, 1);
    con_zlib = false;
    for (int k = 0; k < n; k++) free(t[k].b), t[k] = (texto){0};
}

/* 3. Donde no cambia nada, los mismos bytes que con las letras sueltas; y una cadena apretada con /TK false, letra sobre letra. */
static void como_antes(void) {
#define L(a) a " /H 90 Tf 1 0 0 1 20 40 Tm (R) Tj 1 0 0 1 60 60 Tm (S) Tj "
#define SUELTAS(a) a " BT /H 90 Tf 1 0 0 1 20 40 Tm (R) Tj ET BT /H 90 Tf 1 0 0 1 60 60 Tm (S) Tj ET "
    static const char *const c[][2] = {
        {"/F gs /A gs BT" L("") "ET", NULL}, {"/F gs /A gs" SUELTAS(""), NULL},
        {".2 .4 .9 rg BT" L("") "ET", NULL}, {".2 .4 .9 rg" SUELTAS(""), NULL},
        {"/A gs BT /H 60 Tf 10 20 Td (A) Tj 100 90 Td (B) Tj ET", NULL}, {"/A gs BT /H 60 Tf 10 20 Td (A) Tj ET BT /H 60 Tf 110 110 Td (B) Tj ET", NULL},
        {"/F gs q /V gs Q /A gs BT" L("") "ET", NULL}, {"/F gs /A gs" SUELTAS(""), NULL},
        {"/A gs /V gs BT /F gs" L("") "ET", NULL}, {"/X Do", "/A gs" SUELTAS("")}, /* dentro del BT no cambia */
        {"/A gs BT /H 90 Tf 1 0 0 1 20 40 Tm (R) Tj q 1 0 0 1 60 60 Tm (S) Tj Q ET", NULL}, {"/A gs" SUELTAS(""), NULL}, /* q acaba el objeto */
    };
    parejas("como antes", c, 4, 0);
    parejas("gs dentro", c + 8, 1, 2);
    parejas("q dentro", c + 10, 1, 0);
    static const char *const tk[][2] = {
        {"/F gs /A gs BT /T 60 Tf -30 Tc 20 50 Td (AAAA) Tj ET", NULL},
        {"/A gs BT /T 60 Tf 20 50 Td (A) Tj ET BT /T 60 Tf 50 50 Td (A) Tj ET BT /T 60 Tf 80 50 Td (A) Tj ET BT /T 60 Tf 110 50 Td (A) Tj ET", NULL},
        {"/A gs BT /T 60 Tf -30 Tc 20 50 Td (AAAA) Tj ET", NULL}, {"/A gs 20 50 150 60 re f", NULL},
        {"/F gs /A gs BT /H 90 Tf -40 Tc 20 50 Td (HOH) Tj ET", NULL},
        {"/F gs /A gs BT /H 90 Tf -40 Tc 20 50 Td (H) Tj (O) Tj (H) Tj ET", NULL},
    };
    parejas("cadenas", tk, 3, 1);
#define FUERA(a, b) a " BT" b " 1 0 0 1 20 40 Tm (a) Tj 1 0 0 1 60 60 Tm (a) Tj 1 0 0 1 90 30 Tm (a) Tj ET"
#define FUERA1(a, b) a " BT" b " 1 0 0 1 20 40 Tm (a) Tj ET BT" b " 1 0 0 1 60 60 Tm (a) Tj ET BT" b " 1 0 0 1 90 30 Tm (a) Tj ET"
    static const char *const fuera[][2] = {
        {FUERA("/A gs .7 .2 .1 rg", " /E 80 Tf"), NULL}, {FUERA1("/A gs .7 .2 .1 rg", " /E 80 Tf"), NULL},
        {FUERA("/A gs /Pattern cs /P scn", " /H 130 Tf"), NULL}, {FUERA1("/A gs /Pattern cs /P scn", " /H 130 Tf"), NULL},
        {FUERA("/A gs 1 Tr 9 w /Pattern CS /P SCN", " /H 130 Tf"), NULL}, {FUERA1("/A gs 1 Tr 9 w /Pattern CS /P SCN", " /H 130 Tf"), NULL},
    };
    parejas("Type3 y patrones", fuera, 3, 0);
}

/* 4. Muchas cadenas translúcidas que no se pisan, y luego dos encima: hasta esas, la página no se pinta antes de acabar. Y una cadena girada
 * con dos letras en esquinas opuestas, contra el grupo. */
static void separadas(void) {
    static uint8_t a[BYTES];
    texto t[6] = {{0}};
    const char *c[6][2] = {{0}};
    for (int k = 0; k < 4; k++) {
        const char *const abre = k == 1 ? "/A gs " : "/A gs BT ", *const entre = k == 1 ? "BT " : "", *const cierra = k == 1 ? "ET " : "";
        poner(&t[k], ".9 .8 .3 rg 0 0 240 120 re f .1 .2 .6 rg %s", abre);
        for (int i = 0; i < 60; i++) poner(&t[k], "%s/H 12 Tf 1 0 0 1 %d %d Tm (R) Tj %s", entre, 5 + 22 * (i % 10), 10 + 30 * (i / 10), cierra);
        if (k > 1) poner(&t[k], "/T 60 Tf 1 0 0 1 100 90 Tm (A) Tj ");
        if (k != 1) poner(&t[k], "ET");
    }
    poner(&t[4], ".9 .8 .3 rg 0 0 240 120 re f BT /A gs /H 90 Tf .7 .7 -.7 .7 60 5 Tm ");
    poner(&t[5], "/A gs ");
    for (int i = 0; i < 3; i++) {
        poner(&t[4], ".%d .2 .6 rg .7 .7 -.7 .7 %d 5 Tm [(R) -900 (S)] TJ ", 9 - 4 * i, 70 + 12 * i);
        poner(&t[5], ".%d .2 .6 rg BT /H 90 Tf .7 .7 -.7 .7 %d 5 Tm [(R) -900 (S)] TJ ET ", 9 - 4 * i, 70 + 12 * i);
    }
    poner(&t[4], "ET");
    for (int k = 0; k < 4; k++) c[k][0] = t[k].b;
    c[4][0] = t[4].b;
    c[5][0] = ".9 .8 .3 rg 0 0 240 120 re f /X Do";
    c[5][1] = t[5].b;
    parejas("separadas", (const char *const (*)[2])c, 1, 0);
    parejas("dos encima", (const char *const (*)[2])c + 2, 1, 0);
    parejas("girada", (const char *const (*)[2])c + 4, 1, 2);
#if defined(KRIPTA_B1) || defined(KRIPTA_GU1)
    pdf p;
    documento(&p, (const char *const (*)[2])c, 4);
    bp_doc *d = pdf_abrir(&p);
    for (int k = 0; k < 3; k++) {
        const unsigned antes = bp_ld_vaciados;
        dibujar(d, k, LADO, LADO, 4, a);
        COMPROBAR(bp_ld_vaciados - antes == (k == 2), "separadas %d: la lista se vacía %u veces", k, bp_ld_vaciados - antes);
    }
    bp_close(d);
    pdf_liberar(&p);
#endif
    for (int k = 0; k < 6; k++) free(t[k].b);
}

/* 5. Lo que no debería estar entre BT y ET: igual con cualquier número de hilos y por ventanas. */
static void mal_hechos(void) {
    static const char *const c[][2] = {
        {"/A gs BT /H 90 Tf 20 50 Td (AB) Tj 40 40 120 120 re f -40 9 Td (C) Tj ET", NULL}, {"", NULL},
        {"/A gs BT /H 90 Tf 20 50 Td (AB) Tj BT -30 20 Td (CD) Tj ET 20 20 Td (E) Tj ET", NULL}, {"", NULL},
        {"/A gs BT /H 90 Tf 20 50 Td (AB) Tj q /X Do Q -40 9 Td (C) Tj", "/B gs BT /H 60 Tf 20 80 Td (XY) Tj -50 5 Td (Z) Tj ET"}, {"", NULL},
        {"/A gs BT /H 90 Tf 5 Tr 20 50 Td (AB) Tj -40 9 Td 7 Tr (C) Tj ET .1 .1 .9 rg 0 0 240 240 re f", NULL}, {"", NULL},
    };
    parejas("mal hechos", c, 4, 255);
    static const char *const mezcla[][2] = {
        {"/A gs BT /H 90 Tf 20 50 Td (AB) Tj /E 90 Tf -30 20 Td (a) Tj /H 90 Tf -20 9 Td (CD) Tj 30 -20 Td (E) Tj ET", NULL}, {"", NULL},
        {"/A gs BT /H 90 Tf 20 50 Td (AB) Tj /Pattern cs /P scn -30 20 Td (O) Tj 1 0 0 rg -20 9 Td (CD) Tj 30 -20 Td (E) Tj ET", NULL}, {"", NULL},
    };
    parejas("mezcla", mezcla, 2, 255);
}

/* Lo mismo con mucho contenido: entre dos cadenas que se pisan, cada orden, repartidas entre colores para que caigan en trozos y en costuras. */
static void con_mucho(void) {
    enum { VUELTAS = 3, RELLENO = 4700000, UNO = 22 /* bytes de cada color */ };
    static const char *const orden[] = {
        "", "q", "Q", "q Q", "Q q", "1 0 0 1 2 1 cm", "/B gs", "/M gs", "/F gs", "/X Do", "/D sh", "/a BMC", "EMC", "/a << /b 1 >> BDC", "zz",
        "1 1 9 9 re", "1 1 9 9 re W n", "1 1 9 9 re f", "1 1 9 9 re f*", "1 1 m 9 1 l 9 9 l h", "1 1 m 9 1 l 9 9 l 1 9 l h f", "1 1 m 9 1 l 9 9 l h n",
        "1 1 m 9 9 l S", "1 1 m 9 9 9 2 3 4 c b", "f", "n", "1 J 3 w 5 5 m 5 5 l S 7 5 m 7 5 l S 9 5 m 9 5 l S", "q 1 J 3 w 5 5 m 5 5 l S Q",
        "q 1 0 0 1 3 3 cm 0 0 2 2 re f Q q 1 0 0 1 6 3 cm 0 0 2 2 re f Q q 1 0 0 1 9 3 cm 0 0 2 2 re f Q", "ET BT", "BT", "ET", "2 Tr", "7 Tr", "0 Tc 0 Tw",
        "/E 14 Tf (a) Tj /H 14 Tf", "/OC /L BDC", "/OC /L BDC EMC", "/OC /L BDC 1 1 9 9 re f EMC", "/OC /L BDC 1 1 m 9 1 l 9 9 l 1 9 l h f EMC",
        "/OC /L BDC /X Do EMC", "/OC /L BDC (R) Tj EMC", "/OC /L BDC q EMC",
    };
    enum { N = sizeof(orden) / sizeof(orden[0]), BLOQUES = VUELTAS * N };
    static uint8_t a[BYTES], b[BYTES];
    for (int capa = 0; capa < 2; capa++) {
        texto t = {0};
        for (int i = 0; i < BLOQUES; i++) {
            const bool junta = i / N == 1; /* esta vuelta, con cadenas en TJ y con escapes, que no se leen igual */
            const bool opaca = i / N == 2; /* y esta, con la primera opaca, y los colores entre las dos */
            texto r = {0};
            for (int j = 0; j < RELLENO / UNO / BLOQUES; j++) poner(&r, ".%04d .%04d .%04d rg\n", (int)azar(10000), (int)azar(10000), (int)azar(10000));
            if (!opaca) poner(&t, "%s", r.b);
            poner(&t, "q 1 0 0 1 %d %d cm q %s BT /H 14 Tf 2 3 Td %s %s%s%s -3 2 Td .%d .1 .7 rg /A gs %s -2 -4 Td .2 .%d .1 rg (X) Tj ET Q Q EMC\n", 4 + 18 * (i % 13),
                  4 + 22 * (i / 13), opaca ? "" : "/A gs", junta ? "[(R) 300 (S)] TJ" : "(RS) Tj", orden[i % N], opaca ? "\n" : "", opaca ? r.b : "", (int)azar(10), junta ? "(\\113M) Tj" : "(KM) Tj", (int)azar(10));
            free(r.b);
        }
        COMPROBAR(t.n > 4u << 20, "mucho: solo %zu bytes", t.n);
        const char *const c[1][2] = {{t.b, "/A gs 0 0 9 9 re f"}};
        pdf p;
        con_zlib = true;
        con_capa = capa == 1;
        documento(&p, c, 1);
        con_capa = con_zlib = false;
        bp_doc *d = pdf_abrir(&p);
        COMPROBAR(d != NULL, "mucho: no se abre");
        for (int hilos = 1; d && hilos <= 8; hilos++) {
            dibujar(d, 0, LADO, LADO, hilos, hilos == 1 ? a : b);
            for (int i = 0; hilos > 1 && i < BLOQUES; i++) {
                int m = 0;
                for (int y = 0; y < 66; y++) {
                    const int k = ((LADO - 1 - 3 * (2 + 22 * (i / 13)) - y) * LADO + 3 * (2 + 18 * (i % 13))) * 4;
                    if (k >= 0 && memcmp(a + k, b + k, 54 * 4) != 0) m++;
                }
                COMPROBAR(m == 0, "mucho, capa %d: «%s», vuelta %d, no sale igual con %d hilos", capa, orden[i % N], i / N, hilos);
            }
            COMPROBAR(hilos == 1 || memcmp(a, b, BYTES) == 0, "mucho, capa %d: no sale igual con %d hilos", capa, hilos);
        }
        if (d) bp_close(d);
        pdf_liberar(&p);
        free(t.b);
    }
}

/* 6. Si falla una reserva, o la página lo dice o sale bien; y la siguiente, bien. */
static void sin_memoria(void) {
#if FALLA_MEMORIA
    static uint8_t a[BYTES], b[BYTES];
    static const char *const c[][2] = {{"/A gs BT /T 90 Tf 20 40 Td (A) Tj 40 30 Td (A) Tj 2 Tr 6 w /H 90 Tf -60 9 Td (RS) Tj 1 0 0 1 5 200 Tm 0 Tr /H 20 Tf (O) Tj ET", NULL}};
    pdf p;
    documento(&p, c, 1);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, LADO, LADO, 1, a);
    bp_close(d);
    int mal = 0, hechas = 0;
    for (int k = 0; k < 4; k++) { /* con cuatro hilos, por la lista de la página */
        seguidas = k % 2;
        for (cual = cuenta = 0; cuenta >= cual; cual++, hechas++) {
            d = pdf_abrir(&p);
            bp_render_opts o;
            memset(&o, 0, sizeof o);
            o.num_threads = k < 2 ? 1 : 4;
            memset(b, 0, sizeof b);
            cuenta = 0;
            activo = 1;
            const int r = bp_render_page(d, 0, LADO, LADO, &o, b);
            activo = 0;
            if (r == 0 && !bp_render_incomplete() && memcmp(a, b, BYTES) != 0) mal++;
            dibujar(d, 0, LADO, LADO, 1, b);
            if (memcmp(a, b, BYTES) != 0) mal++;
            bp_close(d);
        }
    }
    seguidas = 0;
    COMPROBAR(!mal && hechas > 20, "%d fallos de memoria, %d mal", hechas, mal);
    pdf_liberar(&p);
#endif
}

int main(void) {
    a_mano();
    contra_grupo();
    opaca_debajo();
    como_antes();
    separadas();
    mal_hechos();
    con_mucho();
    sin_memoria();
    return resultado("texto_junto");
}
