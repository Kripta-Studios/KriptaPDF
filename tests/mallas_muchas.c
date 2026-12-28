/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de mallas con miles de parches o de triángulos (Kripta Studios; ISO 32000-1, 8.7.4.5.5 a 8.7.4.5.8). Páginas de 300 x 300 cuyo
 * fondo son tiras más altas que la página y muy finas, rectas o inclinadas, que la tapan varias veces, y lo último de la malla, un cuadro de otro
 * color, tiene que verse entero y encima: con parches de Coons y tensor, translúcidos, con /Function, en un patrón, con triángulos, y en un Separation y en un DeviceN.
 * Y una malla que se pasa de lo que admite el motor: la página no sale entera, y bp_render_incomplete lo dice; con las demás, no.
 * Sale con 0 si todo va bien. */
#include "prueba.h"

enum { LADO = 300, TIRAS = 3500, EN_FILA = 500, PINTAN = 8, DEMASIADOS = 10000, X0 = 90, Y0 = 60, X1 = 210, Y1 = 180 };

static uint8_t *dos_bytes(uint8_t *p, double v) { /* /Decode de -100 a 412 */
    const unsigned n = (unsigned)((v + 100.0) * 65535.0 / 512.0 + 0.5);
    *p++ = (uint8_t)(n >> 8);
    *p++ = (uint8_t)n;
    return p;
}

/* El rectángulo, con el lado de arriba corrido cae a la derecha, como un parche plano de un color, de nc componentes. */
static void rectangulo(texto *t, bool tensor, double x, double y, double w, double h, double cae, const uint8_t *c, int nc) {
    static const int pos[16][2] = {{0, 0}, {0, 1}, {0, 2}, {0, 3}, {1, 3}, {2, 3}, {3, 3}, {3, 2},
                                   {3, 1}, {3, 0}, {2, 0}, {1, 0}, {1, 1}, {1, 2}, {2, 2}, {2, 1}};
    uint8_t b[1 + 16 * 4 + 4 * 3] = {0}, *p = b + 1;
    for (int k = 0; k < (tensor ? 16 : 12); k++) p = dos_bytes(dos_bytes(p, x + w * pos[k][0] / 3.0 + cae * pos[k][1] / 3.0), y + h * pos[k][1] / 3.0);
    for (int k = 0; k < 4; k++)
        for (int i = 0; i < nc; i++) *p++ = c[i];
    anadir(t, b, (size_t)(p - b));
}

static void vertice(texto *t, int bandera, double x, double y, const uint8_t c[3]) {
    uint8_t b[8] = {(uint8_t)bandera};
    memcpy(dos_bytes(dos_bytes(b + 1, x), y), c, 3);
    anadir(t, b, sizeof(b));
}

