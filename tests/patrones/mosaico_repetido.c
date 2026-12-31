/* SPDX-License-Identifier: AGPL-3.0-only */
/* Celdas de mosaico guardadas entre los rellenos de una página (Kripta Studios): cada relleno sale igual que si fuera el único, también con
 * patrones que se usan unos a otros, sin recursos propios o sin color, y miles de rellenos de una celda larga se pintan todos. La /BBox larga
 * de un mosaico se lee una vez, y no en cada relleno. Una celda que se pintó con el presupuesto de la página gastado no sirve para otra
 * página. */
#include <time.h>

#include "prueba.h"

#define LADO 200
#define CASILLA 40

/* Los rellenos posibles: el patrón, y su color si no lo tiene. */
static const char *const usos[] = {
    "/Pattern cs /A scn", "/Pattern cs /B scn", "/Pattern cs /C scn", "/Pattern cs /H scn", "/U cs 1 0 0 /S scn", "/U cs 0 .5 1 /S scn",
};
enum { USOS = sizeof(usos) / sizeof(usos[0]) };

static void hacer(pdf *p, const char *contenido) {
#define CELDA(x, paso) "/Type /Pattern /PatternType 1 " x " /TilingType 1 /BBox [0 0 " paso " " paso "] /XStep " paso " /YStep " paso
#define ALFA "/ExtGState << /M << /ca .5 >> >>"
    pdf_arbol(p, 1, 3, 1);
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << " ALFA " /ColorSpace << /U [/Pattern /DeviceRGB] >>"
                  " /Pattern << /A 5 0 R /B 6 0 R /C 7 0 R /H 8 0 R /S 9 0 R >> >> >>", LADO, LADO);
    pdf_contenido(p, contenido);
    /* A y B se usan el uno al otro; C usa los dos */
    static const char a[] = "/M gs 1 0 0 rg 0 0 4 9 re f /Pattern cs /B scn 3 3 6 6 re f";
    static const char b[] = "/M gs 0 0 1 rg 1 1 5 3 re f /Pattern cs /A scn 0 4 7 3 re f";
    static const char c[] = "/M gs /Pattern cs /A scn 0 0 6 11 re f /B scn 5 0 6 11 re f";
    static const char h[] = "/M gs 0 .6 0 rg 0 0 3.3 7 re f"; /* con los recursos de la página */
    static const char s[] = "/M gs 1 1 4.5 4.5 re f";
    pdf_flujo(p, a, sizeof(a) - 1, CELDA("/PaintType 1", "9") " /Resources << " ALFA " /Pattern << /B 6 0 R >> >>");
    pdf_flujo(p, b, sizeof(b) - 1, CELDA("/PaintType 1", "7") " /Resources << " ALFA " /Pattern << /A 5 0 R >> >>");
    pdf_flujo(p, c, sizeof(c) - 1, CELDA("/PaintType 1", "11") " /Resources << " ALFA " /Pattern << /A 5 0 R /B 6 0 R >> >>");
    pdf_flujo(p, h, sizeof(h) - 1, CELDA("/PaintType 1", "7"));
    pdf_flujo(p, s, sizeof(s) - 1, CELDA("/PaintType 2", "6") " /Resources << " ALFA " >>");
    pdf_acabar(p);
}

static void pintar(const char *contenido, uint8_t *px) {
    pdf p = {0};
    hacer(&p, contenido);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, LADO, LADO, 1, px);
    bp_close(d);
    pdf_liberar(&p);
}

/* 25 rellenos, uno en cada casilla, elegidos con s. */
static void mezcla(uint32_t s) {
    static uint8_t todos[LADO * LADO * 4], uno[LADO * LADO * 4];
    texto t = {0};
    char q[25][96];
    int cual[25];
    for (int i = 0; i < 25; i++) {
        s = s * 1664525u + 1013904223u;
        cual[i] = (int)((s >> 16) % USOS);
        snprintf(q[i], sizeof(q[i]), "q %s %d %d 38 38 re f Q\n", usos[cual[i]], i % 5 * CASILLA + 1, i / 5 * CASILLA + 1);
        poner(&t, "%s", q[i]);
    }
    pintar(t.b, todos);
    for (int i = 0; i < 25; i++) {
        pintar(q[i], uno);
        int distintos = 0, tinta = 0;
        for (int y = 0; y < CASILLA; y++) {
            const size_t f = ((size_t)(LADO - (i / 5 + 1) * CASILLA + y) * LADO + (size_t)(i % 5 * CASILLA)) * 4u;
            distintos += memcmp(todos + f, uno + f, CASILLA * 4u) != 0;
            for (size_t x = 0; x < CASILLA * 4u; x++) tinta += uno[f + x] < 250;
        }
        COMPROBAR(distintos == 0, "relleno %d (%s): %d filas distintas de cuando va solo", i, usos[cual[i]], distintos);
        COMPROBAR(tinta > 500, "relleno %d (%s): no pinta", i, usos[cual[i]]);
    }
    free(t.b);
}

