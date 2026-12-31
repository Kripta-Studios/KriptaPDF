/* SPDX-License-Identifier: AGPL-3.0-only */
/* Una máscara suave que sale otra vez en la página, desde otro diccionario u otro contenido (Kripta Studios;
 * src/dibujo/kripta_mascara_guardada.inc): sale de la que se guardó, y todo queda igual que si se hubiera calculado, también los presupuestos. Se
 * compara con la misma página con copias del grupo de la máscara, cada una con su número, que no se pueden aprovechar. */
#include "prueba.h"

extern unsigned bp_mg_usadas; /* kripta_mascara_guardada.inc: máscaras que han salido de una guardada */

enum { LADO = 560, CASOS = 12, AGOTAN = 60, DE_DENTRO = 40 };
#define GRUPO "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Group << /S /Transparency /CS /DeviceRGB >> "
#define ACABA "/Resources << /ExtGState << /D << /SMask << /Type /Mask /S /Luminosity /G 3 0 R >> >> >> >> "

/* Cada caso: lo que lleva la primera máscara, la segunda, el contenido que las usa, y si la segunda sale de la primera (-1: da igual). */
static const struct { const char *nombre, *una, *otra, *c; int sale; } casos[CASOS] = {
    {"igual", "/S /Luminosity", "/S /Luminosity", "q /U gs 1 0 0 rg 5 5 90 90 re f Q q /O gs 0 0 1 rg 5 5 90 90 re f Q", 1},
    {"al revés", "/S /Luminosity", "/S /Luminosity", "q /O gs 1 0 0 rg 5 5 90 90 re f Q q /U gs 0 0 1 rg 5 5 90 90 re f Q", 1},
    {"en la página y en un formulario", "/S /Luminosity", "/S /Luminosity", "q /U gs 1 0 0 rg 5 5 90 90 re f Q /F Do", 0},
    {"en dos formularios", "/S /Luminosity", "/S /Luminosity", "/H Do /F Do", 1},
    {"el mismo fondo", "/S /Luminosity /BC [.3 .3 .3]", "/S /Luminosity /BC [.3 .3 .3]", "q /U gs 1 0 0 rg 5 5 90 90 re f Q q /O gs 0 0 1 rg 5 5 90 90 re f Q", -1},
    {"otro fondo", "/S /Luminosity /BC [.3 .3 .3]", "/S /Luminosity /BC [.6 .6 .6]", "q /U gs 1 0 0 rg 5 5 90 90 re f Q q /O gs 0 0 1 rg 5 5 90 90 re f Q", 0},
    {"otro tipo", "/S /Luminosity", "/S /Alpha", "q /U gs 1 0 0 rg 5 5 90 90 re f Q q /O gs 0 0 1 rg 5 5 90 90 re f Q", 0},
    {"con función", "/S /Luminosity", "/S /Luminosity /TR << /FunctionType 2 /Domain [0 1] /N 1 /C0 [1] /C1 [0] >>",
     "q /U gs 1 0 0 rg 5 5 90 90 re f Q q /O gs 0 0 1 rg 5 5 90 90 re f Q", 0},
    {"otra matriz", "/S /Luminosity", "/S /Luminosity", "q /U gs 1 0 0 rg 5 5 90 90 re f Q q .9 0 0 .8 3 5 cm /O gs 0 0 1 rg 5 5 90 90 re f Q", 0},
    {"matriz movida un poco", "/S /Luminosity", "/S /Luminosity", "q /U gs 1 0 0 rg 5 5 90 90 re f Q q 1 0 0 1 .01 0 cm /O gs 0 0 1 rg 5 5 90 90 re f Q", 0},
    {"con otra detrás", "/S /Luminosity", "/S /Luminosity", "q /U gs 1 0 0 rg 5 5 90 90 re f Q q /V gs 0 1 0 rg 5 5 90 90 re f Q q /W gs 0 1 1 rg 5 5 90 90 re f Q q /O gs 0 0 1 rg 5 5 90 90 re f Q", 0},
    {"con recorte", "/S /Luminosity", "/S /Luminosity", "q /U gs 1 0 0 rg 5 5 90 90 re f Q q 50 5 m 95 50 l 50 95 l 5 50 l h W n /O gs 0 0 1 rg 0 0 100 100 re f Q", 1},
};
static uint8_t a[LADO * LADO * 4], b[LADO * LADO * 4], blanca[LADO * LADO * 4];

