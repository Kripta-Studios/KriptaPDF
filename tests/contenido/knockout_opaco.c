/* SPDX-License-Identifier: AGPL-3.0-only */
/* Grupos knockout con todo opaco (Kripta Studios; bp_grupo_knockout_sobra, ISO 32000-1, 11.4.6): sustituir a lo de debajo o ponerse encima es lo
 * mismo, así que /K no cambia el dibujo. Con algo que no lo sea (alfa, modo de fusión o una imagen con alfa), el knockout tiene que
 * seguir quitando lo que tapa. */
#include "prueba.h"

enum { LADO = 400, PX = 1100 }; /* más grande que una textura: se pinta a la escala de la página */
static uint8_t con[PX * PX * 4], sin[PX * PX * 4];

/* Objetos que se pisan; lo último, un cuadro con el estado /X, el formulario /F o la imagen /I. */
static const char OBJETOS[] = "1 0 0 rg 40 40 200 200 re f 0 0 1 rg 90 90 m 300 120 l 200 330 l h f 0 .6 0 RG 9 w 60 300 m 320 60 l S "
                              "BT /T 90 Tf 60 180 Td (Kripta) Tj ET ";

static void hacer(int hilos, bool k, const char *cola, const char *gs, const char *smask, const char *de_dentro, uint8_t *px) {
    pdf p = {0};
    texto t = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /XObject << /G 5 0 R >> >> >>", LADO, LADO);
    pdf_contenido(&p, ".9 .9 .5 rg 0 0 400 200 re f /G Do");
    poner(&t, "%s%s", OBJETOS, cola);
    pdf_flujo(&p, t.b, t.n, "/Type /XObject /Subtype /Form /BBox [0 0 400 400] /Group << /S /Transparency /K %s >> /Resources << /Font << /T 6 0 R >> "
              "/ExtGState << /X << %s >> >> /XObject << /I 7 0 R /F 8 0 R >> >>", k ? "true" : "false", gs);
    free(t.b);
    pdf_objeto(&p, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica-Bold >>");
    pdf_flujo(&p, "\x10\x80\xF0\x40\xC0\x20", 6, "/Type /XObject /Subtype /Image /Width 3 /Height 2 /BitsPerComponent 8 /ColorSpace /DeviceGray %s", smask);
    const char *f = "/Y gs 0 .5 .5 rg 100 100 150 150 re f";
    pdf_flujo(&p, f, strlen(f), "/Type /XObject /Subtype /Form /BBox [0 0 400 400] /Resources << /ExtGState << /Y << %s >> >> >>", de_dentro);
    pdf_flujo(&p, "\x80\x80\x80\x80\x80\x80", 6, "/Type /XObject /Subtype /Image /Width 3 /Height 2 /BitsPerComponent 8 /ColorSpace /DeviceGray");
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, PX, PX, hilos, px);
    bp_close(d);
    pdf_liberar(&p);
}

/* La mayor diferencia de niveles entre las dos. */
static int peor(void) {
    int m = 0;
    for (int i = 0; i < PX * PX * 4; i++) {
        const int d = abs(con[i] - sin[i]);
        if (d > m) m = d;
    }
    return m;
}

/* El píxel (x, y) de una página de 100 x 100 con el grupo knockout de contenido f y, encima, otro con un cuadro a media tinta. */
static void color(const char *f, bool otro, int hilos, int x, int y, uint8_t c[4]) {
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R /Resources << /XObject << /F 5 0 R /G 6 0 R >> >> >>");
    pdf_contenido(&p, otro ? "/F Do /G Do" : "/F Do");
    pdf_flujo(&p, f, strlen(f), "/Type /XObject /Subtype /Form /BBox [0 0 110 100] /Group << /S /Transparency /I true /K true >> /Resources << >>");
    const char *g = "1 0 0 rg 10 10 80 80 re f /A gs 0 0 1 rg 20 20 60 60 re f";
    pdf_flujo(&p, g, strlen(g), "/Type /XObject /Subtype /Form /BBox [0 0 110 100] /Group << /S /Transparency /I true /K true >> "
              "/Resources << /ExtGState << /A << /ca .5 >> >> >>");
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, PX, PX, hilos, con);
    memcpy(c, con + 4 * (y * PX + x), 4);
    bp_close(d);
    pdf_liberar(&p);
}

