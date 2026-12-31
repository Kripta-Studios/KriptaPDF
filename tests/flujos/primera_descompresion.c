/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de lo primero que descomprime el proceso, desde varios hilos a la vez (Kripta Studios): dos abren y dibujan cada uno su documento y
 * otros dos inflan por trozos. libdeflate elige entonces sus funciones para la CPU, y sin bp_libdeflate_lista era una carrera, que solo se
 * ve con ThreadSanitizer: por eso no se descomprime nada antes. Todos sacan lo suyo bien. Sale con 0 si va bien. */
#include "bp_internal.h"
#include "flujos/kripta_inflado.h"
#include "prueba.h"

enum { LADO = 64, HILOS = 4 };
static const char contenido[] = "0 0 1 rg 0 0 32 64 re f % lo bastante largo para que haya algo que sumar";

static texto comprimido;
static pdf documento;
static int han_llegado; /* sin orden: que esperar no sincronice a los hilos */

typedef struct tarea {
    int k;
    bool bien;
} tarea;

static void *hacer(void *arg) {
    tarea *t = arg;
    __atomic_fetch_add(&han_llegado, 1, __ATOMIC_RELAXED);
    while (__atomic_load_n(&han_llegado, __ATOMIC_RELAXED) < HILOS) {}
    if (t->k % 2) {
        uint8_t sale[256];
        bp_zstream s;
        memset(&s, 0, sizeof(s));
        if (bp_inflateInit(&s) != Z_OK) return NULL;
        s.next_in = (uint8_t *)comprimido.b;
        s.avail_in = (uInt)comprimido.n;
        s.next_out = sale;
        s.avail_out = sizeof(sale);
        t->bien = bp_inflate(&s, Z_NO_FLUSH) == Z_STREAM_END && sizeof(sale) - s.avail_out == strlen(contenido) &&
                  memcmp(sale, contenido, strlen(contenido)) == 0;
        bp_inflateEnd(&s);
        return NULL;
    }
    char error[256];
    bp_doc *d = bp_open_memory((const uint8_t *)documento.t.b, documento.t.n, error, sizeof(error));
    uint8_t px[LADO * LADO * 4];
    bp_render_opts o;
    memset(&o, 0, sizeof(o));
    o.num_threads = 1;
    t->bien = d && bp_render_page(d, 0, LADO, LADO, &o, px) == 0;
    for (int i = 0; t->bien && i < LADO * LADO; i++) t->bien = px[4 * i] == (i % LADO < LADO / 2 ? 0 : 255) && px[4 * i + 2] == 255;
    bp_close(d);
    return NULL;
}

int main(void) {
    comprimido = zlib_sin_comprimir(contenido, strlen(contenido));
    pdf_objeto(&documento, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&documento, "<< /Type /Pages /Count 1 /Kids [3 0 R] >>");
    pdf_objeto(&documento, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 64 64] /Contents 4 0 R /Resources << >> >>");
    pdf_flujo(&documento, comprimido.b, comprimido.n, "/Filter /FlateDecode");
    pdf_acabar(&documento);
    pthread_t h[HILOS];
    tarea t[HILOS];
    for (int k = 0; k < HILOS; k++) {
        t[k] = (tarea){k, false};
        if (pthread_create(&h[k], NULL, hacer, &t[k])) exit(2);
    }
    for (int k = 0; k < HILOS; k++) {
        pthread_join(h[k], NULL);
        COMPROBAR(t[k].bien, "el hilo %d no saca lo que debe", k);
    }
    pdf_liberar(&documento);
    free(comprimido.b);
    return resultado("primera_descompresion");
}
