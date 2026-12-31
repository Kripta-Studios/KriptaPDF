/* SPDX-License-Identifier: AGPL-3.0-only */
/* Sin memoria no se cae (Kripta Studios): la página se dibuja muchas veces y en cada una falla una reserva distinta, o todas desde
 * una. Lo que falte por dibujar no importa. Solo con glibc y sin los analizadores, que traen sus propias reservas. */
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define ANALIZADOR 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#define ANALIZADOR 1
#endif
#endif

#include "pares.h"

#if defined(__GLIBC__) && !defined(ANALIZADOR)
#include <errno.h>

void *__libc_malloc(size_t n);
void *__libc_calloc(size_t a, size_t b);
void *__libc_realloc(void *p, size_t n);

static int activo, cuenta, cual, seguidas;

static bool falla(size_t n) {
    if (!__atomic_load_n(&activo, __ATOMIC_RELAXED) || n < 64) return false;
    const int i = __atomic_fetch_add(&cuenta, 1, __ATOMIC_RELAXED);
    if (i != cual && !(seguidas && i > cual)) return false;
    errno = ENOMEM;
    return true;
}

void *malloc(size_t n) { return falla(n) ? NULL : __libc_malloc(n); }
void *calloc(size_t a, size_t b) { return falla(a * b) ? NULL : __libc_calloc(a, b); }
void *realloc(void *p, size_t n) { return falla(n) ? NULL : __libc_realloc(p, n); }

static bool acaba(void) { /* ¿ya no ha fallado ninguna? Un fallo temprano deja menos reservas que pedir: cuántas ha habido no dice cuántas quedan */
    __atomic_store_n(&activo, 0, __ATOMIC_RELAXED);
    return cuenta <= cual;
}

/* Todo lo que se le puede pedir a un documento, también abrirlo: nombres y cadenas de muchos largos, para que las reservas de la
 * arena caigan en cualquiera, y un árbol de páginas hondo, que obliga a hacer el índice. Lo que se queda guardado tras un fallo no
 * puede estar a medias: después, sin fallos, la página mide lo que tiene que medir. */
static int de_principio_a_fin(void) {
    enum { NIVELES = 24, IMAGENES = 260 };
    pdf p = {0};
    pdf_objeto(&p, "<< /Type /Catalog /Pages 4 0 R /Outlines 2 0 R >>");
    pdf_objeto(&p, "<< /First 3 0 R /Last 3 0 R /Count 1 >>");
    pdf_objeto(&p, "<< /Title (Uno) /Parent 2 0 R /Dest [%d 0 R /Fit] >>", 4 + NIVELES);
    for (int i = 0; i < NIVELES; i++)
        pdf_objeto(&p, "<< /Type /Pages /Count 1 /Kids [%d 0 R] /MediaBox [0 0 %d 40] /CropBox [0 0 %d 40] /Rotate %d /Resources << >> >>",
                   5 + i, 100 + i, 60 + i, i % 2 ? 90 : 0);
    pdf_objeto(&p, "<< /Type /Page /Parent %d 0 R /Contents %d 0 R /Annots [<< /Type /Annot /Subtype /Text /T (yo) /Contents <686F6C61>"
                   " /Rect [1 1 9 9] /C [1 0 0] >>] >>", 3 + NIVELES, 5 + NIVELES);
    texto c = {0};
    for (int i = 0; i < IMAGENES; i++)
        poner(&c, "q 9 0 0 9 %d %d cm BI /W 1 /H 1 /BPC 8 /CS %s /F /AHx /Sobra%0*d (%0*d) ID 0%d> EI Q\n", i % 20 * 3, i / 20 * 3,
              i % 3 ? "/G" : "[/I /RGB 1 <102030405060>]", 1 + i * 7 % 90, i, 1 + i * 11 % 70, i, i % 2);
    pdf_contenido(&p, c.b);
    pdf_acabar(&p);
    static uint8_t im[50 * 50 * 4];
    int hechas = 0;
    for (seguidas = 0; seguidas < 2; seguidas++) {
        for (cual = 0;; cual += seguidas ? 5 : 1) {
            char err[128];
            bp_render_opts opc = {0};
            opc.num_threads = 1;
            cuenta = 0;
            __atomic_store_n(&activo, 1, __ATOMIC_RELAXED);
            bp_doc *d = bp_open_memory((const uint8_t *)p.t.b, p.t.n, err, sizeof(err));
            if (d) {
                bp_page_box caja;
                bp_text_span *t = NULL;
                bp_search_hit *e = NULL;
                bp_outline_item *m = NULL;
                bp_annot *a = NULL;
                int n = 0;
                (void)bp_page_info(d, 0, &caja);
                (void)bp_render_page(d, 0, 50, 50, &opc, im);
                if (bp_get_outlines(d, &m, &n, 100) == 0) bp_free_outlines(m, n);
                if (bp_get_annotations(d, 0, &a, &n) == 0) bp_free_annotations(a, n);
                if (bp_extract_text(d, 0, &t, &n) == 0) bp_free_text_spans(t, n);
                if (bp_search_text(d, "a", &e, &n, 9) == 0) bp_free_search_hits(e);
            }
            const bool fin = acaba();
            if (d) {
                bp_page_box caja = {0};
                const int mal = bp_page_info(d, 0, &caja);
                COMPROBAR(!mal && caja.x1 == 83.0 && caja.y1 == 40.0 && caja.rotate == 90, "reserva %d%s sin memoria: la página queda en %g x %g a %d grados", cual,
                          seguidas ? " y siguientes" : "", caja.x1, caja.y1, caja.rotate);
                bp_close(d);
            }
            hechas++;
            if (fin) break;
        }
    }
    free(c.b);
    pdf_liberar(&p);
    return hechas;
}