static void mascara(pdf *p) {
    pdf_flujo(p, "0.7 g 5 5 90 90 re f 0.2 g 20 40 m 80 90 l 70 10 l f", 52, GRUPO);
}

/* Objetos: 1 y 2, el árbol; 3, la máscara de dentro; 4 y 5, la misma máscara dos veces; 6 y 7, otras dos; y cuatro por página. */
static void comprobar_casos(void) {
    static const char dentro[] = "q /D gs 0.9 0.8 0.3 rg 0 0 100 80 re f Q 0.5 0.9 0.6 rg 10 20 30 70 re f";
    pdf p = {0};
    pdf_arbol(&p, 2 * CASOS, 8, 4);
    mascara(&p);
    for (int i = 0; i < 4; i++) {
        texto t = {0};
        poner(&t, i < 2 ? "%s" : "%s 0.%d g 3 3 9 9 re f", dentro, 2 + i);
        pdf_flujo(&p, t.b, t.n, GRUPO ACABA);
        free(t.b);
    }
    for (int k = 0; k < 2 * CASOS; k++) {
        texto r = {0};
        poner(&r, "/Resources << /ExtGState << /U << /SMask << /Type /Mask %s /G 4 0 R >> >> /O << /SMask << /Type /Mask %s /G %d 0 R >> >> "
                  "/V << /SMask << /Type /Mask /S /Luminosity /G 6 0 R >> >> /W << /SMask << /Type /Mask /S /Luminosity /G 7 0 R >> >> >>",
              casos[k / 2].una, casos[k / 2].otra, 4 + k % 2);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R %s /XObject << /F %d 0 R /H %d 0 R >> >> >>", 9 + 4 * k, r.b, 10 + 4 * k, 11 + 4 * k);
        pdf_contenido(&p, casos[k / 2].c);
        pdf_flujo(&p, "/O gs 0 0 1 rg 5 5 90 90 re f", 29, "/Type /XObject /Subtype /Form /BBox [-1 -1 101 101] %s >> ", r.b);
        pdf_flujo(&p, "/U gs 0 1 0 rg 5 5 90 90 re f", 29, "/Type /XObject /Subtype /Form /BBox [-1 -1 101 101] %s >> ", r.b);
        free(r.b);
    }
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    memset(blanca, 255, sizeof(blanca));
    for (int k = 0; k < CASOS; k++) {
        for (int hilos = 1; hilos <= 8; hilos *= 2) {
            unsigned antes = bp_mg_usadas;
            dibujar(d, 2 * k, LADO, LADO, hilos, a);
            const unsigned con = bp_mg_usadas - antes;
            antes = bp_mg_usadas;
            dibujar(d, 2 * k + 1, LADO, LADO, hilos, b);
            COMPROBAR(memcmp(a, b, sizeof(a)) == 0, "%s, %d hilos: distinta de calcularla", casos[k].nombre, hilos);
            COMPROBAR(memcmp(a, blanca, sizeof(a)) != 0, "%s: en blanco", casos[k].nombre);
            COMPROBAR(casos[k].sale < 0 || (con > 0) == casos[k].sale, "%s, %d hilos: %u salen de la guardada", casos[k].nombre, hilos, con);
            COMPROBAR(bp_mg_usadas == antes, "%s, %d hilos: con copias también", casos[k].nombre, hilos);
        }
    }
    bp_close(d);
    pdf_liberar(&p);
}

