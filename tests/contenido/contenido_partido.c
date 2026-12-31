/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los contenidos partidos en varios flujos, que se inflan a la vez (bp_unir_flujos): sale lo mismo con cualquier número de
 * hilos que con uno, que los lee en orden. Cortados por en medio de una orden, vacíos, repetidos, con la
 * suma mal, a medias, sin filtro, con dos, más de los que caben en una tanda, por su número o por lo que ocupan, y uno que da mucho más
 * de lo que se aparta para él. Y con muchos de 8 MB no se tienen todos a la vez. Sale con 0 si todo va bien. */
#if defined(__unix__) || defined(__APPLE__)
#include <sys/resource.h>
#endif
#include <zlib.h>

#include "prueba.h"
#include "bp_internal.h"

enum { LADO = 200, PAGINAS = 9, MAX = 80 };

static uint32_t semilla = 20261230u;
static double azar(double a, double b) {
    semilla = semilla * 1664525u + 1013904223u;
    return a + (b - a) * (double)(semilla >> 8) / 16777216.0;
}

static texto comprimir(const char *c, size_t n) {
    uLongf m = compressBound((uLong)n);
    texto z = {(char *)malloc(m), 0, 0};
    if (!z.b || compress2((Bytef *)z.b, &m, (const Bytef *)c, (uLong)n, 9) != Z_OK) exit(2);
    z.n = (size_t)m;
    return z;
}

/* La página i, en n flujos de unos `bytes` entre todos. */
static void pagina(pdf *p, int i, int n, size_t bytes) {
    texto t = {0}, k = {0};
    while (t.n < bytes) {
        poner(&t, "%.2f %.2f %.2f rg %.1f %.1f m", azar(0, 1), azar(0, 1), azar(0, 1), azar(0, 200), azar(0, 200));
        for (int j = 0; j < 3; j++)
            poner(&t, " %.1f %.1f %.1f %.1f %.1f %.1f c", azar(0, 200), azar(0, 200), azar(0, 200), azar(0, 200), azar(0, 200), azar(0, 200));
        poner(&t, " f\n");
    }
    const int primero = p->n + 1;
    size_t va = 0;
    for (int f = 0; f < n; f++) {
        size_t hasta = f + 1 == n ? t.n : t.n * (size_t)(f + 1) / (size_t)n;
        while (hasta < t.n && t.b[hasta] != ' ' && t.b[hasta] != '\n') hasta++; /* en medio de una orden, pero no de un número */
        if (i == 2 && f == 1) hasta = va;
        texto q = {0};
        anadir(&q, t.b + va, hasta - va);
        const size_t blancos = i == 7 && f == 2 ? 400000 : i == 8 ? 60000 : 0;
        if (blancos) {
            char *b = (char *)malloc(blancos);
            if (!b) exit(2);
            memset(b, ' ', blancos);
            anadir(&q, b, blancos);
            free(b);
        }
        texto z = i == 7 && f == 2 ? comprimir(q.b, q.n) : zlib_sin_comprimir(q.b ? q.b : "", q.n);
        free(q.b);
        size_t m = z.n;
        if (i == 3 && f == 1) z.b[m - 1] ^= 1;
        if (i == 3 && f == 2) m /= 2;
        if (i == 4 && f == 1) pdf_flujo(p, t.b + va, hasta - va, "%s", "");
        else if (i == 4 && f == 2) {
            texto h = {0};
            for (size_t j = 0; j < m; j++) poner(&h, "%02x", (unsigned)(uint8_t)z.b[j]);
            poner(&h, ">");
            pdf_flujo(p, h.b, h.n, "/Filter [/ASCIIHexDecode /FlateDecode]");
            free(h.b);
        } else pdf_flujo(p, z.b, m, "/Filter /FlateDecode");
        poner(&k, " %d 0 R", primero + f);
        if (i == 5) poner(&k, " %d 0 R", primero + f / 2);
        free(z.b);
        va = hasta;
    }
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Contents [%s ] /Resources << >> >>", k.b);
    free(t.b);
    free(k.b);
}

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define CON_SANEADOR 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define CON_SANEADOR 1
#endif
#endif

