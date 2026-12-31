/* SPDX-License-Identifier: AGPL-3.0-only */
/* ISO 32000-1, 11.4.6, 11.6.4 y 11.6.7. Sobre el amarillo de la página, un knockout pinta rojo
 * y luego azul en la mitad izquierda de cada celda. La opacidad deja pasar el amarillo, la falta
 * de forma deja pasar el rojo. El grupo se usa aislado y sin aislar, con los mismos recursos. */
#include "prueba.h"

enum { L = 192 };
static uint8_t ref[2][4 * L * L], px[4 * L * L];
#define FORM "/Type /XObject /Subtype /Form /BBox [0 0 96 96] "
#define MOSAICO "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 12 12] /XStep 12 /YStep 12 "
#define TINTA "0 0 1 rg 0 0 6 12 re f"
#define RELLENO "/Pattern cs /P scn 12 12 72 72 re f"
#define RECURSOS "<< /Pattern << /P 9 0 R >> >>"

typedef struct caso {
    const char *objeto, *celda;
    uint8_t dentro[3];
} caso;
static const caso casos[] = {
    {RELLENO, "/A gs " TINTA, {191, 191, 64}},
    {RELLENO, "/Cero gs " TINTA, {255, 255, 0}},
    {RELLENO, "/Forma gs " TINTA, {191, 0, 64}},
    {RELLENO, "/Suave gs " TINTA, {191, 191, 64}},
    {RELLENO, "/G Do", {191, 191, 64}},
    {"/Pattern CS /P SCN 16 w 12 48 m 84 48 l S", "/A gs " TINTA, {191, 191, 64}},
    {"/Pattern cs /D scn 12 12 72 72 re f*", "/A gs " TINTA, {191, 191, 64}},
    {"/F Do", "/A gs " TINTA, {191, 191, 64}},
    {"/H Do", "/A gs " TINTA, {191, 191, 64}},
    {"BT /T 1 Tf 12 42 Td [(aa) 0 (aaaa)] TJ ET", TINTA, {191, 191, 64}},
    {"/Mitad gs " RELLENO, "/A gs " TINTA, {223, 223, 32}},
    {"/MediaForma gs " RELLENO, "/A gs " TINTA, {223, 96, 32}},
    {"/Pattern cs /P scn BT /L 54 Tf 23 29 Td (H) Tj ET", "/A gs " TINTA, {191, 191, 64}},
    {"/Pattern CS /P SCN 16 w 12 44 72 26 re B", "/A gs " TINTA, {191, 191, 64}},
    {"/Linea gs /Pattern CS /P SCN 16 w 12 44 72 26 re B*", "/A gs " TINTA, {223, 223, 32}},
    {RELLENO " " RELLENO, "/A gs " TINTA, {191, 191, 64}}
};

static pdf hacer(const caso *c, int lado) {
    pdf p = {0};
    pdf_arbol(&p, 2, 3, 1);
    for (int i = 0; i < 2; i++)
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 5 0 R /Resources << /XObject << /K %d 0 R >> >> >>", lado, lado, 6 + i);
    pdf_contenido(&p, "1 1 0 rg 0 0 96 96 re f /K Do");
    texto t = {0};
    poner(&t, "1 0 0 rg 0 0 96 96 re f %s", c->objeto);
    for (int i = 0; i < 2; i++)
        pdf_flujo(&p, t.b, t.n, FORM "/Group << /S /Transparency /K true /I %s >> /Resources 8 0 R", i ? "true" : "false");
    free(t.b);
    pdf_objeto(&p, "<< /Pattern << /P 9 0 R /D 10 0 R >> /XObject << /F 11 0 R /H 12 0 R >> /Font << /T 13 0 R /L << /Type /Font /Subtype /Type1 /BaseFont /Helvetica-Bold >> >> "
                   "/ExtGState << /Mitad << /ca .5 >> /Linea << /CA .5 >> /MediaForma << /ca .5 /AIS true >> >> >>");
    pdf_flujo(&p, c->celda, strlen(c->celda), MOSAICO "/Resources 15 0 R");
    const char *d = "/Pattern cs /P scn 0 0 12 12 re f";
    pdf_flujo(&p, d, strlen(d), MOSAICO "/Resources " RECURSOS);
    pdf_flujo(&p, RELLENO, strlen(RELLENO), FORM "/Resources " RECURSOS);
    pdf_flujo(&p, RELLENO, strlen(RELLENO), FORM "/Group << /S /Transparency >> /Resources " RECURSOS);
    pdf_objeto(&p, "<< /Type /Font /Subtype /Type3 /FontBBox [0 0 12 12] /FontMatrix [1 0 0 1 0 0] "
                   "/CharProcs << /a 14 0 R >> /Encoding << /Type /Encoding /Differences [97 /a] >> /FirstChar 97 /LastChar 97 /Widths [12] /Resources 15 0 R >>");
    pdf_contenido(&p, "12 0 d0 /A gs " TINTA);
    pdf_objeto(&p, "<< /ExtGState << /A << /ca .25 >> /Cero << /ca 0 >> /Forma << /ca .25 /AIS true >> "
                   "/Suave << /SMask << /S /Luminosity /G 16 0 R >> >> >> /XObject << /G 17 0 R >> >>");
    const char *luz = ".25 g 0 0 12 12 re f", *g = "/A gs " TINTA;
    pdf_flujo(&p, luz, strlen(luz), FORM "/Group << /S /Transparency /I true /CS /DeviceGray >> /Resources << >>");
    pdf_flujo(&p, g, strlen(g), FORM "/Group << /S /Transparency /I true >> /Resources << /ExtGState << /A << /ca .25 >> >> >>");
    pdf_acabar(&p);
    return p;
}

