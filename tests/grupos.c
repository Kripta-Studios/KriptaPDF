/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los grupos de transparencia no aislados y knockout (Kripta Studios; ISO 32000-1, 11.4). Cada página de
 * 100 x 100 se pinta con un fondo (0,8 0,6 0,4) y encima se dibuja un Form XObject con /Group; c = (0,5 1 0,25) y
 * c * fondo = (0,4 0,6 0,1). Se mira el color en dos puntos:
 *  1. Aislado y knockout, dos rellenos a /ca 0,5 (amarillo y verde): solo cuenta el segundo, 0,5 fondo + 0,5 verde.
 *  2. No aislado con c en Multiply: se funde con el fondo de la página, c * fondo.
 *  3. No aislado y knockout: azul opaco y, en la mitad izquierda, c en Multiply, que se funde con el fondo de la
 *     página y no con el azul (c * fondo a la izquierda, azul a la derecha).
 *  4. Aislado con c en Multiply: se funde con el transparente, sale c.
 *  5. No aislado sin modos de fusión propios que dibuja el grupo de 2: el de dentro se funde con el fondo de la página.
 *  6. El grupo de 2 dibujado con /ca 0,5: mitad fondo, mitad c * fondo.
 *  7. Aislado y knockout: azul y, en la mitad izquierda, c en Multiply: a la izquierda c (contra el transparente).
 *  8. Aislado y knockout: rojo y, en la mitad izquierda, un relleno con /ca 0: deja ver el fondo de la página.
 *  9. El grupo de 2 con una máscara suave de luminancia 0,5: como 6.
 * 10. Fondo rojo a la izquierda y (0,2 0,8 1) a la derecha; el grupo de 2, de 50 de ancho, solo a la derecha:
 *     rojo a la izquierda, (0,1 0,8 0,25) a la derecha (el fondo del grupo se toma en su sitio).
 * Cada página, igual con 1 y con 8 hilos. Sale con 0 si todo va bien. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kret_pdf_engine.h"

enum { LADO = 100 };

#define FONDO "0.8 0.6 0.4 rg 0 0 100 100 re f "
#define C "0.5 1 0.25 rg "
#define MULT "/ExtGState << /M << /BM /Multiply >> >>"
#define GRUPO_C "/XObject << /Fm 24 0 R >>"

typedef struct pagina {
    const char *recursos, *contenido;
    int x[2], y[2];          /* puntos que se miran, en el espacio de la página */
    uint8_t rgb[2][3];       /* color esperado en cada uno */
} pagina;

static const pagina paginas[] = {
    {"<< /XObject << /Fm 23 0 R >> >>", FONDO "/Fm Do", {50, 50}, {50, 50}, {{102, 179, 51}, {102, 179, 51}}},
    {"<< " GRUPO_C " >>", FONDO "/Fm Do", {50, 50}, {50, 50}, {{102, 153, 26}, {102, 153, 26}}},
    {"<< /XObject << /Fm 25 0 R >> >>", FONDO "/Fm Do", {25, 75}, {50, 50}, {{102, 153, 26}, {0, 0, 255}}},
    {"<< /XObject << /Fm 26 0 R >> >>", FONDO "/Fm Do", {50, 50}, {50, 50}, {{128, 255, 64}, {128, 255, 64}}},
    {"<< /XObject << /Fm 27 0 R >> >>", FONDO "/Fm Do", {50, 50}, {50, 50}, {{102, 153, 26}, {102, 153, 26}}},
    {"<< " GRUPO_C " /ExtGState << /H << /ca 0.5 >> >> >>", FONDO "/H gs /Fm Do", {50, 50}, {50, 50},
     {{153, 153, 64}, {153, 153, 64}}},
    {"<< /XObject << /Fm 28 0 R >> >>", FONDO "/Fm Do", {25, 75}, {50, 50}, {{128, 255, 64}, {0, 0, 255}}},
    {"<< /XObject << /Fm 29 0 R >> >>", FONDO "/Fm Do", {25, 75}, {50, 50}, {{204, 153, 102}, {255, 0, 0}}},
    {"<< " GRUPO_C " /ExtGState << /S << /SMask << /S /Luminosity /G 30 0 R >> >> >> >>", FONDO "/S gs /Fm Do",
     {50, 50}, {50, 50}, {{153, 153, 64}, {153, 153, 64}}},
    {"<< /XObject << /Fm 31 0 R >> >>", "1 0 0 rg 0 0 50 100 re f 0.2 0.8 1 rg 50 0 50 100 re f q 1 0 0 1 50 0 cm /Fm Do Q",
     {25, 75}, {50, 50}, {{255, 0, 0}, {26, 204, 64}}},
};
enum { NPAG = sizeof(paginas) / sizeof(paginas[0]) };

