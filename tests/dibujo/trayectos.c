/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de trayectos y operadores de compatibilidad (Kripta Studios). Cada página de 100 x 100 se pinta de rojo y
 * luego se rellena (regla no nula, ISO 32000-1, 8.5.3.3.2) un trayecto con varios subtrayectos; se mira el color
 * de la mitad izquierda y de la derecha:
 *  1. BX ... EX anidados (8.9.x, tabla 32) con operadores desconocidos y operandos de todos los tipos: se ignoran
 *     y el trayecto que se construye entre medias se rellena después (verde en las dos mitades).
 *  2. Un operador desconocido fuera de BX/EX entre dos 're' que se solapan: la caja del lote y la del trayecto
 *     tienen el mismo sentido y suman (verde en las dos mitades).
 *  3. Una caja entera y la mitad izquierda recorrida al revés con m l l l h: se anulan a la izquierda (rojo) y la
 *     derecha queda verde.
 *  4. Lo mismo con un 're' de anchura negativa.
 *  5. Con la regla par-impar (f*) dos cajas del mismo sentido también dejan la izquierda sin pintar.
 * Cada página, igual con 1 y con 8 hilos. Sale con 0 si todo va bien. */
#include "prueba.h"

enum { LADO = 64 };

static const char *const contenidos[] = {
    "1 0 0 rg 0 0 100 100 re f\n"
    "BX 1 2.5 -3 /Nombre (cadena (anidada)) <414243> [1 [2] (x) /N] << /K [1 2] /V (v) >> opDesconocido\n"
    "BX true false null otroOperador EX\n"
    "0 1 0 rg 0 0 100 100 re 3 4 zzz EX\n"
    "0 0 100 100 re f",
    "1 0 0 rg 0 0 100 100 re f 0 1 0 rg 0 0 100 100 re 3 4 zzz 0 0 50 100 re f",
    "1 0 0 rg 0 0 100 100 re f 0 1 0 rg 0 0 100 100 re 0 0 m 0 100 l 50 100 l 50 0 l h f",
    "1 0 0 rg 0 0 100 100 re f 0 1 0 rg 0 0 100 100 re 50 0 -50 100 re f",
    "1 0 0 rg 0 0 100 100 re f 0 1 0 rg 0 0 100 100 re 0 0 50 100 re f*",
};
enum { NPAG = sizeof(contenidos) / sizeof(contenidos[0]) };
/* 1 = verde, 0 = rojo; mitad izquierda y derecha de cada página */
static const int esperado[NPAG][2] = {{1, 1}, {1, 1}, {0, 1}, {0, 1}, {0, 1}};

static pdf pdf_de_prueba(void) {
    pdf p = {0};
    pdf_arbol(&p, NPAG, 3, 2);
    for (int i = 0; i < NPAG; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R >>", 4 + 2 * i);
        pdf_contenido(&p, contenidos[i]);
    }
    pdf_acabar(&p);
    return p;
}

int main(void) {
    pdf doc = pdf_de_prueba();
    bp_doc *d = pdf_abrir(&doc);
    static uint8_t a[LADO * LADO * 4];
    for (int p = 0; p < NPAG; p++) {
        dibujar_igual(d, p, LADO, a);
        for (int m = 0; m < 2; m++) {
            const uint8_t *c = a + ((size_t)(LADO / 2) * LADO + (size_t)(m ? 3 * LADO / 4 : LADO / 4)) * 4u;
            int verde = c[0] == 0 && c[1] == 255 && c[2] == 0, rojo = c[0] == 255 && c[1] == 0 && c[2] == 0;
            COMPROBAR(esperado[p][m] ? verde : rojo, "página %d, mitad %s = (%d, %d, %d), se esperaba %s", p + 1,
                      m ? "derecha" : "izquierda", c[0], c[1], c[2], esperado[p][m] ? "verde" : "rojo");
        }
    }
    bp_close(d);
    pdf_liberar(&doc);
    return resultado("trayectos");
}
