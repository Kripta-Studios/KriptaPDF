/* SPDX-License-Identifier: AGPL-3.0-only */
/* Lo que comparten las pruebas (Kripta Studios): contar los fallos, escribir un PDF en memoria, abrirlo y dibujarlo. */
#ifndef KRIPTA_PRUEBA_H
#define KRIPTA_PRUEBA_H

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kret_pdf_engine.h"
#include "nivel.h"

#if defined(__GNUC__)
#define COMO_PRINTF(formato, datos) __attribute__((format(printf, formato, datos)))
#else
#define COMO_PRINTF(formato, datos)
#endif

/* SEGUN_SANEADOR(n, a, t): n en un build normal, a con ASan y t con TSan. Ahí todo va varias veces más lento, y cada cosa a su paso: una
 * prueba de coste tiene otro tope, que sigue separando lo que tarda de lo que tardaría con el fallo que vigila, o repite menos. */
#if defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define PRUEBA_TSAN 1
#elif __has_feature(address_sanitizer)
#define PRUEBA_ASAN 1
#endif
#endif
#if defined(__SANITIZE_THREAD__) || defined(PRUEBA_TSAN)
#define SEGUN_SANEADOR(n, a, t) t
#elif defined(__SANITIZE_ADDRESS__) || defined(PRUEBA_ASAN)
#define SEGUN_SANEADOR(n, a, t) a
#else
#define SEGUN_SANEADOR(n, a, t) n
#endif

static int fallos = 0;
#define COMPROBAR(c, ...) do { if (!(c)) { fprintf(stderr, "FALLO: " __VA_ARGS__); fputc('\n', stderr); fallos++; } } while (0)

/* La última línea de main: lo dice y da el código de salida. */
static inline int resultado(const char *prueba) {
    printf("%s: %s\n", prueba, fallos ? "FALLA" : "ok");
    return fallos ? 1 : 0;
}

/* Bytes que crecen, siempre con un cero detrás. Sin memoria, la prueba acaba. */
typedef struct texto {
    char *b;
    size_t n, cap;
} texto;

static inline void hacer_sitio(texto *t, size_t n) {
    if (t->cap - t->n > n) return;
    t->cap = 2 * (t->n + n) + 256;
    t->b = (char *)realloc(t->b, t->cap);
    if (!t->b) {
        fprintf(stderr, "FALLO: sin memoria\n");
        exit(2);
    }
}

static inline void anadir(texto *t, const void *datos, size_t n) {
    hacer_sitio(t, n);
    if (n > 0) memcpy(t->b + t->n, datos, n);
    t->n += n;
    t->b[t->n] = '\0';
}

static inline void poner_va(texto *t, const char *fmt, va_list ap) {
    hacer_sitio(t, 256);
    va_list otra;
    va_copy(otra, ap);
    const int n = vsnprintf(t->b + t->n, t->cap - t->n, fmt, otra);
    va_end(otra);
    if (n < 0) exit(2);
    if ((size_t)n >= t->cap - t->n) {
        hacer_sitio(t, (size_t)n);
        vsnprintf(t->b + t->n, t->cap - t->n, fmt, ap);
    }
    t->n += (size_t)n;
}

COMO_PRINTF(2, 3) static inline void poner(texto *t, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    poner_va(t, fmt, ap);
    va_end(ap);
}

enum { BLOQUE_ZLIB = 65535 }; /* lo más que cabe en un bloque sin comprimir; lleva 5 bytes de cabecera */

/* Los n bytes de c en formato zlib, con bloques sin comprimir. */
static inline texto zlib_sin_comprimir(const char *c, size_t n) {
    texto z = {0};
    uint32_t a = 1, b = 0;
    anadir(&z, "\x78\x01", 2);
    for (size_t i = 0; i < n; i += BLOQUE_ZLIB) {
        const size_t k = n - i < BLOQUE_ZLIB ? n - i : BLOQUE_ZLIB;
        const uint8_t cabecera[5] = {i + k == n, (uint8_t)k, (uint8_t)(k >> 8), (uint8_t)~k, (uint8_t)(~k >> 8)};
        anadir(&z, cabecera, sizeof(cabecera));
        anadir(&z, c + i, k);
    }
    for (size_t i = 0; i < n; i++) {
        a = (a + (uint8_t)c[i]) % 65521u;
        b = (b + a) % 65521u;
    }
    const uint8_t adler[4] = {(uint8_t)(b >> 8), (uint8_t)b, (uint8_t)(a >> 8), (uint8_t)a};
    anadir(&z, adler, sizeof(adler));
    return z;
}

