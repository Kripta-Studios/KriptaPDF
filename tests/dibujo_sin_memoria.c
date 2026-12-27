/* SPDX-License-Identifier: AGPL-3.0-only */
/* Una página no se queda a medias sin decirlo cuando falta memoria para un plano (Kripta Studios): grupos, máscaras suaves, patrones,
 * sombreados, relleno y trazo juntos con opacidad, capas ocultas, recortes e imágenes giradas. Falla una reserva grande, o todas desde una, mientras se dibuja. Si bp_render_page da 0 y
 * bp_render_incomplete también, el dibujo es el de siempre (sin guardar una textura en 8 bits, a dos niveles como mucho). Con varios hilos,
 * una sola que falle no se nota: la página se repite con uno. Después, ya con memoria, el mismo documento la dibuja bien. Como en sin_memoria.c, solo con glibc y sin los analizadores. Sale con 0 si todo va bien. */
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define ANALIZADOR 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#define ANALIZADOR 1
#endif
#endif

#include "prueba.h"

#if defined(__GLIBC__) && !defined(ANALIZADOR)
#include <errno.h>

void *__libc_malloc(size_t n);
void *__libc_calloc(size_t a, size_t b);
void *__libc_realloc(void *p, size_t n);

enum { LADO = 150, GRANDE = LADO * LADO };

static int activo, cuenta, cual, seguidas;

static bool falla(size_t n) {
    if (n < GRANDE || !__atomic_load_n(&activo, __ATOMIC_RELAXED)) return false;
    const int i = __atomic_fetch_add(&cuenta, 1, __ATOMIC_RELAXED);
    if (i != cual && !(seguidas && i > cual)) return false;
    errno = ENOMEM;
    return true;
}

void *malloc(size_t n) { return falla(n) ? NULL : __libc_malloc(n); }
void *calloc(size_t a, size_t b) { return falla(b && a > SIZE_MAX / b ? SIZE_MAX : a * b) ? NULL : __libc_calloc(a, b); }
void *realloc(void *p, size_t n) { return falla(n) ? NULL : __libc_realloc(p, n); }

static const char *const PAGINAS[] = {
    "0.2 0.6 0.9 rg 0 0 100 60 re f /G Do /H Do", /* un grupo aislado y otro que no */
    "0.9 0.8 0.1 rg 0 0 100 50 re f /K Do",       /* knockout */
    "/M gs 1 0 0 rg 5 5 90 90 re f 0 0 1 RG 7 w 10 10 m 90 80 l S /F Do /N gs 0 g 0 0 9 9 re f", /* máscara suave */
    "q 20 15 60 70 re W n /M gs /G Do Q q 10 10 70 70 re W n /M gs /S sh Q",
    "/Pattern cs /P scn 10 10 80 80 re f /Pattern CS /P SCN 6 w 5 95 m 95 5 l S /M gs 0 0 60 60 re f",
    "/A gs 1 0 0 rg 0 0.4 0 RG 9 w 20 20 60 60 re B /S sh",
    "/OC /L BDC 1 0 0 rg 0 0 100 90 re f q 0 0 1 rg 9 9 50 50 re f Q EMC 0 0.5 0 rg 10 10 30 30 re f", /* una capa oculta */
    "q /OC /L BDC 1 0 0 rg 0 0 100 90 re f Q 0 0 1 rg 9 9 50 50 re f EMC 0 0.5 0 rg 10 10 30 30 re f", /* el Q cierra su q dentro */
    "10 10 m 90 20 l 60 90 l h W n 5 40 m 95 45 l 50 5 l h W n 1 0 0 rg 0 0 100 100 re f /S sh",
    "10 10 m 90 20 l 60 90 l h W n q 60 20 -20 60 25 10 cm /I Do Q",
    "q 60 20 -20 60 25 10 cm 0 0 1 1 re W n /I Do Q",
};
enum { N = sizeof(PAGINAS) / sizeof(PAGINAS[0]) };

static void formulario(pdf *p, const char *grupo, const char *contenido) {
    pdf_flujo(p, contenido, strlen(contenido), "/Type /XObject /Subtype /Form /BBox [0 0 100 100] %s /Resources 3 0 R", grupo);
}

