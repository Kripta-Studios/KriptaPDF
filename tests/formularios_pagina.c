/* SPDX-License-Identifier: AGPL-3.0-only */
/* Varios formularios del tamaño de la página (Kripta Studios; kripta_lienzo_grabar.inc). La superficie que se reserva para cada uno
 * casi nunca se escribe, y entonces no cuenta en el presupuesto de la lista: la página no monta la suya. Primero, la memoria: con seis que
 * no la escriben (sin modos de fusión, que irían por otro camino), y con cuarenta seguidos y seis anidados que sí, que se quedan en el
 * presupuesto. Después, páginas al azar, con uno en el que cabe una superficie y no dos: lo mismo con 1, 2, 4 y 8 hilos, y al repetir. */
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define ANALIZADOR 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#define ANALIZADOR 1
#endif
#endif
#ifndef ANALIZADOR
#define ANALIZADOR 0
#endif

#include "prueba.h"
#include <sys/resource.h>

extern size_t bp_ld_copias_max;
static uint32_t semilla;
static uint32_t azar(uint32_t n) {
    semilla = semilla * 1664525u + 1013904223u;
    return (semilla >> 8) % n;
}

static double pico_mb(void) {
    struct rusage r;
    getrusage(RUSAGE_SELF, &r);
#ifdef __APPLE__
    return (double)r.ru_maxrss / 1048576.0;
#else
    return (double)r.ru_maxrss / 1024.0;
#endif
}

enum { ANCHO = 700, ALTO = 640, FORMAS = 6 };
#define RECURSOS "/Resources << /ExtGState << /A << /ca .5 /CA .7 >> /M << /BM /%s >> >> /XObject << /F0 5 0 R /F1 6 0 R /F2 7 0 R " \
                 "/F3 8 0 R /F4 9 0 R /F5 10 0 R /I 11 0 R >> /Shading << /S 12 0 R >> /Font << /T 13 0 R >> >>"

/* Lo que pinta un formulario: del que hace k solo se llama a los que van detrás. */
static void dentro(texto *t, int k) {
    for (int i = 1 + (int)azar(5); i > 0; i--) {
        const int x = (int)azar(600), y = (int)azar(560);
        poner(t, ".%d .%d .%d rg .%d .2 .6 RG ", 1 + (int)azar(9), 1 + (int)azar(9), 1 + (int)azar(9), 1 + (int)azar(9));
        switch (azar(9)) {
        case 0: poner(t, "%d.3 %d.6 80.5 41.2 re f\n", x, y); break;
        case 1: poner(t, "%d %d m %d %d l %d %d l h f\n", x, y, (int)azar(700), (int)azar(640), (int)azar(700), (int)azar(640)); break;
        case 2: poner(t, "3.5 w %d %d m %d %d l S\n", x, y, (int)azar(700), (int)azar(640)); break;
        case 3: poner(t, "BT /T 14 Tf 1 0 0 1 %d %d Tm (superficie) Tj ET\n", x, y); break;
        case 4: poner(t, "q 90.4 0 0 70.7 %d.2 %d.9 cm /I Do Q\n", x, y); break;
        case 5: poner(t, "q %d.5 %d.5 120 90 re W n /S sh Q\n", x, y); break;
        case 6: poner(t, "q %d.4 %d.4 200 150 re W n %d %d 90 200 re f Q\n", x, y, x - 20, y - 20); break;
        case 7: poner(t, "q /A gs %d %d 150 60 re f Q\n", x, y); break;
        default: if (k + 1 < FORMAS) poner(t, "/F%d Do\n", k + 1 + (int)azar((uint32_t)(FORMAS - k - 1))); break;
        }
    }
}