/* Una página con el recurso 5 (un estado con /Font, una Type 3 o un patrón, con lo suyo fundido: la media tinta de dentro cuenta como forma) y el grupo, que pinta un cuadro
 * azul y encima algo con f. pone: lo que va antes del Do. */
static void de_fuera(int hilos, bool k, const char *recursos, const char *pone, const char *f, uint8_t *px) {
    pdf p = {0};
    texto t = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R /Resources << /XObject << /G 5 0 R >> /Font << /T 6 0 R >> "
                   "/Pattern << /P 7 0 R >> >> >>");
    poner(&t, "%s /G Do", pone);
    pdf_contenido(&p, t.b);
    free(t.b);
    pdf_flujo(&p, f, strlen(f), "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Group << /S /Transparency /I true /K %s >> /Resources << %s >>",
              k ? "true" : "false", recursos);
    pdf_objeto(&p, "<< /Type /Font /Subtype /Type3 /FontBBox [0 0 1 1] /FontMatrix [1 0 0 1 0 0] /FirstChar 65 /LastChar 65 /Widths [1] "
                   "/Encoding << /Differences [65 /a] >> /CharProcs << /a 8 0 R >> /Resources << /ExtGState << /A << /BM /Multiply >> >> >> >>");
    const char *m = "/A gs 1 0 0 rg 0 0 50 50 re f";
    pdf_flujo(&p, m, strlen(m), "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 50 50] /XStep 50 /YStep 50 "
              "/Resources << /ExtGState << /A << /BM /Multiply >> >> >>");
    const char *g = "1 0 d0 /A gs 1 0 0 rg 0 0 1 1 re f";
    pdf_flujo(&p, g, strlen(g), " ");
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, PX, PX, hilos, px);
    bp_close(d);
    pdf_liberar(&p);
}

/* El grupo opaco a su tamaño y, encima, otra vez a la mitad sobre un fondo liso, con /K y sin él: la mayor diferencia en la segunda copia, que
 * tiene bordes inclinados. */
static int copia(int hilos) {
    static uint8_t *const px[2] = {con, sin};
    for (int k = 0; k < 2; k++) {
        pdf p = {0};
        pdf_arbol(&p, 1, 3, 1);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R /Resources << /XObject << /G 5 0 R >> >> >>");
        pdf_contenido(&p, "/G Do 1 g 0 0 60 60 re f .5 0 0 .5 3 3 cm /G Do");
        const char *g = "0 .6 0 rg 10 10 60 60 re f /F Do";
        pdf_flujo(&p, g, strlen(g), "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Group << /S /Transparency /K %s >> /Resources << /XObject << /F 6 0 R >> >>",
                  k ? "true" : "false");
        const char *f = "1 0 0 rg 0 0 m 93 21 l 38 97 l h f 0 0 1 RG 0 w 3 90 m 95 7 l S";
        pdf_flujo(&p, f, strlen(f), "/Type /XObject /Subtype /Form /BBox [-2 -2 102 102] /Resources << >>");
        pdf_acabar(&p);
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, 0, PX, PX, hilos, px[k]);
        bp_close(d);
        pdf_liberar(&p);
    }
    int m = 0;
    for (int y = PX * 45 / 100; y < PX; y++) {
        for (int i = 4 * y * PX; i < 4 * (y * PX + PX / 2); i++) {
            const int d = abs(con[i] - sin[i]);
            if (d > m) m = d;
        }
    }
    return m;
}

