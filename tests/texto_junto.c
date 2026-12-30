/* SPDX-License-Identifier: AGPL-3.0-only */
/* /TK (ISO 32000-1, 9.3.8; Kripta Studios, src/kripta_texto_junto.inc): las letras translúcidas de un BT...ET que se pisan se componen como
 * un grupo knockout no aislado. Contra colores calculados a mano, con cuadrados en píxeles enteros; contra ese grupo escrito en el PDF con una
 * letra por BT...ET; y donde no tiene que cambiar nada (/TK false, todo opaco, letras separadas), contra las letras sueltas, byte a
 * byte. Todo, igual con 1, 2, 4 y 8 hilos, y por ventanas; y si falla una reserva la página lo dice o sale bien. */
#include "kripta_profile.h"
#include "bp_internal.h"
#include "prueba.h"
#include "falla_memoria.h"

enum { LADO = 240, BYTES = LADO * LADO * 4, LETRAS = 6 };

static uint32_t semilla = 30122026u;
static uint32_t azar(uint32_t n) {
    semilla = semilla * 1664525u + 1013904223u;
    return (semilla >> 8) % n;
}

#define RECURSOS \
    "/Resources << /Font << /H 3 0 R /T 4 0 R >> /ExtGState << /F << /TK false >> /V << /TK true >> /A << /ca .5 /CA .5 >> /B << /ca .3 /CA .7 >>" \
    " /O << /ca 1 /CA 1 /BM /Normal >> /M << /BM /Multiply /ca .6 >> /N << /BM /Normal >> /S << /SMask << /S /Luminosity /G 6 0 R >> >>" \
    " /Z << /SMask /None >> >> /XObject << /X %d 0 R >> /Shading << /D 7 0 R >> >>"

/* Una página por contenido; el formulario /X de cada una es un grupo knockout no aislado con el contenido que sigue, si no es NULL. */
static void documento(pdf *p, const char *const (*c)[2], int n) {
    memset(p, 0, sizeof *p);
    pdf_arbol(p, n, 10, 3);
    pdf_objeto(p, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica-Bold >>");
    pdf_objeto(p, "<< /Type /Font /Subtype /Type3 /FontBBox [0 0 1000 1000] /FontMatrix [.001 0 0 .001 0 0] /FirstChar 97 /LastChar 97"
                  " /Widths [1000] /Encoding << /Type /Encoding /Differences [97 /a] >> /CharProcs << /a 5 0 R >> /Resources << >> >>");
    pdf_contenido(p, "1000 0 0 0 1000 1000 d1 0 0 1000 1000 re f");
    pdf_flujo(p, "/D sh", 5, "/Type /XObject /Subtype /Form /BBox [0 0 240 240] /Group << /S /Transparency /CS /DeviceGray >>"
                             " /Resources << /Shading << /D 7 0 R >> >>");
    pdf_objeto(p, "<< /ShadingType 2 /ColorSpace /DeviceGray /Coords [0 0 240 0] /Extend [true true]"
                  " /Function << /FunctionType 2 /Domain [0 1] /N 1 /C0 [.2] /C1 [1] >> >>");
    pdf_objeto(p, "null");
    pdf_objeto(p, "null");
    for (int i = 0; i < n; i++) {
        const int num = 10 + 3 * i;
        pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 240 240] /Contents %d 0 R " RECURSOS " >>", num + 1, num + 2);
        pdf_contenido(p, c[i][0]);
        const char *g = c[i][1] ? c[i][1] : "";
        pdf_flujo(p, g, strlen(g), "/Type /XObject /Subtype /Form /BBox [0 0 240 240] /Group << /S /Transparency /K true >> " RECURSOS, num + 2);
    }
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
    enum { ALTO = 48 };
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
            const int lado = 30 + (int)azar(90), x = (int)azar(130), y = (int)azar(130), q = k % 3 == 0 ? 0 : (int)azar(4);
            const double g[3] = {.1 * azar(11), .1 * azar(11), .1 * azar(11)}, ca = q == 0 ? .5 : q == 1 ? .3 : q == 2 ? .6 : 1.0;
            poner(u, "/N gs /%c gs %.3f %.3f %.3f rg /T %d Tf 1 0 0 1 %d %d Tm (a) Tj ", "ABMO"[q], g[0], g[1], g[2], lado, x, y);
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
    };
    parejas("como antes", c, 4, 0);
    parejas("gs dentro", c + 8, 1, 2);
    static const char *const tk[][2] = {
        {"/F gs /A gs BT /T 60 Tf -30 Tc 20 50 Td (aaaa) Tj ET", NULL},
        {"/A gs BT /T 60 Tf 20 50 Td (a) Tj ET BT /T 60 Tf 50 50 Td (a) Tj ET BT /T 60 Tf 80 50 Td (a) Tj ET BT /T 60 Tf 110 50 Td (a) Tj ET", NULL},
        {"/A gs BT /T 60 Tf -30 Tc 20 50 Td (aaaa) Tj ET", NULL}, {"/A gs 20 50 150 60 re f", NULL},
        {"/F gs /A gs BT /H 90 Tf -40 Tc 20 50 Td (HOH) Tj ET", NULL},
        {"/F gs /A gs BT /H 90 Tf -40 Tc 20 50 Td (H) Tj (O) Tj (H) Tj ET", NULL},
    };
    parejas("cadenas", tk, 3, 1);
}

/* 4. Lo que no debería estar entre BT y ET: igual con cualquier número de hilos y por ventanas. */
static void mal_hechos(void) {
    static const char *const c[][2] = {
        {"/A gs BT /H 90 Tf 20 50 Td (AB) Tj 40 40 120 120 re f -40 9 Td (C) Tj ET", NULL}, {"", NULL},
        {"/A gs BT /H 90 Tf 20 50 Td (AB) Tj BT -30 20 Td (CD) Tj ET 20 20 Td (E) Tj ET", NULL}, {"", NULL},
        {"/A gs BT /H 90 Tf 20 50 Td (AB) Tj q /X Do Q -40 9 Td (C) Tj", "/B gs BT /H 60 Tf 20 80 Td (XY) Tj -50 5 Td (Z) Tj ET"}, {"", NULL},
        {"/A gs BT /H 90 Tf 5 Tr 20 50 Td (AB) Tj -40 9 Td 7 Tr (C) Tj ET .1 .1 .9 rg 0 0 240 240 re f", NULL}, {"", NULL},
    };
    parejas("mal hechos", c, 4, 255);
}

/* 5. Si falla una reserva, o la página lo dice o sale bien; y la siguiente, bien. */
static void sin_memoria(void) {
#if FALLA_MEMORIA
    static uint8_t a[BYTES], b[BYTES];
    static const char *const c[][2] = {{"/A gs BT /T 90 Tf 20 40 Td (a) Tj 40 30 Td (a) Tj 2 Tr 6 w /H 90 Tf -60 9 Td (RS) Tj ET", NULL}};
    pdf p;
    documento(&p, c, 1);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, LADO, LADO, 1, a);
    bp_close(d);
    int mal = 0, hechas = 0;
    for (seguidas = 0; seguidas < 2; seguidas++) {
        for (cual = cuenta = 0; cuenta >= cual; cual++, hechas++) {
            d = pdf_abrir(&p);
            bp_render_opts o;
            memset(&o, 0, sizeof o);
            o.num_threads = 1;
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
    como_antes();
    mal_hechos();
    sin_memoria();
    return resultado("texto_junto");
}
