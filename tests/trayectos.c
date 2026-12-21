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
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kret_pdf_engine.h"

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

static size_t pdf_de_prueba(char *b, size_t cap) {
    size_t off[2 + 2 * NPAG], n = (size_t)snprintf(b, cap, "%%PDF-1.4\n");
    int k = 0;
    off[k++] = n;
    n += (size_t)snprintf(b + n, cap - n, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    off[k++] = n;
    n += (size_t)snprintf(b + n, cap - n, "2 0 obj\n<< /Type /Pages /Count %d /Kids [", NPAG);
    for (int i = 0; i < NPAG; i++) n += (size_t)snprintf(b + n, cap - n, " %d 0 R", 3 + 2 * i);
    n += (size_t)snprintf(b + n, cap - n, " ] >>\nendobj\n");
    for (int i = 0; i < NPAG; i++) {
        off[k++] = n;
        n += (size_t)snprintf(b + n, cap - n, "%d 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100]"
                              " /Contents %d 0 R >>\nendobj\n", 3 + 2 * i, 4 + 2 * i);
        off[k++] = n;
        n += (size_t)snprintf(b + n, cap - n, "%d 0 obj\n<< /Length %zu >>\nstream\n%s\nendstream\nendobj\n",
                              4 + 2 * i, strlen(contenidos[i]), contenidos[i]);
    }
    size_t xref = n;
    n += (size_t)snprintf(b + n, cap - n, "xref\n0 %d\n0000000000 65535 f \n", k + 1);
    for (int i = 0; i < k; i++) n += (size_t)snprintf(b + n, cap - n, "%010zu 00000 n \n", off[i]);
    n += (size_t)snprintf(b + n, cap - n, "trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", k + 1, xref);
    return n;
}

static int fallos = 0;
#define COMPROBAR(c, ...) do { if (!(c)) { fprintf(stderr, "FALLO: " __VA_ARGS__); fputc('\n', stderr); fallos++; } } while (0)

static void dibujar(bp_doc *d, int pagina, int hilos, uint8_t *px) {
    bp_render_opts o;
    memset(&o, 0, sizeof(o));
    o.num_threads = hilos;
    COMPROBAR(bp_render_page(d, pagina, LADO, LADO, &o, px) == 0, "bp_render_page(página %d, %d hilos)", pagina + 1, hilos);
}

int main(void) {
    static char pdf[8192];
    char err[256] = "";
    size_t n = pdf_de_prueba(pdf, sizeof(pdf));
    bp_doc *d = bp_open_memory((const uint8_t *)pdf, n, err, sizeof(err));
    if (!d) {
        fprintf(stderr, "FALLO: bp_open_memory: %s\n", err);
        return 1;
    }
    static uint8_t a[LADO * LADO * 4], b[LADO * LADO * 4];
    for (int p = 0; p < NPAG; p++) {
        dibujar(d, p, 1, a);
        dibujar(d, p, 8, b);
        COMPROBAR(memcmp(a, b, sizeof(a)) == 0, "página %d distinta con 1 y con 8 hilos", p + 1);
        for (int m = 0; m < 2; m++) {
            const uint8_t *c = a + ((size_t)(LADO / 2) * LADO + (size_t)(m ? 3 * LADO / 4 : LADO / 4)) * 4u;
            int verde = c[0] == 0 && c[1] == 255 && c[2] == 0, rojo = c[0] == 255 && c[1] == 0 && c[2] == 0;
            COMPROBAR(esperado[p][m] ? verde : rojo, "página %d, mitad %s = (%d, %d, %d), se esperaba %s", p + 1,
                      m ? "derecha" : "izquierda", c[0], c[1], c[2], esperado[p][m] ? "verde" : "rojo");
        }
    }
    bp_close(d);
    printf("trayectos: %s\n", fallos ? "FALLA" : "ok");
    return fallos ? 1 : 0;
}
