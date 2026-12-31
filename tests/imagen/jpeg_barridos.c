/* SPDX-License-Identifier: AGPL-3.0-only */
/* Un JPEG con decenas de miles de barridos (Kripta Studios; ITU-T T.81, B.2.3), en una imagen pequeña o en una grande, progresivo o
 * secuencial, con datos o vacíos: se dibuja enseguida. En uno secuencial cada componente va en un solo barrido, y con los datos en
 * ese salen los suyos aunque detrás haya otros vacíos. Sale con 0 si todo va bien. */
#include "coste.h"

enum { LADO = 200 };

static void marca(texto *t, int m, const void *datos, size_t n) {
    const uint8_t c[4] = {0xff, (uint8_t)m, (uint8_t)((n + 2) >> 8), (uint8_t)(n + 2)};
    anadir(t, c, 4);
    anadir(t, datos, n);
}

/* Barridos de un componente: el espectro ss a se, y todos los bloques a cero (llenos) o ninguno. Las tablas solo tienen el código 0. */
static void jpeg(const char *caso, int lado, int barridos, bool progresivo, int ss, bool llenos, double tope) {
    texto j = {0};
    uint8_t dqt[65], sof[9] = {8, (uint8_t)(lado >> 8), (uint8_t)lado, (uint8_t)(lado >> 8), (uint8_t)lado, 1, 1, 0x11, 0}, dht[18] = {0, 1};
    memset(dqt, 1, sizeof(dqt));
    dqt[0] = 0;
    anadir(&j, "\xff\xd8", 2);
    marca(&j, 0xdb, dqt, sizeof(dqt));
    marca(&j, progresivo ? 0xc2 : 0xc0, sof, sizeof(sof));
    marca(&j, 0xc4, dht, sizeof(dht));
    dht[0] = 0x10;
    marca(&j, 0xc4, dht, sizeof(dht));
    const size_t bloques = (size_t)((lado + 7) / 8) * (size_t)((lado + 7) / 8), n = llenos ? (bloques * (progresivo ? 1 : 2) + 7) / 8 : 0;
    char *ceros = (char *)calloc(n + 1, 1);
    if (!ceros) exit(2);
    const uint8_t dc[6] = {1, 1, 0, 0, 0, 0}, otro[6] = {1, 1, 0, (uint8_t)ss, (uint8_t)(ss || !progresivo ? 63 : 0), 0};
    marca(&j, 0xda, progresivo ? dc : otro, 6);
    anadir(&j, ceros, n);
    for (int i = 0; i < barridos; i++) {
        marca(&j, 0xda, otro, 6);
        anadir(&j, ceros, n);
    }
    anadir(&j, "\xff\xd9", 2);
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Contents 4 0 R /Resources << /XObject << /I 5 0 R >> >> >>");
    pdf_contenido(&p, "200 0 0 200 0 0 cm /I Do");
    pdf_flujo(&p, j.b, j.n, "/Type /XObject /Subtype /Image /Width %d /Height %d /ColorSpace /DeviceGray /BitsPerComponent 8 /Filter /DCTDecode",
              lado, lado);
    pdf_acabar(&p);
    static const uint8_t gris[3] = {128, 128, 128};
    ver_coste(caso, &p, LADO, gris, tope);
    pdf_liberar(&p);
    free(ceros);
    free(j.b);
}

int main(void) {
    jpeg("pequeña, DC", 64, 50000, true, 0, true, 1.0);
    jpeg("pequeña, AC", 64, 50000, true, 1, true, 1.0);
    jpeg("pequeña, vacíos", 64, 50000, true, 1, false, 1.0);
    jpeg("pequeña, secuencial", 64, 50000, false, 0, true, 1.0);
    jpeg("grande, vacíos", 2000, 5000, true, 1, false, 1.0);
    jpeg("grande, secuencial, vacíos", 2000, 5000, false, 0, false, 1.0);
    return resultado("jpeg_barridos");
}
