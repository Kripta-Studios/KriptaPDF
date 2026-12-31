/* SPDX-License-Identifier: AGPL-3.0-only */
/* Mallas de parches al azar, con uno o con varios hilos (Kripta Studios; ISO 32000-1, 8.7.4.5.7 y 8.7.4.5.8). Con un hilo se pintan de uno en
 * uno; con más, por lotes y franjas (kripta_mallas_4_6_7.inc), y tiene que salir lo mismo byte a byte. Parches de todos los tamaños, plegados
 * y unos encima de otros, sueltos o con el borde del anterior, de Coons y tensor, en gris, RGB, CMYK e Indexed, opacos, translúcidos, con
 * Multiply, recortados, con los datos cortados y en más de un lote. Sale con 0 si todo va bien. */
#include <math.h>

#include "prueba.h"

enum { LADO = 300, PAGINAS = 24 };

static uint32_t semilla = 20261229u;

static double azar(double a, double b) {
    semilla ^= semilla << 13;
    semilla ^= semilla >> 17;
    semilla ^= semilla << 5;
    return a + (b - a) * (double)(semilla >> 8) / 16777216.0;
}

static uint8_t *dos_bytes(uint8_t *p, double v) { /* /Decode de -100 a 412 */
    const unsigned n = (unsigned)((fmin(fmax(v, -100.0), 412.0) + 100.0) * 65535.0 / 512.0 + 0.5);
    *p++ = (uint8_t)(n >> 8);
    *p++ = (uint8_t)n;
    return p;
}

/* Un parche de lado w cerca de (x, y), con sus puntos movidos hasta mueve veces el lado. */
static void parche(texto *t, bool tensor, int bandera, double x, double y, double w, double mueve, int nc) {
    static const int pos[16][2] = {{0, 0}, {0, 1}, {0, 2}, {0, 3}, {1, 3}, {2, 3}, {3, 3}, {3, 2},
                                   {3, 1}, {3, 0}, {2, 0}, {1, 0}, {1, 1}, {1, 2}, {2, 2}, {2, 1}};
    uint8_t b[1 + 16 * 4 + 4 * 4], *p = b + 1;
    b[0] = (uint8_t)bandera;
    for (int k = bandera ? 4 : 0; k < (tensor ? 16 : 12); k++) {
        const double u = pos[k][0] / 3.0 + azar(-mueve, mueve), v = pos[k][1] / 3.0 + azar(-mueve, mueve);
        p = dos_bytes(dos_bytes(p, x + w * u), y + w * v);
    }
    for (int k = bandera ? 2 : 0; k < 4; k++)
        for (int i = 0; i < nc; i++) *p++ = (uint8_t)azar(0, 256);
    anadir(t, b, (size_t)(p - b));
}

int main(void) {
    static const char *const cs[4] = {"/DeviceGray", "/DeviceRGB", "/DeviceCMYK", "[/Indexed /DeviceRGB 3 <FF000000FF000000FFFFFF00>]"};
    static const char *const rango[4] = {"0 1", "0 1 0 1 0 1", "0 1 0 1 0 1 0 1", "0 3"};
    static const int comps[4] = {1, 3, 4, 1};
    static const char *const pinta[4] = {"/S sh", "/E gs /S sh", "/M gs /S sh", "20 30 m 280 60 l 150 290 l h W n /S sh"};
    pdf doc = {0};
    pdf_arbol(&doc, PAGINAS, 3, 3);
    for (int p = 0; p < PAGINAS; p++) {
        pdf_objeto(&doc, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 300 300] /Contents %d 0 R /Resources << /ExtGState << /E << /ca 0.4 >>"
                   " /M << /BM /Multiply /ca 0.8 >> >> /Shading << /S %d 0 R >> >> >>", 4 + 3 * p, 5 + 3 * p);
        char orden[128];
        snprintf(orden, sizeof(orden), "0.9 0.8 0.3 rg 40 40 200 90 re f %s", pinta[p / 2 % 4]);
        pdf_contenido(&doc, orden);
        texto f = {0};
        const bool tensor = p % 2;
        const int c = p / 8 % 3 == 2 && p % 3 == 0 ? 3 : (p + p / 8) % 3;
        const int n = p == 5 ? 20000 : p % 5 == 0 ? 8192 : 300 + (int)azar(0, 900); /* más de un lote, uno justo y parte de uno */
        double x = 0, y = 0, w = 0;
        for (int i = 0; i < n; i++) {
            const int bandera = i > 0 && azar(0, 1) < 0.4 ? 1 + (int)azar(0, 3) : 0;
            if (bandera) {
                x += azar(-w, w);
                y += azar(-w, w);
            } else {
                x = azar(-40, 320);
                y = azar(-40, 320);
                w = azar(0, 1) < 0.03 ? azar(60, 300) : azar(0.2, n > 2000 ? 12 : 40);
            }
            parche(&f, tensor, bandera, x, y, w, azar(0, 1) < 0.2 ? 1.0 : 0.15, comps[c]);
        }
        if (p % 7 == 3) f.n -= 9; /* el último, a medias */
        pdf_flujo(&doc, f.b, f.n, "/ShadingType %d /ColorSpace %s /BitsPerCoordinate 16 /BitsPerComponent 8 /BitsPerFlag 8 /Decode [-100 412 -100 412 %s]",
                  tensor ? 7 : 6, cs[c], rango[c]);
        free(f.b);
    }
    pdf_acabar(&doc);
    bp_doc *d = pdf_abrir(&doc);
    static uint8_t uno[LADO * LADO * 4], px[LADO * LADO * 4];
    for (int vuelta = 0; vuelta < 2; vuelta++) /* la segunda, del revés y con lo ya guardado */
        for (int q = 0; q < PAGINAS; q++) {
            const int p = vuelta ? PAGINAS - 1 - q : q;
            dibujar(d, p, LADO, LADO, 1, uno);
            int pintados = 0;
            for (int i = 0; i < LADO * LADO; i++) pintados += uno[4 * i] != 255 || uno[4 * i + 1] != 255 || uno[4 * i + 2] != 255;
            COMPROBAR(pintados > LADO * LADO / 8, "página %d: solo se ven %d píxeles", p + 1, pintados);
            for (int h = 2; h <= 8; h += h < 4 ? 1 : 4) {
                dibujar(d, p, LADO, LADO, h, px);
                COMPROBAR(memcmp(uno, px, sizeof(px)) == 0, "página %d: con %d hilos sale otra cosa que con uno", p + 1, h);
            }
        }
    bp_close(d);
    pdf_liberar(&doc);
    return resultado("mallas_franjas");
}
