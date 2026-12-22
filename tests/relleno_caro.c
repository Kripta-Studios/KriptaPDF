/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba del relleno de paths caros (Kripta Studios): los de miles de aristas activas por fila, que pinta la rejilla
 * de vueltas (src/kripta_kr.inc). Cada página pinta un fondo rojo y encima, en verde, un path de respuesta conocida:
 *  1. Un cuadro macizo hecho de miles de agujas solapadas: cobertura 1 dentro y 0 fuera.
 *  2 y 3. Regla par-impar con el mismo cuadro un número impar (dentro) y par (fuera) de veces.
 *  4. Alfa 0,5 sobre el macizo de agujas.
 *  5. Paralelogramos que entran por la izquierda y salen por la derecha y cubren la página.
 *  6. 65 536 vueltas con todos los cortes en la misma x: ni la celda ni el número de vueltas caben en 16 bits (y
 *     65 536 es 0 en 16 bits).
 *  7. 65 536 vueltas con los cortes repartidos dentro de un píxel: las celdas caben, su suma no.
 *  8. 65 536 vueltas que llegan de la izquierda de la página y se deshacen dentro de ella.
 *  9 y 10. Un abanico de triángulos con lados comunes y sentidos alternos: macizo, sin costuras. Y con el mismo al
 *     revés: 0 vueltas en todas partes, ni una mancha.
 *  11 a 14. Un path repetido miles de veces: como dibujado una vez (K0), con la diferencia que admite la rejilla. Un
 *     triángulo que se sale de la página, una estrella (no nula), la estrella par-impar con alfa, modo Multiply y
 *     recorte, y un triángulo con un vértice a 10^6 px. También en una superficie ancha y otra alta.
 *  15. Una coordenada enorme, que la rejilla no admite: la pinta K0.
 * Los de las páginas 1, 2, 3, 5, 8, 9 y 10, también como recorte (W, W*) de un cuadro verde que llena la página: deja lo
 * mismo que el relleno, también dentro de otro recorte que solo deja vivas las filas de en medio.
 * Cada página, igual con 1, 2, 3 y 8 hilos. Sale con 0 si todo va bien. */
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kret_pdf_engine.h"

/* 1 px = 1 unidad. Las páginas UNA... son las VARIAS..., REPES en total, con el path dibujado una vez. */
enum { LADO = 100, VARIAS = 10, REPES = 5, UNA = VARIAS + REPES, RECORTES = UNA + REPES, NREC = 7,
       NPAG = RECORTES + 2 * NREC, GRANDE = 1000 };
#define FONDO "1 0 0 rg 0 0 100 100 re f 0 1 0 rg\n"

typedef struct texto { char *b; size_t n, cap; } texto;

static void poner(texto *t, const char *f, ...) {
    if (t->cap - t->n < 512) {
        t->cap = t->cap * 2 + 4096;
        t->b = (char *)realloc(t->b, t->cap);
        if (!t->b) { fprintf(stderr, "FALLO: sin memoria\n"); exit(1); }
    }
    va_list a;
    va_start(a, f);
    t->n += (size_t)vsnprintf(t->b + t->n, t->cap - t->n, f, a);
    va_end(a);
}

/* Un cuadro de lado a lado de la página, de x0 a x1, algo inclinado: los rectángulos rectos van por otra ruta. */
static void cuadro(texto *t, double x0, double x1) {
    poner(t, "%.4f 0 m %.4f 100 l %.4f 100 l %.4f 0 l h\n", x0, x0 + 0.01, x1 + 0.01, x1);
}

/* 20 000 triángulos con centro en (50, 50) y radio 45; seguidos, comparten un radio. */
static void abanico(texto *t, bool al_reves) {
    const int n = 20000;
    for (int i = 0; i < n; i++) {
        const bool cambia = (i & 1) != al_reves;
        const double a = (i + cambia) * 6.283185307179586 / n, b = (i + !cambia) * 6.283185307179586 / n;
        poner(t, "50 50 m %.6f %.6f l %.6f %.6f l h\n", 50 + 45 * cos(a), 50 + 45 * sin(a), 50 + 45 * cos(b), 50 + 45 * sin(b));
    }
}

/* Agujas de 0,05 de ancho y paso 0,008: cubren [20, 80] x [0, 100]. */
static void agujas(texto *t) {
    for (int i = 0; i < 7494; i++) cuadro(t, 20 + i * 0.008, 20.05 + i * 0.008);
}

/* Los paths de las páginas VARIAS...: lo que va antes, el path, el operador y cuántas veces (impar) se repite. */
static const struct { const char *antes, *path, *op; int veces; } repes[REPES] = {
    {"", "-30 -20 m 130 40 l 20 125 l h\n", "f", 12001},
    {"", "50 95 m 22 9 l 95 62 l 5 62 l 78 9 l h\n", "f", 9001},
    {"/M gs 25 10 50 80 re W n\n", "50 95 m 22 9 l 95 62 l 5 62 l 78 9 l h\n", "f*", 9001},
    {"", "10 10 m 1000000 40000 l 30 90 l h\n", "f", 9001},
    {"", "20 -20 m 80 -20 l 50 100000000000000000000 l h\n", "f", 9001},
};