/* Tantas que se acaba el presupuesto de las máscaras: en el mismo sitio que calculándolas. */
static void comprobar_presupuesto(void) {
    /* Todas con la misma caja, y cada una pinta su celda. */
    pdf p = {0};
    texto c = {0}, dentro = {0}, suyos = {0}, r[2] = {{0}, {0}};
    for (int j = 0; j < DE_DENTRO; j++) { /* cada una gasta otra superficie */
        poner(&dentro, "q /D%d gs 0.9 0.8 0.%d rg 0 %d 100 2 re f Q\n", j, j % 10, 2 * j);
        poner(&suyos, "/D%d << /SMask << /Type /Mask /S /Luminosity /G 3 0 R >> >> ", j);
    }
    pdf_arbol(&p, 2, 4 + AGOTAN, 2);
    mascara(&p);
    for (int i = 0; i < AGOTAN; i++) {
        pdf_flujo(&p, dentro.b, dentro.n, GRUPO "/Resources << /ExtGState << %s >> >> ", suyos.b);
        poner(&c, "q /M%d gs 0.%d 0 0.%d rg 0 0 .1 .1 re 99.9 99.9 .1 .1 re %.2f %.2f 3 2.5 re f Q\n", i, i % 10, 9 - i % 10, 3.5 * (i % 28), 97.0 - 3.8 * (i / 28));
        for (int k = 0; k < 2; k++) poner(&r[k], "/M%d << /SMask << /Type /Mask /S /Luminosity /G %d 0 R >> >> ", i, k ? 4 + i : 4);
    }
    for (int k = 0; k < 2; k++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R /Resources << /ExtGState << %s >> >> >>", 5 + AGOTAN + 2 * k, r[k].b);
        pdf_contenido(&p, c.b);
    }
    pdf_acabar(&p);
    for (int hilos = 1; hilos <= 8; hilos *= 8) {
        bp_doc *d = pdf_abrir(&p); /* otra vez: con uno en el que ya se ha acabado algo no se guardan */
        const unsigned antes = bp_mg_usadas;
        dibujar(d, 0, LADO, LADO, hilos, a);
        const unsigned con = bp_mg_usadas - antes;
        dibujar(d, 1, LADO, LADO, hilos, b);
        COMPROBAR(memcmp(a, b, sizeof(a)) == 0, "%d máscaras, %d hilos: distinta de calcularlas", AGOTAN, hilos);
        COMPROBAR(con > 0 && con < AGOTAN - 1, "%d máscaras, %d hilos: %u salen de la guardada", AGOTAN, hilos, con);
        bp_close(d);
    }
    pdf_liberar(&p);
    free(c.b);
    free(dentro.b);
    free(suyos.b);
    free(r[0].b);
    free(r[1].b);
}

/* Con un formulario que va directo dentro de otro, hasta que se acaban las repeticiones de la página (BP_FORM_REPETICIONES): en la misma
 * máscara que calculándolas, y con cualquier número de hilos, aunque los de dentro vayan por la lista del lienzo. */
static void comprobar_repeticiones(void) {
    enum { GRANDE = 1100, USOS = 80 };
#define FORMA "/Type /XObject /Subtype /Form /BBox [0 0 100 100] "
#define SUYOS "/ExtGState << /E << /ca .37 >> /D << /SMask << /Type /Mask /S /Luminosity /G 3 0 R >> >> >> "
    static const char fuera[] = ".9 .8 .7 rg 3 3 80 90 re f /B Do q 1 0 0 1 2 1 cm /B Do Q q 1 0 0 1 4 3 cm /B Do Q";
    static const char hondo[] = "/E gs .6 .9 .5 rg 10 10 m 91 37 l 33 88 l f .2 .4 .9 rg 20 5 m 71 67 l 13 58 l f";
    static const char suelto[] = "/E gs .31 .22 .83 rg 7 9 m 93 31 l 38 90 l f .92 .37 .13 rg 17 4 m 64 71 l 9 52 l f";
    static const char suya[] = "/E gs /A Do q /D gs 0.5 g 0 0 100 60 re f Q";
    const size_t bytes = (size_t)GRANDE * GRANDE * 4;
    uint8_t *con = malloc(bytes), *sin = malloc(bytes);
    pdf p = {0};
    texto c = {0}, r[2] = {{0}, {0}};
    pdf_arbol(&p, 2, 7 + USOS, 2);
    mascara(&p);
    pdf_flujo(&p, fuera, strlen(fuera), FORMA "/Resources << " SUYOS "/XObject << /B 5 0 R >> >> ");
    pdf_flujo(&p, hondo, strlen(hondo), FORMA "/Resources << " SUYOS ">> ");
    pdf_flujo(&p, suelto, strlen(suelto), FORMA "/Resources << " SUYOS ">> ");
    for (int i = 0; i < USOS; i++) {
        pdf_flujo(&p, suya, strlen(suya), GRUPO "/Resources << " SUYOS "/XObject << /A 4 0 R >> >> ");
        poner(&c, "q /M%d gs 0.%d 0 0.%d rg 0 0 .1 .1 re 99.9 99.9 .1 .1 re %d %d 9 9 re f Q q 1 0 0 1 %d.%d %d cm /C Do Q\n",
              i, i % 10, 9 - i % 10, 10 * (i % 10), 10 * (i / 10), i % 7, i % 10, i % 5);
        for (int k = 0; k < 2; k++) poner(&r[k], "/M%d << /SMask << /Type /Mask /S /Luminosity /G %d 0 R >> >> ", i, k ? 7 + i : 7);
    }
    for (int k = 0; k < 2; k++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R /Resources << /XObject << /C 6 0 R >> /ExtGState << %s >> >> >>",
                   8 + USOS + 2 * k, r[k].b);
        pdf_contenido(&p, c.b);
    }
    pdf_acabar(&p);
    for (int hilos = 1; hilos <= 4; hilos *= 4) {
        bp_doc *d = pdf_abrir(&p);
        const unsigned antes = bp_mg_usadas;
        dibujar(d, 0, GRANDE, GRANDE, hilos, con);
        const unsigned salen = bp_mg_usadas - antes;
        dibujar(d, 1, GRANDE, GRANDE, hilos, sin);
        COMPROBAR(memcmp(con, sin, bytes) == 0, "%d máscaras con formularios dentro, %d hilos: distinta de calcularlas", USOS, hilos);
        COMPROBAR(salen > 0 && salen < USOS - 1, "%d máscaras con formularios dentro, %d hilos: %u salen de la guardada", USOS, hilos, salen);
        bp_close(d);
    }
    pdf_liberar(&p);
    free(con);
    free(sin);
    free(c.b);
    free(r[0].b);
    free(r[1].b);
}