static void ventanas(bp_doc *d, int k, int i) {
    enum { V = L / 2 };
    for (int j = 0; j < 4; j++) {
        const int x = j % 2, y = j / 2;
        bp_render_opts o = {0};
        o.num_threads = 2;
        o.use_viewport = 1;
        o.vx0 = x * .5;
        o.vy0 = y * .5;
        o.vx1 = o.vx0 + .5;
        o.vy1 = o.vy0 + .5;
        int peor = bp_render_page(d, i, V, V, &o, px) ? 255 : 0;
        for (int f = 0; f < V; f++) {
            const uint8_t *fila = ref[i] + 4 * (L * (y * V + f) + x * V);
            for (int a = 0; a < 4 * V; a++) {
                const int m = abs(fila[a] - px[4 * V * f + a]);
                if (m > peor) peor = m;
            }
        }
        COMPROBAR(peor <= 2, "caso %d, página %d, ventana %d a %d niveles", k, i + 1, j, peor);
    }
}

/* El grupo ocupa un cuarto de página y toda la ventana. Cabe al contar la página completa. Cada objeto
 * sustituye al anterior en la misma celda, de modo que tiene que salir el color de una sola pasada. */
static void comparar_repetido(pdf *p, int i, const char *tipo, int v) {
    static const uint8_t dentro[3] = {191, 191, 64};
    enum { MAX_V = 512 };
    static uint8_t pagina[4 * 4 * MAX_V * MAX_V], ventana[4 * MAX_V * MAX_V];
    const int lado = 2 * v;
    bp_doc *d = pdf_abrir(p);
    bp_render_opts o = {.num_threads = 4, .use_viewport = 1, .vx1 = .5, .vy0 = .5, .vy1 = 1};
    COMPROBAR(!bp_render_page(d, i, v, v, &o, ventana), "ventana del mosaico repetido");
    dibujar(d, i, lado, lado, 1, pagina);
    comprobar_punto(pagina, lado, i, v * 5 / 32, v / 2, dentro, 2);
    comprobar_punto(ventana, v, i, v * 5 / 32, v / 2, dentro, 2);
    int peor = 0;
    for (int y = 0; y < v; y++) {
        for (int a = 0; a < 4 * v; a++) {
            const int m = abs(pagina[4 * lado * (y + v) + a] - ventana[4 * v * y + a]);
            if (m > peor) peor = m;
        }
    }
    COMPROBAR(peor <= 2, "mosaico repetido %s, ventana a %d niveles", tipo, peor);
    bp_close(d);
    pdf_liberar(p);
}

static void muchas(bool en_formulario) {
    texto t = {0};
    for (int j = 0; j < 52; j++) poner(&t, "%s", en_formulario ? "/H Do " : "/Pattern cs /P scn 0 0 96 96 re f ");
    const caso c = {t.b, "/A gs " TINTA, {191, 191, 64}};
    pdf p = hacer(&c, 192);
    free(t.b);
    comparar_repetido(&p, 1, en_formulario ? "en formulario" : "directo", 320);
}

/* Cada Tj de la Type 3 pinta una forma completa, aunque el CharProc con su opacidad pinte
 * solo media caja. Contar también un trazo inexistente partiría el grupo a mitad de la ventana. */
static void letras_repetidas(void) {
    texto t = {0};
    for (int j = 0; j < 52; j++) poner(&t, "BT /T 8 Tf 87.5 Tz (a) Tj ET ");
    const caso c = {t.b, TINTA, {191, 191, 64}};
    pdf p = hacer(&c, 192);
    free(t.b);
    comparar_repetido(&p, 0, "con letras Type 3", 320);
}

/* El texto con relleno y trazo puede agotar la cota de tramas. El último formulario, con su
 * propia forma, sí cabe junto con el grupo entero y ha de verse también en la ventana. */
static void texto_y_formulario(void) {
    texto t = {0};
    poner(&t, "BT /L 12 Tf 2 Tr 70 48 Td ");
    for (int j = 0; j < 52; j++) poner(&t, "(M) Tj 0 0 Td ");
    poner(&t, "ET /H Do");
    const caso c = {t.b, "/A gs " TINTA, {191, 191, 64}};
    pdf p = hacer(&c, 192);
    free(t.b);
    comparar_repetido(&p, 1, "tras texto con relleno y trazo", 320);
}

