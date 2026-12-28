/* SPDX-License-Identifier: AGPL-3.0-only */
/* Un JPEG 2000 con diez mil cambios de orden de progresión en sus POC (Kripta Studios; ITU-T T.800, A.6.6): se dibuja enseguida, y
 * como el que no lleva ninguno. Sale con 0 si todo va bien. */
#include "coste.h"

enum { LADO = 100 };

static void marca(texto *t, int m, const void *datos, size_t n) {
    const uint8_t c[4] = {0xff, (uint8_t)m, (uint8_t)((n + 2) >> 8), (uint8_t)(n + 2)};
    anadir(t, c, 4);
    anadir(t, datos, n);
}

static void probar(int ordenes, int por_marca, double tope) {
    texto j = {0};
    /* Rsiz, Xsiz, Ysiz, XOsiz, YOsiz, XTsiz, YTsiz, XTOsiz, YTOsiz, Csiz y el componente */
    const uint8_t siz[39] = {0, 0, 0, 0, 0, 64, 0, 0, 0, 64, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 64, 0, 0, 0, 64, [35] = 1, 7, 1, 1};
    const uint8_t cod[10] = {0, 0, 0, 1, 0, 1, 4, 4, 0, 1}, qcd[5] = {0x40, 0x40, 0x48, 0x48, 0x50}, uno[7] = {0, 0, 0, 1, 2, 1, 0};
    anadir(&j, "\xff\x4f", 2);
    marca(&j, 0x51, siz, sizeof(siz));
    marca(&j, 0x52, cod, sizeof(cod));
    marca(&j, 0x5c, qcd, sizeof(qcd));
    for (int k = 0; k < ordenes; k += por_marca) {
        texto o = {0};
        for (int i = k; i < ordenes && i < k + por_marca; i++) anadir(&o, uno, sizeof(uno));
        marca(&j, 0x5f, o.b, o.n);
        free(o.b);
    }
    const uint8_t sot[8] = {0, 0, 0, 0, 0, 12 + 2 + 16, 0, 1};
    marca(&j, 0x90, sot, sizeof(sot));
    anadir(&j, "\xff\x93\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\xff\xd9", 20);
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R /Resources << /XObject << /I 5 0 R >> >> >>");
    pdf_contenido(&p, "1 0 0 rg 0 0 100 100 re f 100 0 0 100 0 0 cm /I Do");
    pdf_flujo(&p, j.b, j.n, "/Type /XObject /Subtype /Image /Width 64 /Height 64 /ColorSpace /DeviceGray /BitsPerComponent 8 /Filter /JPXDecode");
    pdf_acabar(&p);
    char caso[64];
    snprintf(caso, sizeof(caso), "%d órdenes, %d por marca", ordenes, por_marca);
    static const uint8_t gris[3] = {128, 128, 128};
    ver_coste(caso, &p, LADO, gris, tope);
    pdf_liberar(&p);
    free(j.b);
}

int main(void) {
    probar(0, 1, 1.0);
    probar(1, 1, 1.0);
    probar(10000, 9000, 1.0);
    probar(10000, 1, 1.0);
    return resultado("jpx_ordenes");
}