int main(void) {
    static const uint8_t fondo[3] = {40, 160, 80}, cuadro[3] = {200, 60, 120};
    static const char dec[] = "/BitsPerCoordinate 16 /BitsPerComponent 8 /BitsPerFlag 8 /Decode [-100 412 -100 412 0 1";
    static const char *const pinta[PINTAN + 1] = {"/S sh", "/S sh", "/E gs /S sh", "/S sh", "/Pattern cs /P scn 0 0 300 300 re f", "/S sh",
                                                  "/S sh", "/S sh", "0 0 4 4 re W n /S sh"};
    pdf doc = {0};
    pdf_arbol(&doc, PINTAN + 1, 3, 3);
    for (int p = 0; p <= PINTAN; p++) {
        pdf_objeto(&doc, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 300 300] /Contents %d 0 R /Resources << /ExtGState << /E << /ca 0.5 >> >>"
                   " /Shading << /S %d 0 R >> /Pattern << /P << /PatternType 2 /Shading %d 0 R >> >> >> >>", 4 + 3 * p, 5 + 3 * p, 5 + 3 * p);
        pdf_contenido(&doc, pinta[p]);
        texto f = {0};
        const bool tensor = p == 1 || p == 2, funcion = p == 3 || p == 6; /* con un solo componente */
        if (p == 5) { /* triángulos sueltos: 400.000, de los que solo se ven dos */
            for (int i = 0; i < 6; i++) vertice(&f, 0, i == 1 || i == 3 || i == 4 ? 400 : -90, i == 2 || i > 3 ? 400 : -90, fondo);
            vertice(&f, 0, 5.1, -90, fondo);
            vertice(&f, 0, 5.2, 400, fondo);
            for (int i = 0; i < 400000; i++) vertice(&f, 1, i % 2 ? 5.2 : 5.1, i % 2 ? 400 : -90, fondo);
            for (int k = 0; k < 6; k++) vertice(&f, 0, k % 3 == 0 ? X0 : k % 3 == 1 ? X1 : k > 3 ? X1 : X0, k == 0 || k == 1 || k == 4 ? Y0 : Y1, cuadro);
        } else {
            const uint8_t t[2] = {0, 255};
            for (int i = 0; i < (p < PINTAN ? TIRAS : DEMASIADOS); i++)
                if (p == 1) rectangulo(&f, tensor, -404.0 + 708.0 * (i % EN_FILA) / EN_FILA, -10, 1.8, 320, 100, fondo, 3); /* inclinadas */
                else rectangulo(&f, tensor, -4.0 + 308.0 * (i % EN_FILA) / EN_FILA, -10, 1.2, 320, 0, funcion ? t : fondo, funcion ? 1 : 3);
            rectangulo(&f, tensor, X0, Y0, X1 - X0, Y1 - Y0, 0, funcion ? t + 1 : cuadro, funcion ? 1 : 3);
        }
        if (p == 6)
            pdf_flujo(&doc, f.b, f.n, "/ShadingType 6 %s] /ColorSpace [/Separation /T /DeviceRGB << /FunctionType 2 /Domain [0 1] /N 1 /C0 [%.6f %.6f %.6f] /C1 [%.6f %.6f %.6f] >>]",
                      dec, fondo[0] / 255.0, fondo[1] / 255.0, fondo[2] / 255.0, cuadro[0] / 255.0, cuadro[1] / 255.0, cuadro[2] / 255.0);
        else if (p == 7)
            pdf_flujo(&doc, f.b, f.n, "/ShadingType 6 %s 0 1 0 1] /ColorSpace [/DeviceN [/A /B /C] /DeviceRGB %d 0 R]", dec, 6 + 3 * PINTAN);
        else if (funcion)
            pdf_flujo(&doc, f.b, f.n, "/ShadingType 6 /ColorSpace /DeviceRGB %s] /Function << /FunctionType 2 /Domain [0 1] /N 1 /C0 [%.6f %.6f %.6f] /C1 [%.6f %.6f %.6f] >>",
                      dec, fondo[0] / 255.0, fondo[1] / 255.0, fondo[2] / 255.0, cuadro[0] / 255.0, cuadro[1] / 255.0, cuadro[2] / 255.0);
        else
            pdf_flujo(&doc, f.b, f.n, "/ShadingType %d /ColorSpace /DeviceRGB %s 0 1 0 1]", p == 5 ? 4 : tensor ? 7 : 6, dec);
        free(f.b);
    }
    pdf_flujo(&doc, "{ }", 3, "/FunctionType 4 /Domain [0 1 0 1 0 1] /Range [0 1 0 1 0 1]"); /* el tinte de la 8 */
    pdf_acabar(&doc);
    bp_doc *d = pdf_abrir(&doc);
    static uint8_t px[LADO * LADO * 4];
    for (int p = 0; p < PINTAN; p++) {
        dibujar_hilos(d, p, LADO, px);
        COMPROBAR(bp_render_incomplete() == 0, "página %d: dice que no está entera", p + 1);
        for (int y = 5; y < LADO; y += 10)
            for (int x = 5; x < LADO; x += 10) {
                const uint8_t *c = x > X0 && x < X1 && y > Y0 && y < Y1 ? cuadro : fondo;
                uint8_t e[3];
                for (int i = 0; i < 3; i++) e[i] = p == 2 ? (uint8_t)((c[i] + 255) / 2) : c[i]; /* translúcida, sobre el blanco */
                comprobar_punto(px, LADO, p, x, y, e, 2);
            }
    }
    dibujar(d, PINTAN, LADO, LADO, 1, px);
    COMPROBAR(bp_render_incomplete() != 0, "faltan parches y no lo dice");
    dibujar(d, 0, LADO, LADO, 1, px);
    COMPROBAR(bp_render_incomplete() == 0, "el aviso se queda para la página siguiente");
    bp_close(d);
    pdf_liberar(&doc);
    return resultado("mallas_muchas");
}
