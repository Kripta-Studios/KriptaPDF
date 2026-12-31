/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las rayas finas en las imágenes (Kripta Studios). Una imagen de paleta o una plantilla de 120 x 120 con una fila y una
 * columna negras de cada siete, dibujada en 100 x 100 píxeles: ninguna raya desaparece y cada una pesa lo que mide. De 8 bits y de
 * 1, con clave de color, con /SMask, con una /Mask de otra medida y girada. Ampliada, la de paleta va a escalones, y el píxel que pisa dos lleva de
 * cada uno lo que pisa. Y un trozo de la página, los mismos píxeles que la página entera. */
#include <math.h>
#include "prueba.h"

enum { LADO = 100, N = 120, CADA = 7 };

static bool negra(int x, int y) { return x % CADA == 3 || y % CADA == 3; }

static void imagen(pdf *p, int bits, const char *resto, bool alreves) {
    texto h = {0};
    for (int y = 0; y < N; y++) {
        if (bits == 8) {
            for (int x = 0; x < N; x++) poner(&h, negra(x, y) != alreves ? "01" : "00");
        } else {
            for (int x = 0; x < N; x += 8) {
                unsigned b = 0;
                for (int k = 0; k < 8; k++) b = b << 1 | (negra(x + k, y) != alreves);
                poner(&h, "%02X", b);
            }
        }
    }
    poner(&h, ">");
    pdf_objeto(p, "<< /Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent %d %s /Filter /ASCIIHexDecode /Length %d >>\n"
                  "stream\n%s\nendstream", N, N, bits, resto, (int)h.n, h.b);
    free(h.b);
}

static double oscuro(const uint8_t *px, int x, int y) { return (255 - px[4 * (y * LADO + x)]) / 255.0; }

int main(void) {
    static const char *const nombre[] = {"de paleta, 8 bits", "de paleta, 1 bit", "plantilla", "con clave de color", "con /SMask",
                                         "con /Mask más fina", "girada"};
    enum { TIPOS = sizeof(nombre) / sizeof(nombre[0]), GIRADA = TIPOS + 1, PAG };
#define PALETA "/ColorSpace [/Indexed /DeviceRGB 1 <FFFFFF000000>]"
    static const char *const recursos = "/Resources << /XObject << /I0 %d 0 R /I1 %d 0 R /I2 %d 0 R /I3 %d 0 R /I4 %d 0 R /I5 %d 0 R /I6 %d 0 R /E %d 0 R >> >>";
    pdf p = {0};
    pdf_arbol(&p, PAG, 3, 2);
    const int im = 3 + 2 * PAG;
    char rec[480];
    snprintf(rec, sizeof(rec), recursos, im, im + 1, im + 2, im + 3, im + 4, im + 5, im, im + 6);
    for (int i = 0; i < PAG; i++) {
        texto c = {0};
        if (i < TIPOS - 1) poner(&c, "0 g q 100 0 0 100 0 0 cm /I%d Do Q", i);
        else if (i == TIPOS - 1) poner(&c, "q 0 100 -100 0 100 0 cm /I6 Do Q");
        else if (i == GIRADA) poner(&c, "0.3 0.5 0.7 rg q 0 100 -100 0 100 0 cm /I2 Do Q");
        else poner(&c, "0 g q 100 0 0 100 0 0 cm /E Do Q");
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R %s >>", 4 + 2 * i, rec);
        pdf_contenido(&p, c.b);
        free(c.b);
    }
    char con[80];
    imagen(&p, 8, PALETA, false);
    imagen(&p, 1, PALETA, false);
    imagen(&p, 1, "/ImageMask true /Decode [1 0]", false);
    imagen(&p, 8, PALETA " /Mask [0 0]", false);
    snprintf(con, sizeof(con), PALETA " /SMask %d 0 R", im + 7);
    imagen(&p, 8, con, false);
    pdf_objeto(&p, "<< /Type /XObject /Subtype /Image /Width 1 /Height 1 /BitsPerComponent 8 " PALETA " /Mask %d 0 R"
                   " /Filter /ASCIIHexDecode /Length 3 >>\nstream\n01>\nendstream", im + 8);
    pdf_objeto(&p, "<< /Type /XObject /Subtype /Image /Width 8 /Height 1 /BitsPerComponent 1 " PALETA
                   " /Filter /ASCIIHexDecode /Length 3 >>\nstream\n55>\nendstream");
    pdf_objeto(&p, "<< /Type /XObject /Subtype /Image /Width 1 /Height 1 /BitsPerComponent 8 /ColorSpace /DeviceGray"
                   " /Filter /ASCIIHexDecode /Length 3 >>\nstream\nFF>\nendstream");
    imagen(&p, 1, "/ImageMask true", true);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    static uint8_t px[LADO * LADO * 4];
    for (int i = 0; i < TIPOS; i++) {
        dibujar_igual(d, i, LADO, px);
        /* cada fila y cada columna de la página, contra lo que mide lo negro que le toca */
        double peor = 0.0;
        for (int y = 0; y < LADO; y++) {
            for (int x = 0; x < LADO; x++) {
                const double paso = (double)N / LADO;
                double pesa = 0.0;
                for (int k = (int)(y * paso); k < N && k < (y + 1) * paso; k++)
                    for (int j = (int)(x * paso); j < N && j < (x + 1) * paso; j++)
                        if (i == TIPOS - 1 ? negra(N - 1 - k, j) : negra(j, k))
                            pesa += (fmin((x + 1) * paso, j + 1) - fmax(x * paso, j)) * (fmin((y + 1) * paso, k + 1) - fmax(y * paso, k));
                peor = fmax(peor, fabs(oscuro(px, x, y) - pesa / (paso * paso)));
            }
        }
        COMPROBAR(peor < 0.02, "%s: un píxel se aparta %.2f de lo que pisa", nombre[i], peor);
    }
    dibujar_igual(d, TIPOS, LADO, px);
    for (int x = 0; x < LADO; x++) {
        double pesa = 0.0;
        for (int k = 1; k < 8; k += 2) pesa += fmax(0.0, fmin(x + 1, (k + 1) * 12.5) - fmax(x, k * 12.5));
        COMPROBAR(fabs(oscuro(px, x, 50) - pesa) < 0.01, "ampliada: píxel %d, %.2f en vez de %.2f", x, oscuro(px, x, 50), pesa);
    }
    /* un trozo de la página, con las muestras leídas de otra manera, lleva los mismos píxeles */
    for (int lado = 100; lado <= 400; lado += 25)
        for (int i = TIPOS - 1; i < PAG; i++) comprobar_ventanas(d, i, lado, lado / 25);
    bp_close(d);
    pdf_liberar(&p);
    printf("imagen_fina: %s\n", fallos ? "FALLA" : "ok");
    return fallos != 0;
}
