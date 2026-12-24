/* SPDX-License-Identifier: AGPL-3.0-only */
/* Máscara por clave de color (Kripta Studios; ISO 32000-1, 8.9.6.4): la muestra cuyo color cae en los rangos de /Mask no se
 * pinta. Una imagen ampliada, mitad roja y mitad del color clave (verde), sobre una página azul: entre las dos mitades puede
 * haber una transición del rojo al fondo, pero en ningún píxel aparece el verde, que no se pinta. */
#include "prueba.h"

enum { LADO = 100, ANCHO = 2048, ALTO = 32 };

/* Cada píxel es rojo, azul o una mezcla de los dos. `a_lo_ancho`: la mitad roja es la izquierda; si no, la de arriba. */
static void comprobar(const char *nombre, bp_doc *d, int pagina, bool a_lo_ancho) {
    static uint8_t px[LADO * LADO * 4];
    dibujar_igual(d, pagina, LADO, px);
    int verdes = 0, raros = 0, rojos = 0, azules = 0, peor = 0;
    for (int y = 0; y < LADO; y++) {
        for (int x = 0; x < LADO; x++) {
            const uint8_t *q = px + ((size_t)y * LADO + (size_t)x) * 4u;
            const int por = a_lo_ancho ? x : y;
            if (q[1] > 1) { verdes++; if (q[1] > peor) peor = q[1]; }
            if (abs(q[0] + q[2] - 255) > 2) raros++;
            if (por < 20 && (q[0] < 254 || q[2] > 1)) rojos++;
            if (por >= 80 && (q[0] > 1 || q[2] < 254)) azules++;
        }
    }
    COMPROBAR(verdes == 0, "%s: %d píxeles con el color clave, hasta %d de verde", nombre, verdes, peor);
    COMPROBAR(raros == 0, "%s: %d píxeles que no son mezcla del rojo y el fondo", nombre, raros);
    COMPROBAR(rojos == 0, "%s: %d píxeles de la mitad que se pinta no son rojos", nombre, rojos);
    COMPROBAR(azules == 0, "%s: %d píxeles de la mitad enmascarada no dejan ver el fondo", nombre, azules);
}

int main(void) {
    static const char imagen[] = "/Type /XObject /Subtype /Image /ColorSpace /DeviceRGB /BitsPerComponent 8"
                                 " /Mask [0 0 250 255 0 0] /Width %d /Height %d";
    pdf p = {0};
    pdf_arbol(&p, 2, 3, 2);
    /* Dos muestras, una roja y una enmascarada, que ocupan la página entera. */
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Resources << /XObject << /I 7 0 R >> >>"
                   " /Contents 4 0 R >>");
    pdf_contenido(&p, "0 0 1 rg 0 0 100 100 re f 100 0 0 100 0 0 cm /I Do");
    /* Una imagen mucho más ancha que la página, de la que solo se ve un trozo: la mitad de arriba roja y la de abajo, no. */
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Resources << /XObject << /I 8 0 R >> >>"
                   " /Contents 6 0 R >>");
    pdf_contenido(&p, "0 0 1 rg 0 0 100 100 re f 2048 0 0 100 -1000 0 cm /I Do");
    pdf_flujo(&p, "\xff\0\0\0\xff\0", 6, imagen, 2, 1);
    static uint8_t ancha[ANCHO * ALTO * 3];
    for (size_t i = 0; i < sizeof(ancha); i += 3) ancha[i + (i < sizeof(ancha) / 2 ? 0 : 1)] = 255;
    pdf_flujo(&p, ancha, sizeof(ancha), imagen, ANCHO, ALTO);
    pdf_acabar(&p);

    bp_doc *d = pdf_abrir(&p);
    comprobar("dos muestras", d, 0, true);
    comprobar("imagen ancha", d, 1, false);
    bp_close(d);
    pdf_liberar(&p);
    return resultado("clave_color");
}
