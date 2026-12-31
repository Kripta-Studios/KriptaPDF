/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los sombreados de malla (Kripta Studios; ISO 32000-1, 8.7.4.5.5 a 8.7.4.5.8). Páginas de 64 x 64:
 *  - tipos 4, 6 y 7 con las banderas 1, 2 y 3 y /BitsPerFlag 2, 4 y 8, con los bits altos sueltos: solo valen los dos
 *    bajos (tablas 82 y 84). El color crece con x, así que un triángulo o un parche mal unido se nota;
 *  - un parche plegado por su diagonal, donde (u, v) y (v, u) caen en el mismo punto: se ve el de mayor v (8.7.4.5.7);
 *  - dos triángulos que se pisan, con /ca 0.5: el sombreado es un solo objeto, y se ve solo el segundo;
 *  - tipos 4 y 5 en un espacio Indexed: se interpola entre los colores de la paleta, no entre los índices (8.7.4.4);
 *  - tipo 5 con /Function (una, y una por componente) y en Separation: se interpola t, o la tinta, y no el color.
 * Sale con 0 si todo va bien. */
#include "prueba.h"

#include <math.h>

enum { LADO = 64, NPAG = 3 * 2 + 3 * 2 * 3 + 1 + 3 + 1 + 2 };

typedef struct { uint8_t b[4096]; size_t bits; } flujo;

static void meter(flujo *f, unsigned v, int n) {
    for (int i = n - 1; i >= 0; i--, f->bits++)
        if ((v >> i) & 1u) f->b[f->bits / 8] |= (uint8_t)(0x80u >> (f->bits % 8));
}
static void alinear(flujo *f) { f->bits = (f->bits + 7) / 8 * 8; }
static void punto(flujo *f, double x, double y) { /* /Decode [-64 128 -64 128] */
    meter(f, (unsigned)((x + 64.0) / 192.0 * 65535.0 + 0.5), 16);
    meter(f, (unsigned)((y + 64.0) / 192.0 * 65535.0 + 0.5), 16);
}
static void color(flujo *f, double r, double g, double b) {
    const double c[3] = {r, g, b};
    for (int i = 0; i < 3; i++) meter(f, (unsigned)(c[i] * 255.0 + 0.5), 8);
}
static void bandera(flujo *f, int v, int n) { meter(f, (0xA8u | (unsigned)v) & ((1u << n) - 1u), n); }

static void vertice(flujo *f, int fl, int nf, double x, double y) {
    bandera(f, fl, nf);
    punto(f, x, y);
    color(f, x / 64.0, 0.0, 1.0 - x / 64.0);
    alinear(f);
}

/* Un parche plano de esquinas a (u = v = 0), b (v = 1), c y d (u = 1); desde: el primer punto y el primer color que escribe. */
static void parche(flujo *f, int fl, int nf, bool tensor, const double e[4][2], int desde) {
    static const int pos[16][2] = {{0, 0}, {0, 1}, {0, 2}, {0, 3}, {1, 3}, {2, 3}, {3, 3}, {3, 2},
                                   {3, 1}, {3, 0}, {2, 0}, {1, 0}, {1, 1}, {1, 2}, {2, 2}, {2, 1}};
    bandera(f, fl, nf);
    for (int k = desde; k < (tensor ? 16 : 12); k++) {
        const double u = pos[k][0] / 3.0, v = pos[k][1] / 3.0;
        double q[2];
        for (int i = 0; i < 2; i++)
            q[i] = (1 - u) * (1 - v) * e[0][i] + (1 - u) * v * e[1][i] + u * v * e[2][i] + u * (1 - v) * e[3][i];
        punto(f, q[0], q[1]);
    }
    for (int k = desde / 2; k < 4; k++) color(f, e[k][0] / 64.0, 0.0, 1.0 - e[k][0] / 64.0);
    alinear(f);
}

static void plegado(flujo *f) { /* x = 32 (u + v), y = 64 (u - v)^2 */
    static const int pos[16][2] = {{0, 0}, {0, 1}, {0, 2}, {0, 3}, {1, 3}, {2, 3}, {3, 3}, {3, 2},
                                   {3, 1}, {3, 0}, {2, 0}, {1, 0}, {1, 1}, {1, 2}, {2, 2}, {2, 1}};
    static const double cuad[4] = {0.0, 0.0, 1.0 / 3.0, 1.0}; /* t^2 en la base de Bernstein cúbica */
    bandera(f, 0, 8);
    for (int k = 0; k < 16; k++) {
        const int i = pos[k][0], j = pos[k][1];
        punto(f, 32.0 * (i + j) / 3.0, 64.0 * (cuad[i] + cuad[j] - 2.0 * i * j / 9.0));
    }
    color(f, 0, 0, 0);
    color(f, 0, 0, 1); /* v = 1 */
    color(f, 0, 0, 0);
    color(f, 1, 0, 0); /* u = 1 */
}

