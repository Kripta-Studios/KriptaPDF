/* SPDX-License-Identifier: AGPL-3.0-only */
/* Lo que deja en cada píxel del borde un recorte con curvas (Kripta Studios; bp_rs_buscar y bp_rs_acabar). Con unos pocos se busca en sus
 * listas, sin un mapa del tamaño de la página: con glibc se cuenta la memoria que pide. Y piezas contiguas con un borde curvo común,
 * pocas, muchas (hace falta el mapa), repetidas y dentro de un formulario, dan lo mismo con 1, 2, 4 y 8 hilos y al repetir. */
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define ANALIZADOR 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#define ANALIZADOR 1
#endif
#endif

#include "prueba.h"

static size_t pedido;
#if defined(__GLIBC__) && !defined(ANALIZADOR)
#define MIDE 1
void *__libc_calloc(size_t a, size_t b);
void *calloc(size_t a, size_t b) {
    __atomic_add_fetch(&pedido, a * b, __ATOMIC_RELAXED);
    return __libc_calloc(a, b);
}
#else
#define MIDE 0
#endif

enum { LADO = 1200, PAGINAS = 5 };
static const char *const pagina[PAGINAS] = {"sin recorte", "un recorte", "ocho piezas", "treinta piezas", "piezas repetidas en un formulario"};

/* Piezas contiguas entre x = 40 y 560: cada una recorta con el borde de la de al lado, y dentro van una foto y un velo. */
static void piezas(texto *t, int n) {
    for (int i = 0; i < n; i++) {
        const double a = 40.3 + 520.0 * i / n, b = 40.3 + 520.0 * (i + 1) / n, d = 90.0 / n;
        poner(t, "q %.3f 30 m %.3f 200 %.3f 400 %.3f 570 c %.3f 570 l %.3f 400 %.3f 200 %.3f 30 c h W n "
                 "q %.3f 0 0 560 %.3f 20 cm /I Do Q /V gs .1 .%d .7 rg %.3f 20 %.3f 560 re f Q\n",
              a, a + d, a - d, a, b, b - d, b + d, b, b - a + 20.0, a - 10.0, i % 10, a - 10.0, b - a + 20.0);
    }
}

int main(void) {
    static uint8_t una[LADO * LADO * 4], otra[LADO * LADO * 4];
    const char *rec = "/Resources << /XObject << /I 13 0 R /F 14 0 R >> /ExtGState << /V << /ca .15 >> >> >>";
    pdf p = {0};
    pdf_arbol(&p, PAGINAS, 3, 1);
    for (int i = 0; i < PAGINAS; i++) pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 600 600] /Contents %d 0 R %s >>", 8 + i, rec);
    for (int i = 0; i < PAGINAS; i++) {
        texto t = {0};
        poner(&t, ".9 .8 .3 rg 100 100 300 380 re f\n");
        if (i == 0) poner(&t, "q 540 0 0 560 30 20 cm /I Do Q /V gs .1 .2 .7 rg 30 20 540 560 re f\n");
        else if (i < 4) piezas(&t, i == 1 ? 1 : i == 2 ? 8 : 30);
        else poner(&t, "/F Do .2 .6 .3 rg 200 0 60 600 re f /F Do\n");
        pdf_contenido(&p, t.b);
        free(t.b);
    }
    uint8_t foto[40 * 30 * 3];
    for (size_t i = 0; i < sizeof(foto); i++) foto[i] = (uint8_t)(i * 37u + i / 120u * 11u);
    pdf_flujo(&p, (const char *)foto, sizeof(foto), "%s", "/Type /XObject /Subtype /Image /Width 40 /Height 30 /BitsPerComponent 8 /ColorSpace /DeviceRGB");
    texto t = {0};
    piezas(&t, 5);
    pdf_flujo(&p, t.b, t.n, "/Type /XObject /Subtype /Form /BBox [0 0 600 600] %s", rec);
    free(t.b);
    pdf_acabar(&p);
    size_t pide[PAGINAS];
    for (int i = 0; i < PAGINAS; i++) {
        bp_doc *d = pdf_abrir(&p);
        const size_t antes = pedido;
        dibujar(d, i, LADO, LADO, 1, una);
        pide[i] = pedido - antes;
        for (int v = 0; v < 2; v++) {
            for (int h = 1; h <= 8; h *= 2) {
                dibujar(d, i, LADO, LADO, h, otra);
                COMPROBAR(memcmp(una, otra, sizeof(una)) == 0, "%s: distinta con %d hilos", pagina[i], h);
            }
        }
        if (getenv("PRUEBA_VER")) printf("%s: %zu KB\n", pagina[i], pide[i] >> 10);
        bp_close(d);
    }
    /* la cobertura y la máscara, un byte por píxel cada una; el mapa serían cuatro más */
    COMPROBAR(!MIDE || pide[1] < pide[0] + (size_t)4 * LADO * LADO, "un recorte con curvas pide %zu KB; sin él, %zu", pide[1] >> 10, pide[0] >> 10);
    pdf_liberar(&p);
    return resultado("recorte_tandas");
}
