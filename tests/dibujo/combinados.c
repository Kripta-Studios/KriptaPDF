/* SPDX-License-Identifier: AGPL-3.0-only */
/* Formularios, patrones, máscaras suaves y letras Type 3 unos dentro de otros (Kripta Studios): el trabajo no se multiplica al pasar de
 * una clase a otra, el dibujo es el mismo con cualquier número de hilos y al repetirlo, y cabe en poca memoria.
 *  - 96 patrones encadenados, cada uno a través de 31 formularios encadenados;
 *  - 96 patrones con 31 formularios en la celda, y en cada uno el patrón siguiente;
 *  - árboles de doce niveles con cuatro hijos en cada uno, de letras, y de patrones y letras por turnos. Cada hijo se coloca con otra
 *    matriz, para que no valga lo guardado de su hermano.
 * Sale con 0 si todo va bien. */
#include "coste.h"

enum { LADO = 500, PATRONES = 96, FORMULARIOS = 31, NIVELES = 12, HIJOS = 4 };
#define FORMULARIO "/Type /XObject /Subtype /Form /BBox [0 0 200 200] "
#define CELDA "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 %d %d] /XStep %d /YStep %d "

/* La página: el objeto 3, y su contenido el 4. */
static void pagina(pdf *p, const char *recursos, const char *contenido) {
    pdf_arbol(p, 1, 3, 1);
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Contents 4 0 R /Resources << %s >> >>", recursos);
    pdf_contenido(p, contenido);
}

static void acabar(const char *caso, pdf *p, double tope) {
    pdf_acabar(p);
    ver_coste(caso, p, LADO, NULL, tope);
    pdf_liberar(p);
}

/* El patrón k es el objeto 5 + k (FORMULARIOS + 1), y sus formularios los siguientes. */
static int patron(int k) { return 5 + k * (FORMULARIOS + 1); }

static void encadenados(void) {
    pdf p = {0};
    pagina(&p, "/Pattern << /P 5 0 R >>", "/Pattern cs /P scn 0 0 200 200 re f");
    for (int k = 0; k < PATRONES; k++) {
        pdf_flujo(&p, "/F Do", 5, CELDA "/Resources << /XObject << /F %d 0 R >> >>", 50, 50, 50, 50, patron(k) + 1);
        for (int i = 0; i < FORMULARIOS; i++) {
            if (i + 1 < FORMULARIOS) {
                pdf_flujo(&p, "/F Do", 5, FORMULARIO "/Resources << /XObject << /F %d 0 R >> >>", patron(k) + i + 2);
            } else if (k + 1 < PATRONES) {
                pdf_flujo(&p, "/Pattern cs /P scn 0 0 200 200 re f", 35, FORMULARIO "/Resources << /Pattern << /P %d 0 R >> >>", patron(k + 1));
            } else {
                pdf_flujo(&p, "0 .5 0 rg 0 0 200 200 re f", 26, FORMULARIO);
            }
        }
    }
    acabar("96 patrones por 31 formularios, encadenados", &p, 1.0);
}

static void abanico(void) {
    pdf p = {0};
    texto r = {0}, c = {0};
    poner(&r, "/Pattern <<");
    for (int k = 0; k < PATRONES; k++) {
        poner(&r, " /P%d %d 0 R", k, patron(k));
        poner(&c, "/Pattern cs /P%d scn %d %d 20 20 re f\n", k, k % 10 * 20, k / 10 * 20);
    }
    poner(&r, " >>");
    pagina(&p, r.b, c.b);
    for (int k = 0; k < PATRONES; k++) {
        texto usa = {0}, tiene = {0};
        for (int i = 0; i < FORMULARIOS; i++) {
            poner(&usa, "/F%d Do ", i);
            poner(&tiene, "/F%d %d 0 R ", i, patron(k) + 1 + i);
        }
        pdf_flujo(&p, usa.b, usa.n, CELDA "/Resources << /XObject << %s >> >>", 160, 160, 160, 160, tiene.b);
        for (int i = 0; i < FORMULARIOS; i++) {
            char s[96];
            const bool ultimo = k + 1 == PATRONES;
            snprintf(s, sizeof(s), "%s %d %d 20 20 re f", ultimo ? "0 .5 0 rg" : "/Pattern cs /P scn", i % 8 * 20, i / 8 * 20);
            if (ultimo) pdf_flujo(&p, s, strlen(s), FORMULARIO);
            else pdf_flujo(&p, s, strlen(s), FORMULARIO "/Resources << /Pattern << /P %d 0 R >> >>", patron(k + 1));
        }
        free(usa.b);
        free(tiene.b);
    }
    free(r.b);
    free(c.b);
    acabar("96 patrones por 31 formularios en cada celda", &p, 1.0);
}