int main(void) {
    static const int nf[3] = {2, 4, 8};
    static const char dec[] = "/BitsPerCoordinate 16 /BitsPerComponent 8 /Decode [-64 128 -64 128";
    pdf doc = {0};
    pdf_arbol(&doc, NPAG, 3, 3);
    for (int p = 0; p < NPAG; p++) {
        pdf_objeto(&doc, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 64 64] /Contents %d 0 R /Resources << /ExtGState << /E << /ca 0.5 >> >> /Shading << /S %d 0 R >> >> >>",
                   4 + 3 * p, 5 + 3 * p);
        pdf_contenido(&doc, p == 28 ? "/E gs /S sh" : "/S sh");
        flujo f = {{0}, 0};
        texto d = {0};
        if (p < 6) {
            const int n = nf[p % 3], b = p / 3 + 1; /* con 1 comparte vb y vc; con 2, va y vc */
            vertice(&f, 0, n, b == 1 ? 0 : 64, 0);
            vertice(&f, 0, n, b == 1 ? 64 : 0, 0);
            vertice(&f, 0, n, 0, 64);
            vertice(&f, b, n, 64, 64);
            poner(&d, "/ShadingType 4 /ColorSpace /DeviceRGB /BitsPerFlag %d %s 0 1 0 1 0 1]", n, dec);
        } else if (p < 24) {
            const int q = p - 6, n = nf[q % 3], b = q / 3 % 3 + 1;
            const bool tensor = q >= 9;
            /* el lado que comparten va de (32, 64) a (32, 0) en el primero, y es su borde b */
            static const double uno[3][4][2] = {{{0, 64}, {32, 64}, {32, 0}, {0, 0}}, {{0, 0}, {0, 64}, {32, 64}, {32, 0}}, {{32, 0}, {0, 0}, {0, 64}, {32, 64}}};
            static const double dos[4][2] = {{32, 64}, {32, 0}, {64, 0}, {64, 64}};
            parche(&f, 0, n, tensor, uno[b - 1], 0);
            parche(&f, b, n, tensor, dos, 4);
            poner(&d, "/ShadingType %d /ColorSpace /DeviceRGB /BitsPerFlag %d %s 0 1 0 1 0 1]", tensor ? 7 : 6, n, dec);
        } else if (p == 24) {
            plegado(&f);
            poner(&d, "/ShadingType 7 /ColorSpace /DeviceRGB /BitsPerFlag 8 %s 0 1 0 1 0 1]", dec);
        } else if (p == 28) {
            for (int k = 0; k < 6; k++) { /* los dos, toda la página */
                bandera(&f, 0, 8);
                punto(&f, k % 3 == 1 ? 128 : 0, k % 3 == 2 ? 128 : 0);
                color(&f, k < 3, 0, k >= 3);
                alinear(&f);
            }
            poner(&d, "/ShadingType 4 /ColorSpace /DeviceRGB /BitsPerFlag 8 %s 0 1 0 1 0 1]", dec);
        } else if (p > 28) {
            for (int k = 0; k < 4; k++) { /* de la entrada 0 a la 2, y la 1, verde, en medio */
                if (p == 29) meter(&f, k == 3, 8);
                punto(&f, k % 2 * 64, k / 2 * 64);
                meter(&f, k % 2 ? 2 : 0, 8);
            }
            poner(&d, "/ShadingType %d /VerticesPerRow 2 /BitsPerFlag 8 /ColorSpace [/Indexed /DeviceRGB 2 <0000FF 00FF00 FF0000>] %s 0 255]", p == 29 ? 4 : 5, dec);
        } else {
            static const char una[] = "<< /FunctionType 2 /Domain [0 1] /C0 [0 0 1] /C1 [1 0 0] /N 4 >>";
            for (int k = 0; k < 4; k++) {
                punto(&f, k % 2 * 64, k / 2 * 64);
                meter(&f, k % 2 ? 255 : 0, 8);
            }
            poner(&d, "/ShadingType 5 /VerticesPerRow 2 %s 0 1] ", dec);
            if (p == 25) poner(&d, "/ColorSpace /DeviceRGB /Function %s", una);
            else if (p == 26) poner(&d, "/ColorSpace /DeviceRGB /Function [<< /FunctionType 2 /Domain [0 1] /N 4 >> << /FunctionType 2 /Domain [0 1] /C1 [0] /N 1 >> << /FunctionType 2 /Domain [0 1] /C0 [1] /C1 [0] /N 4 >>]");
            else poner(&d, "/ColorSpace [/Separation /Tinta /DeviceRGB %s]", una);
        }
        pdf_flujo(&doc, (const char *)f.b, (f.bits + 7) / 8, "%s", d.b);
        free(d.b);
    }
    pdf_acabar(&doc);
    bp_doc *d = pdf_abrir(&doc);
    static uint8_t a[LADO * LADO * 4];
    for (int p = 0; p < NPAG; p++) {
        dibujar_igual(d, p, LADO, a);
        for (int k = 0; k < 144; k++) {
            const int x = 2 + k % 12 * 5, y = 2 + k / 12 * 5;
            double r = (x + 0.5) / 64.0, b = 1.0 - r;
            if (p == 24) { /* s = u + v, w = (v - u) */
                const double s = (x + 0.5) / 32.0, w = sqrt((y - 0.5) / 64.0), v = (s + w) / 2.0, u = (s - w) / 2.0;
                if (u < 0.05 || v > 0.95 || w < 0.2) continue; /* fuera, o junto al pliegue */
                r = u * (1.0 - v);
                b = (1.0 - u) * v;
            } else if (p > 24 && p < 28) {
                r = r * r * r * r;
                b = 1.0 - r;
            }
            uint8_t e[3] = {(uint8_t)(255.0 * r + 0.5), 0, (uint8_t)(255.0 * b + 0.5)};
            if (p == 28) memcpy(e, (const uint8_t[3]){128, 128, 255}, 3);
            comprobar_punto(a, LADO, p, x, y, e, p == 24 ? 5 : 2);
        }
    }
    bp_close(d);
    pdf_liberar(&doc);
    return resultado("mallas_banderas");
}
