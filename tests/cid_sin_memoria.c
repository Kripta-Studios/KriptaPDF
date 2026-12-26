/* SPDX-License-Identifier: AGPL-3.0-only */
/* Lo que las fuentes de un documento comparten (la tabla de CID a Unicode de una colección de Adobe, las caras sustitutas) se guarda
 * (Kripta Studios): si falta memoria mientras se hace, la fuente de esa página puede quedarse sin letras, pero la siguiente que lo use
 * tiene que salir entera. La primera página falla en una reserva distinta cada vez y la segunda, ya con memoria, se compara con la de un
 * documento que no ha fallado; también la primera, dibujada otra vez. Las dos páginas no comparten letras.
 * Solo con glibc y sin los analizadores, que traen sus propias reservas. */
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

static int activo, cuenta, cual;

static bool falla(size_t n) {
    if (!__atomic_load_n(&activo, __ATOMIC_RELAXED) || n < 64) return false;
    if (__atomic_fetch_add(&cuenta, 1, __ATOMIC_RELAXED) != cual) return false;
    errno = ENOMEM;
    return true;
}

void *malloc(size_t n) { return falla(n) ? NULL : __libc_malloc(n); }
void *calloc(size_t a, size_t b) { return falla(a * b) ? NULL : __libc_calloc(a, b); }
void *realloc(void *p, size_t n) { return falla(n) ? NULL : __libc_realloc(p, n); }

/* la A y la B, el silabario de media anchura, un ideograma y la coma vertical */
#define FUENTE "/Type /Font /Subtype /Type0 /BaseFont /NoEsta /Encoding /Identity-H /DescendantFonts [<< /Type /Font /Subtype" \
    " /CIDFontType0 /BaseFont /NoEsta /DW 700 /CIDSystemInfo << /Registry (Adobe) /Ordering (%s) /Supplement 2 >> >>]"
#define SIMPLE "/Type /Font /Subtype /Type1 /BaseFont /%s"
#define TEXTO "BT /B 20 Tf 5 60 Td <002200230042005F0001> Tj 0 -30 Td <0024002500260027> Tj ET"
#define OTRO "BT /A 20 Tf 5 60 Td <0030003100320033> Tj ET"

int main(void) {
    static const char *const colecciones[] = {"Japan1", "GB1", "CNS1", "Korea1", "Times-Roman", "Symbol"};
    static uint8_t buena[100 * 100 * 4], primera[100 * 100 * 4], im[100 * 100 * 4];
    int hechas = 0, mal = 0;
    for (int k = 0; k < 6; k++) {
        texto a = {0}, b = {0};
        poner(&a, k < 4 ? FUENTE : SIMPLE, colecciones[k]);
        poner(&b, k < 4 ? FUENTE : SIMPLE, colecciones[k]);
        const par_objeto objetos[] = {{a.b, NULL}, {b.b, NULL}};
        const par p[] = {{"", OTRO, TEXTO, 100, 0}, {"", "BT /C 20 Tf 5 60 Td (x) Tj ET", "", 100, 0}};
        pdf doc = pares_pdf("/Font << /A 3 0 R /B 4 0 R /C << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> >>", objetos, 2, p, 2);
        bp_doc *d = pdf_abrir(&doc);
        dibujar(d, 1, 100, 100, 1, buena);
        dibujar(d, 0, 100, 100, 1, primera);
        bp_close(d);
        int tinta = 0;
        for (size_t j = 0; j < sizeof(buena); j++) tinta += buena[j] < 128;
        COMPROBAR(tinta > 100, "%s: solo %d componentes oscuros", colecciones[k], tinta);
        for (cual = cuenta = 0; cuenta >= cual; cual++) { /* hasta que esa petición ya no se hace */
            d = pdf_abrir(&doc);
            dibujar(d, 2, 100, 100, 1, im);
            bp_render_opts opc = {0};
            opc.num_threads = 1;
            cuenta = 0;
            activo = 1;
            (void)bp_render_page(d, 0, 100, 100, &opc, im);
            activo = 0;
            const int pedidas = cuenta;
            dibujar(d, 1, 100, 100, 1, im);
            const bool segunda = memcmp(im, buena, sizeof(im)) == 0;
            dibujar(d, 0, 100, 100, 1, im);
            bp_close(d);
            hechas++;
            const bool otra_vez = memcmp(im, primera, sizeof(im)) == 0;
            if (segunda && otra_vez) continue;
            if (++mal < 9)
                printf("  %s: %s cambia si falla la reserva %d de %d\n", colecciones[k], segunda ? "la primera página, otra vez," : "la segunda página",
                       cual, pedidas);
        }
        pdf_liberar(&doc);
        free(a.b);
        free(b.b);
    }
    printf("cid_sin_memoria: %d fallos de memoria, %d mal\n", hechas, mal);
    COMPROBAR(hechas > 100 && mal == 0, "%d de %d", mal, hechas);
    return fallos != 0;
}
#else
int main(void) {
    printf("cid_sin_memoria: no se puede probar aquí\n");
    return 0;
}
#endif