/* Un árbol con una hoja y otro nodo en cada nivel, y uno ancho: falla una sola reserva al hacer el índice y después, con memoria,
 * cada página tiene que ser la suya. */
static int cada_pagina_en_su_sitio(int niveles, int hojas) {
    pdf p = {0};
    const int paso = hojas + 1, total = niveles * hojas;
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R >>");
    for (int i = 0; i < niveles; i++) {
        texto k = {0};
        const int yo = 2 + i * paso;
        for (int h = 0; h < hojas; h++) poner(&k, "%d 0 R ", yo + 1 + h);
        if (i + 1 < niveles) poner(&k, "%d 0 R", yo + paso);
        poner(&k, "] /Count %d /MediaBox [0 0 %d 50] /CropBox [0 0 %d 45] >>", total - i * hojas, 2000 + i, 1000 + i);
        pdf_objeto(&p, "<< /Type /Pages /Kids [%s", k.b);
        free(k.b);
        for (int h = 0; h < hojas; h++) pdf_objeto(&p, "<< /Type /Page /Parent %d 0 R /Rotate %d >>", yo, (i * hojas + h) % 4 * 90);
    }
    pdf_acabar(&p);
    int hechas = 0;
    for (cual = 0, seguidas = 0;; cual++) {
        char err[128];
        bp_page_box c;
        bp_doc *d = bp_open_memory((const uint8_t *)p.t.b, p.t.n, err, sizeof(err));
        if (!d) break;
        cuenta = 0;
        __atomic_store_n(&activo, 1, __ATOMIC_RELAXED);
        (void)bp_page_info(d, total - 1, &c);
        const bool fin = acaba();
        int mal = 0;
        for (int i = 0; i < total; i++) {
            memset(&c, 0, sizeof(c));
            mal += bp_page_info(d, i, &c) != 0 || c.x1 != 1000 + i / hojas || c.rotate != i % 4 * 90;
        }
        COMPROBAR(!mal, "%d niveles de %d hojas, reserva %d sin memoria: %d páginas de %d no son la suya", niveles, hojas, cual, mal, total);
        bp_close(d);
        hechas++;
        if (fin) break;
    }
    pdf_liberar(&p);
    return hechas;
}

/* Un JPEG de una tinta que sale dos veces en la página 1, y queda guardado, y una en la 2. Falle lo que falle en la 1, después la 2 sale
 * bien: ni leído como RGB ni a medias. */
static int jpeg_guardado(void) {
    static const char hex[] = /* liso, de 8 x 8 y una componente (jpeg_espacios.c) */
        "FFD8FFDB0043000101010101010101010101010101010101010101010101010101010101010101010101010101010101010101010101"
        "0101010101010101010101010101010101FFC0000B080008000801011100FFC4001400010000000000000000000000000000000AFFC4"
        "0014100100000000000000000000000000000000FFDA0008010100003F00480FFFD9";
    static uint8_t bien[60 * 60 * 4], im[60 * 60 * 4];
    uint8_t jpg[1024];
    const size_t nj = de_hex(hex, jpg, sizeof(jpg));
    pdf p = {0};
    pdf_arbol(&p, 2, 4, 2);
    pdf_flujo(&p, jpg, nj, "/Type /XObject /Subtype /Image /Width 8 /Height 8 /BitsPerComponent 8 /Filter /DCTDecode"
              " /ColorSpace [/Separation /Tinta /DeviceRGB << /FunctionType 2 /Domain [0 1] /C0 [1 1 1] /C1 [0 0.3 0.7] /N 1 >>]");
    for (int i = 0; i < 2; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 60 60] /Contents %d 0 R /Resources << /XObject << /I 3 0 R >> >> >>", 5 + 2 * i);
        pdf_contenido(&p, i ? "q 50 0 0 50 5 5 cm /I Do Q" : "q 20 0 0 20 5 5 cm /I Do Q q 20 0 0 20 30 30 cm /I Do Q");
    }
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 1, 60, 60, 1, bien);
    bp_close(d);
    int hechas = 0;
    seguidas = 0;
    for (cual = 0;; cual++) {
        d = pdf_abrir(&p);
        bp_render_opts opc = {0};
        opc.num_threads = 1;
        cuenta = 0;
        __atomic_store_n(&activo, 1, __ATOMIC_RELAXED);
        (void)bp_render_page(d, 0, 60, 60, &opc, im);
        const bool fin = acaba();
        dibujar(d, 1, 60, 60, 1, im);
        COMPROBAR(memcmp(im, bien, sizeof(im)) == 0, "reserva %d sin memoria: el JPEG guardado queda mal para la página 2", cual);
        bp_close(d);
        hechas++;
        if (fin) break;
    }
    pdf_liberar(&p);
    return hechas;
}

