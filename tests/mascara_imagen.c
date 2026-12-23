/* SPDX-License-Identifier: AGPL-3.0-only */
/* ISO 32000-1, tabla 89 y 11.6.4.3. La máscara propia de una imagen sustituye a la del estado gráfico
 * solo para esa imagen. Se mantienen el recorte, el alfa constante y el modo de fusión. */
#include "prueba.h"

enum { LADO = 100 };

int main(void) {
    pdf p = {0};
    pdf_arbol(&p, 2, 3, 10);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R"
                  " /Resources << /ExtGState << /G << /SMask << /S /Luminosity /G 5 0 R >>"
                  " /ca 0.5 /BM /Multiply >> >> /XObject << /S 6 0 R /M 7 0 R /C 8 0 R /N 9 0 R /D 10 0 R >> >> >>");
    /* Rojo sobre azul en Multiply da negro. La máscara del estado es negra y oculta lo que no la sustituye. */
    pdf_contenido(&p, "0 0 1 rg 0 0 100 100 re f /G gs "
                      "q 20 0 0 100 0 0 cm /S Do Q "
                      "q 20 0 0 100 20 0 cm /M Do Q "
                      "q 20 0 0 100 40 0 cm /C Do Q "
                      "q 20 0 0 100 60 0 cm /N Do Q "
                      "q 80 50 20 50 re W n 20 0 0 100 80 0 cm /D Do Q");
    static const char negro[] = "0 g 0 0 100 100 re f";
    pdf_flujo(&p, negro, sizeof(negro) - 1, "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << >>"
              " /Group << /S /Transparency /I true /CS /DeviceGray >>");
    static const char *mascaras[] = {
        "/SMask 11 0 R", "/Mask 12 0 R", "/Mask [0 0 0 0 0 0]", "", "/SMask 11 0 R /Mask [255 255 0 0 0 0]"
    };
    for (int i = 0; i < 5; i++)
        pdf_flujo(&p, "\xff\0\0", 3, "/Type /XObject /Subtype /Image /Width 1 /Height 1 /BitsPerComponent 8"
                  " /ColorSpace /DeviceRGB %s", mascaras[i]);
    pdf_flujo(&p, "\x80", 1, "/Type /XObject /Subtype /Image /Width 1 /Height 1 /BitsPerComponent 8"
              " /ColorSpace /DeviceGray");
    pdf_flujo(&p, "\0", 1, "/Type /XObject /Subtype /Image /Width 1 /Height 1 /ImageMask true /BitsPerComponent 1");
    /* En un grupo knockout se aplica la máscara del estado al componer cada objeto en el grupo.
     * También aquí la imagen S la sustituye y la siguiente N vuelve a usar la del estado. */
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 14 0 R"
                  " /Resources << /XObject << /F 15 0 R >> >> >>");
    pdf_contenido(&p, "/F Do");
    static const char grupo[] = "/G gs 50 0 0 100 0 0 cm /S Do 1 0 0 1 1 0 cm /N Do";
    pdf_flujo(&p, grupo, sizeof(grupo) - 1, "/Type /XObject /Subtype /Form /BBox [0 0 100 100]"
              " /Group << /S /Transparency /I true /K true /CS /DeviceRGB >>"
              " /Resources << /ExtGState << /G << /SMask << /S /Luminosity /G 5 0 R >> >> >>"
              " /XObject << /S 6 0 R /N 9 0 R >> >>");
    pdf_acabar(&p);

    bp_doc *d = pdf_abrir(&p);
    static uint8_t px[LADO * LADO * 4];
    dibujar_igual(d, 0, LADO, px);
    static const uint8_t azul[] = {0, 0, 255}, mitad[] = {0, 0, 128}, cuarto[] = {0, 0, 191};
    comprobar_punto(px, LADO, 0, 10, 50, cuarto, 1);
    comprobar_punto(px, LADO, 0, 30, 50, mitad, 1);
    comprobar_punto(px, LADO, 0, 50, 50, mitad, 1);
    comprobar_punto(px, LADO, 0, 70, 50, azul, 0);
    comprobar_punto(px, LADO, 0, 90, 75, cuarto, 1);
    comprobar_punto(px, LADO, 0, 90, 25, azul, 0);
    dibujar_igual(d, 1, LADO, px);
    comprobar_punto(px, LADO, 1, 25, 50, (const uint8_t[]){255, 127, 127}, 1);
    comprobar_punto(px, LADO, 1, 75, 50, (const uint8_t[]){255, 255, 255}, 0);
    bp_close(d);
    pdf_liberar(&p);
    return resultado("mascara_imagen");
}
