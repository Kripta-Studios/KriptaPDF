/* SPDX-License-Identifier: AGPL-3.0-only */
/* Un perfil ICC que no se puede leer por falta de memoria no se recuerda como uno que no vale (Kripta Studios): la primera página falla
 * en una reserva distinta cada vez, y la segunda, ya con memoria, tiene que salir como en un documento que no ha fallado. Con dos
 * perfiles de tablas, de tres y de cuatro componentes, uno en hexadecimal, en un relleno y en una imagen. */
#include "prueba.h"
#include "falla_memoria.h"

#if FALLA_MEMORIA
enum { LADO = 60 };

static void be(texto *t, uint32_t v, int n) {
    for (int i = n - 1; i >= 0; i--) {
        const char b = (char)(uint8_t)(v >> (8 * i));
        anadir(t, &b, 1);
    }
}

/* lut16 a Lab, de n componentes: curvas rectas y dos nodos por lado, con colores que no son los del dispositivo. */
static texto perfil(int n) {
    const int nodos = 1 << n, largo = 52 + 4 * n + 6 * nodos + 12;
    texto p = {0};
    be(&p, (uint32_t)(144 + largo), 4);
    be(&p, 0, 4);
    be(&p, 0x02000000u, 4);
    anadir(&p, n == 3 ? "scnrRGB Lab " : "prtrCMYKLab ", 12);
    while (p.n < 36) be(&p, 0, 1);
    anadir(&p, "acsp", 4);
    while (p.n < 128) be(&p, 0, 1);
    be(&p, 1, 4);
    anadir(&p, "A2B0", 4);
    be(&p, 144, 4);
    be(&p, (uint32_t)largo, 4);
    anadir(&p, "mft2", 4);
    be(&p, 0, 4);
    be(&p, (uint32_t)n << 24 | 0x030200u, 4);
    for (int i = 0; i < 9; i++) be(&p, i % 4 == 0 ? 65536u : 0u, 4);
    be(&p, 0x00020002u, 4);
    for (int i = 0; i < n; i++) be(&p, 0xFFFFu, 4);
    for (int i = 0; i < nodos; i++) {
        be(&p, 0x3000u + 0xB000u * (uint32_t)i / (uint32_t)nodos, 2);
        be(&p, 0x6000u + 0x1000u * (uint32_t)(i % 5), 2);
        be(&p, 0x5800u + 0x1000u * (uint32_t)(i % 6), 2);
    }
    for (int i = 0; i < 3; i++) be(&p, 0xFFFFu, 4);
    return p;
}

static bp_doc *documento(pdf *p) {
    pdf_arbol(p, 2, 3, 2);
    for (int i = 0; i < 2; i++) {
        pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << /ColorSpace << /A [/ICCBased 7 0 R]"
                   " /B [/ICCBased 8 0 R] >> /XObject << /I 9 0 R >> >> >>", LADO, LADO, 4 + 2 * i);
        pdf_contenido(p, "/A cs .2 .7 .4 scn 3 3 20 50 re f /B cs .1 .8 .3 .2 scn 30 3 20 20 re f 20 0 0 20 30 30 cm /I Do");
    }
    texto t = perfil(3), h = {0};
    pdf_flujo(p, t.b, t.n, "%s", " /N 3");
    free(t.b);
    t = perfil(4);
    for (size_t i = 0; i < t.n; i++) poner(&h, "%02x", (unsigned)(uint8_t)t.b[i]);
    anadir(&h, ">", 1);
    pdf_flujo(p, h.b, h.n, "%s", " /N 4 /Filter /ASCIIHexDecode");
    free(t.b);
    free(h.b);
    char im[16 * 16 * 4];
    for (int i = 0; i < 16 * 16 * 4; i++) im[i] = (char)(uint8_t)(i * 37 % 251);
    pdf_flujo(p, im, sizeof(im), "%s", " /Type /XObject /Subtype /Image /Width 16 /Height 16 /BitsPerComponent 8 /ColorSpace [/ICCBased 8 0 R]");
    pdf_acabar(p);
    return pdf_abrir(p);
}

int main(void) {
    static uint8_t buena[LADO * LADO * 4], im[LADO * LADO * 4];
    pdf p = {0};
    bp_doc *d = documento(&p);
    dibujar(d, 1, LADO, LADO, 1, buena);
    bp_close(d);
    const uint8_t *a = buena + 4 * (30 * LADO + 10); /* sin el perfil, sería (51, 178, 102) */
    COMPROBAR(abs(a[0] - 51) + abs(a[1] - 178) + abs(a[2] - 102) > 60, "el relleno no lleva su perfil: %d %d %d", a[0], a[1], a[2]);
    int hechas = 0, mal = 0;
    for (cual = cuenta = 0; cuenta >= cual; cual++) { /* hasta que esa petición ya no se hace */
        d = pdf_abrir(&p);
        bp_render_opts opc = {0};
        opc.num_threads = 1;
        cuenta = 0;
        activo = 1;
        (void)bp_render_page(d, 0, LADO, LADO, &opc, im);
        activo = 0;
        const int pedidas = cuenta;
        dibujar(d, 1, LADO, LADO, 1, im);
        bp_close(d);
        hechas++;
        if (memcmp(im, buena, sizeof(im)) != 0 && mal++ < 12) printf("  falla la reserva %d de %d y la segunda página cambia\n", cual, pedidas);
    }
    pdf_liberar(&p);
    COMPROBAR(hechas > 20 && !mal, "%d fallos de memoria: %d con otra segunda página", hechas, mal);
    return resultado("perfil_sin_memoria");
}
#else
int main(void) {
    printf("perfil_sin_memoria: no se puede probar aquí\n");
    return 0;
}
#endif