/* Buscar cuando falla una sola reserva: da error, o falta el texto de una página como mucho. */
static int buscar(void) {
    enum { PAGINAS = 4, VECES = 12 };
    pdf p = {0};
    pdf_arbol(&p, PAGINAS, 3, 2);
    for (int i = 0; i < PAGINAS; i++) {
        texto c = {0};
        for (int k = 0; k < VECES; k++) poner(&c, "BT /F 9 Tf 9 %d Td (Hola) Tj ET\n", 9 + 10 * k);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 99 200] /Contents %d 0 R /Resources << /Font << /F %d 0 R >> >> >>", 4 + 2 * i, 3 + 2 * PAGINAS);
        pdf_contenido(&p, c.b);
        free(c.b);
    }
    pdf_objeto(&p, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
    pdf_acabar(&p);
    int hechas = 0;
    seguidas = 0;
    for (cual = 0;; cual++) {
        bp_doc *d = pdf_abrir(&p);
        bp_search_hit *e = NULL;
        int n = 0;
        cuenta = 0;
        __atomic_store_n(&activo, 1, __ATOMIC_RELAXED);
        const int r = bp_search_text(d, "hola", &e, &n, 99);
        const bool fin = acaba();
        COMPROBAR(r ? !e && n == 0 : n >= (PAGINAS - 1) * VECES, "buscar con la reserva %d sin memoria: %d, con %d de %d", cual, r, n, PAGINAS * VECES);
        if (fin) COMPROBAR(!r && n == PAGINAS * VECES, "buscar sin fallos: %d, con %d", r, n);
        bp_free_search_hits(e);
        bp_close(d);
        hechas++;
        if (fin) break;
    }
    pdf_liberar(&p);
    return hechas;
}

int main(void) {
    /* Recortes y rellenos seguidos, que van en un lote; nombres, cadenas y listas. */
    texto c = {0};
    poner(&c, "[3 2] 0 d 5 5 m 90 9 l S /Uno gs BT /F 12 Tf 20 20 Td [(ho) -30 (la) 20 (x)] TJ ET q\n");
    for (int i = 0; i < 60; i++) {
        const int x = i * 37 % 50, y = i * 53 % 50;
        poner(&c, "%d %d m %d %d l %d %d l h W n 0.%d 0 .4 rg %d %d 70 70 re f\n", x - 60, y - 60, x + 90, y, x, y + 95, i % 10, x - 20, y - 20);
        poner(&c, "%d %d m %d %d l %d %d l h f\n", x, y, x + 30, y + 3, x + 9, y + 40);
        if (i % 6 == 5) poner(&c, "Q q\n");
    }
    poner(&c, "Q");
    const par p = {"", c.b, c.b, 100, 0};
    pdf doc = pares_pdf("/Font << /F << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> >> /ExtGState << /Uno << /ca .9 >> >>", NULL, 0, &p, 1);
    static uint8_t im[100 * 100 * 4];
    int hechas = 0;
    for (int hilos = 1; hilos <= 4; hilos += 3) {
        for (seguidas = 0; seguidas < 2; seguidas++) {
            for (cual = 0;; cual += seguidas ? 5 : 1) {
                bp_doc *d = pdf_abrir(&doc);
                bp_render_opts opc = {0};
                opc.num_threads = hilos;
                cuenta = 0;
                __atomic_store_n(&activo, 1, __ATOMIC_RELAXED);
                (void)bp_render_page(d, 0, 100, 100, &opc, im);
                const bool fin = acaba();
                bp_close(d);
                hechas++;
                if (fin) break;
            }
        }
    }
    printf("sin_memoria: %d dibujos\n", hechas);
    COMPROBAR(hechas > 100, "solo %d dibujos", hechas);
    const int enteras = de_principio_a_fin();
    printf("sin_memoria: %d veces de principio a fin\n", enteras);
    COMPROBAR(enteras > 100, "solo %d veces", enteras);
    const int arboles = cada_pagina_en_su_sitio(24, 1) + cada_pagina_en_su_sitio(24, 3) + cada_pagina_en_su_sitio(2, 90);
    printf("sin_memoria: %d índices de páginas\n", arboles);
    COMPROBAR(arboles > 20, "solo %d índices", arboles);
    const int imagenes = jpeg_guardado();
    printf("sin_memoria: %d veces el JPEG guardado\n", imagenes);
    COMPROBAR(imagenes > 10, "solo %d veces", imagenes);
    const int busquedas = buscar();
    printf("sin_memoria: %d búsquedas\n", busquedas);
    COMPROBAR(busquedas > 10, "solo %d búsquedas", busquedas);
    free(c.b);
    pdf_liberar(&doc);
    return fallos != 0;
}
#else
int main(void) {
    printf("sin_memoria: no se puede probar aquí\n");
    return 0;
}
#endif
