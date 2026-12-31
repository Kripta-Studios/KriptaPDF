/* SPDX-License-Identifier: AGPL-3.0-only */
/* Una raya dentro de un recorte de menos de medio píxel (Kripta Studios): el borde de una celda de una tabla, recortado a la mitad de su
 * grosor. La máscara del recorte se queda sin píxeles, y la raya no salía. Tiene que verse, en los píxeles que toca el recorte, como sin él;
 * fuera, nada. Un relleno en el mismo recorte sigue saliendo con lo que cubre, y un recorte vacío no deja pintar. */
#include "prueba.h"

extern unsigned bp_ld_vaciados;

enum { LADO = 400, CASOS = 8 };
static uint8_t px[LADO * LADO * 4], ocho[LADO * LADO * 4];
static int gris(int x, int y) { return px[4 * (y * LADO + x)]; }

/* Las rayas van a la lista del lienzo como lo demás: una tabla entera no la vacía con cada una, y sale igual con varios hilos. También con un
 * relleno delante y otro detrás en su mismo recorte, que se cortan con la máscara: la raya, no, y se sigue viendo. */
static void en_la_lista(bool rellenos) {
    enum { L = 800, N = 600 }; /* con menos de 512 x 512 píxeles no hay lista */
    static uint8_t una[L * L * 4], otra[L * L * 4];
    const char *const relleno = rellenos ? ".95 g 0 0 800 800 re f " : "";
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << >> >>", L, L);
    texto t = {0};
    poner(&t, "0.95 g 0 0 %d %d re f ", L, L);
    for (int i = 0; i < N; i++) {
        const double x = 20 + 30.7 * (i % 25), y = 20 + 30.7 * (i / 25);
        poner(&t, "q %.2f %.2f 25 .3 re W n %s0 0 .9 RG .6 w %.2f %.2f m %.2f %.2f l S %sQ ", x, y, relleno, x, y + .3, x + 25, y + .3, relleno);
        poner(&t, "q %.2f %.2f 25 25 re W n .2 g %.2f %.2f 9 9 re f Q ", x, y, x + 6, y + 8);
    }
    pdf_contenido(&p, t.b);
    free(t.b);
    pdf_acabar(&p);
    for (int hilos = 1; hilos <= 8; hilos *= 2) {
        bp_doc *d = pdf_abrir(&p);
        bp_ld_vaciados = 0;
        uint8_t *const sale = hilos == 1 ? una : otra;
        dibujar(d, 0, L, L, hilos, sale);
        long azul = 0;
        for (int i = 0; i < L * L; i++) azul += sale[4 * i + 2] - sale[4 * i];
        COMPROBAR(azul >= (long)N * 25 * 40, "tabla %d: las rayas apenas se ven con %d hilos (%ld)", rellenos, hilos, azul);
        COMPROBAR(bp_ld_vaciados == 0, "tabla %d: la lista se vacía %u veces con %d hilos", rellenos, bp_ld_vaciados, hilos);
        COMPROBAR(memcmp(una, sale, sizeof(una)) == 0, "tabla %d: distinta con %d hilos", rellenos, hilos);
        bp_close(d);
    }
    pdf_liberar(&p);
}

/* Una tabla con cada borde pintado dos veces, recortado a la mitad de su grosor: cada ventana, igual que su trozo de la página. */
static void ventanas(void) {
    enum { W = 578, H = 793, ALTO = 6 };
    static uint8_t entera[W * H * 4], trozo[W * ALTO * 4], columna[ALTO * H * 4];
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 595.32 841.92] /Contents 4 0 R /Resources << >> >>");
    texto t = {0};
    poner(&t, ".72 w ");
    for (int k = 0; k < 60; k++) {
        const double y = 30 + 13.07 * k, x = 20 + 9.13 * k;
        for (int m = 0; m < 2; m++) {
            poner(&t, "q 20 %.2f 250 .36 re W n 20 %.2f m 270 %.2f l S Q ", y - .36 * m, y, y);
            poner(&t, "q %.2f 300 .36 200 re W n %.2f 300 m %.2f 500 l S Q ", x - .36 * m, x, x);
        }
    }
    pdf_contenido(&p, t.b);
    free(t.b);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, W, H, 1, entera);
    int filas = 0, columnas = 0;
    bp_render_opts o = {.bg_rgba = 0xFFFFFFFFu, .num_threads = 1, .use_viewport = 1, .vx1 = 1.0, .vy1 = 1.0};
    for (int y = 0; y + ALTO <= H; y++) {
        o.vy0 = (double)y / H;
        o.vy1 = (double)(y + ALTO) / H;
        COMPROBAR(bp_render_page(d, 0, W, ALTO, &o, trozo) == 0, "ventana de la fila %d", y);
        int peor = 0;
        for (int i = 0; i < W * ALTO * 4; i++) peor = abs(trozo[i] - entera[y * W * 4 + i]) > peor ? abs(trozo[i] - entera[y * W * 4 + i]) : peor;
        filas += peor > 8;
    }
    o.vy0 = 0.0;
    o.vy1 = 1.0;
    for (int x = 0; x + ALTO <= W; x++) {
        o.vx0 = (double)x / W;
        o.vx1 = (double)(x + ALTO) / W;
        COMPROBAR(bp_render_page(d, 0, ALTO, H, &o, columna) == 0, "ventana de la columna %d", x);
        int peor = 0;
        for (int i = 0; i < ALTO * H * 4; i++) {
            const int dif = abs(columna[i] - entera[(i / (ALTO * 4) * W + x) * 4 + i % (ALTO * 4)]);
            if (dif > peor) peor = dif;
        }
        columnas += peor > 8;
    }
    COMPROBAR(filas == 0 && columnas == 0, "ventanas distintas de la página: %d por filas y %d por columnas", filas, columnas);
    bp_close(d);
    pdf_liberar(&p);
}