/* Las páginas RECORTES... recortan con el path de estas; desde RECORTES + NREC, dentro de FRANJA. */
static const int de_relleno[NREC] = {0, 1, 2, 4, 7, 8, 9};
#define FRANJA "0 30 m 100 30 l 100 70 l 0.5 70 l h W n\n"

static void contenido(texto *t, int pagina) {
    if (pagina >= RECORTES) {
        const int k = pagina - RECORTES, p = de_relleno[k % NREC];
        texto c = {0};
        contenido(&c, p);
        const size_t antes = strlen(FONDO), n = c.n - antes - (p == 1 || p == 2 ? 2 : 1);   /* sin el fondo ni el operador */
        poner(t, FONDO "%s", k < NREC ? "" : FRANJA);
        for (size_t j = 0; j < n; j += 256) poner(t, "%.*s", (int)(n - j < 256 ? n - j : 256), c.b + antes + j);
        poner(t, "%s n 0 0 100 100 re f", p == 1 || p == 2 ? "W*" : "W");
        free(c.b);
        return;
    }
    poner(t, FONDO);
    switch (pagina) {
    case 0: agujas(t); poner(t, "f"); break;
    case 1: case 2:
        for (int i = 0; i < 9000 + pagina; i++) cuadro(t, 20, 80);
        poner(t, "f*");
        break;
    case 3: poner(t, "/G gs\n"); agujas(t); poner(t, "f"); break;
    case 4:
        for (int i = 0; i < 9000; i++) {
            const double x = -160 + i * 0.03;
            poner(t, "%.3f 0 m %.3f 100 l %.3f 100 l %.3f 0 l h\n", x, x + 150, x + 150.5, x + 0.5);
        }
        poner(t, "f");
        break;
    case 5: for (int i = 0; i < 65536; i++) cuadro(t, 20, 80); poner(t, "f"); break;
    case 6: for (int i = 0; i < 65536; i++) cuadro(t, 20 + (i % 1000) * 0.0009, 80 + (i % 1000) * 0.0009); poner(t, "f"); break;
    case 7: for (int i = 0; i < 65536; i++) cuadro(t, -20, 80); poner(t, "f"); break;
    case 8: abanico(t, false); poner(t, "f"); break;
    case 9: abanico(t, false); abanico(t, true); poner(t, "f"); break;
    default: {
        const int k = (pagina - VARIAS) % REPES, veces = pagina < UNA ? repes[k].veces : 1;
        poner(t, "%s", repes[k].antes);
        for (int i = 0; i < veces; i++) poner(t, "%s", repes[k].path);
        poner(t, "%s", repes[k].op);
    }
    }
}

