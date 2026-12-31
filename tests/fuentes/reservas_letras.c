/* SPDX-License-Identifier: AGPL-3.0-only */
/* Una cadena por letra. El intérprete puede reutilizar la memoria del trayecto ya pintado o copiado.
 * La lista crece y se lee en otros hilos. Compara con la pintura directa. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <stdlib.h>
#include <string.h>
#include "sistema/kripta_reserva.h"

static int trayectos;
static void contar(const char *nombre) {
    if (strcmp(nombre, "bp_path_grow_pts") == 0 || strcmp(nombre, "bp_path_grow_subs") == 0)
        __atomic_fetch_add(&trayectos, 1, __ATOMIC_RELAXED);
}
/* Al entrar por bp_realloc se mantiene la cuenta de los fallos de memoria de la página. */
#undef realloc
#define realloc(p, n) (contar(__func__), bp_realloc(p, n))
#include "dibujo/bp_rast.c"
#undef realloc

#include "prueba.h"

int main(void) {
    enum { LAD = 620, FILAS = 36, COLUMNAS = 40, N = FILAS * COLUMNAS };
    static uint8_t directa[LAD * LAD * 4], lista[LAD * LAD * 4];
    texto c = {0};
    poner(&c, "BT /F 2 Tf\n");
    for (int i = 0; i < N; i++) {
        poner(&c, "1 0 0 1 %d %d Tm (%c) Tj\n", 2 + i % COLUMNAS * 2, 4 + i / COLUMNAS * 2, "OoAe"[i % 4]);
    }
    poner(&c, "ET");
    pdf p = {0};
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&p, "<< /Type /Pages /Count 1 /Kids [3 0 R] >>");
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R "
                   "/Resources << /Font << /F << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> >> >> >>");
    pdf_contenido(&p, c.b);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, LAD, LAD, 1, directa);
    int tinta = 0;
    for (size_t j = 0; j < sizeof(directa); j += 4) tinta += directa[j] < 128;
    COMPROBAR(tinta > N, "faltan letras: %d píxeles oscuros", tinta);
    for (int h = 1; h <= 8; h *= 2) {
        __atomic_store_n(&trayectos, 0, __ATOMIC_RELAXED);
        dibujar(d, 0, LAD, LAD, h, lista);
        int t = __atomic_load_n(&trayectos, __ATOMIC_RELAXED);
        printf("%d hilos, %d reservas para %d letras\n", h, t, N);
        COMPROBAR(t > 0 && t < 64, "%d reservas de trabajo con %d hilos", t, h);
        COMPROBAR(!memcmp(directa, lista, sizeof(lista)), "dibujo distinto con %d hilos", h);
    }
    bp_close(d);
    pdf_liberar(&p);
    free(c.b);
    return resultado("reservas_letras");
}