/* 24 flujos que dan 7,9 MB cada uno, con ocho hilos: 181 MiB unidos, y no otros tantos sin unir. El pico es el de todo el proceso: va lo
 * primero. */
static void memoria(void) {
#if (defined(__unix__) || defined(__APPLE__)) && !defined(CON_SANEADOR)
    enum { FLUJOS = 24, UNO = 7900000 };
    static uint8_t px[LADO * LADO * 4];
    char *b = (char *)malloc(UNO);
    if (!b) exit(2);
    memset(b, ' ', UNO);
    memcpy(b, "1 0 0 rg 0 0 200 200 re f", 25);
    texto z = comprimir(b, UNO), k = {0};
    free(b);
    pdf p = {0};
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&p, "<< /Type /Pages /Count 1 /Kids [3 0 R] >>");
    for (int f = 0; f < FLUJOS; f++) poner(&k, " %d 0 R", 4 + f);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Contents [%s ] /Resources << >> >>", k.b);
    for (int f = 0; f < FLUJOS; f++) pdf_flujo(&p, z.b, z.n, "/Filter /FlateDecode");
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, LADO, LADO, 8, px);
    bp_close(d);
    COMPROBAR(px[0] == 255 && px[1] == 0, "los flujos de 8 MB no se pintan");
    struct rusage r;
    getrusage(RUSAGE_SELF, &r);
#if defined(__APPLE__)
    const double pico = (double)r.ru_maxrss / 1048576.0;
#else
    const double pico = (double)r.ru_maxrss / 1024.0;
#endif
    printf("24 flujos de 8 MB: %.0f MiB\n", pico);
    COMPROBAR(pico < 290.0, "24 flujos de 8 MB piden %.0f MiB", pico);
    free(z.b);
    free(k.b);
    pdf_liberar(&p);
#endif
}

int main(void) {
    memoria();
    static const int flujos[PAGINAS] = {2, 8, 8, 8, 6, 9, MAX, 8, 50};
    pdf p = {0};
    texto k = {0};
    int de = 2;
    for (int i = 0; i < PAGINAS; i++) poner(&k, " %d 0 R", de += flujos[i] + 1);
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&p, "<< /Type /Pages /Count %d /Kids [%s ] >>", PAGINAS, k.b);
    for (int i = 0; i < PAGINAS; i++) pagina(&p, i, flujos[i], i == 0 ? 70000 : 160000);
    pdf_acabar(&p);
    free(k.b);
    static uint8_t bien[PAGINAS][LADO * LADO * 4], px[LADO * LADO * 4];
    static const int hilos[] = {1, 2, 3, 8, 16};
    for (int h = 0; h < 5; h++) {
        bp_doc *d = pdf_abrir(&p);
        for (int v = 0; v < 2 * PAGINAS; v++) {
            const int i = v < PAGINAS ? v : 2 * PAGINAS - 1 - v;
            dibujar(d, i, LADO, LADO, hilos[h], h == 0 && v < PAGINAS ? bien[i] : px);
            COMPROBAR((h == 0 && v < PAGINAS) || memcmp(px, bien[i], sizeof(px)) == 0, "página %d distinta con %d hilos, vez %d", i + 1, hilos[h], v + 1);
        }
        bp_close(d);
    }
    for (int i = 0; i < PAGINAS; i++) { /* una página sin nada pintado no probaría nada */
        int pintados = 0;
        for (size_t j = 0; j < sizeof(px); j += 4) pintados += bien[i][j] != 255;
        COMPROBAR(pintados > LADO * LADO / 4, "la página %d solo pinta %d píxeles", i + 1, pintados);
    }
    pdf_liberar(&p);
    return resultado("contenido_partido");
}
