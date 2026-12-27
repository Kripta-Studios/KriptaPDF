/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las rayas hechas con imágenes de menos de un píxel (Kripta Studios). De 0,3 píxeles de alto o de ancho, sin máscara, con
 * una /SMask de 1 bit o de plantilla: se ven todas, caiga donde caiga cada una, en la fila o la columna en la que están, y las que ya
 * se veían no cambian de sitio. También si la matriz las tuerce una millonésima. No las que pintan a medias, con transparencia
 * (dentro de un recorte tampoco; sin transparencia, un recorte no quita ninguna) ni las tiras de una trama, que juntas en una fila
 * pesarían varias veces: la media de una trama en tiras es la que es. Ni los módulos de un código QR, de menos de un píxel por los
 * dos lados: su media tampoco cambia. Y un trozo de la página lleva los mismos píxeles que la página entera.
 * Las torcidas algo más, dentro de un recorte recto, salen iguales con cualquier número de hilos. Y en una figura cortada en tiras igual
 * de largas que se montan, la que no pisa ningún centro no tapa la fila que ha pintado la anterior; sobre un fondo, una raya sí se ve.
 * Y también si lo que hay antes en su fila es una tira que no pinta, está fuera de su recorte o ha quedado tapada;
 * tampoco pinta en ella la que acaba justo en su centro, que sería en unos trozos de la página sí y en otros no; la que lo pisa, aunque
 * sea por media milésima, sí; y una que se lee a trozos, que no va por centros, no se sale de su sitio;
 * una que no deja marca (/Separation /None) entre dos que se montan no corta la figura;
 * y si no se sabe, por haber otra imagen torcida por medio, lo mismo en la página que en un trozo en el que esa no cae. */
#include <math.h>
#include "prueba.h"

enum { LADO = 100, RAYAS = 24, TIPOS = 7, TRANSPARENTE = TIPOS, RECORTADA, OPACA, TRAMA, MODULOS, VENTANA, TORCIDA, TIRAS, FONDO, TAPADAS, COMUN, CENTRO, PISA, MARGEN, TROZOS, SOLAPE, PAG };
#define IMAGEN(ancho, resto, datos) "<< /Type /XObject /Subtype /Image /Width " #ancho " /Height 1 " resto \
                                    " /Filter /ASCIIHexDecode /Length %d >>\nstream\n" datos "\nendstream"

/* dónde empieza cada línea, y su fila o su columna */
static const struct { double en; int pixel; } montadas[4] = {{19.93, 79}, {30.17, 69}, {18.93, 19}, {39.17, 39}};
/* las que no se montan: se tocan */
static const struct { double en, alto; int pixel; } tocadas[2] = {{59.62, 0.9, 39}, {69.62, 0.24, 29}};

/* una tira que tiene el centro de la fila en la que cae una raya, a 0,3 por debajo, y que no está a la vista */
static const char *const tapadas[] = {"q 50 0 0 0.88 40 %d.32 cm /H Do Q", "q 50 0 0 0.88 40 %d.32 cm /E Do Q", "q 0 0 5 5 re W n q 50 0 0 0.88 40 %d.32 cm /N Do Q Q",
                                      "q 50 0 0 0.88 40 %1$d.32 cm /N Do Q 1 g 40 %1$d 50 5 re f", "q 50 0 0 0.88 40 %d.32 cm /N Do Q /R Do",
                                      "q 50 0 0 0.88 40 %1$d.32 cm /N Do Q q /G gs 50 0 0 5 40 %1$d cm /N Do Q",
                                      "q 50 0 0 0.88 40 %d.32 cm /N Do Q q 3 1 -1 3 10 2 cm /N Do Q", "q 50 0 0 0.88 40 %d.32 cm /S Do Q"};
enum { TAPADA = sizeof(tapadas) / sizeof(*tapadas) };

static double oscuro(const uint8_t *px, int lado, int x, int y) { return (255 - px[4 * (y * lado + x)]) / 255.0; }