/* Lo que dibuja HIJOS veces el objeto n, de esa clase: F, formulario; G, con /Group; P, patrón; S, máscara; T, letra. */
static void usar(char clase, int n, texto *recursos, texto *contenido) {
    static const char *const dibuja[] = {"/X Do", "/X Do", "/Pattern cs /X scn 0 0 200 200 re f", "/X gs .5 g 0 0 200 200 re f",
                                         "BT /X 200 Tf (a) Tj ET"};
    static const char *const tiene[] = {"/XObject << /X %d 0 R >>", "/XObject << /X %d 0 R >>", "/Pattern << /X %d 0 R >>",
                                        "/ExtGState << /X << /SMask << /Type /Mask /S /Luminosity /G %d 0 R >> >> >>", "/Font << /X %d 0 R >>"};
    const int k = (int)(strchr("FGPST", clase) - "FGPST");
    const char *corte = strstr(tiene[k], "%d");
    anadir(recursos, tiene[k], (size_t)(corte - tiene[k]));
    poner(recursos, "%d%s", n, corte + 2);
    for (int i = 0; i < HIJOS; i++)
        poner(contenido, "q %.5f 0 0 %.5f %d %d cm %s Q\n", 0.99 - 0.007 * i, 0.98 - 0.005 * i, i, i / 2, dibuja[k]);
}

/* El nivel k es el objeto 5 + 2 k, de la clase clases[k % n]. */
static void arbol(const char *clases) {
    pdf p = {0};
    texto r = {0}, c = {0};
    const int n = (int)strlen(clases);
    usar(clases[0], 5, &r, &c);
    pagina(&p, r.b, c.b);
    for (int k = 0; k < NIVELES; k++) {
        const char clase = clases[k % n];
        r.n = c.n = 0;
        r.b[0] = c.b[0] = '\0';
        if (clase == 'T') poner(&c, "1000 0 d0 5 0 0 5 0 0 cm\n");
        if (k + 1 < NIVELES) usar(clases[(k + 1) % n], 7 + 2 * k, &r, &c);
        else poner(&c, "0 .6 0 rg 20 20 150 150 re f");
        if (clase == 'P') {
            pdf_flujo(&p, c.b, c.n, CELDA "/Resources << %s >>", 200, 200, 200, 200, r.b);
        } else if (clase == 'T') {
            pdf_objeto(&p, "<< /Type /Font /Subtype /Type3 /FontBBox [0 0 1000 1000] /FontMatrix [.001 0 0 .001 0 0] /FirstChar 97 /LastChar 97 "
                       "/Widths [1000] /Encoding << /Differences [97 /a] >> /CharProcs << /a %d 0 R >> /Resources << %s >> >>", p.n + 2, r.b);
        } else {
            pdf_flujo(&p, c.b, c.n, FORMULARIO "%s /Resources << %s >>", clase == 'F' ? "" : clase == 'G' ? "/Group << /S /Transparency /CS /DeviceRGB >>"
                      : "/Group << /S /Transparency /CS /DeviceGray >>", r.b);
        }
        if (clase == 'T') pdf_contenido(&p, c.b);
        else pdf_objeto(&p, "null");
    }
    free(r.b);
    free(c.b);
    char caso[64];
    snprintf(caso, sizeof(caso), "árbol %s", clases);
    acabar(caso, &p, 1.0);
}

int main(void) {
    encadenados();
    abanico();
    arbol("T");
    arbol("PT");
    return resultado("combinados");
}