#define FORMA(caja, grupo, recursos, cont)                                                                          \
    "<< /Type /XObject /Subtype /Form /BBox [" caja "] /Group << /S /Transparency " grupo " >> /Resources << "     \
    recursos " >> /Length %zu >>\nstream\n" cont "\nendstream"

/* Formularios (no pueden ir directos), numerados a partir de 3 + 2 * NPAG = 23; el %zu es la longitud de cont. */
typedef struct forma {
    const char *dicc, *cont;
} forma;
#define F(caja, grupo, recursos, cont) {FORMA(caja, grupo, recursos, cont), cont}
static const forma formas[] = {
    F("0 0 100 100", "/I true /K true", "/ExtGState << /A << /ca 0.5 >> >>",
      "/A gs 1 1 0 rg 0 0 100 100 re f 0 0.8 0 rg 0 0 100 100 re f"),
    F("0 0 100 100", "/I false", MULT, "/M gs " C "0 0 100 100 re f"),
    F("0 0 100 100", "/K true", MULT, "0 0 1 rg 0 0 100 100 re f /M gs " C "0 0 50 100 re f"),
    F("0 0 100 100", "/I true", MULT, "/M gs " C "0 0 100 100 re f"),
    F("0 0 100 100", "", GRUPO_C, "/Fm Do"),
    F("0 0 100 100", "/I true /K true", MULT, "0 0 1 rg 0 0 100 100 re f /M gs " C "0 0 50 100 re f"),
    F("0 0 100 100", "/I true /K true", "/ExtGState << /Z << /ca 0 >> >>", "1 0 0 rg 0 0 100 100 re f /Z gs 0 0 50 100 re f"),
    F("0 0 100 100", "/CS /DeviceGray", "", "0.5 g 0 0 100 100 re f"),
    F("0 0 50 100", "", MULT, "/M gs " C "0 0 50 100 re f"),
};
enum { NFORMAS = sizeof(formas) / sizeof(formas[0]) };
_Static_assert(3 + 2 * NPAG == 23, "las páginas citan el primer formulario como 23 0 R");

static size_t pdf_de_prueba(char *b, size_t cap) {
    size_t off[2 + 2 * NPAG + NFORMAS], n = (size_t)snprintf(b, cap, "%%PDF-1.4\n");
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
                              " /Resources %s /Contents %d 0 R >>\nendobj\n", 3 + 2 * i, paginas[i].recursos, 4 + 2 * i);
        off[k++] = n;
        n += (size_t)snprintf(b + n, cap - n, "%d 0 obj\n<< /Length %zu >>\nstream\n%s\nendstream\nendobj\n",
                              4 + 2 * i, strlen(paginas[i].contenido), paginas[i].contenido);
    }
    for (int i = 0; i < NFORMAS; i++) {
        off[k++] = n;
        n += (size_t)snprintf(b + n, cap - n, "%d 0 obj\n", k);
        n += (size_t)snprintf(b + n, cap - n, formas[i].dicc, strlen(formas[i].cont));
        n += (size_t)snprintf(b + n, cap - n, "\nendobj\n");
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
    static char pdf[32768];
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
        for (int k = 0; k < 2; k++) {
            /* el píxel cuyo centro es el punto (x + 0.5, y - 0.5) de la página: 1 px = 1 pt */
            const uint8_t *c = a + ((size_t)(LADO - paginas[p].y[k]) * LADO + (size_t)paginas[p].x[k]) * 4u;
            const uint8_t *e = paginas[p].rgb[k];
            int ok = 1;
            for (int j = 0; j < 3; j++) ok &= abs((int)c[j] - (int)e[j]) <= 2;
            COMPROBAR(ok, "página %d, punto (%d, %d) = (%d, %d, %d), se esperaba (%d, %d, %d)", p + 1, paginas[p].x[k],
                      paginas[p].y[k], c[0], c[1], c[2], e[0], e[1], e[2]);
        }
    }
    bp_close(d);
    printf("grupos: %s\n", fallos ? "FALLA" : "ok");
    return fallos ? 1 : 0;
}
