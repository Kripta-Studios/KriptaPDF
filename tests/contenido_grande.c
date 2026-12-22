/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba del /Contents grande (Kripta Studios), el que se descomprime y tokeniza por trozos en varios hilos: el
 * dibujo es el mismo con 1, 4 y 8 hilos, en un flujo y en tres. Los flujos son Deflate sin compresión, para pasar del
 * umbral (4 MiB) y saber qué cae en cada corte (un trozo es 1 MiB de contenido): entre Tj y ET, dentro de ET, en un
 * blanco largo entre los dos, entre h y f de un polígono de menos de un píxel y dentro de un diccionario de
 * propiedades. El resto es, en todas sus escrituras:
 *  - texto de 0.3 px seguido de ET, que no se dibuja: la mitad izquierda de la página queda blanca;
 *  - cajas escritas con m, l y h, en los dos sentidos, trazadas a rayas o rellenas unas sobre otras;
 *  - contenido marcado con diccionarios de propiedades, con delimitadores en cadenas y comentarios.
 * Además, un flujo único cortado a la mitad o con un bloque dañado, que se dibuja hasta el daño y una sola vez (la
 * caja roja translúcida del principio lo dice), y uno con cierres sueltos. Sale con 0 si todo va bien. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kret_pdf_engine.h"

enum { LADO = 200, TROZO = 1 << 20, BLOQUE = 65535, CAP_PDF = 8 << 20 };

typedef enum dano { ENTERO, CORTADO, BLOQUE_ROTO, CIERRES } dano;

typedef struct bufer {
    uint8_t *b;
    size_t n;
} bufer;

static void pon(bufer *d, const char *s) {
    size_t n = strlen(s);
    memcpy(d->b + d->n, s, n);
    d->n += n;
}

/* Comentario hasta que falten `antes` bytes para el siguiente múltiplo de TROZO. */
static void rellenar(bufer *d, size_t antes) {
    size_t fin = (d->n / TROZO + 1) * TROZO - antes;
    d->b[d->n++] = '%';
    while (d->n < fin - 1) d->b[d->n++] = '.';
    d->b[d->n++] = '\n';
}

/* Pone `a` justo antes del corte y `b` justo después. */
static void en_el_corte(bufer *d, const char *a, const char *b) {
    rellenar(d, strlen(a));
    pon(d, a);
    pon(d, b);
}

static void cortes(bufer *d, int k) {
    static const char texto[] = "BT /F 0.3 Tf 10 20 Td (MMMMMMMMMMMMMMMM) Tj";
    char blanco[256];
    switch (k % 6) {
    case 0: en_el_corte(d, texto, "\nET\n"); break;
    case 1: en_el_corte(d, "BT /F 0.3 Tf 10 30 Td [(MMMMMMMM) 5 (MMMMMMMM)] TJ ", "ET\n"); break;
    case 2: en_el_corte(d, "BT /F 0.3 Tf 10 40 Td <4D4D4D4D4D4D4D4D> Tj E", "T\n"); break;
    case 3:
        memset(blanco, ' ', 200);
        blanco[200] = '\0';
        rellenar(d, strlen(texto) + 100);
        pon(d, texto);
        pon(d, blanco);
        pon(d, "ET\n");
        break;
    case 4: en_el_corte(d, "0 0 1 rg 120.2 20.2 m 120.9 20.3 l 120.4 20.8 l h", "\nf\n"); break;
    case 5: en_el_corte(d, "/Span << /A [1 << /B (>>\\)) >>] /C <3E3E> % >>\n", "/D 1 >> BDC EMC\n"); break;
    }
}