/* Con un formulario de dos Do que la primera vez se prueba a dibujar sobremuestreado: eso no se vuelve a cobrar con cada máscara que sale de
 * la guardada, y a la última, que lleva muchas dentro, le queda el mismo presupuesto que si se hubieran calculado. */
static void comprobar_primera_vez(void) {
    enum { GRANDE = 1100, USOS = 40, MUCHAS = 500, G = 6, ULTIMA = G + USOS, HOJA = ULTIMA + 1 };
    static const char suelto[] = "/E gs .31 .22 .83 rg 7 9 m 93 31 l 38 90 l f .92 .37 .13 rg 17 4 m 64 71 l 9 52 l f";
    static const char dos[] = "q /D gs /B Do Q /B Do", suya[] = "q /D gs /S Do Q";
    const size_t bytes = (size_t)GRANDE * GRANDE * 4;
    uint8_t *con = malloc(bytes), *sin = malloc(bytes);
    pdf p = {0};
    texto c = {0}, u = {0}, m = {0}, r[2] = {{0}, {0}};
    pdf_arbol(&p, 2, HOJA, 2);
    mascara(&p);
    pdf_flujo(&p, suelto, strlen(suelto), FORMA "/Resources << " SUYOS ">> ");
    pdf_flujo(&p, dos, strlen(dos), FORMA "/Resources << " SUYOS "/XObject << /B 4 0 R >> >> ");
    for (int i = 0; i < USOS; i++) {
        pdf_flujo(&p, suya, strlen(suya), GRUPO "/Resources << " SUYOS "/XObject << /S 5 0 R >> >> ");
        poner(&c, "q /M%d gs 0.%d 0 0.%d rg 0 0 .1 .1 re 99.9 99.9 .1 .1 re %d %d 9 9 re f Q\n", i, i % 10, 9 - i % 10, 10 * (i % 10), 10 * (i / 10));
        for (int k = 0; k < 2; k++) poner(&r[k], "/M%d << /SMask << /Type /Mask /S /Luminosity /G %d 0 R >> >> ", i, k ? G + i : G);
    }
    for (int i = 0; i < MUCHAS; i++) {
        poner(&u, "q /D%d gs .%d g %d %d 3 3 re f Q\n", i, 1 + i % 9, 5 * (i % 20), 4 * (i / 20));
        poner(&m, "/D%d << /SMask << /Type /Mask /S /Luminosity /G 3 0 R >> >> ", i);
    }
    pdf_flujo(&p, u.b, strlen(u.b), GRUPO "/Resources << /ExtGState << %s >> >> ", m.b);
    poner(&c, "/U gs 0 0 1 rg 0 0 100 100 re f\n");
    for (int k = 0; k < 2; k++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R /Resources << /ExtGState << %s /U << /SMask << /Type /Mask /S /Luminosity /G %d 0 R >> >> >> >> >>",
                   HOJA + 1 + 2 * k, r[k].b, ULTIMA);
        pdf_contenido(&p, c.b);
    }
    pdf_acabar(&p);
    for (int hilos = 1; hilos <= 4; hilos *= 4) {
        bp_doc *d = pdf_abrir(&p);
        const unsigned antes = bp_mg_usadas;
        dibujar(d, 0, GRANDE, GRANDE, hilos, con);
        const unsigned salen = bp_mg_usadas - antes;
        dibujar(d, 1, GRANDE, GRANDE, hilos, sin);
        COMPROBAR(memcmp(con, sin, bytes) == 0, "lo que solo se prueba la primera vez, %d hilos: se cobra con cada una de la guardada", hilos);
        COMPROBAR(salen > 0, "lo que solo se prueba la primera vez, %d hilos: ninguna sale de la guardada", hilos);
        bp_close(d);
    }
    pdf_liberar(&p);
    free(con);
    free(sin);
    free(c.b);
    free(u.b);
    free(m.b);
    free(r[0].b);
    free(r[1].b);
}

