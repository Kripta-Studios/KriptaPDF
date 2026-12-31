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

/* Página 0: un grupo knockout de 8000 objetos agota el presupuesto (cada uno cuesta un dieciseisavo de la página; si no
 * hubiera ningún estado con alfa, no se pintaría como knockout) y detrás el formulario 7, a la mitad para que vaya por su textura.
 * Página 1: solo el formulario 7. */
static pdf pdf_presupuesto(void) {
    pdf p = {0};
    texto caro = {0};
    for (int i = 0; i < 8000; i++) anadir(&caro, "0 0 1 1 re f ", 13);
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
                                  " /Group << /S /Transparency /I true /K true >> /Resources << /ExtGState << /A << /ca .5 >> >> >>");
    free(caro.b);
    pdf_acabar(&p);
    return p;
}

/* Página 0: una textura cuya máscara suave es el formulario 9. Página 1: ese formulario, pintado del mismo tamaño y guardado. La página 0 sale
 * igual se haya visto antes la otra o no. */
static void probar_mascara_pintada(void) {
    enum { L = 400 };
    static uint8_t sola[L * L * 4], a[L * L * 4];
    pdf doc = {0};
    pdf_arbol(&doc, 2, 3, 2);
    for (int i = 0; i < 2; i++) {
        pdf_objeto(&doc, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R /Resources << /XObject << /T %d 0 R >> >> >>",
                   4 + 2 * i, 7 + i);
        pdf_contenido(&doc, "q .3 .4 -.4 .3 60 15 cm /T Do Q");
    }
    const char *con = "/S gs .1 .2 .7 rg 0 0 100 100 re f", *pinta = "/F Do",
               *f = ".87 .43 .21 rg 3 3 m 97 20 l 60 91 l f .5 .77 .31 rg 20 30 m 90 45 l 33 80 l f";
    pdf_flujo(&doc, con, strlen(con), "/Type /XObject /Subtype /Form /BBox [0 0 100 100]"
                                      " /Resources << /ExtGState << /S << /SMask << /Type /Mask /S /Luminosity /G 9 0 R >> >> >> >>");
    pdf_flujo(&doc, pinta, strlen(pinta), "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << /XObject << /F 9 0 R >> >>");
    pdf_flujo(&doc, f, strlen(f), "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Group << /S /Transparency /CS /DeviceRGB >>");
    pdf_acabar(&doc);
    for (int antes = 0; antes < 2; antes++) {
        bp_doc *d = pdf_abrir(&doc);
        if (antes) dibujar(d, 1, L, L, 1, a);
        dibujar(d, 0, L, L, 1, antes ? a : sola);
        bp_close(d);
    }
    COMPROBAR(memcmp(a, sola, sizeof(a)) == 0, "una máscara sale distinta si su formulario se ha pintado antes");
    pdf_liberar(&doc);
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

/* ISO 32000-1, 11.4.6 y 11.6.4. Azul al 50 % sobre rojo en un grupo knockout aislado.
 * Como opacidad sustituye al rojo por azul semitransparente sobre el blanco de la página.
 * Como forma conserva la mitad de rojo. El cero de una /Mask siempre recorta la forma. */
static void probar_alfa_forma(void) {
    pdf p = {0};
    pdf_arbol(&p, 2, 3, 2);
    for (int i = 0; i < 2; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R"
                       " /Resources << /ExtGState << /A << /AIS true >> >> /XObject << /F 7 0 R >> >> >>", 4 + 2 * i);
        pdf_contenido(&p, i == 0 ? "/F Do" : "/A gs /F Do");
    }
    static const char grupo[] =
        "1 0 0 rg 0 0 100 100 re f "
        "q 50 0 0 20 0 80 cm /S Do Q q /A gs 50 0 0 20 50 80 cm /S Do Q "
        "q /O gs 50 0 0 20 0 60 cm /Z Do Q q /A gs 50 0 0 20 50 60 cm /Z Do Q "
        "q /M gs 50 0 0 20 0 40 cm /I Do Q q /A gs /M gs 50 0 0 20 50 40 cm /I Do Q "
        "0 0 1 rg q /C gs 0 20 50 20 re f Q q /A gs /C gs 50 20 50 20 re f Q "
        "q 25 0 20 20 re W n 50 0 0 20 0 0 cm /Z Do Q "
        "q /O gs 25 0 0 20 50 0 cm /E Do 1 0 0 1 1 0 cm /K Do Q";
    pdf_flujo(&p, grupo, sizeof(grupo) - 1, "/Type /XObject /Subtype /Form /BBox [0 0 100 100]"
              " /Group << /S /Transparency /I true /K true /CS /DeviceRGB >>"
              " /Resources << /ExtGState << /A << /AIS true >> /O << /AIS false >> /C << /ca 0.5 >>"
              " /M << /SMask << /S /Luminosity /G 16 0 R >> >> >>"
              " /XObject << /S 8 0 R /Z 9 0 R /I 10 0 R /E 11 0 R /K 12 0 R >> >>");
    static const char *const mascaras[] = {"/SMask 13 0 R", "/SMask 14 0 R", "", "/Mask 15 0 R", "/Mask [0 0 0 0 255 255]"};
    for (int i = 0; i < 5; i++)
        pdf_flujo(&p, "\0\0\xff", 3, "/Type /XObject /Subtype /Image /Width 1 /Height 1 /BitsPerComponent 8"
                  " /ColorSpace /DeviceRGB %s", mascaras[i]);
    for (int i = 0; i < 2; i++)
        pdf_flujo(&p, i ? "\0" : "\x80", 1, "/Type /XObject /Subtype /Image /Width 1 /Height 1 /BitsPerComponent 8"
                  " /ColorSpace /DeviceGray");
    pdf_flujo(&p, "\xff", 1, "/Type /XObject /Subtype /Image /Width 1 /Height 1 /ImageMask true /BitsPerComponent 1");
    static const char gris[] = "0.5 g 0 0 100 100 re f";
    pdf_flujo(&p, gris, sizeof(gris) - 1, "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << >>"
              " /Group << /S /Transparency /I true /CS /DeviceGray >>");
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    static uint8_t px[LADO * LADO * 4];
    static const uint8_t forma[] = {127, 0, 128}, opacidad[] = {127, 127, 255}, rojo[] = {255, 0, 0}, blanco[] = {255, 255, 255};
    for (int i = 0; i < 2; i++) {
        dibujar_igual(d, i, LADO, px);
        for (int y = 30; y <= 90; y += 20) {
            if (y == 70) continue;
            comprobar_punto(px, LADO, i, 25, y, i ? forma : opacidad, 1);
            comprobar_punto(px, LADO, i, 75, y, forma, 1);
        }
        comprobar_punto(px, LADO, i, 25, 70, blanco, 0);
        comprobar_punto(px, LADO, i, 75, 70, rojo, 0);
        comprobar_punto(px, LADO, i, 10, 10, rojo, 0);
        comprobar_punto(px, LADO, i, 35, 10, i ? rojo : blanco, 0);
        comprobar_punto(px, LADO, i, 60, 10, rojo, 0);
        comprobar_punto(px, LADO, i, 85, 10, rojo, 0);
    }
    bp_close(d);
    pdf_liberar(&p);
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
    probar_mascara_pintada();
    probar_alfa_forma();
    return resultado("grupos");
}
