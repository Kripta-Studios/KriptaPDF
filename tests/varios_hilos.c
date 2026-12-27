/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de usar un documento desde varios hilos (Kripta Studios). Con formularios anidados, un hilo con 512 KB de pila,
 * como los secundarios de macOS, dibuja, saca el texto y busca lo mismo que uno con 8 MB. Lo que gasta una página es suyo:
 * dibujar otra no lo repone ni lo cambia. Y con dibujos, texto y búsquedas a la vez mientras se vacían las cachés, todo sale
 * como con un hilo solo. Sale con 0 si todo va bien. */
#include "bp_internal.h"
#include "prueba.h"

enum { LADO = 200, PAGINAS = 4, HILOS = 4, VUELTAS = 6 };

/* Páginas 1 a 3: un formulario con otro dentro, y así 12, 14 (el texto llega hasta 16) y 47 veces; el de dentro lleva texto.
 * Página 4: el de la 1, girado y translúcido, varias veces. */
static pdf pdf_de_prueba(void) {
    static const int honda[3] = {12, 14, 47};
    pdf p = {0};
    int forma[3];
    pdf_arbol(&p, PAGINAS, 3, 1);
    int n = 3 + PAGINAS + 1; /* tras las páginas, la fuente */
    for (int i = 0; i < 3; i++) forma[i] = (n += honda[i]) - 1;
    for (int i = 0; i < PAGINAS; i++)
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Contents %d 0 R /Resources << /XObject << /X %d 0 R >> "
                       "/ExtGState << /A << /ca .5 >> >> >> >>", n + i, forma[i % 3]);
    pdf_objeto(&p, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
    for (int i = 0; i < 3; i++) {
        pdf_flujo(&p, "1 0 0 rg 10 10 90 90 re f 0 g BT /F 20 Tf 20 60 Td (fondo) Tj ET", 64,
                  "/Type /XObject /Subtype /Form /BBox [0 0 200 200] /Resources << /Font << /F %d 0 R >> >>", 3 + PAGINAS);
        for (int k = 1; k < honda[i]; k++) {
            char c[96];
            snprintf(c, sizeof(c), "q .99 .02 -.02 .99 1 1 cm /X Do Q 0 0 1 rg %d 5 3 8 re f", k * 4);
            pdf_flujo(&p, c, strlen(c), "/Type /XObject /Subtype /Form /BBox [0 0 200 200] /Group << /S /Transparency /I true >> "
                      "/Resources << /XObject << /X %d 0 R >> >>", p.n);
        }
    }
    for (int i = 0; i < 3; i++) pdf_contenido(&p, "/X Do");
    pdf_contenido(&p, "/A gs q .9 .3 -.3 .9 40 5 cm /X Do Q q .5 .3 -.3 .5 90 50 cm /X Do Q q .9 .3 -.3 .9 60 25 cm /X Do Q");
    pdf_acabar(&p);
    return p;
}

typedef struct lectura {
    uint8_t px[PAGINAS][LADO * LADO * 4];
    int textos[PAGINAS], hallados;
} lectura;

typedef struct tarea {
    bp_doc *d;
    lectura *l;
    int empieza, vueltas;
    bool vacia;
    const lectura *buena;
    int distintas;
} tarea;

static void *leer(void *arg) {
    tarea *t = arg;
    bp_render_opts o;
    memset(&o, 0, sizeof(o));
    for (int v = 0; v < t->vueltas; v++) {
        for (int i = 0; i < PAGINAS; i++) {
            const int p = (i + t->empieza) % PAGINAS;
            o.num_threads = 1 + v % 2;
            if (bp_render_page(t->d, p, LADO, LADO, &o, t->l->px[p])) t->distintas++;
            bp_text_span *s = NULL;
            if (bp_extract_text(t->d, p, &s, &t->l->textos[p])) t->distintas++;
            bp_free_text_spans(s, t->l->textos[p]);
            if (t->vacia) bp_trim_caches(t->d);
        }
        bp_search_hit *h = NULL;
        if (bp_search_text(t->d, "fondo", &h, &t->l->hallados, 100)) t->distintas++;
        bp_free_search_hits(h);
        if (t->buena && memcmp(t->l, t->buena, sizeof(lectura))) t->distintas++;
    }
    return NULL;
}

/* Las tareas a la vez, en hilos con esa pila. */
static void hacer(tarea *t, int n, size_t pila) {
    pthread_t h[HILOS];
    pthread_attr_t a;
    if (pthread_attr_init(&a) || pthread_attr_setstacksize(&a, pila)) exit(2);
    for (int i = 0; i < n; i++)
        if (pthread_create(&h[i], &a, leer, &t[i])) exit(2);
    for (int i = 0; i < n; i++) pthread_join(h[i], NULL);
    pthread_attr_destroy(&a);
}

int main(void) {
    static lectura buena, corta, varias[HILOS];
    pdf doc = pdf_de_prueba();

    bp_doc *d = pdf_abrir(&doc);
    tarea t = {d, &buena, 0, 1, false, NULL, 0};
    hacer(&t, 1, (size_t)8 << 20);
    COMPROBAR(t.distintas == 0 && buena.textos[0] == 1 && buena.textos[1] == 1 && buena.textos[3] == 3 && buena.hallados == 5,
              "con 8 MB: %d fallos; textos %d, %d y %d; hallados %d", t.distintas, buena.textos[0], buena.textos[1],
              buena.textos[3], buena.hallados);

    /* Lo que lleva gastado una página no cambia porque se dibuje o se lea otra, en este hilo o en otro. */
    bp_cuenta mia = {.dec_pagina = 11, .dec_imagenes = 22, .pintura = 33, .sueltas = 44, .pasos = 55}, antes = mia;
    bp_cuenta *const fuera = bp_cuenta_abrir(&mia);
    t = (tarea){d, &corta, 0, 1, false, &buena, 0};
    leer(&t);
    hacer(&t, 1, (size_t)8 << 20);
    COMPROBAR(bp_cuenta_abrir(fuera) == &mia && memcmp(&mia, &antes, sizeof(mia)) == 0 && t.distintas == 0,
              "otra página cambia lo gastado por esta");
    bp_close(d);

    d = pdf_abrir(&doc);
    memset(&corta, 0, sizeof(corta));
    t = (tarea){d, &corta, 0, 1, false, &buena, 0};
    hacer(&t, 1, (size_t)512 << 10);
    COMPROBAR(t.distintas == 0, "con 512 KB de pila sale distinto");
    bp_close(d);

    d = pdf_abrir(&doc);
    d->mem_budget_bytes = (size_t)32 << 20; /* con tan poca, cada página vacía además las cachés al acabar */
    tarea ts[HILOS];
    for (int i = 0; i < HILOS; i++) ts[i] = (tarea){d, &varias[i], i, VUELTAS, i == 3, &buena, 0};
    hacer(ts, HILOS, (size_t)512 << 10);
    for (int i = 0; i < HILOS; i++) COMPROBAR(ts[i].distintas == 0, "hilo %d de %d: %d distintas", i + 1, HILOS, ts[i].distintas);
    bp_close(d);
    pdf_liberar(&doc);
    return resultado("varios_hilos");
}