static void figuras(bufer *d, int k) {
    static const char *const letra[] = {"(MM\\115M) Tj", "<4D4D4D4D> Tj", "[(MM) -20 (MM)] TJ", "(MMMM) Tj", "[ (MMMM) ]TJ"};
    char s[512];
    int x = 5 + k * 7 % 80, y = 5 + k * 13 % 190, u = 105 + k * 11 % 60, v = 5 + k * 17 % 130;
    snprintf(s, sizeof(s), "BT /F 0.3 Tf 1 0 0 1 %d %d Tm %s\nET\n", x, y, letra[k % 5]);
    pon(d, s);
    if (k % 60 == 30) {
        static const char *const marca[] = {"/Span <</Lang(es)>> BDC EMC\n", "/P << /A << /B (>> \\) f) >> % >> f\n>>BDC\nEMC\n",
                                            "/F<</Alt<3E3E>/N[1 null(>)]>>DP\n"};
        pon(d, marca[k / 60 % 3]);
    }
    if (k % 40 == 0) { /* la caja va detrás de un triángulo: no puede ir al lote de rectángulos */
        snprintf(s, sizeof(s), "[5 3] 0 d %d %d m %d %d l %d %d l h %d %d m %d %d l %d %d l %d %d l h S [] 0 d\n",
                 u, v, u + 4, v, u, v + 4, u + 20, v + 9, u + 20, v + 2, u + 6, v + 2, u + 6, v + 9);
        pon(d, s);
    }
    if (k % 40 == 20) { /* dos cajas que se pisan, en sentidos opuestos: el hueco común no se rellena */
        snprintf(s, sizeof(s), "0 0.6 0 rg %d %d m %d %d l %d %d l %d %d l h %d %d m %d %d l %d %d l %d %d l h f\n",
                 u, v, u + 8, v, u + 8, v + 8, u, v + 8, u + 4, v + 4, u + 4, v + 12, u + 12, v + 12, u + 12, v + 4);
        pon(d, s);
    }
}

static size_t contenido(uint8_t *b, size_t n, int flujo, dano que) {
    bufer d = {b, 0};
    if (flujo == 0) pon(&d, "/G gs 1 0 0 rg 150 150 40 40 re f /N gs 0 g\n");
    for (int k = 0; d.n < n; k++) {
        if (TROZO - d.n % TROZO < 1024) cortes(&d, (int)(d.n / TROZO) + flujo);
        figuras(&d, k + 1000 * flujo);
        if (que == CIERRES && k % 5000 == 0) pon(&d, ") } ] > {\n");
    }
    return d.n;
}

/* zlib con bloques sin comprimir. */
static void comprimir(bufer *p, const uint8_t *c, size_t n, dano que) {
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < n; i++) {
        a = (a + c[i]) % 65521u;
        b = (b + a) % 65521u;
    }
    p->b[p->n++] = 0x78;
    p->b[p->n++] = 0x01;
    size_t medio = n / 2 / BLOQUE;
    for (size_t i = 0; i < n; i += BLOQUE) {
        size_t m = n - i < BLOQUE ? n - i : BLOQUE;
        unsigned no = ~(unsigned)m & 0xFFFFu;
        if (que == BLOQUE_ROTO && i / BLOQUE == medio) no ^= 0x10u;
        p->b[p->n++] = i + m == n;
        p->b[p->n++] = (uint8_t)m;
        p->b[p->n++] = (uint8_t)(m >> 8);
        p->b[p->n++] = (uint8_t)no;
        p->b[p->n++] = (uint8_t)(no >> 8);
        memcpy(p->b + p->n, c + i, m);
        p->n += m;
    }
    for (int k = 24; k >= 0; k -= 8) p->b[p->n++] = (uint8_t)((b << 16 | a) >> k);
}

