/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba del texto dentro de un recorte que ya tiene máscara (Kripta Studios; src/dibujo/kripta_lienzo.inc, bp_ld_texto). Una imagen vacía el
 * lienzo diferido y deja hecha la máscara del recorte de página; las cadenas de detrás, en ese mismo recorte, tienen que ir otra vez a
 * la lista y no pintarse una a una. La máscara se suelta con Q, la cambia otro W, y dentro de contenido marcado la cambia y la quita
 * EMC: lo guardado se pinta antes. Al azar, los mismos bytes con 1 hilo, que no usa el lienzo, y con 2, 4 y 8. La idea de contar los
 * rellenos sueltos es de tests/texto_reabre.c. */
#include "bp_internal.h"

static long sueltas;
static void contar_relleno(const bp_path *path, bp_mat ctm, bool even_odd, float r, float g, float b, float a, bp_blend_mode bm,
                           const uint8_t *clip_mask, bp_surface *surf, int num_threads) {
    if (path->pt_len > 20) __atomic_fetch_add(&sueltas, 1, __ATOMIC_RELAXED);
    bp_rast_fill_path(path, ctm, even_odd, r, g, b, a, bm, clip_mask, surf, num_threads);
}
#define bp_rast_fill_path contar_relleno
#include "../../src/contenido/bp_render.c"
#undef bp_rast_fill_path
#include "prueba.h"

enum { ANCHO = 800, ALTO = 760, CADENAS = 400, AZAR = 60 };

static uint32_t semilla = 26122026u;
static uint32_t azar(uint32_t n) {
    semilla = semilla * 1664525u + 1013904223u;
    return (semilla >> 8) % n;
}

static void con_hilos(const char *contenido, int hilos, uint8_t *px) {
    pdf p = {0};
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R /OCProperties << /OCGs [6 0 R 7 0 R] /D << /ON [6 0 R] /OFF [7 0 R] >> >> >>");
    pdf_objeto(&p, "<< /Type /Pages /Count 1 /Kids [3 0 R] >>");
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /Font << /T 5 0 R >> "
                   "/XObject << /I 8 0 R /F 9 0 R >> /Properties << /V 6 0 R /O 7 0 R >> /ExtGState << /A << /ca .5 >> /B << /ca 1 >> >> >> >>",
               ANCHO, ALTO);
    pdf_contenido(&p, contenido);
    pdf_objeto(&p, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
    pdf_objeto(&p, "<< /Type /OCG /Name (V) >>");
    pdf_objeto(&p, "<< /Type /OCG /Name (O) >>");
    pdf_flujo(&p, "\x10\x80\xF0\x40\xC0\x20", 6, "/Type /XObject /Subtype /Image /Width 3 /Height 2 /BitsPerComponent 8 /ColorSpace /DeviceGray");
    const char *g = "0 .4 .9 rg 10.5 10.5 100 40 re f 20 20 30 60 re W n BT /T 20 Tf 5 35 Td (Forma) Tj ET";
    pdf_flujo(&p, g, strlen(g), "/Type /XObject /Subtype /Form /BBox [0 0 150 120] /Resources << /Font << /T 5 0 R >> >>");
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    if (!d) exit(2);
    dibujar(d, 0, ANCHO, ALTO, hilos, px);
    bp_close(d);
    pdf_liberar(&p);
}

static const char *const recortes[] = {"30.4 20.6 740.3 700.8 re W n", "30 20 m 400 -60 770 100 760 700 c 300 760 l h W* n",
                                       "20 20 300 700 re 340.5 30.5 440 690 re W n"};
static void cadena(texto *t, double x, double y) { poner(t, "BT /T 9 Tf %.2f %.2f Td (Cadena %d) Tj ET\n", x, y, (int)azar(1000)); }

int main(void) {
    const size_t n = (size_t)ANCHO * ALTO * 4u;
    uint8_t *uno = (uint8_t *)malloc(n), *otro = (uint8_t *)malloc(n);
    if (!uno || !otro) return 2;
    for (int k = 0; k < 3; k++) {
        texto t = {0};
        poner(&t, "q %s q 60 0 0 60 400 400 cm /I Do Q\n", recortes[k]);
        for (int i = 0; i < CADENAS; i++) {
            poner(&t, "q 1 0 0 1 0 0 cm "); /* los niveles de dentro comparten la máscara */
            cadena(&t, 5 + 78 * (i % 10), 720 - 17 * (i / 10));
            poner(&t, "Q ");
        }
        poner(&t, "Q ");
        cadena(&t, 5, 5);
        con_hilos(t.b, 1, uno);
        sueltas = 0;
        con_hilos(t.b, 8, otro);
        COMPROBAR(memcmp(uno, otro, n) == 0, "recorte %d: 8 hilos no dan lo mismo", k);
        COMPROBAR(sueltas < CADENAS / 20, "recorte %d: %ld de %d cadenas pintadas una a una", k, sueltas, CADENAS);
        free(t.b);
    }
    for (int k = 0; k < AZAR; k++) {
        texto t = {0};
        int q = 0, mc = 0;
        for (int i = 0; i < 200; i++) {
            const double x = azar(ANCHO * 4) / 4.0 - 20, y = azar(ALTO * 4) / 4.0 - 10;
            switch (azar(20)) {
            case 0: case 1: poner(&t, "q %s\n", recortes[azar(3)]); q++; break;
            case 2: poner(&t, "%.2f %.2f 300.3 200.6 re W n\n", x, y); break;
            case 3: poner(&t, "q\n"); q++; break;
            case 4: case 5: case 6: if (q > 0) { poner(&t, "Q\n"); q--; } break;
            case 7: poner(&t, "q 40 0 0 40 %.2f %.2f cm /I Do Q\n", x, y); break;
            case 8: poner(&t, "/OC /%c BDC\n", "VO"[azar(2)]); mc++; break;
            case 9: case 10: if (mc > 0) { poner(&t, "EMC\n"); mc--; } break;
            case 11: poner(&t, ".%d .2 .7 rg %.2f %.2f %.2f 40 re f\n", (int)azar(10), x, y, 10.3 + azar(90)); break;
            case 12: poner(&t, "1.5 w %.2f %.2f m %.2f %.2f l S\n", x, y, x + azar(200), y + azar(60)); break;
            case 13: poner(&t, "BT %d Tr /T 60 Tf %.2f %.2f Td (Zz) Tj ET 0 Tr\n", (int)azar(8), x, y); break;
            case 14: poner(&t, "/%c gs\n", "AB"[azar(2)]); break;
            case 15: poner(&t, "q 1 0 0 1 %.2f %.2f cm /F Do Q\n", x, y); break;
            default: for (int j = 0; j < 10; j++) cadena(&t, x, y + 11 * j); break;
            }
        }
        con_hilos(t.b, 1, uno);
        for (int h = 2; h <= 8; h *= 2) {
            con_hilos(t.b, h, otro);
            COMPROBAR(memcmp(uno, otro, n) == 0, "página %d: %d hilos no dan lo mismo que 1", k, h);
        }
        free(t.b);
    }
    free(uno);
    free(otro);
    return resultado("texto_mascara");
}
