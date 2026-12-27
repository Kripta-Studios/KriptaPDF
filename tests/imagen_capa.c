/* SPDX-License-Identifier: AGPL-3.0-only */
/* Una imagen con recorte se compone por trozos de fila, sin una capa del tamaño de la página: han de salir los mismos bytes que con
 * la capa entera, que es como va si además hay una /SMask en el estado gráfico (aquí, blanca: no quita nada). Con cada clase de
 * imagen, a más y a menos de su tamaño, girada, con recorte recto y de borde suave, alfa, modos de fusión y varios hilos. */
#include "prueba.h"

enum { LADO = 700, ANCHO = 90, ALTO = 70, CLASES = 7 };

static const char *const clases[CLASES] = {
    "/BitsPerComponent 8 /ColorSpace /DeviceRGB",
    "/BitsPerComponent 8 /ColorSpace /DeviceRGB /SMask 7 0 R",
    "/BitsPerComponent 8 /ColorSpace /DeviceRGB /SMask 8 0 R",
    "/BitsPerComponent 8 /ColorSpace /DeviceRGB /Mask [0 90 0 255 0 255]",
    "/BitsPerComponent 1 /ImageMask true",
    "/BitsPerComponent 8 /ColorSpace [/Indexed /DeviceRGB 3 <FF0000 00FF00 0000FF 808080>]",
    "/BitsPerComponent 8 /ColorSpace /DeviceCMYK",
};
static const int canales[CLASES] = {3, 3, 3, 3, 0, 1, 4};

static void pagina(int clase, int escala, bool girada, bool redondo, int modo, bool capa, int hilos, uint8_t *px) {
    static const char *const modos[3] = {"/Normal /ca 1", "/Normal /ca 0.6", "/Multiply /ca 0.8"};
    const int m = escala; /* la reducción: 1, a su tamaño; 0, ampliada */
    const int w = m ? ANCHO * 8 * m : ANCHO, h = m ? ALTO * 8 * m : ALTO;
    const size_t fila = canales[clase] ? (size_t)(w * canales[clase]) : (size_t)(w + 7) / 8, bytes = fila * (size_t)h;
    char *d = (char *)malloc(bytes), *s = (char *)malloc((size_t)w * (size_t)h);
    if (!d || !s) exit(2);
    for (size_t i = 0; i < bytes; i++) d[i] = (char)(clase == 5 ? (i / 5 + i / fila / 3) & 3 : (i * 2654435769u) >> 21);
    for (size_t i = 0; i < (size_t)w * (size_t)h; i++) s[i] = (char)((i / (size_t)w + i % (size_t)w) * 3);
    char o[600];
    const int n = snprintf(o, sizeof(o),
        "0.9 0.7 0.3 rg 0 0 %d 300 re f 0.2 0.5 0.4 rg /E gs q %s W n %s /I Do Q\n", LADO,
        redondo ? "20 340 m 340 690 l 680 350 l 350 15 l h" : "31.4 40.7 620.3 590.2 re",
        girada ? "560 120 -110 520 90 25 cm" : "655.5 0 0 630.25 22.25 33.5 cm");
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /XObject << /I 5 0 R >>"
                   " /ExtGState << /E << /BM %s %s >> >> >> >>", LADO, LADO, modos[modo],
               capa ? "/SMask << /S /Luminosity /G 6 0 R >>" : "");
    pdf_flujo(&p, o, (size_t)n, "%s", "");
    pdf_flujo(&p, d, bytes, "/Type /XObject /Subtype /Image /Width %d /Height %d %s", w, h, clases[clase]);
    static const char blanco[] = "1 g -10 -10 2000 2000 re f";
    pdf_flujo(&p, blanco, sizeof(blanco) - 1, "/Type /XObject /Subtype /Form /BBox [-10 -10 2000 2000] /Group << /S /Transparency"
              " /CS /DeviceGray >>");
    pdf_flujo(&p, s, (size_t)w * (size_t)h, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8"
              " /ColorSpace /DeviceGray", w, h);
    pdf_flujo(&p, s, (size_t)(w / 2) * (size_t)(h / 2), "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8"
              " /ColorSpace /DeviceGray", w / 2, h / 2);
    pdf_acabar(&p);
    bp_doc *doc = pdf_abrir(&p);
    dibujar(doc, 0, LADO, LADO, hilos, px);
    bp_close(doc);
    pdf_liberar(&p);
    free(d);
    free(s);
}

int main(void) {
    static uint8_t entera[LADO * LADO * 4], trozos[LADO * LADO * 4];
    for (int caso = 0; caso < CLASES * 24; caso++) {
        const int clase = caso % CLASES, r = caso / CLASES, escala = r % 2, modo = r / 2 % 3;
        const bool girada = r / 6 % 2, redondo = r / 12 % 2;
        /* la que trae su /SMask no usa la del estado gráfico, pero con ella va igualmente por la capa entera */
        pagina(clase, escala, girada, redondo, modo, true, 1, entera);
        for (int hilos = 1; hilos <= 8; hilos += 7) {
            pagina(clase, escala, girada, redondo, modo, false, hilos, trozos);
            int mal = 0, donde = 0;
            for (int i = 0; i < LADO * LADO * 4; i++) if (entera[i] != trozos[i] && !mal++) donde = i / 4;
            COMPROBAR(mal == 0, "%s, escala %d, modo %d%s%s, %d hilos: %d bytes distintos, el primero en (%d, %d)", clases[clase],
                      escala, modo, girada ? ", girada" : "", redondo ? ", redondo" : "", hilos, mal, donde % LADO, donde / LADO);
        }
        bool hay = false;
        for (int i = 0; i < LADO * 200 * 4 && !hay; i++) hay = trozos[i] != 255;
        COMPROBAR(hay, "caso %d: en blanco", caso);
    }
    return resultado("imagen_capa");
}
