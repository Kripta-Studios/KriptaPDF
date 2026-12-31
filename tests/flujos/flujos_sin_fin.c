/* SPDX-License-Identifier: AGPL-3.0-only */
/* Flujos que no son imágenes y se inflan a más de 2 GiB (Kripta Studios; ISO 32000-1, 7.4.4 y 7.8.2): se saca una parte y se
 * dibuja lo que dice, en vez de dejarlos en blanco o de leerlos enteros. Con todos los hilos se corta en el mismo sitio. */
#include "prueba.h"

enum { LADO = 100, INFLA = 2300000, LARGO = 4400000 };

/* Un flujo zlib con los n bytes de dice, sin comprimir, y detrás 2,3 GB de ceros, que en un contenido son espacios. */
static texto sin_fin(const char *dice, size_t n) {
    /* Un bloque de deflate con las longitudes de un bit: cada byte a cero son 1032 bytes a cero. */
    static const uint8_t bloque[] = {0xed, 0xc1, 0x01, 0x09, 0x00, 0x00, 0x00, 0x80, 0xa0, 0xfe, 0xaf, 0xee, 0x88, 0x1a};
    texto t = {0};
    anadir(&t, (const uint8_t[2]){0x78, 0x9c}, 2);
    for (size_t i = 0; i < n;) {
        const unsigned m = n - i < 65535u ? (unsigned)(n - i) : 65535u;
        anadir(&t, (const uint8_t[5]){0, (uint8_t)m, (uint8_t)(m >> 8), (uint8_t)~m, (uint8_t)(~m >> 8)}, 5);
        anadir(&t, dice + i, m);
        i += m;
    }
    anadir(&t, bloque, sizeof(bloque));
    uint8_t *ceros = (uint8_t *)calloc(INFLA, 1);
    if (!ceros) exit(2);
    anadir(&t, ceros, INFLA);
    free(ceros);
    return t;
}

static void mirar(const char *que, pdf *p, const uint8_t dentro[3], const uint8_t fuera[3]) {
    pdf_acabar(p);
    bp_doc *d = pdf_abrir(p);
    static uint8_t im[LADO * LADO * 4];
    dibujar_hilos(d, 0, LADO, im);
    printf("%s\n", que);
    comprobar_punto(im, LADO, 0, 50, 50, dentro, 0);
    comprobar_punto(im, LADO, 0, 10, 50, fuera, 0);
    bp_close(d);
    pdf_liberar(p);
}

/* El contenido de la página: lo del principio se ve, y lo que venga detrás en otro flujo Flate, ya no. */
static void contenido(const char *que, const char *dice, size_t n) {
    static const char tapa[] = "0 0 1 rg 0 0 100 100 re f";
    pdf p = {0};
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&p, "<< /Type /Pages /Kids [3 0 R] /Count 1 >>");
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents [4 0 R 5 0 R] >>");
    texto t = sin_fin(dice, n), z = zlib_sin_comprimir(tapa, sizeof(tapa) - 1);
    pdf_flujo(&p, t.b, t.n, "/Filter /FlateDecode");
    pdf_flujo(&p, z.b, z.n, "/Filter /FlateDecode");
    mirar(que, &p, (const uint8_t[3]){255, 0, 0}, (const uint8_t[3]){0, 255, 0});
    free(t.b);
    free(z.b);
}

int main(void) {
    static const char dibujo[] = "0 1 0 rg 0 0 100 100 re f 1 0 0 rg 20 20 60 60 re f ";
    contenido("contenido", dibujo, sizeof(dibujo) - 1);
    /* con más de 4 MB comprimidos lo leen varios hilos */
    char *largo = (char *)malloc(LARGO);
    if (!largo) return 2;
    memset(largo, ' ', LARGO);
    memcpy(largo + LARGO - sizeof(dibujo), dibujo, sizeof(dibujo) - 1);
    contenido("contenido largo", largo, LARGO);
    free(largo);

    pdf p = {0};
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&p, "<< /Type /Pages /Kids [3 0 R] /Count 1 >>");
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Resources << /XObject << /F 5 0 R >> >> /Contents 4 0 R >>");
    pdf_contenido(&p, "0 1 0 rg 0 0 100 100 re f /F Do");
    static const char hoja[] = "1 0 0 rg 20 20 60 60 re f ";
    texto t = sin_fin(hoja, sizeof(hoja) - 1);
    pdf_flujo(&p, t.b, t.n, "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Filter /FlateDecode");
    mirar("formulario", &p, (const uint8_t[3]){255, 0, 0}, (const uint8_t[3]){0, 255, 0});
    free(t.b);

    /* La función de un sombreado axial, con dos muestras: de rojo a rojo */
    p = (pdf){0};
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&p, "<< /Type /Pages /Kids [3 0 R] /Count 1 >>");
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Resources << /Shading << /S << /ShadingType 2"
                   " /ColorSpace /DeviceRGB /Coords [0 0 100 0] /Extend [true true] /Function 5 0 R >> >> >> /Contents 4 0 R >>");
    pdf_contenido(&p, "0 1 0 rg 0 0 100 100 re f 20 20 60 60 re W n /S sh");
    t = sin_fin("\377\0\0\377\0\0", 6);
    pdf_flujo(&p, t.b, t.n, "/FunctionType 0 /Domain [0 1] /Range [0 1 0 1 0 1] /Size [2] /BitsPerSample 8 /Filter /FlateDecode");
    mirar("función", &p, (const uint8_t[3]){255, 0, 0}, (const uint8_t[3]){0, 255, 0});
    free(t.b);
    return resultado("flujos_sin_fin");
}