int main(void) {
    pdf p = {0};
    pdf_arbol(&p, PAG, 3, 2);
    const int im = 3 + 2 * PAG;
    char rec[400];
    snprintf(rec, sizeof(rec), "/Resources << /ExtGState << /G << /ca 0.5 >> >> /XObject << /P %d 0 R /Q %d 0 R /T %d 0 R /A %d 0 R /B %d 0 R /N %d 0 R /H %d 0 R /E %d 0 R /R %d 0 R /S %d 0 R /V %d 0 R >> >>",
             im, im + 1, im + 3, im + 4, im + 5, im + 6, im + 7, im + 9, im + 10, im + 11, im + 12);
    for (int i = 0; i < PAG; i++) {
        texto c = {0};
        if (i == TRANSPARENTE) poner(&c, "/G gs ");
        if (i == RECORTADA) poner(&c, "-10 -10 m 300 -10 l 0 300 l h W n /G gs ");
        if (i == OPACA) poner(&c, "-10 -10 m 300 -10 l 0 300 l h W n ");
        for (int k = 0; k < RAYAS && i <= OPACA; k++) {
            const double de = 2.0 + 4.05 * k;
            if (i < TIPOS - 1 && (i & 1)) poner(&c, "q 0.3 0 0 100 %.2f 0 cm /%c Do Q\n", de, "PQT"[i / 2]);
            else poner(&c, "q 100 %s 0 0.3 0 %.2f cm /%c Do Q\n", i == TIPOS - 1 ? "0.0000001" : "0", de, i < TIPOS - 1 ? "PQT"[i / 2] : 'P');
        }
        for (int k = 0; k < 416 && i == TRAMA; k++) poner(&c, "q 100 0 0 0.24 0 %.2f cm /%c Do Q\n", 0.24 * k, k & 1 ? 'A' : 'B');
        for (int k = 0; k < 10000 && i == MODULOS; k++)
            if ((k / 100 + k) % 2 == 0) poner(&c, "q 0.4 0 0 0.4 %.1f %.1f cm /P Do Q\n", 0.4 * (k % 100), 0.4 * (k / 100));
        for (int k = 0; k < 49 && i == VENTANA; k++) poner(&c, "q 100 0 0 0.3 0 %.2f cm /P Do Q\n", 1.85 + 2.0 * k);
        for (int k = 0; k < 16 && i == TORCIDA; k++) poner(&c, "q 30 10 40 80 re W n 64 0 .00006 .011 12 %.3f cm /P Do Q\n", 12.007 + 4.9 * k);
        /* una línea negra en una fila (o columna) y la tira blanca que se le monta 0,3 píxeles, hacia abajo y hacia arriba */
        for (int k = 0; k < 4 && (i == TIRAS || i == SOLAPE); k++) {
            const char *en = k < 2 ? "q 50 0 0 0.9 40 %.2f cm /%c Do Q\n" : "q 0.9 0 0 50 %.2f 40 cm /%c Do Q\n";
            poner(&c, en, montadas[k].en, 'P');
            if (i == SOLAPE) poner(&c, en, montadas[k].en + (k & 1 ? -0.3 : 0.3), 'S');
            poner(&c, en, montadas[k].en + (k & 1 ? -0.6 : 0.6), 'N');
        }
        for (int k = 0; k < 2 && i == TIRAS; k++) {
            poner(&c, "q 50 0 0 0.9 40 %.2f cm /P Do Q\n", tocadas[k].en);
            for (int t = 0; t < 2; t++) poner(&c, "q 50 0 0 %.2f 40 %.2f cm /N Do Q\n", tocadas[k].alto, tocadas[k].en + 0.9 + t * tocadas[k].alto);
        }
        /* encima de un fondo, y pegada a una imagen */
        if (i == FONDO) poner(&c, "q 50 0 0 40 40 20 cm /N Do Q q 50 0 0 0.3 40 40.1 cm /P Do Q q 20 0 0 40 5 20 cm /N Do Q q 20 0 0 0.3 5 60 cm /P Do Q\n");
        for (int k = 0; k < 9 && i == COMUN; k++) { /* un borde de la raya es el de la tira en la que está: arriba, abajo, a los lados */
            const double y = 10 * k + 5 + 0.013 * k;
            poner(&c, "q 30 0 0 0.65 5 %.3f cm /N Do Q q 30 0 0 0.25 5 %.3f cm /P Do Q\n", y + 0.2, y + 0.2);
            poner(&c, "q 30 0 0 0.65 40 %.3f cm /N Do Q q 30 0 0 0.25 40 %.3f cm /P Do Q\n", y + 0.15, y + 0.55);
            poner(&c, "q 0.65 0 0 5 %.3f %d cm /N Do Q q 0.25 0 0 5 %.3f %d cm /P Do Q\n", 75.2 + 2.007 * k, 10 * k + 2, 75.2 + 2.007 * k, 10 * k + 2);
            /* y una tira que se toca con otra justo cuatro veces más gruesa */
            poner(&c, "q 30 0 0 0.8 5 %.3f cm /N Do Q q 30 0 0 0.2 5 %.3f cm /P Do Q\n", 10 * k + 7.02 + 0.005 * k, 10 * k + 7.82 + 0.005 * k);
        }
        /* la negra tiene el centro de la fila (o de la columna), y la blanca que la sigue acaba, o empieza, justo en él */
        const double pisa = i == PISA ? 0.0005 : 0.0;
        for (int k = 0; k < 36 && (i == CENTRO || i == PISA); k++) {
            const double s = 0.37 + 0.09 * (k % 7), en = (k < 18 ? 5 * k + 4.5 : 5 * (k - 18) + 6.5), de = k & 1 ? en - 0.8 + pisa : en - pisa;
            const char *caja = k < 18 ? "q 30 0 0 %.9f 5 %.9f cm /%c Do Q\n" : "q %.9f 0 0 30 %.9f 5 cm /%c Do Q\n";
            poner(&c, "q %.2f 0 0 %.2f 0 0 cm\n", k < 18 ? 1.0 : s, k < 18 ? s : 1.0);
            poner(&c, caja, 0.7 / s, (k & 1 ? en - 0.2 : en - 0.5) / s, 'P');
            poner(&c, caja, 0.8 / s, de / s, 'N');
            poner(&c, "Q\n");
        }
        /* la que pisa el centro por una millonésima de píxel justa, y la grande que cabe entre dos centros, en una fila de otra */
        for (int k = 0; k < 90 && i == MARGEN; k++) poner(&c, "q 30 0 0 0.7 5 %d cm /P Do Q q 30 0 0 0.8 5 %d.499999 cm /N Do Q\n", k + 5, k + 5);
        if (i == TROZOS) poner(&c, "q 50 0 0 0.7 40 55 cm /P Do Q q 50 0 0 0.4 40 55.55 cm /V Do Q");
        for (int k = 0; k < TAPADA && i == TAPADAS; k++) {
            poner(&c, tapadas[k], 10 * (k + 1));
            poner(&c, " q 50 0 0 0.3 40 %d.02 cm /P Do Q\n", 10 * (k + 1));
        }
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R %s >>", 4 + 2 * i, rec);
        pdf_contenido(&p, c.b);
        free(c.b);
    }
#define UN_PIXEL "/BitsPerComponent 8 /ColorSpace /DeviceRGB"
    pdf_objeto(&p, IMAGEN(1, UN_PIXEL, "000000>"), 7);
    pdf_objeto(&p, IMAGEN(1, UN_PIXEL " /SMask %d 0 R", "000000>"), im + 2, 7);
    pdf_objeto(&p, IMAGEN(1, "/BitsPerComponent 1 /ColorSpace /DeviceGray", "80>"), 3);
    pdf_objeto(&p, IMAGEN(1, "/BitsPerComponent 1 /ImageMask true", "00>"), 3);
    static const char *const trama[] = {"55", "AA"};
    for (int t = 0; t < 2; t++) {
        texto h = {0};
        for (int k = 0; k < 25; k++) poner(&h, "%s", trama[t]);
        pdf_objeto(&p, IMAGEN(200, "/BitsPerComponent 1 /ImageMask true", "%s>"), (int)h.n + 1, h.b);
        free(h.b);
    }
    pdf_objeto(&p, IMAGEN(1, UN_PIXEL, "FFFFFF>"), 7);
    pdf_objeto(&p, IMAGEN(1, UN_PIXEL " /SMask %d 0 R", "FFFFFF>"), im + 8, 7);
    pdf_objeto(&p, IMAGEN(1, "/BitsPerComponent 1 /ColorSpace /DeviceGray", "00>"), 3);
    pdf_objeto(&p, IMAGEN(1, "/BitsPerComponent 1 /ImageMask true", "80>"), 3);
    pdf_objeto(&p, "<< /Type /XObject /Subtype /Form /BBox [40 50 90 55] /Length 21 >>\nstream\n1 g 40 50 50 5 re f  \nendstream");
    pdf_objeto(&p, IMAGEN(1, "/BitsPerComponent 8 /ColorSpace [/Separation /None /DeviceGray << /FunctionType 2 /Domain [0 1] /C0 [1] /C1 [0] /N 1 >>]", "FF>"), 3);
    enum { MUCHO = 4200 };
    char *negra = (char *)calloc(MUCHO, MUCHO);
    if (!negra) return 2;
    pdf_flujo(&p, negra, (size_t)MUCHO * MUCHO, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 /ColorSpace /DeviceGray", MUCHO, MUCHO);
    free(negra);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    static uint8_t px[LADO * LADO * 4], otra[LADO * LADO * 4];
    for (int i = 0; i < TIPOS; i++) {
        const bool columna = i < TIPOS - 1 && (i & 1);
        dibujar_igual(d, i, LADO, px);
        for (int k = 0; k < RAYAS; k++) {
            const double de = 2.0 + 4.05 * k, medio = columna ? de + 0.15 : LADO - de - 0.15;
            for (int j = -1; j <= 1; j++) {
                const int c = (int)medio + j;
                const double o = columna ? oscuro(px, LADO, c, 50) : oscuro(px, LADO, 50, c);
                COMPROBAR(o == (j == 0), "página %d, raya %d, en %.2f: %.2f en el píxel %d", i + 1, k, medio, o, c);
            }
        }
    }
    dibujar_igual(d, TRANSPARENTE, LADO, px);
    dibujar_igual(d, RECORTADA, LADO, otra);
    COMPROBAR(memcmp(px, otra, sizeof(px)) == 0, "con transparencia, un recorte que no toca nada cambia las rayas");
    dibujar_igual(d, 0, LADO, px);
    dibujar_igual(d, OPACA, LADO, otra);
    COMPROBAR(memcmp(px, otra, sizeof(px)) == 0, "sin transparencia, un recorte que no toca nada cambia las rayas");
    dibujar_igual(d, TRAMA, LADO, px);
    double suma = 0.0;
    for (int y = 0; y < LADO; y++)
        for (int x = 0; x < LADO; x++) suma += oscuro(px, LADO, x, y) / (LADO * LADO);
    COMPROBAR(fabs(suma - 0.5) < 0.03, "una trama a medias, en tiras: %.2f", suma);
    dibujar_igual(d, MODULOS, LADO, px);
    suma = 0.0;
    for (int y = LADO - 40; y < LADO; y++)
        for (int x = 0; x < 40; x++) suma += oscuro(px, LADO, x, y) / 1600.0;
    COMPROBAR(fabs(suma - 0.5) < 0.1, "un ajedrez de módulos de 0,4 píxeles: %.2f", suma);
    dibujar_igual(d, TIRAS, LADO, px);
    for (int k = 0; k < 4; k++) {
        const int c = montadas[k].pixel;
        const double o = k < 2 ? oscuro(px, LADO, 60, c) : oscuro(px, LADO, c, 30);
        COMPROBAR(o == 1.0, "tiras montadas, línea %d: %.2f en el píxel %d", k, o, c);
    }
    for (int k = 0; k < 2; k++) COMPROBAR(oscuro(px, LADO, 60, tocadas[k].pixel) == 1.0, "tiras que se tocan, línea %d: %.2f", k, oscuro(px, LADO, 60, tocadas[k].pixel));
    dibujar_igual(d, FONDO, LADO, px);
    COMPROBAR(oscuro(px, LADO, 15, LADO - 61) == 1.0, "una raya pegada a una imagen: %.2f", oscuro(px, LADO, 15, LADO - 61));
    COMPROBAR(oscuro(px, LADO, 60, LADO - 41) == 1.0, "una raya sobre un fondo: %.2f", oscuro(px, LADO, 60, LADO - 41));
    dibujar_igual(d, TAPADAS, LADO, px);
    for (int k = 0; k < TAPADA; k++) {
        const double o = oscuro(px, LADO, 60, LADO - 1 - 10 * (k + 1));
        COMPROBAR(o == 1.0, "una raya donde hubo una tira que no se ve, forma %d: %.2f", k, o);
    }
    comprobar_ventanas(d, TAPADAS, LADO, 10);
    comprobar_ventanas(d, TIRAS, LADO, 10);
    comprobar_ventanas(d, SOLAPE, LADO, 10);
    dibujar_igual(d, SOLAPE, LADO, px);
    for (int k = 0; k < 4; k++) {
        const double o = k < 2 ? oscuro(px, LADO, 60, montadas[k].pixel) : oscuro(px, LADO, montadas[k].pixel, 30);
        COMPROBAR(o == 1.0, "una tira sin marca corta la figura, línea %d: %.2f", k, o);
    }
    dibujar_igual(d, COMUN, LADO, px);
    for (int k = 0; k < 9; k++) {
        const int y = LADO - 1 - 10 * k - 5;
        COMPROBAR(oscuro(px, LADO, 20, y) == 1.0 && oscuro(px, LADO, 55, y) == 1.0, "una raya en el borde de una tira, %d: %.2f y %.2f", k,
                  oscuro(px, LADO, 20, y), oscuro(px, LADO, 55, y));
    }
    comprobar_ventanas(d, COMUN, LADO, 10);
    comprobar_ventanas(d, COMUN, LADO, 7);
    for (int i = CENTRO; i <= PISA; i++) {
        dibujar_igual(d, i, LADO, px);
        for (int k = 0; k < 36; k++) {
            const double o = k < 18 ? oscuro(px, LADO, 20, LADO - 1 - (5 * k + 4)) : oscuro(px, LADO, 5 * (k - 18) + 6, LADO - 10);
            COMPROBAR(o == (i == PISA ? 0.0 : 1.0), "una tira que %s el centro de la fila de otra, %d: %.2f", i == PISA ? "pisa" : "acaba en", k, o);
        }
        comprobar_ventanas(d, i, LADO, 10);
        comprobar_ventanas(d, i, LADO, 7);
    }
    comprobar_ventanas(d, MARGEN, LADO, 10);
    dibujar_igual(d, TROZOS, LADO, px);
    COMPROBAR(oscuro(px, LADO, 60, LADO - 57) == 0.0, "una que se lee a trozos se sale de su sitio: %.2f", oscuro(px, LADO, 60, LADO - 57));
    for (int lado = 600; lado <= 1200; lado += 75) comprobar_ventanas(d, VENTANA, lado, 25);
    static uint8_t grande[1000 * 1000 * 4];
    for (int lado = 700; lado <= 1000; lado += 100) dibujar_hilos(d, TORCIDA, lado, grande);
    bp_close(d);
    pdf_liberar(&p);
    return resultado("imagen_raya");
}