/* Un grupo opaco con más objetos de los que caben en el cupo de los knockout, y su copia a la mitad: la página por franjas y entera, y con
 * 1, 2, 4 y 8 hilos, da lo mismo. */
static void cupo(void) {
    pdf p = {0};
    texto t = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R /Resources << /XObject << /G 5 0 R >> >> >>");
    pdf_contenido(&p, ".9 .9 .5 rg 0 0 100 100 re f /G Do .5 0 0 .5 3 3 cm /G Do");
    for (int i = 0; i < 960; i++) poner(&t, ".%d .%d .3 rg %d 0 %d 100 re f\n", i % 10, i * 7 % 10, i / 16, 100 - i / 16);
    pdf_flujo(&p, t.b, t.n, "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Group << /S /Transparency /K true >> /Resources << >>");
    free(t.b);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    comprobar_ventanas(d, 0, PX, PX / 10);
    dibujar(d, 0, PX, PX, 1, con);
    for (int hilos = 2; hilos <= 8; hilos *= 2) {
        dibujar(d, 0, PX, PX, hilos, sin);
        COMPROBAR(memcmp(con, sin, sizeof(con)) == 0, "cupo agotado: distinta con %d hilos (%d niveles)", hilos, peor());
    }
    bp_close(d);
    pdf_liberar(&p);
}

/* El grupo opaco a su tamaño arriba y a la mitad debajo, sin tocarse: una ventana que solo ve el de debajo lo pinta como la página. */
static void debajo(void) {
    enum { ALTO = 2 * PX, DESDE = ALTO * 7 / 10, TROZO = ALTO - DESDE };
    static uint8_t entera[PX * ALTO * 4], trozo[PX * TROZO * 4];
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 200] /Contents 4 0 R /Resources << /XObject << /G 5 0 R >> >> >>");
    pdf_contenido(&p, "q 1 0 0 1 0 98 cm /G Do Q .5 0 0 .5 3 3 cm /G Do");
    const char *g = "0 .6 0 rg 10 10 60 60 re f 1 0 0 rg 0 0 m 93 21 l 38 97 l h f 0 0 1 RG 0 w 3 90 m 95 7 l S";
    pdf_flujo(&p, g, strlen(g), "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Group << /S /Transparency /K true >> /Resources << >>");
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, PX, ALTO, 1, entera);
    for (int hilos = 1; hilos <= 8; hilos *= 2) {
        bp_render_opts o = {0};
        o.num_threads = hilos;
        o.use_viewport = 1;
        o.vx1 = o.vy1 = 1.0;
        o.vy0 = (double)DESDE / ALTO;
        COMPROBAR(bp_render_page(d, 0, PX, TROZO, &o, trozo) == 0, "no dibuja la ventana");
        int m = 0;
        for (int i = 0; i < PX * TROZO * 4; i++) m = abs(trozo[i] - entera[4 * PX * DESDE + i]) > m ? abs(trozo[i] - entera[4 * PX * DESDE + i]) : m;
        COMPROBAR(m <= 1, "%d hilos: la copia de debajo cambia hasta %d niveles en una ventana sin la de arriba", hilos, m);
    }
    bp_close(d);
    pdf_liberar(&p);
}

