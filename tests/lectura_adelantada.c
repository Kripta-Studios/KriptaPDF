/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los contenidos largos que otro hilo lee por adelantado (kripta_lectura_adelantada.inc): salen como leídos de uno en uno, con
 * cualquier número de hilos, enteros y por trozos (BP_SITIO_A_TROZOS). Son órdenes de números con todo lo que corta una tirada, o engaña a
 * quien empieza a leer por en medio, cada vez en otro byte: imágenes en línea, cadenas, comentarios y nombres con órdenes dentro, listas,
 * números raros, más operandos de los que caben, y uno más largo que lo que se guarda de un trozo a otro. Y se comprueba que se usa. */
#include <zlib.h>

#include "prueba.h"
#include "bp_internal.h"

enum { LADO = 160, PAGINAS = 6 };

static uint32_t semilla = 20261230u;
static double azar(double a, double b) {
    semilla = semilla * 1664525u + 1013904223u;
    return a + (b - a) * (double)(semilla >> 8) / 16777216.0;
}

static void trampa(texto *t, int i) {
    switch (i) {
    case 0: poner(t, "q 20 0 0 20 %d %d cm BI /W 8 /H 2 /BPC 8 /CS /G ID 1 0 0 rg 0 0 9 E EI Q\n", (int)azar(0, 140), (int)azar(0, 140)); break;
    case 1: poner(t, "/X << /A (\\) 0 0 200 200 re f 1 1 m ( 5 5 l ) 6 6 l S) /B [1 0 0 rg] >> BDC\n EMC\n"); break;
    case 2: poner(t, "%% 0 0 1 rg 0 0 200 200 re f 1 2 m 3 4 l S\r"); break;
    case 3: poner(t, "[3 2] 0 d 5 w 10 %d m 150 %d l S [] 0 d 1 w\n", (int)azar(0, 160), (int)azar(0, 160)); break;
    case 4: poner(t, "+.5 -.25 0.50000000000000000000001 rg 1234567890.12345678 --3 m 1.2.3 4 l n 1e2 5 m 5 . l n\n"); break;
    case 5: for (int k = 0; k < 70; k++) poner(t, "%d ", k); poner(t, "re f\n"); break;
    case 6: poner(t, "7 7 /Nada gs 3 4 m 9 9 true l null 5 5 l S /DeviceRGB cs .2 .7 .1 sc\n"); break;
    case 7: poner(t, "BT 10 0 0 10 5 5 Tm (1 0 0 rg) Tj ET BT <30313233> Tj 1 0 0 rg ET\n"); break;
    case 8: poner(t, "q 1 0 0 1 3.1415926535897932 3 cm 0.9 0 0 .9 1.0000000000000001 1 cm 10 10 30 30 re W n 0 1 1 rg 0 0 99 99 re f Q\n"); break;
    case 9: poner(t, "10 10 m 20 20 30 5 40 40 c 60 10 70 70 v 80 80 90 10 y h B* 5 5 m 3 l 9 S\n"); break;
    case 10: poner(t, "\n\n\n   \t  \f 1 0 0 RG%%nada\n0 0 m 160 %d l S\n", (int)azar(0, 160)); break;
    case 11: poner(t, "q 1 w Q BI 1 1 m 2 2 l 0 0 1 rg 0 0 160 160 re f ID 1 0 0 rg 0 0 9 EI\n"); break; /* BI no acaba en su operador */
    default: poner(t, "q Q q 2 w 1 J 1 j 4 M .3 i Q\n"); break;
    }
}