/* Un formulario que solo se ha dibujado en una capa oculta: su textura, si se guarda, lleva las rayas, y la página siguiente sale como en un
 * documento recién abierto. */
static void oculto_antes(void) {
    enum { W = 300, H = 400 };
    static uint8_t sola[W * H * 4], tras[W * H * 4];
    pdf p = {0};
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R /OCProperties << /OCGs [7 0 R] /D << /OFF [7 0 R] >> >> >>");
    pdf_objeto(&p, "<< /Type /Pages /Count 2 /MediaBox [0 0 %d %d] /Resources << /Properties << /No 7 0 R >> /XObject << /F 8 0 R >> >> /Kids [3 0 R 5 0 R] >>", W, H);
    for (int k = 0; k < 2; k++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /Contents %d 0 R >>", 4 + 2 * k);
        pdf_contenido(&p, k ? "/F Do /F Do /F Do" : "/OC /No BDC /F Do /F Do /F Do EMC");
    }
    pdf_objeto(&p, "<< /Type /OCG /Name (no) >>");
    texto t = {0};
    for (int i = 0; i < 12; i++) {
        const double x = 20 + 20.13 * i, y = x + 10;
        poner(&t, "q %.3f 30 .35 150 re W n %.3f 0 m %.3f 400 l S Q q 20 %.3f 150 .35 re W n 0 %.3f m 300 %.3f l S Q ", x, x, x, y, y, y);
    }
    pdf_flujo(&p, t.b, t.n, "/Type /XObject /Subtype /Form /BBox [0 0 %d %d]", W, H);
    free(t.b);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 1, W, H, 1, sola);
    bp_close(d);
    int tinta = 0;
    for (int i = 0; i < W * H; i++) tinta += sola[4 * i] < 200;
    for (int hilos = 1; hilos <= 8; hilos += 7) {
        d = pdf_abrir(&p);
        dibujar(d, 0, W, H, hilos, tras);
        for (int i = 0; i < W * H; i++) COMPROBAR(tras[4 * i] == 255, "la capa oculta pinta en %d,%d", i % W, i / W);
        dibujar(d, 1, W, H, hilos, tras);
        COMPROBAR(tinta > 500 && memcmp(sola, tras, sizeof(sola)) == 0, "con %d hilos, tras la capa oculta sale otra cosa (%d píxeles con tinta)", hilos, tinta);
        bp_close(d);
    }
    pdf_liberar(&p);
}

int main(void) {
    ventanas();
    oculto_antes();
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << >> >>", LADO, LADO);
    texto t = {0};
    poner(&t, "1 0 0 -1 0 %d cm q 0 0 400 400 re W n .5 w ", LADO);
    for (int k = 0; k < CASOS; k++) {
        const double y = 20 + 20 * k + k / 8.0 + 0.03, x = y;
        poner(&t, "q 10 %.3f 40 .25 re W n 10 %.3f m 50 %.3f l S Q 60 %.3f m 100 %.3f l S ", y, y + .25, y + .25, y + .25, y + .25);
        poner(&t, "q 110 %.3f 40 .25 re W n 0 0 400 400 re f Q q 160 %.3f 40 0 re W n 160 %.3f m 200 %.3f l S Q ", y, y, y + .1, y + .1);
        poner(&t, "q %.3f 210 .25 40 re W n %.3f 210 m %.3f 250 l S Q %.3f 260 m %.3f 300 l S ", x, x + .25, x + .25, x + .25, x + .25);
        /* el recorte de fuera corta la raya por la mitad */
        poner(&t, "q 220 0 20 400 re W n 210 %.3f 40 .25 re W n 210 %.3f m 250 %.3f l S Q ", y, y + .25, y + .25);
    }
    poner(&t, "Q");
    pdf_contenido(&p, t.b);
    free(t.b);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, LADO, LADO, 1, px);
    dibujar(d, 0, LADO, LADO, 8, ocho);
    COMPROBAR(memcmp(px, ocho, sizeof(px)) == 0, "cambia con ocho hilos");
    for (int k = 0; k < CASOS; k++) {
        const double c = 20 + 20 * k + k / 8.0 + 0.03;
        const int de = (int)c, a = (int)(c + 0.25 - 0.07) + 1; /* los que toca el recorte: menos de un dieciseisavo no cuenta */
        int tinta = 0;
        for (int i = de - 2; i < a + 2; i++) {
            const bool toca = i >= de && i < a;
            const int h = toca ? gris(80, i) : 255, v = toca ? gris(i, 280) : 255;
            COMPROBAR(gris(30, i) == h, "raya horizontal %d, fila %d: %d y no %d", k, i, gris(30, i), h);
            COMPROBAR(gris(i, 230) == v, "raya vertical %d, columna %d: %d y no %d", k, i, gris(i, 230), v);
            COMPROBAR(abs(gris(230, i) - h) <= (i == a && !toca ? 90 : 0) && gris(215, i) == 255 && gris(245, i) == 255, "raya %d con otro recorte, fila %d", k, i);
            COMPROBAR(gris(180, i) == 255, "recorte vacío %d, fila %d: %d", k, i, gris(180, i));
            COMPROBAR(gris(130, i) >= 150, "relleno %d, fila %d: %d", k, i, gris(130, i));
            tinta += 255 - gris(30, i);
        }
        COMPROBAR(tinta >= 50, "raya %d: apenas se ve (%d)", k, tinta);
    }
    bp_close(d);
    pdf_liberar(&p);
    en_la_lista(false);
    en_la_lista(true);
    return resultado("recorte_fino");
}