static void pdf_de_prueba(texto *t) {
    size_t off[3 + 2 * NPAG];
    int k = 0;
    poner(t, "%%PDF-1.4\n");
    off[k++] = t->n;
    poner(t, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    off[k++] = t->n;
    poner(t, "2 0 obj\n<< /Type /Pages /Count %d /Kids [", NPAG);
    for (int i = 0; i < NPAG; i++) poner(t, " %d 0 R", 3 + 2 * i);
    poner(t, " ] >>\nendobj\n");
    for (int i = 0; i < NPAG; i++) {
        texto c = {0};
        contenido(&c, i);
        off[k++] = t->n;
        poner(t, "%d 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Resources << /ExtGState << /G"
                 " << /ca 0.5 >> /M << /ca 0.5 /BM /Multiply >> >> >> /Contents %d 0 R >>\nendobj\n", 3 + 2 * i, 4 + 2 * i);
        off[k++] = t->n;
        poner(t, "%d 0 obj\n<< /Length %zu >>\nstream\n", 4 + 2 * i, c.n);
        for (size_t j = 0; j < c.n; j += 256) poner(t, "%.*s", (int)(c.n - j < 256 ? c.n - j : 256), c.b + j);
        poner(t, "\nendstream\nendobj\n");
        free(c.b);
    }
    const size_t xref = t->n;
    poner(t, "xref\n0 %d\n0000000000 65535 f \n", k + 1);
    for (int i = 0; i < k; i++) poner(t, "%010zu 00000 n \n", off[i]);
    poner(t, "trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", k + 1, xref);
}

static int fallos = 0;
#define COMPROBAR(c, ...) do { if (!(c)) { fprintf(stderr, "FALLO: " __VA_ARGS__); fputc('\n', stderr); fallos++; } } while (0)

static void dibujar(bp_doc *d, int pagina, int ancho, int alto, int hilos, uint8_t *px) {
    bp_render_opts o;
    memset(&o, 0, sizeof(o));
    o.num_threads = hilos;
    COMPROBAR(bp_render_page(d, pagina, ancho, alto, &o, px) == 0, "bp_render_page(página %d, %d hilos)", pagina + 1, hilos);
}

/* Verde esperado (0..1) en el píxel (x, y); -1: borde, no se mira. */
static double esperado(int pagina, int x, int y) {
    if (pagina >= RECORTES) {
        const int k = pagina - RECORTES;
        if (k >= NREC && (y < 29 || y > 70)) return 0.0;
        if (k >= NREC && (y < 31 || y > 68 || x < 1)) return -1.0;
        return esperado(de_relleno[k % NREC], x, y);
    }
    const double dx = x - 49.5, dy = y - 49.5, r2 = dx * dx + dy * dy;
    const bool dentro = x > 20 && x < 79, fuera = x < 19 || x > 81;
    switch (pagina) {
    case 0: case 1: case 5: case 6: return dentro ? 1.0 : (fuera ? 0.0 : -1.0);
    case 2: return 0.0;
    case 3: return dentro ? 0.5 : (fuera ? 0.0 : -1.0);
    case 4: return 1.0;
    case 7: return x < 79 ? 1.0 : (x > 80 ? 0.0 : -1.0);
    case 8: return r2 < 44.0 * 44.0 ? 1.0 : (r2 > 46.0 * 46.0 ? 0.0 : -1.0);
    case 9: return 0.0;
    default: return -1.0;
    }
}

int main(void) {
    static uint8_t px[NPAG][LADO * LADO * 4], otro[LADO * LADO * 4];
    texto t = {0};
    char err[256] = "";
    pdf_de_prueba(&t);
    bp_doc *d = bp_open_memory((const uint8_t *)t.b, t.n, err, sizeof(err));
    if (!d) {
        fprintf(stderr, "FALLO: bp_open_memory: %s\n", err);
        return 1;
    }
    static const int hilos[] = {2, 3, 8};
    for (int p = 0; p < NPAG; p++) {
        dibujar(d, p, LADO, LADO, 1, px[p]);
        for (int h = 0; (p < UNA || p >= RECORTES) && h < 3; h++) {
            dibujar(d, p, LADO, LADO, hilos[h], otro);
            COMPROBAR(memcmp(px[p], otro, sizeof(otro)) == 0, "página %d: distinta con %d hilos", p + 1, hilos[h]);
        }
        int malos = 0;
        for (int i = 0; i < LADO * LADO; i++) {
            const double v = esperado(p, i % LADO, i / LADO);
            if (v < 0.0) continue;
            const double r = px[p][i * 4] - 255.0 * (1.0 - v), g = px[p][i * 4 + 1] - 255.0 * v;
            malos += r > 0.6 || r < -0.6 || g > 0.6 || g < -0.6;
        }
        COMPROBAR(malos == 0, "página %d: %d píxeles distintos de lo esperado", p + 1, malos);
    }
    /* los abanicos, a 10 px por unidad: con la x en float sobre más subcolumnas salen las costuras que a 1 px no */
    uint8_t *g = (uint8_t *)malloc((size_t)GRANDE * GRANDE * 4);
    for (int p = 8; g && p < 10; p++) {
        dibujar(d, p, GRANDE, GRANDE, 3, g);
        int malos = 0;
        for (int i = 0; i < GRANDE * GRANDE; i++) {
            const double v = esperado(p, i % GRANDE / 10, i / GRANDE / 10);
            if (v >= 0.0) malos += g[i * 4] != (v > 0.5 ? 0 : 255) || g[i * 4 + 1] != (v > 0.5 ? 255 : 0);
        }
        COMPROBAR(malos == 0, "página %d a %d px: %d píxeles distintos de lo esperado", p + 1, GRANDE, malos);
    }
    COMPROBAR(g != NULL, "sin memoria");
    free(g);
    /* repetido y una vez: en cada subfila, cada extremo de tramo se mueve menos de media subcolumna (1/128 de píxel);
     * en un píxel de la estrella caben pocos, y 6 niveles sobran */
    static const int sup[][2] = {{LADO, LADO}, {1000, 10}, {8, 1250}};
    static uint8_t una[LADO * LADO * 4];
    for (int k = 0; k < REPES; k++)
        for (int f = 0; f < 3; f++) {
            dibujar(d, VARIAS + k, sup[f][0], sup[f][1], 3, otro);
            dibujar(d, UNA + k, sup[f][0], sup[f][1], 3, una);
            int peor = 0;
            for (int i = 0; i < sup[f][0] * sup[f][1] * 4; i++) {
                const int v = abs(otro[i] - una[i]);
                if (v > peor) peor = v;
            }
            COMPROBAR(peor <= 6, "página %d a %d x %d: se aparta %d niveles del path dibujado una vez", VARIAS + k + 1,
                      sup[f][0], sup[f][1], peor);
        }
    bp_close(d);
    free(t.b);
    if (fallos == 0) printf("relleno_caro: bien\n");
    return fallos ? 1 : 0;
}