static size_t pdf_de_prueba(uint8_t *pdf, uint8_t *tmp, uint8_t *z, int flujos, dano que) {
    bufer p = {pdf, 0};
    size_t off[8];
    int k = 0;
    char s[512];
    pon(&p, "%PDF-1.4\n");
    off[k++] = p.n;
    pon(&p, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    off[k++] = p.n;
    pon(&p, "2 0 obj\n<< /Type /Pages /Count 1 /Kids [3 0 R] >>\nendobj\n");
    off[k++] = p.n;
    snprintf(s, sizeof(s), "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Resources << /Font << /F"
             " << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> >> /ExtGState << /G << /ca 0.5 >> /N << /ca 1 >>"
             " >> >> /Contents %s >>\nendobj\n", LADO, LADO, flujos == 1 ? "4 0 R" : "[4 0 R 5 0 R 6 0 R]");
    pon(&p, s);
    for (int f = 0; f < flujos; f++) {
        bufer c = {z, 0};
        comprimir(&c, tmp, contenido(tmp, (size_t)(flujos == 1 ? 25 : 9) * TROZO / 4, f, que), que);
        off[k++] = p.n;
        snprintf(s, sizeof(s), "%d 0 obj\n<< /Filter /FlateDecode /Length %zu >>\nstream\n", k,
                 que == CORTADO ? c.n * 4 / 5 : c.n);
        pon(&p, s);
        memcpy(p.b + p.n, z, c.n);
        p.n += c.n;
        pon(&p, "\nendstream\nendobj\n");
    }
    size_t xref = p.n;
    snprintf(s, sizeof(s), "xref\n0 %d\n0000000000 65535 f \n", k + 1);
    pon(&p, s);
    for (int i = 0; i < k; i++) {
        snprintf(s, sizeof(s), "%010zu 00000 n \n", off[i]);
        pon(&p, s);
    }
    snprintf(s, sizeof(s), "trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", k + 1, xref);
    pon(&p, s);
    return p.n;
}

static int fallos = 0;
#define COMPROBAR(c, ...) do { if (!(c)) { fprintf(stderr, "FALLO: " __VA_ARGS__); fputc('\n', stderr); fallos++; } } while (0)

static void probar(const uint8_t *pdf, size_t n, const char *caso) {
    static uint8_t px[3][LADO * LADO * 4];
    static const int hilos[3] = {1, 4, 8};
    char err[256] = "";
    bp_doc *d = bp_open_memory(pdf, n, err, sizeof(err));
    COMPROBAR(d != NULL, "%s: bp_open_memory: %s", caso, err);
    if (!d) return;
    for (int h = 0; h < 3; h++) {
        bp_render_opts o;
        memset(&o, 0, sizeof(o));
        o.num_threads = hilos[h];
        COMPROBAR(bp_render_page(d, 0, LADO, LADO, &o, px[h]) == 0, "%s: bp_render_page con %d hilos", caso, hilos[h]);
        int distintos = 0;
        for (size_t i = 0; i < LADO * LADO; i++) distintos += memcmp(px[h] + i * 4, px[0] + i * 4, 4) != 0;
        COMPROBAR(distintos == 0, "%s: %d píxeles distintos con 1 y con %d hilos", caso, distintos, hilos[h]);
    }
    int pintados = 0;
    for (int y = 0; y < LADO; y++) {
        for (int x = 0; x < LADO / 2; x++) pintados += px[0][(y * LADO + x) * 4 + 1] != 255;
    }
    COMPROBAR(pintados == 0, "%s: %d píxeles pintados por texto de 0.3 px", caso, pintados);
    const uint8_t *c = px[2] + ((LADO - 185) * LADO + 185) * 4;
    COMPROBAR(c[0] == 255 && abs((int)c[1] - 128) <= 2 && abs((int)c[2] - 128) <= 2,
              "%s: la caja del principio es (%d, %d, %d), se esperaba (255, 128, 128)", caso, c[0], c[1], c[2]);
    bp_close(d);
}

int main(void) {
    static const struct { const char *nombre; int flujos; dano que; } casos[] = {
        {"un flujo", 1, ENTERO}, {"tres flujos", 3, ENTERO}, {"un flujo cortado", 1, CORTADO},
        {"un flujo con un bloque roto", 1, BLOQUE_ROTO}, {"un flujo con cierres sueltos", 1, CIERRES},
    };
    uint8_t *pdf = malloc(CAP_PDF), *tmp = malloc(CAP_PDF), *z = malloc(CAP_PDF);
    if (!pdf || !tmp || !z) return 1;
    for (size_t i = 0; i < sizeof(casos) / sizeof(casos[0]); i++) {
        probar(pdf, pdf_de_prueba(pdf, tmp, z, casos[i].flujos, casos[i].que), casos[i].nombre);
    }
    free(pdf);
    free(tmp);
    free(z);
    printf("contenido_grande: %s\n", fallos ? "FALLA" : "ok");
    return fallos ? 1 : 0;
}
