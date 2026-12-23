/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los grupos de transparencia no aislados y knockout (Kripta Studios; ISO 32000-1, 11.4). Cada página de
 * 100 x 100 se pinta con un fondo (0,8 0,6 0,4) y encima se dibuja un Form XObject con /Group; c = (0,5 1 0,25) y
 * c * fondo = (0,4 0,6 0,1). Se mira el color en dos puntos:
 *  1. Aislado y knockout, dos rellenos a /ca 0,5 (amarillo y verde): solo cuenta el segundo, 0,5 fondo + 0,5 verde.
 *  2. No aislado con c en Multiply: se funde con el fondo de la página, c * fondo.
 *  3. No aislado y knockout: azul opaco y, en la mitad izquierda, c en Multiply, que se funde con el fondo de la
 *     página y no con el azul (c * fondo a la izquierda, azul a la derecha).
 *  4. Aislado con c en Multiply: se funde con el transparente, sale c.
 *  5. No aislado sin modos de fusión propios que dibuja el grupo de 2: el de dentro se funde con el fondo de la página.
 *  6. El grupo de 2 dibujado con /ca 0,5: mitad fondo, mitad c * fondo.
 *  7. Aislado y knockout: azul y, en la mitad izquierda, c en Multiply: a la izquierda c (contra el transparente).
 *  8. Aislado y knockout: rojo y, en la mitad izquierda, un relleno con /ca 0: deja ver el fondo de la página.
 *  9. El grupo de 2 con una máscara suave de luminancia 0,5: como 6.
 * 10. Fondo rojo a la izquierda y (0,2 0,8 1) a la derecha; el grupo de 2, de 50 de ancho, solo a la derecha:
 *     rojo a la izquierda, (0,1 0,8 0,25) a la derecha (el fondo del grupo se toma en su sitio).
 * Cada página, igual con 1 y con 8 hilos.
 * Aparte, dos páginas con el mismo formulario, que dibuja el grupo de 2: la primera gasta antes el presupuesto de los
 * grupos y la segunda no. Cada una sale igual sola que después de la otra. Sale con 0 si todo va bien. */
#include "prueba.h"

enum { LADO = 100 };

#define FONDO "0.8 0.6 0.4 rg 0 0 100 100 re f "
#define C "0.5 1 0.25 rg "
#define MULT "/ExtGState << /M << /BM /Multiply >> >>"
#define GRUPO_C "/XObject << /Fm 24 0 R >>"

typedef struct pagina {
    const char *recursos, *contenido;
    int x[2], y[2];          /* puntos que se miran, en el espacio de la página */
    uint8_t rgb[2][3];       /* color esperado en cada uno */
} pagina;

static const pagina paginas[] = {
    {"<< /XObject << /Fm 23 0 R >> >>", FONDO "/Fm Do", {50, 50}, {50, 50}, {{102, 179, 51}, {102, 179, 51}}},
    {"<< " GRUPO_C " >>", FONDO "/Fm Do", {50, 50}, {50, 50}, {{102, 153, 26}, {102, 153, 26}}},
    {"<< /XObject << /Fm 25 0 R >> >>", FONDO "/Fm Do", {25, 75}, {50, 50}, {{102, 153, 26}, {0, 0, 255}}},
    {"<< /XObject << /Fm 26 0 R >> >>", FONDO "/Fm Do", {50, 50}, {50, 50}, {{128, 255, 64}, {128, 255, 64}}},
    {"<< /XObject << /Fm 27 0 R >> >>", FONDO "/Fm Do", {50, 50}, {50, 50}, {{102, 153, 26}, {102, 153, 26}}},
    {"<< " GRUPO_C " /ExtGState << /H << /ca 0.5 >> >> >>", FONDO "/H gs /Fm Do", {50, 50}, {50, 50},
     {{153, 153, 64}, {153, 153, 64}}},
    {"<< /XObject << /Fm 28 0 R >> >>", FONDO "/Fm Do", {25, 75}, {50, 50}, {{128, 255, 64}, {0, 0, 255}}},
    {"<< /XObject << /Fm 29 0 R >> >>", FONDO "/Fm Do", {25, 75}, {50, 50}, {{204, 153, 102}, {255, 0, 0}}},
    {"<< " GRUPO_C " /ExtGState << /S << /SMask << /S /Luminosity /G 30 0 R >> >> >> >>", FONDO "/S gs /Fm Do",
     {50, 50}, {50, 50}, {{153, 153, 64}, {153, 153, 64}}},
    {"<< /XObject << /Fm 31 0 R >> >>", "1 0 0 rg 0 0 50 100 re f 0.2 0.8 1 rg 50 0 50 100 re f q 1 0 0 1 50 0 cm /Fm Do Q",
     {25, 75}, {50, 50}, {{255, 0, 0}, {26, 204, 64}}},
};
enum { NPAG = sizeof(paginas) / sizeof(paginas[0]) };

