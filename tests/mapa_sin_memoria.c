/* SPDX-License-Identifier: AGPL-3.0-only */
/* Lo que encuentra quien enseña una página a la que le ha faltado memoria (Kripta Studios).
 * - Su mapa de bits queda relleno entero, con el fondo opaco, o sin tocar, dé error o no; nunca unas filas sí y otras no. Si da error,
 *   bp_render_incomplete lo dice, y si no, está relleno. Falla una reserva, o todas desde una, por los dos caminos de una página grande:
 *   por franjas, sin lienzo, y con él.
 * - Si falta al pedir las medidas de la página, que es lo primero que se pide, el dibujo siguiente no enseña una capa oculta.
 * Con glibc y macOS, y sin los analizadores, que traen sus propias reservas. */
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define ANALIZADOR 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#define ANALIZADOR 1
#endif
#endif

#include "prueba.h"

#if (defined(__GLIBC__) || defined(__APPLE__)) && !defined(ANALIZADOR)
#include <errno.h>
#if defined(__APPLE__)
#include <malloc/malloc.h>
#define PEDIR(n) malloc_zone_malloc(malloc_default_zone(), n)
#define LIMPIO(a, b) malloc_zone_calloc(malloc_default_zone(), a, b)
#define OTRO(p, n) malloc_zone_realloc(malloc_default_zone(), p, n)
#else
void *__libc_malloc(size_t n);
void *__libc_calloc(size_t a, size_t b);
void *__libc_realloc(void *p, size_t n);
#define PEDIR(n) __libc_malloc(n)
#define LIMPIO(a, b) __libc_calloc(a, b)
#define OTRO(p, n) __libc_realloc(p, n)
#endif

static int activo, cuenta, cual, seguidas;

static bool falla(size_t n) {
    if (n < 64 || !__atomic_load_n(&activo, __ATOMIC_RELAXED)) return false;
    const int i = __atomic_fetch_add(&cuenta, 1, __ATOMIC_RELAXED);
    if (i != cual && !(seguidas && i > cual)) return false;
    errno = ENOMEM;
    return true;
}

void *malloc(size_t n) { return falla(n) ? NULL : PEDIR(n); }
void *calloc(size_t a, size_t b) { return falla(b && a > SIZE_MAX / b ? SIZE_MAX : a * b) ? NULL : LIMPIO(a, b); }
void *realloc(void *p, size_t n) { return falla(n) ? NULL : OTRO(p, n); }

static void que_falle(int k) {
    cual = k;
    cuenta = 0;
    __atomic_store_n(&activo, 1, __ATOMIC_RELAXED);
}
/* ¿Ha llegado a fallar alguna? */
static bool ya_no(void) {
    __atomic_store_n(&activo, 0, __ATOMIC_RELAXED);
    return cuenta > cual;
}

enum { LADO = 520, NPX = LADO * LADO }; /* desde 2^18 píxeles y con varios hilos, una página de solo formularios va por franjas */
static const uint8_t MARCA[4] = {1, 2, 3, 0};
static uint8_t px[NPX * 4], bueno[NPX * 4];

static int dibuja(bp_doc *d, int pagina, int hilos) {
    bp_render_opts o = {0};
    o.num_threads = hilos;
    return bp_render_page(d, pagina, LADO, LADO, &o, px);
}

static void marcar(void) {
    for (int i = 0; i < NPX; i++) memcpy(px + 4 * i, MARCA, 4);
}