/* Los bytes escritos en hexadecimal, hasta cap; devuelve cuántos. */
static inline size_t de_hex(const char *h, uint8_t *out, size_t cap) {
    size_t n = 0;
    for (; h[0] && h[1] && n < cap; h += 2) {
        unsigned v;
        if (sscanf(h, "%2x", &v) != 1) break;
        out[n++] = (uint8_t)v;
    }
    return n;
}

/* Un PDF: los objetos se numeran solos desde el 1, en el orden en que se escriben. Se empieza con {0}. */
typedef struct pdf {
    texto t;
    size_t *pos; /* dónde empieza cada objeto */
    int n;       /* cuántos hay */
} pdf;

static inline void pdf_abrir_objeto(pdf *p) {
    if (p->n == 0) poner(&p->t, "%%PDF-1.4\n");
    p->pos = (size_t *)realloc(p->pos, ((size_t)p->n + 1) * sizeof(size_t));
    if (!p->pos) exit(2);
    p->pos[p->n++] = p->t.n;
    poner(&p->t, "%d 0 obj\n", p->n);
}

COMO_PRINTF(2, 3) static inline void pdf_objeto(pdf *p, const char *fmt, ...) {
    pdf_abrir_objeto(p);
    va_list ap;
    va_start(ap, fmt);
    poner_va(&p->t, fmt, ap);
    va_end(ap);
    poner(&p->t, "\nendobj\n");
}

/* Un flujo con esos n bytes; el formato es lo que lleva su diccionario además de /Length. */
COMO_PRINTF(4, 5) static inline void pdf_flujo(pdf *p, const void *datos, size_t n, const char *fmt, ...) {
    pdf_abrir_objeto(p);
    poner(&p->t, "<< ");
    va_list ap;
    va_start(ap, fmt);
    poner_va(&p->t, fmt, ap);
    va_end(ap);
    poner(&p->t, " /Length %zu >>\nstream\n", n);
    anadir(&p->t, datos, n);
    poner(&p->t, "\nendstream\nendobj\n");
}

/* El contenido de una página: un flujo sin nada más en su diccionario. */
static inline void pdf_contenido(pdf *p, const char *c) { pdf_flujo(p, c, strlen(c), "%s", ""); }

