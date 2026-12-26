/* SPDX-License-Identifier: AGPL-3.0-only */
/* Recortes con curvas unos dentro de otros cuando falta memoria a mitad de activarlos (Kripta Studios; bp_rs_activar): los de dentro no se
 * quedan con la máscara de antes, que ya está suelta. Hacen falta dos fallos, el de la máscara del de dentro y el de la que la rehace: se
 * prueban todas las parejas de reservas de ese tamaño, y cada una se dibuja dos veces, con lo que se suelta lleno de 0 y de 255. Si la
 * página cambia, se ha leído memoria suelta. Solo con glibc y sin analizadores, que traen sus propias reservas. */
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
#include <malloc.h>

void *__libc_malloc(size_t n);
void *__libc_calloc(size_t a, size_t b);
void *__libc_realloc(void *p, size_t n);
void __libc_free(void *p);

enum { LADO = 100 };

static int activo, cuenta, una, otra, relleno;

static bool falla(size_t n) {
    if (!activo || n < LADO * LADO) return false;
    const int k = cuenta++;
    if (k != una && k != otra) return false;
    errno = ENOMEM;
    return true;
}

void *malloc(size_t n) { return falla(n) ? NULL : __libc_malloc(n); }
void *calloc(size_t a, size_t b) { return falla(a * b) ? NULL : __libc_calloc(a, b); }
void *realloc(void *p, size_t n) { return falla(n) ? NULL : __libc_realloc(p, n); }
void free(void *p) {
    if (activo && p) memset(p, relleno, malloc_usable_size(p));
    __libc_free(p);
}

static int dibujar_con(const pdf *p, int con, uint8_t *px) {
    bp_doc *d = pdf_abrir(p);
    bp_render_opts opc = {0};
    opc.num_threads = 1;
    memset(px, 255, LADO * LADO * 4);
    cuenta = 0;
    relleno = con;
    activo = 1;
    const int r = bp_render_page(d, 0, LADO, LADO, &opc, px);
    activo = 0;
    bp_close(d);
    return r;
}

int main(void) {
    static uint8_t a[LADO * LADO * 4], b[LADO * LADO * 4];
    (void)mallopt(M_MMAP_THRESHOLD, 1 << 28); /* lo suelto se puede seguir leyendo: se mira qué pinta, no si se cae */
    (void)mallopt(M_TRIM_THRESHOLD, 1 << 28);
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 300 300] /Contents 4 0 R /Resources << /Shading << /S << /ShadingType 2 "
                   "/ColorSpace /DeviceRGB /Coords [0 0 300 0] /Extend [true true] /Function << /FunctionType 2 /Domain [0 1] /C0 [1 0 0] /C1 [0 0 1] "
                   "/N 1 >> >> >> >> >>");
    /* El primer sombreado le da máscara al nivel de fuera. Luego quedan dos recortes por activar, otro en ese nivel y uno dentro: al
     * rehacer la de fuera se suelta la que comparte el de dentro, y la suya puede faltar. */
    pdf_contenido(&p, "q 10 10 m 10 370 290 370 290 10 c h W n /S sh 20 10 m 20 350 280 350 280 10 c h W n q 30 10 m 30 330 270 330 270 10 c h W n "
                      "/S sh Q /S sh Q");
    pdf_acabar(&p);
    una = otra = -1;
    (void)dibujar_con(&p, 0, a);
    const int total = cuenta;
    int cambian = 0, u = 0, o = 0;
    for (una = 0; una < total; una++) {
        for (otra = una; otra < total + 2; otra++) { /* al faltar una puede pedirse alguna más */
            const int ra = dibujar_con(&p, 0, a), rb = dibujar_con(&p, 255, b);
            if (ra != rb || memcmp(a, b, sizeof(a)) != 0) cambian++, u = una, o = otra;
        }
    }
    if (getenv("PRUEBA_VER")) printf("%d reservas\n", total);
    COMPROBAR(total >= 4, "solo %d reservas", total);
    COMPROBAR(cambian == 0, "se lee memoria suelta con %d parejas de %d reservas fallidas; la última, la %d y la %d", cambian, total, u, o);
    pdf_liberar(&p);
    return resultado("activar_sin_memoria");
}
#else
int main(void) {
    printf("activar_sin_memoria: no se puede probar aquí\n");
    return 0;
}
#endif