/* Con formularios que heredan la opacidad y se pintan objeto a objeto: gastan de su propio tope, y al acabarse se componen enteros. En la
 * misma máscara que calculándolas. */
static void comprobar_heredados(void) {
    enum { GRANDE = 1100, USOS = 8, VECES = 90 };
    static const char suelto[] = "/E gs .31 .22 .83 rg 7 9 m 93 31 l 38 90 l f .92 .37 .13 rg 17 4 m 64 71 l 9 52 l f";
    const size_t bytes = (size_t)GRANDE * GRANDE * 4;
    uint8_t *con = malloc(bytes), *sin = malloc(bytes), *una = malloc(bytes);
    pdf p = {0};
    texto c = {0}, m = {0}, r[2] = {{0}, {0}};
    pdf_arbol(&p, 3, 5 + USOS, 2);
    mascara(&p);
    pdf_flujo(&p, suelto, strlen(suelto), FORMA "/Resources << " SUYOS ">> ");
    poner(&m, "/E gs");
    for (int i = 0; i < VECES; i++) poner(&m, " /A Do");
    poner(&m, " /D gs .5 g 0 0 100 60 re f");
    for (int i = 0; i < USOS; i++) {
        pdf_flujo(&p, m.b, m.n, GRUPO "/Resources << " SUYOS "/XObject << /A 4 0 R >> >> ");
        poner(&c, "q /M%d gs 0 0 .1 .1 re 99.9 99.9 .1 .1 re %d 5 9 90 re f Q\n", i, 10 * i);
        for (int k = 0; k < 2; k++) poner(&r[k], "/M%d << /SMask << /Type /Mask /S /Luminosity /G %d 0 R >> >> ", i, k ? 5 + i : 5);
    }
    for (int k = 0; k < 3; k++) { /* la tercera, solo con la última: ¿sale otra sin nada gastado? */
        char ultima[80];
        snprintf(ultima, sizeof(ultima), "q /M%d gs 0 0 .1 .1 re 99.9 99.9 .1 .1 re %d 5 9 90 re f Q\n", USOS - 1, 10 * (USOS - 1));
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R /Resources << /ExtGState << %s >> >> >>", 6 + USOS + 2 * k, r[k % 2].b);
        pdf_contenido(&p, k < 2 ? c.b : ultima);
    }
    pdf_acabar(&p);
    for (int hilos = 1; hilos <= 4; hilos *= 4) {
        bp_doc *d = pdf_abrir(&p);
        const unsigned antes = bp_mg_usadas;
        dibujar(d, 0, GRANDE, GRANDE, hilos, con);
        const unsigned salen = bp_mg_usadas - antes;
        dibujar(d, 1, GRANDE, GRANDE, hilos, sin);
        dibujar(d, 2, GRANDE, GRANDE, hilos, una);
        int otros = 0; /* en la franja de la última */
        for (int y = 100; y < GRANDE - 100; y++) {
            const size_t aqui = 4u * ((size_t)y * GRANDE + 11u * 10u * (USOS - 1) + 10u);
            otros += memcmp(con + aqui, una + aqui, 4 * 70) != 0;
        }
        COMPROBAR(memcmp(con, sin, bytes) == 0, "%d máscaras con formularios que heredan, %d hilos: distinta de calcularlas", USOS, hilos);
        COMPROBAR(salen > 0 && salen < USOS - 1, "%d máscaras con formularios que heredan, %d hilos: %u salen de la guardada", USOS, hilos, salen);
        COMPROBAR(otros > 0, "%d máscaras con formularios que heredan, %d hilos: no se acaba el tope", USOS, hilos);
        bp_close(d);
    }
    pdf_liberar(&p);
    free(con);
    free(sin);
    free(una);
    free(c.b);
    free(m.b);
    free(r[0].b);
    free(r[1].b);
}

int main(void) {
    comprobar_casos();
    comprobar_presupuesto();
    comprobar_repeticiones();
    comprobar_primera_vez();
    comprobar_heredados();
    return resultado("mascara_guardada");
}
