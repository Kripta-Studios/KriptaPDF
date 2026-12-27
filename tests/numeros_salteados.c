/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los objetos numerados a saltos (Kripta Studios). 3.000 espacios de color, elegidos 200.000 veces: con números seguidos o de
 * 1024 en 1024, o de 65.536 en 65.536 con menos, cuesta casi lo mismo y sale el mismo dibujo. */
#include <time.h>
#include "prueba.h"

enum { LADO = 60, VECES = 200000 };

/* n espacios, en los objetos 10, 10 + paso, 10 + 2 paso... La tabla de referencias va por secciones. */
static double segundos(int n, int paso, uint8_t *px) {
    texto t = {0}, r = {0}, c = {0}, x = {0};
    poner(&t, "%%PDF-1.4\n");
    for (int i = 0; i < n; i++) poner(&r, " /C%d %d 0 R", i, 10 + i * paso);
    for (int i = 0; i < VECES; i++) poner(&c, "/C%d cs\n", i % n);
    poner(&c, "/C1 cs 0.2 0.4 0.8 scn 10 10 40 40 re f\n");
    size_t pos[5];
    pos[1] = t.n;
    poner(&t, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    pos[2] = t.n;
    poner(&t, "2 0 obj\n<< /Type /Pages /Kids [3 0 R] /Count 1 >>\nendobj\n");
    pos[3] = t.n;
    poner(&t, "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 60 60] /Contents 4 0 R /Resources << /ColorSpace <<%s >> >> >>\nendobj\n", r.b);
    pos[4] = t.n;
    poner(&t, "4 0 obj\n<< /Length %zu >>\nstream\n", c.n);
    anadir(&t, c.b, c.n);
    poner(&t, "\nendstream\nendobj\n");
    poner(&x, "xref\n0 5\n0000000000 65535 f \n");
    for (int i = 1; i < 5; i++) poner(&x, "%010zu 00000 n \n", pos[i]);
    for (int i = 0; i < n; i++) {
        poner(&x, "%d 1\n%010zu 00000 n \n", 10 + i * paso, t.n);
        poner(&t, "%d 0 obj\n[/CalRGB << /WhitePoint [0.95 1 1.09] /Gamma [1 1 1.%d] >>]\nendobj\n", 10 + i * paso, i == 1 ? 0 : i);
    }
    const size_t tabla = t.n;
    anadir(&t, x.b, x.n);
    poner(&t, "trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", 11 + (n - 1) * paso, tabla);
    bp_doc *d = abrir_datos((const uint8_t *)t.b, t.n);
    const clock_t ini = clock();
    dibujar(d, 0, LADO, LADO, 1, px);
    const double s = (double)(clock() - ini) / CLOCKS_PER_SEC;
    bp_close(d);
    free(t.b);
    free(r.b);
    free(c.b);
    free(x.b);
    return s;
}

int main(void) {
    static uint8_t uno[LADO * LADO * 4], otro[sizeof(uno)];
    static const int casos[][2] = {{3000, 1024}, {100, 65536}};
    for (int i = 0; i < 2; i++) {
        const double a = segundos(casos[i][0], 1, uno), b = segundos(casos[i][0], casos[i][1], otro);
        if (getenv("PRUEBA_VER")) printf("%d de %d en %d: %.3f s; seguidos, %.3f s\n", casos[i][0], casos[i][1], casos[i][1], b, a);
        COMPROBAR(memcmp(uno, otro, sizeof(uno)) == 0, "de %d en %d, otro dibujo", casos[i][1], casos[i][1]);
        COMPROBAR(b < 4.0 * a + 0.2, "de %d en %d: %.2f s; seguidos, %.2f s", casos[i][1], casos[i][1], b, a);
    }
    return resultado("numeros_salteados");
}