/* La página i: bytes de contenido, con una trampa cada tantas figuras; con largo, hacia la mitad, una cadena y una imagen en línea de más de un trozo. */
static texto contenido(size_t bytes, int cada, bool largo) {
    texto t = {0};
    for (int n = 0; t.n < bytes; n++) {
        poner(&t, "%.1f %.1f %.1f rg %.1f %.1f m", azar(0, 1), azar(0, 1), azar(0, 1), azar(0, 160), azar(0, 160));
        for (int j = 0; j < 3; j++) poner(&t, " %.1f %.1f %.1f %.1f %.1f %.1f c", azar(0, 160), azar(0, 160), azar(0, 160), azar(0, 160), azar(0, 160), azar(0, 160));
        poner(&t, n % 3 ? " f\n" : " h\nS\n");
        if (azar(0, cada) < 1.0) trampa(&t, (int)azar(0, 13));
        if (largo && t.n > bytes / 2) {
            largo = false;
            poner(&t, "/X << /A (");
            for (int k = 0; k < 20000; k++) poner(&t, "1 %d m 5 5 l S ", k % 100);
            poner(&t, ") >> BDC EMC\nq 60 0 0 60 50 50 cm BI /W 600 /H 500 /BPC 8 /CS /G ID ");
            hacer_sitio(&t, 300000);
            for (int k = 0; k < 300000; k++) t.b[t.n++] = (char)(65 + k / 7 % 20);
            poner(&t, " EI Q\n");
        }
    }
    return t;
}

int main(void) {
    static const struct { int kb, cada; bool largo; } que[PAGINAS] = {{70, 12, false}, {200, 40, false}, {900, 25, false}, {1000, 8, true}, {1200, 60, false}, {80, 1, false}};
    pdf p = {0};
    texto k = {0};
    /* cada una, dos veces: comprimida, que se lee entera, y sin comprimir, que si pasa de 512 KB va por trozos */
    for (int i = 0; i < 2 * PAGINAS; i++) poner(&k, " %d 0 R", 3 + 2 * i);
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&p, "<< /Type /Pages /Count %d /Kids [%s ] >>", 2 * PAGINAS, k.b);
    for (int i = 0; i < PAGINAS; i++) {
        texto t = contenido((size_t)que[i].kb * 1000u, que[i].cada, que[i].largo);
        uLongf m = compressBound((uLong)t.n);
        Bytef *z = (Bytef *)malloc(m);
        if (!z || compress2(z, &m, (const Bytef *)t.b, (uLong)t.n, 9) != Z_OK) exit(2);
        COMPROBAR(m < 512u * 1024u, "la página %d no iría entera: %lu bytes", i + 1, (unsigned long)m);
        for (int v = 0; v < 2; v++) {
            pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 160 160] /Contents %d 0 R /Resources << >> >>", p.n + 2);
            if (v == 0) pdf_flujo(&p, (const char *)z, m, "/Filter /FlateDecode");
            else pdf_flujo(&p, t.b, t.n, "%s", "");
        }
        free(z);
        free(t.b);
    }
    pdf_acabar(&p);
    free(k.b);
    static uint8_t bien[PAGINAS][LADO * LADO * 4], px[LADO * LADO * 4];
    static const int hilos[] = {1, 2, 4, 8};
    for (int h = 0; h < 4; h++) {
        bp_doc *d = pdf_abrir(&p);
        for (int v = 0; v < 2 * PAGINAS; v++) {
            const int i = v / 2;
            const bool ref = h == 0 && v % 2 == 0, trozos = v % 2 == 1 && que[i].kb > 600;
            const uint64_t antes = d->leidas_antes;
            dibujar(d, v, LADO, LADO, hilos[h], ref ? bien[i] : px);
            COMPROBAR(ref || memcmp(px, bien[i], sizeof(px)) == 0, "página %d distinta con %d hilos%s", i + 1, hilos[h], trozos ? ", por trozos" : "");
            const uint64_t usadas = d->leidas_antes - antes;
            COMPROBAR(!ref || usadas == 0, "página %d: con un hilo no se adelanta nada", i + 1);
            if (que[i].cada >= 25 && (hilos[h] > 1 || trozos))
                COMPROBAR(usadas > (uint64_t)que[i].kb * 10u, "página %d con %d hilos%s: solo %llu órdenes leídas antes", i + 1, hilos[h],
                          trozos ? ", por trozos" : "", (unsigned long long)usadas);
        }
        bp_close(d);
    }
    for (int i = 0; i < PAGINAS; i++) { /* una página sin nada pintado no probaría nada */
        int pintados = 0;
        for (size_t j = 0; j < sizeof(px); j += 4) pintados += bien[i][j] != 255;
        COMPROBAR(pintados > LADO * LADO / 4, "la página %d solo pinta %d píxeles", i + 1, pintados);
    }
    pdf_liberar(&p);
    return resultado("lectura_adelantada");
}