int main(void) {
    debajo();
    cupo();
    static const struct { const char *que, *cola, *gs, *smask, *dentro; bool opaco; } caso[] = {
        {"nada más", "", "", "", "", true},
        {"estado opaco", "/X gs 0 1 1 rg 80 80 200 150 re f", "/ca 1.0 /CA 1 /BM /Normal /SMask /None", "", "", true},
        {"imagen", "q 200 0 0 150 90 110 cm /I Do Q", "", "", "", true},
        {"formulario", "/F Do", "", "", "/ca 1", true},
        {"alfa", "/X gs 0 1 1 rg 80 80 200 150 re f", "/ca .5", "", "", false},
        {"alfa del trazo", "/X gs 40 w 80 80 m 300 300 l S", "/CA .5", "", "", false},
        {"fusión", "/X gs 0 1 1 rg 80 80 200 150 re f", "/BM /Multiply", "", "", false},
        {"imagen con alfa", "q 200 0 0 150 90 110 cm /I Do Q", "", "/SMask 9 0 R", "", false},
        {"formulario con alfa", "/F Do", "", "", "/ca .5", false},
        {"formulario con alfa que es forma", "/F Do", "", "", "/ca .5 /AIS true", true},
    };
    for (size_t c = 0; c < sizeof(caso) / sizeof(caso[0]); c++) {
        for (int hilos = 1; hilos <= 8; hilos *= 8) {
            hacer(hilos, true, caso[c].cola, caso[c].gs, caso[c].smask, caso[c].dentro, con);
            hacer(hilos, false, caso[c].cola, caso[c].gs, caso[c].smask, caso[c].dentro, sin);
            if (caso[c].opaco) COMPROBAR(peor() == 0, "%s, %d hilos: /K cambia hasta %d niveles", caso[c].que, hilos, peor());
            else COMPROBAR(peor() > 40, "%s, %d hilos: /K no cambia nada (%d niveles)", caso[c].que, hilos, peor());
        }
    }
    static const struct { const char *que, *recursos, *pone, *f; } fuera[] = {
        {"Type 3 de un /ExtGState", "/ExtGState << /X << /Font [6 0 R 60] >> >>", "", "0 0 1 rg 10 10 60 60 re f BT /X gs 30 30 Td (A) Tj ET"},
        {"Type 3 heredada", "", "/T 60 Tf", "0 0 1 rg 10 10 60 60 re f BT 30 30 Td (A) Tj ET"},
        {"patrón heredado", "", "/Pattern cs /P scn", "q 0 0 1 rg 10 10 60 60 re f Q 30 30 60 60 re f"},
    };
    for (size_t c = 0; c < sizeof(fuera) / sizeof(fuera[0]); c++) {
        for (int hilos = 1; hilos <= 8; hilos *= 8) {
            de_fuera(hilos, true, fuera[c].recursos, fuera[c].pone, fuera[c].f, con);
            de_fuera(hilos, false, fuera[c].recursos, fuera[c].pone, fuera[c].f, sin);
            COMPROBAR(peor() > 40, "%s, %d hilos: /K no cambia nada (%d niveles)", fuera[c].que, hilos, peor());
        }
    }
    for (int hilos = 1; hilos <= 8; hilos *= 8) {
        const int m = copia(hilos);
        COMPROBAR(m == 0, "%d hilos: tras el grupo a su tamaño, /K cambia hasta %d niveles su copia a la mitad", hilos, m);
        uint8_t c[4];
        /* Muchos objetos opacos en un grupo no gastan lo que necesita el siguiente: el azul quita el rojo que tapa. */
        texto t = {0};
        for (int i = 0; i < 16; i++) poner(&t, "0 0 1 1 re f\n");
        color(t.b, true, hilos, PX / 2, PX / 2, c);
        free(t.b);
        COMPROBAR(abs(c[0] - 128) < 3 && abs(c[1] - 128) < 3 && c[2] > 252, "%d hilos: tras un grupo largo, el siguiente da %d %d %d", hilos, c[0], c[1], c[2]);
        /* El borde inclinado de un recorte lleva su cobertura también dentro del grupo. */
        color("q 0 0 m 100 10 l 90 90 l h W n 1 0 0 rg 0 0 100 100 re f 0 0 1 rg 0 0 50 50 re f Q", false, hilos, 0, 0, c);
        int medios = 0;
        for (int i = 0; i < PX * PX; i++) medios += con[4 * i + 1] > 30 && con[4 * i + 1] < 225;
        COMPROBAR(medios > PX / 2, "%d hilos: el borde del recorte solo tiene %d píxeles a medias", hilos, medios);
    }
    return resultado("knockout_opaco");
}