static void relleno_o_sin_tocar(void) {
    static const char *const paginas[] = {
        "0.8 0 0 0.8 5 5 cm /G Do /H Do", /* solo formularios */
        "0.9 0.8 0.1 rg 0 0 100 50 re f q 20 15 60 70 re W n /A gs /G Do Q 0 0 1 RG 7 w 10 10 m 90 80 l S",
        "0.2 0.6 0.9 rg 0 0 100 60 re f /X gs 1 0 0 rg 10 30 70 60 re f", /* con fusión, el papel se pone al final */
    };
    enum { N = sizeof(paginas) / sizeof(paginas[0]) };
    static const char dentro[] = "1 0 0 rg 10 10 60 60 re f 0 0.7 0.3 rg 40 30 55 60 re f";
    static const char grupo[] = "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Group << /S /Transparency /I true >> /Resources << >>";
    pdf p = {0};
    pdf_arbol(&p, N, 6, 2);
    pdf_flujo(&p, dentro, sizeof(dentro) - 1, "%s", grupo);
    pdf_flujo(&p, dentro, sizeof(dentro) - 1, "%s", grupo);
    pdf_objeto(&p, "<< /XObject << /G 3 0 R /H 4 0 R >> /ExtGState << /A << /ca 0.5 /CA 0.5 >> /X << /BM /Multiply >> >> >>");
    for (int i = 0; i < N; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R /Resources 5 0 R >>", 7 + 2 * i);
        pdf_contenido(&p, paginas[i]);
    }
    pdf_acabar(&p);
    int errores_llenos = 0, sin_tocar = 0;
    for (int caso = 0; caso < 4 * N; caso++) {
        const int pag = caso / 4, hilos = caso & 1 ? 4 : 1;
        seguidas = caso >> 1 & 1;
        bool fallo = true;
        for (int k = 0; fallo; k += 1 + k / 8) {
            bp_doc *d = pdf_abrir(&p);
            marcar();
            que_falle(k);
            const int r = dibuja(d, pag, hilos);
            fallo = ya_no();
            const bool falto = bp_render_incomplete() != 0;
            int marcas = 0, opacos = 0;
            for (int i = 0; i < NPX; i++) {
                marcas += memcmp(px + 4 * i, MARCA, 4) == 0;
                opacos += px[4 * i + 3] == 255;
            }
            COMPROBAR(opacos == NPX || marcas == NPX, "página %d, %d hilos, falla la reserva %d%s: %d píxeles opacos y %d sin tocar de %d", pag, hilos, k,
                      seguidas ? " y las que siguen" : "", opacos, marcas, NPX);
            COMPROBAR(r != 0 || opacos == NPX, "página %d, %d hilos, reserva %d: da 0 y no está rellena", pag, hilos, k);
            COMPROBAR(r == 0 || falto, "página %d, %d hilos, reserva %d: da %d y no dice que faltó memoria", pag, hilos, k, r);
            errores_llenos += r != 0 && opacos == NPX;
            sin_tocar += marcas == NPX;
            bp_close(d);
        }
    }
    printf("con error, %d mapas rellenos; %d sin tocar\n", errores_llenos, sin_tocar);
    COMPROBAR(errores_llenos > 0 && sin_tocar > 0, "no han salido los dos casos");
    pdf_liberar(&p);
}

/* Las capas están encendidas, y /M se oculta cuando lo están todas. */
static void medidas_y_capa_oculta(void) {
    enum { CAPAS = 60, PRIMERA = 7 };
    texto c = {0}, relleno = {0};
    for (int i = 0; i < CAPAS; i++) poner(&c, " %d 0 R", PRIMERA + i);
    for (int i = 0; i < 1500; i++) poner(&relleno, "/Z%04d null ", i);
    pdf p = {0};
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R /OCProperties << /OCGs [%s ] /D << /Order [] >> >> >>", c.b);
    pdf_objeto(&p, "%s", "<< /Type /Pages /Count 1 /Kids [3 0 R] >>");
    pdf_objeto(&p, "%s", "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R /Resources << /Properties 5 0 R >> >>");
    pdf_contenido(&p, "1 1 0 rg 0 0 100 100 re f /OC /M BDC 1 0 0 rg 20 20 60 60 re f EMC");
    pdf_objeto(&p, "<< %s /M 6 0 R >>", relleno.b);
    pdf_objeto(&p, "<< /Type /OCMD /P /AllOff /OCGs [%s ] >>", c.b);
    for (int i = 0; i < CAPAS; i++) pdf_objeto(&p, "<< /Type /OCG /Name (%0*d) /Intent [/View /Design] >>", 300, i);
    pdf_acabar(&p);
    free(c.b);
    free(relleno.b);
    static const uint8_t amarillo[4] = {255, 255, 0, 255};
    bp_doc *d = pdf_abrir(&p);
    COMPROBAR(dibuja(d, 0, 1) == 0 && memcmp(px + 4 * (NPX / 2 + LADO / 2), amarillo, 4) == 0, "con memoria, la capa no está oculta");
    memcpy(bueno, px, sizeof(px));
    bp_close(d);
    for (seguidas = 0; seguidas < 2; seguidas++) {
        bool fallo = true;
        for (int k = 0; fallo; k++) {
            d = pdf_abrir(&p);
            bp_page_box caja;
            que_falle(k);
            (void)bp_page_info(d, 0, &caja);
            fallo = ya_no();
            COMPROBAR(dibuja(d, 0, 1) == 0 && !bp_render_incomplete() && memcmp(px, bueno, sizeof(px)) == 0,
                      "al pedir las medidas falló la reserva %d%s, y el dibujo siguiente no sale como siempre", k, seguidas ? " y las que siguen" : "");
            bp_close(d);
        }
    }
    pdf_liberar(&p);
}

int main(void) {
    relleno_o_sin_tocar();
    medidas_y_capa_oculta();
    return resultado("mapa_sin_memoria");
}
#else
int main(void) {
    puts("mapa_sin_memoria: sin glibc ni macOS, o con un analizador, no se prueba");
    return 0;
}
#endif