/* El último de miles de rellenos con una celda larga, que por sí sola agotaría el presupuesto de la página. */
static void muchos(void) {
    static uint8_t px[LADO * LADO * 4];
    pdf p = {0};
    texto celda = {0}, con = {0};
    poner(&celda, "/M gs 1 0 0 rg 0 0 9 9 re f 0 0 9 9 re f ");
    for (int i = 0; i < 9000; i++) poner(&celda, "%s", "0 0 m n ");
    for (int i = 0; i < 3000; i++) poner(&con, "%s", "/Pattern cs /A scn 0 0 9 9 re f ");
    poner(&con, "%s", "/A scn 100 100 90 90 re f");
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /Pattern << /A 5 0 R >> >> >>", LADO, LADO);
    pdf_contenido(&p, con.b);
    pdf_flujo(&p, celda.b, celda.n, CELDA("/PaintType 1", "9") " /Resources << " ALFA " >>");
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, LADO, LADO, 1, px);
    static const uint8_t rosa[3] = {255, 64, 64}; /* dos veces a media opacidad */
    comprobar_punto(px, LADO, 0, 145, 145, rosa, 1);
    bp_close(d);
    pdf_liberar(&p);
    free(celda.b);
    free(con.b);
}

/* La CPU de una página con rellenos de un mosaico cuya /BBox, en otro objeto, lleva detrás sobran números; la menor de tres. */
static double coste(int sobran) {
    static uint8_t px[LADO * LADO * 4];
    texto con = {0}, caja = {0};
    for (int i = 0; i < 8000; i++) poner(&con, "%s", "/Pattern cs /A scn 0 0 9 9 re f ");
    poner(&caja, "%s", "[0 0 9 9");
    for (int i = 0; i < sobran; i++) poner(&caja, "%s", " 0");
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /Pattern << /A 5 0 R >> >> >>", LADO, LADO);
    pdf_contenido(&p, con.b);
    pdf_flujo(&p, "0 0 1 rg 0 0 9 9 re f", 21, "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox 6 0 R /XStep 9 /YStep 9 /Resources << >>");
    pdf_objeto(&p, "%s ]", caja.b);
    pdf_acabar(&p);
    double menor = 1e9;
    for (int i = 0; i < 3; i++) {
        bp_doc *d = pdf_abrir(&p);
        const clock_t t = clock();
        dibujar(d, 0, LADO, LADO, 1, px);
        const double s = (double)(clock() - t) / CLOCKS_PER_SEC;
        if (s < menor) menor = s;
        bp_close(d);
    }
    static const uint8_t azul[3] = {0, 0, 255};
    comprobar_punto(px, LADO, 0, 4, 4, azul, 0);
    pdf_liberar(&p);
    free(con.b);
    free(caja.b);
    return menor;
}

/* La página 1 gasta el presupuesto de los grupos y usa el mosaico en F1 y en F2; la 2, que solo usa F2, sale como si fuera sola. */
static void entre_paginas(void) {
    static uint8_t sola[LADO * LADO * 4], despues[LADO * LADO * 4];
#define GRUPO "/Type /XObject /Subtype /Form /Group << /S /Transparency /I true /K true >> /Resources << /ExtGState << /A << /ca .5 >> >> >> "
#define USA "/Type /XObject /Subtype /Form /BBox [0 0 60 60] /Resources << /Pattern << /P 9 0 R >> >>"
    texto con = {0};
    for (int i = 0; i < 70; i++) poner(&con, "%s", "/Gr Do ");
    poner(&con, "%s", "q 1.3 0 0 1.3 10 10 cm /F1 Do Q q 1.3 0 0 1.3 100 100 cm /F2 Do Q");
    pdf p = {0};
    pdf_arbol(&p, 2, 3, 2);
    for (int i = 0; i < 2; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << /XObject << /F1 7 0 R /F2 8 0 R /Gr 10 0 R >> >> >>",
                   LADO, LADO, 4 + 2 * i);
        pdf_contenido(&p, i ? "q 1.3 0 0 1.3 100 100 cm /F2 Do Q" : con.b);
    }
    pdf_flujo(&p, "/Pattern cs /P scn 0 0 60 60 re f", 33, "%s", USA);
    pdf_flujo(&p, "/Pattern cs /P scn 0 0 60 58 re f", 33, "%s", USA);
    pdf_flujo(&p, "/K Do", 5, CELDA("/PaintType 1", "20") " /Resources << /XObject << /K 11 0 R >> >>");
    pdf_flujo(&p, "/A gs .9 g 0 0 200 200 re f", 27, "%s", GRUPO "/BBox [0 0 200 200]");
    pdf_flujo(&p, "/A gs 1 0 0 rg 0 0 14 14 re f 0 0 1 rg 5 5 14 14 re f", 53, "%s", GRUPO "/BBox [0 0 20 20]");
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 1, LADO, LADO, 1, sola);
    bp_close(d);
    d = pdf_abrir(&p);
    dibujar(d, 0, LADO, LADO, 1, despues);
    dibujar(d, 1, LADO, LADO, 1, despues);
    COMPROBAR(memcmp(sola, despues, sizeof(sola)) == 0, "%s", "la página 2 cambia si antes se dibuja la 1");
    bp_close(d);
    pdf_liberar(&p);
    free(con.b);
}

int main(void) {
    for (uint32_t s = 1; s <= 6; s++) mezcla(s * 7919u);
    muchos();
    entre_paginas();
    const double corta = coste(0), larga = coste(7000);
    COMPROBAR(larga <= 3.0 * corta + 0.05, "la /BBox larga multiplica el coste: %.3f s y %.3f s", corta, larga);
    return resultado("mosaico_repetido");
}
