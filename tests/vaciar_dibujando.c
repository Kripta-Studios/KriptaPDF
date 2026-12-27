/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de vaciar las cachés de un documento mientras se dibuja (Kripta Studios). bp_trim_caches no puede soltar la textura
 * de un formulario que otra página está leyendo. Con un presupuesto de memoria pequeño la llama también el motor al
 * acabar cada página: basta con dibujar dos a la vez. */
#include "bp_internal.h"
#include "prueba.h"
#include <stdatomic.h>

enum { LADO = 300, VUELTAS = 12 };

/* Página 1: un formulario translúcido puesto muchas veces, girado. Página 2: una sola imagen. */
static pdf pdf_de_prueba(void) {
    pdf p = {0};
    pdf_arbol(&p, 2, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 300 300] /Contents 5 0 R /Resources << "
                   "/XObject << /F 6 0 R >> /ExtGState << /A << /ca .5 >> >> >> >>");
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 300 300] /Contents 7 0 R /Resources << "
                   "/XObject << /I 8 0 R >> >> >>");
    texto c = {0};
    poner(&c, "/A gs ");
    for (int i = 0; i < 60; i++) poner(&c, "q .9 .3 -.3 .9 %d %d cm /F Do Q ", 40 + i % 8, i / 8);
    pdf_contenido(&p, c.b);
    free(c.b);
    const char *f = "1 0 0 rg 20 20 160 160 re f 0 .6 0 rg 60 60 m 240 80 l 120 230 l h f 9 w 0 0 .8 RG 20 200 m 220 30 l S";
    pdf_flujo(&p, f, strlen(f), "/Type /XObject /Subtype /Form /BBox [0 0 250 250] /Group << /S /Transparency /I true >>");
    pdf_contenido(&p, "q 300 0 0 300 0 0 cm /I Do Q");
    pdf_flujo(&p, "\x10\x80\xf0\x40", 4,
              "/Type /XObject /Subtype /Image /Width 2 /Height 2 /BitsPerComponent 8 /ColorSpace /DeviceGray");
    pdf_acabar(&p);
    return p;
}

typedef struct tarea {
    bp_doc *d;
    int pagina;
    atomic_int *quedan; /* páginas 1 por dibujar: mientras haya, se repite la 2 */
    const uint8_t *buena;
    int distintas;
} tarea;

static void *repetir(void *arg) {
    tarea *t = arg;
    uint8_t *px = malloc(LADO * LADO * 4);
    if (!px) exit(2);
    bp_render_opts o;
    memset(&o, 0, sizeof(o));
    o.num_threads = 1;
    while (t->pagina ? atomic_load(t->quedan) > 0 : atomic_fetch_sub(t->quedan, 1) > 0) {
        if (bp_render_page(t->d, t->pagina, LADO, LADO, &o, px) || memcmp(px, t->buena, LADO * LADO * 4)) t->distintas++;
    }
    free(px);
    return NULL;
}

int main(void) {
    pdf doc = pdf_de_prueba();
    static uint8_t buena[2][LADO * LADO * 4];
    bp_doc *d = pdf_abrir(&doc);
    dibujar(d, 0, LADO, LADO, 1, buena[0]);
    /* La que está en uso se queda donde estaba; al soltarla, se va. */
    COMPROBAR(d->form_cache_len > 0, "la página 1 no guarda la textura del formulario");
    if (d->form_cache_len > 0) {
        const uint8_t *rgba = d->form_cache[0].rgba;
        const size_t bytes = bp_tex_bytes(d->form_cache[0].w, d->form_cache[0].h);
        d->form_cache[0].usos++;
        bp_trim_caches(d);
        COMPROBAR(d->form_cache_len == 1 && d->form_cache_bytes == bytes, "en uso: quedan %d texturas y %zu bytes, no 1 y %zu",
                  d->form_cache_len, d->form_cache_bytes, bytes);
        COMPROBAR(d->form_cache_len == 1 && d->form_cache[0].rgba == rgba && d->form_cache[0].usos == 1,
                  "la textura en uso no es la que era");
        if (d->form_cache_len == 1) d->form_cache[0].usos--;
        bp_trim_caches(d);
        COMPROBAR(d->form_cache_len == 0 && d->form_cache_bytes == 0, "sueltas: quedan %d texturas", d->form_cache_len);
    }
    dibujar(d, 1, LADO, LADO, 1, buena[1]);
    d->mem_budget_bytes = (size_t)32 << 20; /* con tan poca, cada página vacía las cachés al acabar */
    dibujar(d, 0, LADO, LADO, 1, buena[0]);
    dibujar(d, 1, LADO, LADO, 1, buena[1]);
    atomic_int quedan = VUELTAS;
    tarea t[4];
    pthread_t h[4];
    for (int i = 0; i < 4; i++) {
        t[i] = (tarea){d, i & 1, &quedan, buena[i & 1], 0};
        if (pthread_create(&h[i], NULL, repetir, &t[i])) exit(2);
    }
    for (int i = 0; i < 4; i++) {
        pthread_join(h[i], NULL);
        COMPROBAR(t[i].distintas == 0, "hilo %d: %d dibujos de la página %d distintos", i, t[i].distintas, t[i].pagina + 1);
    }
    bp_close(d);
    pdf_liberar(&doc);
    return resultado("vaciar_dibujando");
}