/* Formularios (no pueden ir directos), numerados a partir de 3 + 2 * NPAG = 23. */
typedef struct forma {
    const char *dicc, *cont;
} forma;
#define F(caja, grupo, recursos, cont)                                                                              \
    {"/Type /XObject /Subtype /Form /BBox [" caja "] /Group << /S /Transparency " grupo " >> /Resources << " recursos " >>", cont}
static const forma formas[] = {
    F("0 0 100 100", "/I true /K true", "/ExtGState << /A << /ca 0.5 >> >>",
      "/A gs 1 1 0 rg 0 0 100 100 re f 0 0.8 0 rg 0 0 100 100 re f"),
    F("0 0 100 100", "/I false", MULT, "/M gs " C "0 0 100 100 re f"),
    F("0 0 100 100", "/K true", MULT, "0 0 1 rg 0 0 100 100 re f /M gs " C "0 0 50 100 re f"),
    F("0 0 100 100", "/I true", MULT, "/M gs " C "0 0 100 100 re f"),
    F("0 0 100 100", "", GRUPO_C, "/Fm Do"),
    F("0 0 100 100", "/I true /K true", MULT, "0 0 1 rg 0 0 100 100 re f /M gs " C "0 0 50 100 re f"),
    F("0 0 100 100", "/I true /K true", "/ExtGState << /Z << /ca 0 >> >>", "1 0 0 rg 0 0 100 100 re f /Z gs 0 0 50 100 re f"),
    F("0 0 100 100", "/CS /DeviceGray", "", "0.5 g 0 0 100 100 re f"),
    F("0 0 50 100", "", MULT, "/M gs " C "0 0 50 100 re f"),
};
enum { NFORMAS = sizeof(formas) / sizeof(formas[0]) };
_Static_assert(3 + 2 * NPAG == 23, "las páginas citan el primer formulario como 23 0 R");

static pdf pdf_de_prueba(void) {
    pdf p = {0};
    pdf_arbol(&p, NPAG, 3, 2);
    for (int i = 0; i < NPAG; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Resources %s /Contents %d 0 R >>",
                   paginas[i].recursos, 4 + 2 * i);
        pdf_contenido(&p, paginas[i].contenido);
    }
    for (int i = 0; i < NFORMAS; i++) pdf_flujo(&p, formas[i].cont, strlen(formas[i].cont), "%s", formas[i].dicc);
    pdf_acabar(&p);
    return p;
}

/* Página 0: un grupo knockout de 500 objetos agota el presupuesto (cada uno cuesta la página entera) y detrás el
 * formulario 7, a la mitad para que vaya por su textura. Página 1: solo el formulario 7. */
static pdf pdf_presupuesto(void) {
    pdf p = {0};
    texto caro = {0};
    for (int i = 0; i < 500; i++) anadir(&caro, "0 0 1 1 re f ", 13);
    pdf_arbol(&p, 2, 3, 2);
    for (int i = 0; i < 2; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R"
                       " /Resources << /XObject << /T 7 0 R /Caro 9 0 R >> >> >>", 4 + 2 * i);
        pdf_contenido(&p, i == 0 ? "/Caro Do 0.5 0 0 0.5 0 0 cm /T Do" : "0.5 0 0 0.5 0 0 cm /T Do");
    }
    const char *t = FONDO "/Fm Do", *fm = "/M gs " C "0 0 100 100 re f";
    pdf_flujo(&p, t, strlen(t), "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << /XObject << /Fm 8 0 R >> >>");
    pdf_flujo(&p, fm, strlen(fm), "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Group << /S /Transparency >>"
                                  " /Resources << " MULT " >>");
    pdf_flujo(&p, caro.b, caro.n, "/Type /XObject /Subtype /Form /BBox [0 0 100 100]"
                                  " /Group << /S /Transparency /I true /K true >> /Resources << >>");
    free(caro.b);
    pdf_acabar(&p);
    return p;
}

static void probar_presupuesto(void) {
    static uint8_t sola[2][LADO * LADO * 4], a[LADO * LADO * 4];
    pdf doc = pdf_presupuesto();
    for (int p = 0; p < 2; p++) {
        bp_doc *d = pdf_abrir(&doc);
        dibujar(d, p, LADO, LADO, 1, sola[p]);
        bp_close(d);
    }
    comprobar_punto(sola[1], LADO, 1, 25, 25, (const uint8_t[3]){102, 153, 26}, 2);
    COMPROBAR(memcmp(sola[0], sola[1], sizeof(a)) != 0, "la página cara no agota el presupuesto");
    for (int primera = 0; primera < 2; primera++) {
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

int main(void) {
    pdf doc = pdf_de_prueba();
    bp_doc *d = pdf_abrir(&doc);
    static uint8_t a[LADO * LADO * 4];
    for (int p = 0; p < NPAG; p++) {
        dibujar_igual(d, p, LADO, a);
        for (int k = 0; k < 2; k++) {
            comprobar_punto(a, LADO, p, paginas[p].x[k], paginas[p].y[k], paginas[p].rgb[k], 2);
        }
    }
    bp_close(d);
    pdf_liberar(&doc);
    probar_presupuesto();
    return resultado("grupos");
}
