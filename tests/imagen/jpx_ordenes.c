/* SPDX-License-Identifier: AGPL-3.0-only */
/* Un JPEG 2000 con diez mil cambios de orden de progresión en sus POC (Kripta Studios; ITU-T T.800, A.6.6): se dibuja enseguida, y
 * como el que no lleva ninguno. Y uno que declara 2^24 bloques
 * en cien bytes y no trae ninguno: no se reservan. Sale con 0 si todo va bien. */
#include "coste.h"

enum { LADO = 100 };

static void marca(texto *t, int m, const void *datos, size_t n) {
    const uint8_t c[4] = {0xff, (uint8_t)m, (uint8_t)((n + 2) >> 8), (uint8_t)(n + 2)};
    anadir(t, c, 4);
    anadir(t, datos, n);
}

/* De lado x lado, en una tesela, con esos niveles y bloques de 2^(2 + lado_bloque). */
static void probar(int lado, int niveles, int lado_bloque, int ordenes, int por_marca, const uint8_t *color) {
    texto j = {0};
    /* Rsiz, Xsiz, Ysiz, XOsiz, YOsiz, XTsiz, YTsiz, XTOsiz, YTOsiz, Csiz y el componente */
    const uint8_t a = (uint8_t)(lado >> 8), b = (uint8_t)lado;
    const uint8_t siz[39] = {[4] = a, b, [8] = a, b, [20] = a, b, [24] = a, b, [35] = 1, 7, 1, 1};
    const uint8_t cod[10] = {0, 0, 0, 1, 0, (uint8_t)niveles, (uint8_t)lado_bloque, (uint8_t)lado_bloque, 0, 1}, uno[7] = {0, 0, 0, 1, 2, 1, 0};
    uint8_t qcd[1 + 1 + 3 * 32] = {0x40, 0x40};
    for (int i = 0; i < 3 * niveles; i++) qcd[2 + i] = i % 3 == 2 ? 0x50 : 0x48;
    anadir(&j, "\xff\x4f", 2);
    marca(&j, 0x51, siz, sizeof(siz));
    marca(&j, 0x52, cod, sizeof(cod));
    marca(&j, 0x5c, qcd, (size_t)(2 + 3 * niveles));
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
    char dic[160], caso[64];
    snprintf(dic, sizeof(dic), "/Type /XObject /Subtype /Image /Width %d /Height %d /ColorSpace /DeviceGray /BitsPerComponent 8 /Filter /JPXDecode",
             lado, lado);
    pdf_flujo(&p, j.b, j.n, "%s", dic);
    pdf_acabar(&p);
    snprintf(caso, sizeof(caso), "lado %d, %d órdenes, %d por marca", lado, ordenes, por_marca);
    ver_coste(caso, &p, LADO, color, 1.0);
    pdf_liberar(&p);
    free(j.b);
}

int main(void) {
    static const uint8_t gris[3] = {128, 128, 128};
    probar(64, 1, 4, 0, 1, gris);
    probar(64, 1, 4, 1, 1, gris);
    probar(64, 1, 4, 10000, 9000, gris);
    probar(64, 1, 4, 10000, 1, gris);
    probar(1 << 14, 10, 0, 0, 1, NULL);
    return resultado("jpx_ordenes");
}