static void hacer(pdf *p) {
    const int n0 = 14;
    texto k = {0};
    for (int i = 0; i < N; i++) poner(&k, " %d 0 R", n0 + 2 * i);
    pdf_objeto(p, "%s", "<< /Type /Catalog /Pages 2 0 R /OCProperties << /OCGs [12 0 R] /D << /OFF [12 0 R] >> >> >>");
    pdf_objeto(p, "<< /Type /Pages /Count %d /Kids [%s ] >>", N, k.b);
    free(k.b);
    pdf_objeto(p, "<< /Properties << /L 12 0 R >> /XObject << /G 4 0 R /H 5 0 R /K 6 0 R /F 7 0 R /I 13 0 R >> /Pattern << /P 9 0 R >> /Shading << /S 10 0 R >> "
                  "/ExtGState << /M << /SMask << /S /Luminosity /G 8 0 R >> >> /N << /SMask /None >> /A << /ca 0.5 /CA 0.5 >> /X << /BM /Multiply /ca 0.7 >> >> >>");
    static const char dentro[] = "/X gs 1 0 0 rg 10 10 60 60 re f 0 0.7 0.3 rg 40 30 55 60 re f";
    formulario(p, "/Group << /S /Transparency /I true >>", dentro);
    formulario(p, "/Group << /S /Transparency >>", dentro);
    formulario(p, "/Group << /S /Transparency /K true >>", dentro);
    formulario(p, "", "0 0.5 0 rg 20 0 30 100 re f 0 0 50 40 re f");
    formulario(p, "/Group << /S /Transparency /CS /DeviceGray >>", "1 g 0 0 100 100 re f 0.4 g 30 0 40 100 re f");
    static const char celda[] = "/X gs 0.8 0 0.8 rg 0 0 5 9 re f 0 0.6 1 rg 3 2 6 5 re f";
    pdf_flujo(p, celda, strlen(celda), "%s", "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 9 9] /XStep 10 /YStep 10 /Resources 3 0 R");
    pdf_objeto(p, "<< /ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 100 0] /Extend [true true] /Function 11 0 R >>");
    pdf_objeto(p, "<< /FunctionType 2 /Domain [0 1] /C0 [1 1 0] /C1 [0 0 1] /N 1 >>");
    pdf_objeto(p, "<< /Type /OCG /Name (oculta) >>");
    uint8_t rgb[40 * 40 * 3];
    for (int i = 0; i < (int)sizeof(rgb); i++) rgb[i] = (uint8_t)(i * 7 % 200);
    pdf_flujo(p, rgb, sizeof(rgb), "/Type /XObject /Subtype /Image /Width 40 /Height 40 /ColorSpace /DeviceRGB /BitsPerComponent 8");
    for (int i = 0; i < N; i++) {
        pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R /Resources 3 0 R >>", n0 + 2 * i + 1);
        pdf_contenido(p, PAGINAS[i]);
    }
    pdf_acabar(p);
}

static bool igual(const uint8_t *a, const uint8_t *b) {
    for (int i = 0; i < LADO * LADO * 4; i++) {
        if (abs(a[i] - b[i]) > 2) return false;
    }
    return true;
}

static int dibuja(bp_doc *d, int pagina, int hilos, uint8_t *px) {
    bp_render_opts o = {0};
    o.num_threads = hilos;
    return bp_render_page(d, pagina, LADO, LADO, &o, px);
}

int main(void) {
    static uint8_t bueno[LADO * LADO * 4], px[LADO * LADO * 4];
    pdf p = {0};
    hacer(&p);
    int casos = 0, errores = 0, dudosos = 0;
    for (int g = 0; g < N; g++) {
        bp_doc *d = pdf_abrir(&p);
        COMPROBAR(dibuja(d, g, 1, bueno) == 0, "con memoria, la página %d no se dibuja", g);
        bp_close(d);
        for (int hilos = 1; hilos <= 4; hilos += 3) {
            for (seguidas = 0; seguidas < 2; seguidas++) {
                for (cual = 0;; cual++) {
                    d = pdf_abrir(&p);
                    cuenta = 0;
                    memset(px, 7, sizeof(px));
                    __atomic_store_n(&activo, 1, __ATOMIC_RELAXED);
                    const int r = dibuja(d, g, hilos, px);
                    __atomic_store_n(&activo, 0, __ATOMIC_RELAXED);
                    const bool ya = cuenta <= cual;
                    casos++;
                    errores += r != 0;
                    const bool falto = bp_render_incomplete() != 0;
                    dudosos += r == 0 && falto;
                    COMPROBAR(falto || (r == 0 && igual(px, bueno)), "página %d, %d hilos, falla la reserva %d%s: da %d, no sale igual y no lo dice", g,
                              hilos, cual, seguidas ? " y las que siguen" : "", r);
                    COMPROBAR(!falto || hilos == 1 || seguidas, "página %d, %d hilos, falla solo la reserva %d: se nota", g, hilos, cual);
                    COMPROBAR(dibuja(d, g, hilos, px) == 0 && !bp_render_incomplete() && igual(px, bueno),
                              "página %d, %d hilos, falló la reserva %d%s: ya con memoria, no sale como siempre", g, hilos, cual,
                              seguidas ? " y las que siguen" : "");
                    bp_close(d);
                    if (ya) break;
                }
            }
        }
    }
    pdf_liberar(&p);
    printf("%d casos; %d dan error y %d avisan\n", casos, errores, dudosos);
    return resultado("dibujo_sin_memoria");
}
#else
int main(void) {
    puts("dibujo_sin_memoria: sin glibc o con un analizador no se prueba");
    return 0;
}
#endif
