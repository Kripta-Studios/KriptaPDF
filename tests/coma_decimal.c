/* SPDX-License-Identifier: AGPL-3.0-only */
/* Con un programa que ha puesto coma decimal (setlocale), una página se ve igual que con punto (Kripta Studios): el contenido que
 * escribe el motor para las apariencias de las anotaciones, para las que no la traen, para los campos y para la /BBox de un formulario
 * grande es PDF, y ahí el separador es siempre el punto (ISO 32000-1, 7.3.3). Sale con 0 si va bien y con 77, que CTest da por
 * saltada, si el sistema no tiene ningún idioma con coma. */
#include <locale.h>
#include "prueba.h"

enum { LADO = 300 };

static const struct caso {
    const char *nombre, *anot;
} casos[] = {
    {"apariencia con matriz de decimales", "/Subtype /Stamp /Rect [10.5 20.25 80.75 60.5] /AP << /N 4 0 R >>"},
    {"rectángulo sin apariencia", "/Subtype /Square /Rect [10.5 20.25 80.75 60.5] /C [.8 .25 .1] /IC [.2 .7 .35] /BS << /W 2.5 >>"},
    {"línea con puntas", "/Subtype /Line /Rect [5 5 95 95] /L [10.5 20.25 80.75 60.5] /LE [/OpenArrow /Circle] /C [.1 .25 .8] /BS << /W 1.5 >>"},
    {"campo de texto con fondo y borde", "/Subtype /Widget /FT /Tx /V (Hola, 1,5) /DA (/Helv 13.5 Tf .8 .25 .1 rg) /Q 1 /Rect [5.5 20.25 90.75 60.5]"
                                         " /MK << /BG [.9 .95 .8] /BC [.3 .4 .5] >> /BS << /W 1.5 >>"},
    {"nota de texto en varias líneas", "/Subtype /FreeText /Contents (uno, dos y tres) /DA (/TiRo 11.5 Tf .25 g) /Rect [5.5 20.25 60.75 80.5]"},
    {"formulario grande con /BBox de decimales", NULL},
};
enum { N = sizeof(casos) / sizeof(casos[0]) };

int main(void) {
    static const char *const idiomas[] = {"es_ES.UTF-8", "es_ES.utf8", "de_DE.UTF-8", "de_DE.utf8", "fr_FR.UTF-8", "fr_FR.utf8", "es_ES", "de_DE", "Spanish_Spain", "German_Germany"};
    pdf o = {0};
    texto hijas = {0};
    for (int i = 0; i < N; i++) poner(&hijas, " %d 0 R", 6 + i);
    pdf_objeto(&o, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&o, "<< /Type /Pages /Count %d /MediaBox [0 0 100 100] /Kids [%s ] >>", N, hijas.b);
    free(hijas.b);
    pdf_contenido(&o, "q /F Do Q");
    pdf_flujo(&o, "0 0 1 rg 0 0 7 3 re f 1 0 0 rg 1 1 2 1 re f", 43, "/Type /XObject /Subtype /Form /BBox [0 0 7 3]");
    texto grande = {0}; /* desde 4 MB comprimidos se lee con varios hilos, y el recorte a la /BBox se escribe como contenido */
    for (int i = 0; i < 150000; i++) poner(&grande, "0.%d 0.%d 0.5 rg %d.%d %d.%d 1.5 1.25 re f\n", i % 10, i / 7 % 10, i * 7 % 100, i % 10, i * 13 / 100 % 100, i % 9);
    texto z = zlib_sin_comprimir(grande.b, grande.n);
    COMPROBAR(z.n > 4u << 20, "el formulario grande ocupa %zu", z.n);
    pdf_flujo(&o, z.b, z.n, "/Type /XObject /Subtype /Form /BBox [10.5 20.25 80.75 60.5] /Filter /FlateDecode");
    free(z.b);
    free(grande.b);
    for (int i = 0; i < N; i++) {
        if (casos[i].anot) pdf_objeto(&o, "<< /Type /Page /Parent 2 0 R /Annots [<< /Type /Annot %s >>] >>", casos[i].anot);
        else pdf_objeto(&o, "<< /Type /Page /Parent 2 0 R /Contents 3 0 R /Resources << /XObject << /F 5 0 R >> >> >>");
    }
    pdf_acabar(&o);
    static uint8_t px[N][LADO * LADO * 4], con[LADO * LADO * 4];
    bp_doc *d = pdf_abrir(&o);
    for (int i = 0; i < N; i++) {
        dibujar(d, i, LADO, LADO, 1, px[i]);
        int tinta = 0;
        for (int k = 0; k < LADO * LADO; k++) tinta += px[i][4 * k] < 250;
        COMPROBAR(tinta > 100, "%s: con punto pinta %d píxeles", casos[i].nombre, tinta);
    }
    bp_close(d);
    size_t k = 0;
    while (k < sizeof(idiomas) / sizeof(idiomas[0]) && !(setlocale(LC_ALL, idiomas[k]) && strcmp(localeconv()->decimal_point, ",") == 0)) k++;
    if (k == sizeof(idiomas) / sizeof(idiomas[0])) {
        printf("coma_decimal: no hay ningún idioma con coma decimal; sin probar\n");
        pdf_liberar(&o);
        return fallos ? 1 : 77;
    }
    d = pdf_abrir(&o);
    for (int i = 0; i < N; i++) {
        for (int hilos = 1; hilos <= 8; hilos += 7) {
            dibujar(d, i, LADO, LADO, hilos, con);
            COMPROBAR(memcmp(px[i], con, sizeof(con)) == 0, "%s: con coma decimal y %d hilos no sale igual", casos[i].nombre, hilos);
        }
    }
    bp_close(d);
    setlocale(LC_ALL, "C");
    pdf_liberar(&o);
    return resultado("coma_decimal");
}