/* La mitad azul no lleva máscara. En la otra mitad, /AIS conserva en la pasada de la forma
 * una máscara con otra dentro. Lo que cuestan no debe cambiar la forma del azul a mitad de página. */
static void mascaras_anidadas(void) {
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 128 128] /Contents 4 0 R /Resources << /XObject << /K 5 0 R >> >> >>");
    pdf_contenido(&p, "1 1 0 rg 0 0 128 128 re f /K Do");
    texto t = {0};
    poner(&t, "1 0 0 rg 0 0 64 64 re f /Pattern cs /P scn ");
    for (int j = 0; j < 52; j++) poner(&t, "0 0 64 64 re f ");
    pdf_flujo(&p, t.b, t.n, "/Type /XObject /Subtype /Form /BBox [0 0 64 64] /Group << /S /Transparency /I true /K true >> "
                            "/Resources << /Pattern << /P 6 0 R >> >>");
    free(t.b);
    const char *tintas = "q /A gs 0 0 1 rg 0 0 28 64 re f Q q /B gs 0 1 0 rg 32 0 32 64 re f Q";
    pdf_flujo(&p, tintas, strlen(tintas), "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 64 64] /XStep 64 /YStep 64 "
              "/Resources << /ExtGState << /A << /ca .25 >> /B << /AIS true /SMask << /S /Luminosity /G 7 0 R >> >> >> >>");
    const char *a = "/M gs .95 g 0 0 64 64 re f", *b = ".75 g 0 0 64 64 re f";
    pdf_flujo(&p, a, strlen(a), FORM "/Group << /S /Transparency /I true /CS /DeviceGray >> "
              "/Resources << /ExtGState << /M << /SMask << /S /Luminosity /G 8 0 R >> >> >> >>");
    pdf_flujo(&p, b, strlen(b), FORM "/Group << /S /Transparency /I true /CS /DeviceGray >> /Resources << >>");
    pdf_acabar(&p);
    comparar_repetido(&p, 0, "con máscaras anidadas", 320);
}

/* Cada grupo de dentro se funde con el fondo. El coste de repetirlo está contado para la página.
 * El azul del mosaico, a la izquierda, no toca el rectángulo que se pinta con Multiply. */
static void grupos_repetidos(void) {
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 128 128] /Contents 4 0 R /Resources << /XObject << /K 5 0 R >> >> >>");
    pdf_contenido(&p, "1 1 0 rg 0 0 128 128 re f /K Do");
    texto t = {0};
    poner(&t, "1 0 0 rg 0 0 64 64 re f ");
    for (int j = 0; j < 19; j++) poner(&t, "/F Do ");
    pdf_flujo(&p, t.b, t.n, "/Type /XObject /Subtype /Form /BBox [0 0 64 64] /Group << /S /Transparency /I false /K true >> "
                            "/Resources << /XObject << /F 6 0 R >> >>");
    free(t.b);
    const char *grupo = "q /M gs .5 .5 .5 rg 40 40 20 20 re f Q /Pattern cs /P scn 0 0 64 64 re f";
    pdf_flujo(&p, grupo, strlen(grupo), "/Type /XObject /Subtype /Form /BBox [0 0 64 64] /Group << /S /Transparency /I false >> "
              "/Resources << /Pattern << /P 7 0 R >> /ExtGState << /M << /BM /Multiply /ca .5 >> >> >>");
    const char *celda = "/A gs 0 0 1 rg 0 0 28 64 re f";
    pdf_flujo(&p, celda, strlen(celda), "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 64 64] /XStep 64 /YStep 64 "
              "/Resources << /ExtGState << /A << /ca .25 >> >> >>");
    pdf_acabar(&p);
    comparar_repetido(&p, 0, "con grupos no aislados", 512);
}

int main(void) {
    static const uint8_t rojo[3] = {255, 0, 0};
    for (int k = 0; k < (int)(sizeof(casos) / sizeof(*casos)); k++) {
        const caso *c = &casos[k];
        pdf p = hacer(c, 96);
        bp_doc *d = pdf_abrir(&p);
        for (int i = 0; i < 2; i++) {
            dibujar(d, i, L, L, 1, ref[i]);
            comprobar_punto(ref[i], L, 2 * k + i, 78, 96, c->dentro, 2);
            comprobar_punto(ref[i], L, 2 * k + i, 90, 96, rojo, 1);
            comprobar_punto(ref[i], L, 2 * k + i, 6, 96, rojo, 1);
        }
        bp_close(d);
        d = pdf_abrir(&p);
        for (int i = 1; i >= 0; i--) ventanas(d, k, i);
        for (int h = 8; h >= 1; h /= 2) {
            for (int i = 1; i >= 0; i--) {
                dibujar(d, i, L, L, h, px);
                COMPROBAR(!memcmp(px, ref[i], sizeof(px)), "caso %d, página %d, %d hilos", k, i + 1, h);
            }
        }
        bp_close(d);
        pdf_liberar(&p);
    }
    muchas(false);
    muchas(true);
    letras_repetidas();
    texto_y_formulario();
    mascaras_anidadas();
    grupos_repetidos();
    return resultado("knockout_mosaico");
}