/* Los objetos 1 (catálogo) y 2 (/Pages): las n páginas son los objetos primera, primera + paso... */
static inline void pdf_arbol(pdf *p, int n, int primera, int paso) {
    texto k = {0};
    for (int i = 0; i < n; i++) poner(&k, " %d 0 R", primera + i * paso);
    pdf_objeto(p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(p, "<< /Type /Pages /Count %d /Kids [%s ] >>", n, k.b);
    free(k.b);
}

/* La tabla xref y el final. Detrás no se puede añadir nada más. */
static inline void pdf_acabar(pdf *p) {
    const size_t xref = p->t.n;
    poner(&p->t, "xref\n0 %d\n0000000000 65535 f \n", p->n + 1);
    for (int i = 0; i < p->n; i++) poner(&p->t, "%010zu 00000 n \n", p->pos[i]);
    poner(&p->t, "trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", p->n + 1, xref);
}

static inline void pdf_liberar(pdf *p) {
    free(p->t.b);
    free(p->pos);
    *p = (pdf){0};
}

static _Thread_local struct { const bp_doc *d; const uint8_t *datos; size_t n; } ultimo_abierto; /* hay pruebas que abren desde dos hilos */

static inline bp_doc *abrir_datos(const uint8_t *datos, size_t n) {
    char err[256] = "";
    bp_doc *d = bp_open_memory(datos, n, err, sizeof(err));
    if (!d) {
        fprintf(stderr, "FALLO: bp_open_memory: %s\n", err);
        exit(1);
    }
    return d;
}

/* Lo abre; si no se puede, la prueba acaba. El documento lee del pdf: se cierra antes de liberarlo. */
static inline bp_doc *pdf_abrir(const pdf *p) {
    ultimo_abierto.datos = (const uint8_t *)p->t.b;
    ultimo_abierto.n = p->t.n;
    bp_doc *d = abrir_datos(ultimo_abierto.datos, ultimo_abierto.n);
    ultimo_abierto.d = d;
    return d;
}

static inline void dibujar(bp_doc *d, int pagina, int ancho, int alto, int hilos, uint8_t *px) {
    bp_render_opts o;
    memset(&o, 0, sizeof(o));
    o.num_threads = hilos;
    COMPROBAR(bp_render_page(d, pagina, ancho, alto, &o, px) == 0, "bp_render_page(página %d, %d x %d, %d hilos)", pagina + 1,
              ancho, alto, hilos);
}

/* Dibuja la página en px con 1 hilo y comprueba que sale igual con 8. */
static inline void dibujar_hilos(bp_doc *d, int pagina, int lado, uint8_t *px) {
    const size_t bytes = (size_t)lado * (size_t)lado * 4u;
    uint8_t *otra = (uint8_t *)malloc(bytes);
    if (!otra) exit(2);
    dibujar(d, pagina, lado, lado, 1, px);
    dibujar(d, pagina, lado, lado, 8, otra);
    COMPROBAR(memcmp(px, otra, bytes) == 0, "página %d distinta con 1 hilo y con 8", pagina + 1);
    free(otra);
}

/* Lo mismo, y que sale igual con cada nivel de instrucciones (nivel.h). En los niveles más bajos, el último documento se
 * abre otra vez: en el de quien llama ya hay cosas hechas y guardadas. */
static inline void dibujar_igual(bp_doc *d, int pagina, int lado, uint8_t *px) {
    dibujar_hilos(d, pagina, lado, px);
    const size_t bytes = (size_t)lado * (size_t)lado * 4u;
    uint8_t *otra = (uint8_t *)malloc(bytes);
    if (!otra) exit(2);
    const int cpu = PRUEBA_NIVEL;
    EN_CADA_NIVEL {
        if (PRUEBA_NIVEL == cpu) continue;
        const bool nuevo = d == ultimo_abierto.d;
        bp_doc *e = nuevo ? abrir_datos(ultimo_abierto.datos, ultimo_abierto.n) : d;
        dibujar(e, pagina, lado, lado, 8, otra);
        if (nuevo) bp_close(e);
        COMPROBAR(memcmp(px, otra, bytes) == 0, "página %d distinta con nivel %d y con nivel %d", pagina + 1, cpu, PRUEBA_NIVEL);
    }
    free(otra);
}

/* El color del punto (x + 0.5, y - 0.5) de una página de lado x lado puntos dibujada a 1 px por punto. */
static inline void comprobar_punto(const uint8_t *px, int lado, int pagina, int x, int y, const uint8_t e[3], int tol) {
    const uint8_t *c = px + ((size_t)(lado - y) * (size_t)lado + (size_t)x) * 4u;
    bool bien = true;
    for (int j = 0; j < 3; j++) bien = bien && abs((int)c[j] - (int)e[j]) <= tol;
    COMPROBAR(bien, "página %d, punto (%d, %d) = (%d, %d, %d), se esperaba (%d, %d, %d)", pagina + 1, x, y, c[0], c[1], c[2],
              e[0], e[1], e[2]);
}

/* Los píxeles de la fila y0 en adelante, pedidos aparte, contra los de la página, de lado x lado. */
static inline void comprobar_ventanas(bp_doc *d, int pagina, int lado, int alto) {
    const size_t fila = (size_t)lado * 4u;
    uint8_t *px = (uint8_t *)malloc(fila * (size_t)lado), *trozo = (uint8_t *)malloc(fila * (size_t)alto);
    if (!px || !trozo) exit(2);
    dibujar(d, pagina, lado, lado, 1, px);
    int distintas = 0;
    for (int y0 = 0; y0 + alto <= lado; y0 += alto) {
        bp_render_opts o = {0};
        o.num_threads = 1;
        o.use_viewport = 1;
        o.vx1 = 1.0;
        o.vy0 = (double)y0 / lado;
        o.vy1 = (double)(y0 + alto) / lado;
        COMPROBAR(bp_render_page(d, pagina, lado, alto, &o, trozo) == 0, "no dibuja la ventana %d", y0);
        distintas += memcmp(trozo, px + fila * (size_t)y0, fila * (size_t)alto) != 0;
    }
    COMPROBAR(distintas == 0, "página %d a %d: %d ventanas distintas", pagina + 1, lado, distintas);
    free(px);
    free(trozo);
}

#endif /* KRIPTA_PRUEBA_H */