static void pagina(pdf *p, uint32_t s, bool al_azar) {
    semilla = s;
    pdf_arbol(p, 1, 3, 1);
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R " RECURSOS " >>", ANCHO, ALTO, al_azar ? "Multiply" : "Normal");
    texto t = {0};
    poner(&t, "1 .9 .8 rg 0 0 %d 90 re f\n", ANCHO);
    for (int i = 0; i < (al_azar ? 3 + (int)azar(9) : FORMAS); i++) {
        const int g = al_azar ? (int)azar(6) : 0;
        if (g < 3) poner(&t, "/F%d Do\n", i % FORMAS);
        else if (g == 3) poner(&t, "q /%c gs /F%d Do Q\n", azar(3) ? 'A' : 'M', (int)azar(FORMAS));
        else if (g == 4) poner(&t, "q 1 0 0 1 %d.5 %d.25 cm /F%d Do Q\n", (int)azar(40), (int)azar(40), (int)azar(FORMAS));
        else dentro(&t, FORMAS);
    }
    pdf_contenido(p, t.b);
    free(t.b);
    for (int k = 0; k < FORMAS; k++) {
        texto f = {0};
        if (al_azar) dentro(&f, k);
        else poner(&f, "0 .%d .5 rg %d.3 %d.7 90 30 re f BT /T 20 Tf 1 0 0 1 %d 500 Tm (hoja) Tj ET\n", k + 1, 40 + 60 * k, 100 + 50 * k, 60 * k);
        pdf_flujo(p, f.b, strlen(f.b), "/Type /XObject /Subtype /Form /BBox [0 0 %d %d] %s " RECURSOS, ANCHO, ALTO,
                  al_azar && azar(3) == 0 ? "/Group << /S /Transparency >>" : "", al_azar ? "Multiply" : "Normal");
        free(f.b);
    }
    pdf_flujo(p, "\x10\x80\xF0\x40", 4, "/Type /XObject /Subtype /Image /Width 2 /Height 2 /BitsPerComponent 8 /ColorSpace /DeviceGray");
    pdf_objeto(p, "<< /ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 700 640] /Extend [true true] "
                  "/Function << /FunctionType 2 /Domain [0 1] /C0 [1 0 0] /C1 [0 0 1] /N 1 >> >>");
    pdf_objeto(p, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
    pdf_acabar(p);
}

/* 3500 x 3200 px: la superficie de la página, y la de cada formulario, son 171 MB. */
static void memoria(void) {
    const size_t n = (size_t)3500 * 3200 * 4;
    pdf p = {0};
    pagina(&p, 1, false);
    uint8_t *v = (uint8_t *)malloc(n);
    bp_doc *d = pdf_abrir(&p);
    if (v) {
        memset(v, 1, n);
        dibujar(d, 0, 350, 320, 4, v);
        const double antes = pico_mb();
        dibujar(d, 0, 3500, 3200, 4, v);
        const double mas = pico_mb() - antes;
        COMPROBAR(ANALIZADOR || mas < 100.0, "seis formularios del tamaño de la página: %.0f MB más", mas);
        int tinta = 0;
        for (size_t i = 0; i < n; i += 4) tinta += v[i] != 255;
        COMPROBAR(tinta > 100000, "solo %d píxeles pintados", tinta);
    }
    COMPROBAR(v != NULL, "sin memoria");
    bp_close(d);
    free(v);
    pdf_liberar(&p);
}

static void iguales(uint32_t s) {
    enum { L = 770, A = 704, N = L * A * 4 };
    static const int hilos[] = {1, 2, 4, 8, 4};
    pdf p = {0};
    pagina(&p, s, true);
    uint8_t *una = (uint8_t *)malloc(N), *otra = (uint8_t *)malloc(N);
    bp_doc *d = pdf_abrir(&p);
    for (int k = 0; k < 5 && una && otra; k++) {
        if (k < 4 && k > 0) { /* cada uno, sin nada guardado de los otros; el último repite */
            bp_close(d);
            d = pdf_abrir(&p);
        }
        dibujar(d, 0, L, A, hilos[k], k ? otra : una);
        COMPROBAR(k == 0 || memcmp(una, otra, N) == 0, "página %u: distinta con %d hilos%s", (unsigned)s, hilos[k], k == 4 ? ", al repetir" : "");
    }
    COMPROBAR(una && otra, "sin memoria");
    bp_close(d);
    free(una);
    free(otra);
    pdf_liberar(&p);
}

/* n formularios distintos del tamaño de la página, cada uno con algo que se pinta a mano (el sombreado); anidados: cada uno llama al
 * siguiente. A 2000 x 2000 px una superficie son 64 MB y, con hilos, el presupuesto, 256: como mucho, cinco, la de la página, y las que
 * abre K0 al anidar. */
static void escriben(int n, bool anidados, int hilos, double tope) {
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 500 500] /Contents 4 0 R /Resources 5 0 R >>");
    texto t = {0};
    poner(&t, "1 .9 .8 rg 0 0 500 90 re f\n");
    for (int i = 0; i < (anidados ? 1 : n); i++) poner(&t, "/F%d Do\n", i);
    pdf_contenido(&p, t.b);
    free(t.b);
    texto r = {0};
    poner(&r, "<< /Shading << /S 6 0 R >> /XObject <<");
    for (int i = 0; i < n; i++) poner(&r, " /F%d %d 0 R", i, 7 + i);
    poner(&r, " >> >>");
    pdf_objeto(&p, "%s", r.b);
    free(r.b);
    pdf_objeto(&p, "<< /ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 500 500] /Function << /FunctionType 2 /Domain [0 1] /C0 [1 0 0] /C1 [0 0 1] /N 1 >> >>");
    for (int i = 0; i < n; i++) {
        texto f = {0};
        poner(&f, "0 .%d .5 rg %d 20 30 460 re f q %d 10 40 480 re W n /S sh Q", 1 + i % 9, i % 460, (i * 37) % 450);
        if (anidados && i + 1 < n) poner(&f, " /F%d Do", i + 1);
        pdf_flujo(&p, f.b, strlen(f.b), "/Type /XObject /Subtype /Form /BBox [0 0 500 500] /Group << /S /Transparency /I true >> /Resources 5 0 R");
        free(f.b);
    }
    pdf_acabar(&p);
    enum { L = 2000 };
    const size_t b = (size_t)L * L * 4;
    uint8_t *v = (uint8_t *)malloc(b);
    bp_doc *d = pdf_abrir(&p);
    if (v) {
        memset(v, 1, b);
        const double antes = pico_mb();
        dibujar(d, 0, L, L, hilos, v);
        const double mas = pico_mb() - antes;
        printf("%d %s, %d hilos: %.0f MB más\n", n, anidados ? "anidados" : "seguidos", hilos, mas);
        COMPROBAR(ANALIZADOR || mas < tope, "%d %s que escriben, %d hilos: %.0f MB más", n, anidados ? "anidados" : "seguidos", hilos, mas);
    }
    COMPROBAR(v != NULL, "sin memoria");
    bp_close(d);
    free(v);
    pdf_liberar(&p);
}

int main(int c, char **q) {
    if (c > 3) { /* a mano: cuántos, 1 si anidados, hilos */
        escriben(atoi(q[1]), atoi(q[2]) != 0, atoi(q[3]), 1e9);
        return 0;
    }
    memoria();
    escriben(40, false, 4, 600.0);
    escriben(6, true, 4, 600.0);
    const size_t antes = bp_ld_copias_max;
    bp_ld_copias_max = (size_t)12 << 20; /* la de 770 x 704 son 8,3 MB */
    for (uint32_t s = 1; s <= 60; s++) iguales(s);
    bp_ld_copias_max = antes;
    for (uint32_t s = 61; s <= 90; s++) iguales(s);
    return resultado("formularios_pagina");
}
