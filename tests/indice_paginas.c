/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba del índice de páginas en árboles muy hondos (Kripta Studios; ISO 32000-1, 7.7.3).
 *  - Un nodo que se contiene a sí mismo no tiene páginas: pedir una da error todas las veces, con cualquier número de hilos,
 *    y el documento no se queda con nada del índice que no se pudo hacer.
 *  - Un árbol de 40 niveles sí la tiene: sale verde, y su /MediaBox es el heredado de la raíz.
 * Sale con 0 si todo va bien. */
#include "bp_internal.h"
#include "prueba.h"

enum { LADO = 32, NIVELES = 40, VECES = 6 };

static void comprobar_vacio(const bp_doc *d, int vez) {
    const bp_page_tree_index *t = &d->tree_idx;
    COMPROBAR(!t->built && t->count == 0, "intento %d: hay índice de un árbol sin páginas", vez);
    COMPROBAR(!t->page_objs && !t->mb_pages && !t->mb_rects && !t->rot_pages && !t->rot_vals && !t->res_pages && !t->res_objs
                  && !t->res_node_objs && !t->crop_pages && !t->crop_ind && !t->crop_rects,
              "intento %d: queda memoria del índice que no se pudo hacer", vez);
}

static void probar_ciclo(void) {
    pdf p = {0};
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&p, "<< /Type /Pages /Count 1 /Kids [2 0 R] /MediaBox [0 0 32 32] /Rotate 90 /Resources << >>"
                   " /CropBox [0 0 16 16] >>");
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    static uint8_t a[LADO * LADO * 4];
    for (int i = 0; i < VECES; i++) {
        bp_render_opts o;
        memset(&o, 0, sizeof(o));
        o.num_threads = i & 1 ? 8 : 1;
        COMPROBAR(bp_render_page(d, 0, LADO, LADO, &o, a) != 0, "intento %d: se dibuja una página que no existe", i);
        comprobar_vacio(d, i);
    }
    bp_close(d);
    pdf_liberar(&p);
}

static void probar_hondo(void) {
    pdf p = {0};
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R >>");
    for (int i = 0; i < NIVELES; i++) {
        pdf_objeto(&p, "<< /Type /Pages /Count 1 /Kids [%d 0 R]%s >>", 3 + i, i ? "" : " /MediaBox [0 0 32 32]");
    }
    pdf_objeto(&p, "<< /Type /Page /Parent %d 0 R /Contents %d 0 R >>", 1 + NIVELES, 3 + NIVELES);
    pdf_contenido(&p, "0 1 0 rg 0 0 32 32 re f");
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    static uint8_t a[LADO * LADO * 4];
    dibujar_igual(d, 0, LADO, a);
    comprobar_punto(a, LADO, 0, 16, 16, (const uint8_t[3]){0, 255, 0}, 0);
    comprobar_punto(a, LADO, 0, 30, 30, (const uint8_t[3]){0, 255, 0}, 0);
    COMPROBAR(d->tree_idx.built && d->tree_idx.count == 1, "árbol de %d niveles sin índice", NIVELES);
    bp_close(d);
    pdf_liberar(&p);
}

int main(void) {
    probar_ciclo();
    probar_hondo();
    return resultado("indice_paginas");
}
