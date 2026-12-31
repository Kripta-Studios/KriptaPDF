/* SPDX-License-Identifier: AGPL-3.0-only */
/* Una imagen que no cabe en lo que puede guardar el lienzo diferido (256 MB por página) se lee una sola vez (Kripta Studios): sola,
 * con su máscara, o la que ya no cabe detrás de otras, y también un JPEG. Con varios hilos salen los mismos bytes que con uno, y con
 * glibc se mira que las reservas grandes no pidan más memoria en total: leerla dos veces la pide dos veces. Si las medidas de su
 * diccionario mienten puede leerse otra vez, pero sin tener más memoria a la vez que el tope y sin cambiar el dibujo. */
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define ANALIZADOR 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#define ANALIZADOR 1
#endif
#endif

#include "prueba.h"

#define MB ((size_t)1 << 20)
static size_t pedido, vivo, pico; /* en reservas de 16 MB o más: los bytes de todas, los de ahora y los de más a la vez */

#if defined(__GLIBC__) && !defined(ANALIZADOR)
#define SE_CUENTA 1
#include <malloc.h>
void *__libc_malloc(size_t n);
void *__libc_calloc(size_t a, size_t b);
void *__libc_realloc(void *p, size_t n);
void __libc_free(void *p);
/* lo que mide de verdad, al darla y al soltarla: así cuadran */
static size_t grande(void *p) {
    const size_t n = p ? malloc_usable_size(p) : 0;
    return n >= 16u * MB ? n : 0;
}
static void *dada(void *p) {
    const size_t n = grande(p);
    if (n == 0) return p;
    __atomic_add_fetch(&pedido, n, __ATOMIC_RELAXED);
    const size_t v = __atomic_add_fetch(&vivo, n, __ATOMIC_RELAXED);
    size_t antes = __atomic_load_n(&pico, __ATOMIC_RELAXED);
    while (v > antes && !__atomic_compare_exchange_n(&pico, &antes, v, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {}
    return p;
}
void *malloc(size_t n) { return dada(__libc_malloc(n)); }
void *calloc(size_t a, size_t b) { return dada(__libc_calloc(a, b)); }
void free(void *p) {
    __atomic_sub_fetch(&vivo, grande(p), __ATOMIC_RELAXED);
    __libc_free(p);
}
void *realloc(void *p, size_t n) {
    const size_t antes = grande(p);
    void *q = __libc_realloc(p, n);
    if (!q && n > 0) return NULL;
    __atomic_sub_fetch(&vivo, antes, __ATOMIC_RELAXED);
    return dada(q);
}
#else
#define SE_CUENTA 0
#endif

enum { CASOS = 7, ANCHO = 800, ALTO = 600 }; /* el lienzo se difiere desde 2^18 píxeles; las imágenes, reducidas menos de 16 veces */

/* Sus muestras en RunLengthDecode, en tiradas de 128 que cambian. */
static void imagen(pdf *p, int w, int h, int comps, const char *resto) {
    const size_t tiradas = ((size_t)w * (size_t)h * (size_t)comps + 127u) / 128u;
    uint8_t *m = (uint8_t *)malloc(2u * tiradas + 1u);
    if (!m) exit(2);
    for (size_t i = 0; i < tiradas; i++) {
        m[2 * i] = 129;
        m[2 * i + 1] = (uint8_t)(i * 37u + i / 900u);
    }
    m[2 * tiradas] = 128;
    pdf_flujo(p, m, 2u * tiradas + 1u, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 /Filter /RunLengthDecode %s", w, h, resto);
    free(m);
}

typedef struct bits { uint8_t *b; size_t n; uint32_t v; int k; } bits;
static void bit(bits *o, uint32_t v, int k) {
    while (k-- > 0) {
        o->v = o->v << 1 | (v >> k & 1u);
        if (++o->k < 8) continue;
        o->b[o->n++] = (uint8_t)o->v;
        if ((o->v & 255u) == 255u) o->b[o->n++] = 0;
        o->k = 0;
    }
}

/* Un JPEG gris de w x h, de cuadros lisos de 8 x 8 de dos tonos: dos bits cada uno, y diez si cambia. El diccionario dice dw x dh. */
static void jpeg(pdf *p, int w, int h, int dw, int dh) {
    static const uint8_t tablas[] = {0xFF, 0xC4, 0, 21, 0x00, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 7, /* de DC: 0 es "0" y 7, "10" */
                                     0xFF, 0xC4, 0, 20, 0x10, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  /* de AC: el final es "0" */
                                     0xFF, 0xDA, 0, 8, 1, 1, 0x00, 0, 63, 0};
    const size_t cuadros = (size_t)((w + 7) / 8) * (size_t)((h + 7) / 8);
    bits o = {(uint8_t *)malloc(3u * cuadros + 400u), 0, 0, 0};
    if (!o.b) exit(2);
    const uint8_t cabeza[] = {0xFF, 0xD8, 0xFF, 0xDB, 0, 67, 0};
    memcpy(o.b, cabeza, sizeof(cabeza));
    memset(o.b + sizeof(cabeza), 8, 64);
    o.n = sizeof(cabeza) + 64u;
    const uint8_t marco[] = {0xFF, 0xC0, 0, 11, 8, (uint8_t)(h >> 8), (uint8_t)h, (uint8_t)(w >> 8), (uint8_t)w, 1, 1, 0x11, 0};
    memcpy(o.b + o.n, marco, sizeof(marco));
    o.n += sizeof(marco);
    memcpy(o.b + o.n, tablas, sizeof(tablas));
    o.n += sizeof(tablas);
    bool claro = false;
    for (size_t i = 0; i < cuadros; i++) {
        const bool cambia = (i * 2654435761u >> 7) % 23u == 0;
        if (cambia) {
            bit(&o, 2, 2);
            bit(&o, claro ? 127 - 100 : 100, 7);
            claro = !claro;
        } else {
            bit(&o, 0, 1);
        }
        bit(&o, 0, 1);
    }
    bit(&o, 127, 7);
    o.b[o.n++] = 0xFF;
    o.b[o.n++] = 0xD9;
    pdf_flujo(p, o.b, o.n, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 /ColorSpace /DeviceGray /Filter /DCTDecode", dw, dh);
    free(o.b);
}

int main(void) {
    static const struct { const char *que; int w, h, dw, dh, mascara, veces; } casos[CASOS] = {
        {"sola", 10000, 9000, 0, 0, 0, 1},          /* 270 MB */
        {"con su máscara", 9000, 7600, 0, 0, 1, 1}, /* 205 y 68: solo no caben juntas; reducida, guarda sus píxeles */
        {"con su máscara, sin reducir", 9000, 7600, 0, 0, 1, 1},
        {"la quinta", 5000, 4000, 0, 0, 0, 5},      /* de 60: caben cuatro */
        {"JPEG", 10400, 9000, 10400, 9000, 0, 1},   /* 281 en RGB; por filas, los 89 de sus planos */
        {"JPEG mayor de lo que dice", 10400, 9000, 200, 150, 0, 2},
        {"JPEG menor de lo que dice", 800, 600, 20000, 15000, 0, 2},
    };
    static uint8_t una[ANCHO * ALTO * 4], otra[ANCHO * ALTO * 4];
    for (int k = 0; k < CASOS; k++) {
        const int dw = casos[k].dw, dh = casos[k].dh;
        const bool miente = dw && (dw != casos[k].w || dh != casos[k].h);
        pdf p = {0};
        pdf_arbol(&p, 1, 3, 1);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /XObject << /I 5 0 R >> >> >>", ANCHO, ALTO);
        texto c = {0};
        poner(&c, ".9 .8 .3 rg 0 0 %d %d re f\n", ANCHO, ALTO / 2);
        for (int i = 0; i < casos[k].veces; i++) poner(&c, "q %s %d %d cm /I Do Q .1 .2 .8 rg %d 40 60 80 re f\n", casos[k].veces > 1 ? "400 0 0 300" : k == 2 ? "9100 0 0 7700" : "780 0 0 580", (k == 2 ? -3000 : 9) + 80 * i, 8 + 50 * i, 10 + 120 * i);
        pdf_contenido(&p, c.b);
        free(c.b);
        if (dw) jpeg(&p, casos[k].w, casos[k].h, dw, dh);
        else imagen(&p, casos[k].w, casos[k].h, 3, casos[k].mascara ? "/ColorSpace /DeviceRGB /SMask 6 0 R" : "/ColorSpace /DeviceRGB");
        if (casos[k].mascara) imagen(&p, casos[k].w, casos[k].h, 1, "/ColorSpace /DeviceGray");
        pdf_acabar(&p);
        size_t con_uno = 0, pico_uno = 0;
        static const int hilos[] = {1, 2, 8};
        for (int h = 0; h < 3; h++) {
            bp_doc *d = pdf_abrir(&p);
            const size_t base = vivo;
            pedido = 0;
            pico = vivo;
            dibujar(d, 0, ANCHO, ALTO, hilos[h], h ? otra : una);
            const size_t suyo = pedido, suma = pico - base;
            bp_close(d);
            if (h == 0) {
                con_uno = suyo;
                pico_uno = suma;
                int colores = 0; /* se ve: hay píxeles que no son ni el papel ni los rectángulos */
                for (int i = 1; i < ANCHO * ALTO; i++) colores += memcmp(una + 4 * i, una + 4 * i - 4, 4) != 0;
                COMPROBAR(colores > 500, "%s: la imagen no se ve", casos[k].que);
            }
            if (SE_CUENTA) printf("%s, %d hilos: %zu MB pedidos, %zu a la vez\n", casos[k].que, hilos[h], suyo / MB, suma / MB);
            COMPROBAR(h == 0 || memcmp(una, otra, sizeof(una)) == 0, "%s: con %d hilos no sale lo mismo que con uno", casos[k].que, hilos[h]);
            COMPROBAR(!SE_CUENTA || dh > casos[k].h || con_uno > (dw ? 80u : 200u) * MB, "%s: solo se han contado %zu MB", casos[k].que, con_uno / MB);
            COMPROBAR(!SE_CUENTA || miente || suyo <= con_uno + con_uno / 10u, "%s: con %d hilos se piden %zu MB, y con uno %zu: se lee otra vez",
                      casos[k].que, hilos[h], suyo / MB, con_uno / MB);
            /* la lista guarda hasta 256 MB mientras se lee la siguiente */
            COMPROBAR(!SE_CUENTA || suma <= pico_uno + (casos[k].veces > 1 ? 272u : 16u) * MB, "%s: con %d hilos hay %zu MB a la vez, y con uno %zu",
                      casos[k].que, hilos[h], suma / MB, pico_uno / MB);
        }
        pdf_liberar(&p);
    }
    return resultado("imagen_una_vez");
}
