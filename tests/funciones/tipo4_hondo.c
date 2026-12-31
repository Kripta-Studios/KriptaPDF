/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de funciones de tipo 4 con muchos niveles de llaves (Kripta Studios; ISO 32000-1, 7.10.5: la norma no pone tope).
 * Cada página de 64 x 64 es un sombreado de tipo 1 sobre toda la página, con x e y de 0 a 64:
 *  - n niveles de if con la condición escrita (true), y de ifelse por la rama falsa;
 *  - una escalera: el nivel i sigue mientras x >= i / n * 64, y el color dice hasta cuál ha llegado;
 *  - ifelse con la condición de cada punto (y > 32), que llega al fondo o sale a la primera.
 * Con n a los dos lados del cambio de camino (64) y con miles. También: llaves dentro de un comentario, que no cuentan; y
 * mal escritas (sin cerrar, sin if detrás, con un operador que no existe), que no pintan ni cuelgan. Igual con 1 y 8 hilos.
 * Sale con 0 si todo va bien. */
#include "prueba.h"

enum { LADO = 64 };

static const int niveles[] = {10, 63, 64, 65, 66, 100, 1000, 5000};
enum { NN = sizeof(niveles) / sizeof(niveles[0]), CLASES = 4, SUELTAS = 6, NPAG = NN * CLASES + SUELTAS };

static void repetir(texto *t, const char *s, int n) { for (int i = 0; i < n; i++) poner(t, "%s", s); }

static texto programa(int clase, int n) {
    texto t = {0};
    if (clase == 0) {
        poner(&t, "{ pop pop ");
        repetir(&t, "true { ", n);
        poner(&t, "0.2 0.4 0.8 ");
        repetir(&t, "} if ", n);
    } else if (clase == 1) {
        poner(&t, "{ pop pop ");
        repetir(&t, "false { 1 0 0 } { ", n);
        poner(&t, "0.2 0.4 0.8 ");
        repetir(&t, "} ifelse ", n);
    } else if (clase == 2) {
        poner(&t, "{ pop 0 exch ");
        for (int i = 0; i < n; i++) poner(&t, "dup %.6f ge { exch pop %d exch ", 64.0 * i / n, i + 1);
        repetir(&t, "} if ", n);
        poner(&t, "pop %d div 0 1 index 1 exch sub ", n);
    } else {
        poner(&t, "{ exch pop ");
        repetir(&t, "dup 32 gt { ", n);
        poner(&t, "pop 0 1 0 ");
        repetir(&t, "} { pop 1 0 1 } ifelse ", n);
    }
    poner(&t, "}");
    return t;
}

static texto suelta(int k) {
    texto t = {0};
    const char *fin = " } if";
    int abre = 200, cierra = 200;
    poner(&t, "%s", k == 0 ? "% {{{{ no cuentan }\n{ pop pop " : "{ pop pop ");
    if (k == 1) cierra = 199;                       /* falta una */
    if (k == 2) fin = " }";                         /* sin if */
    if (k == 5) poner(&t, "true { 1 0 0 } { ");     /* la rama falsa, escrita y honda, se tira */
    repetir(&t, k == 4 ? "true { % }\n" : "true { ", abre);
    poner(&t, k == 3 ? "0 0 1 nada" : "0 0 1");
    repetir(&t, fin, cierra);
    poner(&t, k == 5 ? " } ifelse }" : " }");
    return t;
}

int main(void) {
    pdf doc = {0};
    pdf_arbol(&doc, NPAG, 3, 3);
    for (int i = 0; i < NPAG; i++) {
        pdf_objeto(&doc, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 64 64] /Contents %d 0 R /Resources << /Shading << /S"
                         " << /ShadingType 1 /ColorSpace /DeviceRGB /Domain [0 64 0 64] /Function %d 0 R >> >> >> >>", 4 + 3 * i, 5 + 3 * i);
        pdf_contenido(&doc, "/S sh");
        texto t = i < NN * CLASES ? programa(i % CLASES, niveles[i / CLASES]) : suelta(i - NN * CLASES);
        pdf_flujo(&doc, t.b, t.n, "/FunctionType 4 /Domain [0 64 0 64] /Range [0 1 0 1 0 1]");
        free(t.b);
    }
    pdf_acabar(&doc);
    bp_doc *d = pdf_abrir(&doc);
    static uint8_t a[LADO * LADO * 4];
    for (int p = 0; p < NPAG; p++) {
        dibujar_igual(d, p, LADO, a);
        for (int k = 0; k < 16; k++) {
            const int x = 4 * k + 1, y = 63 - 4 * k;
            uint8_t e[3] = {51, 102, 204};
            if (p >= NN * CLASES) {
                static const uint8_t c[SUELTAS][3] = {{0, 0, 255}, {255, 255, 255}, {255, 255, 255}, {255, 255, 255}, {0, 0, 255}, {255, 0, 0}};
                memcpy(e, c[p - NN * CLASES], 3);
            } else if (p % CLASES == 2) {
                const int n = niveles[p / CLASES];
                int i = 0;
                while (i < n && x + 0.5 >= 64.0 * i / n) i++;
                e[0] = (uint8_t)(255.0 * i / n + 0.5);
                e[1] = 0;
                e[2] = (uint8_t)(255 - e[0]);
            } else if (p % CLASES == 3) {
                const bool alto = y > 32;
                e[0] = alto ? 0 : 255; e[1] = alto ? 255 : 0; e[2] = alto ? 0 : 255;
            }
            comprobar_punto(a, LADO, p, x, y, e, 1);
        }
    }
    bp_close(d);
    pdf_liberar(&doc);
    return resultado("tipo4_hondo");
}
