/* SPDX-License-Identifier: AGPL-3.0-only */
/* Coteja la caja que recibe la lista con el recorrido de todos los puntos ya colocados.
 * La misma prueba corre con la interfaz anterior, que nunca aprovecha los extremos. */
#include "kripta_profile.h"
#define _POSIX_C_SOURCE 200809L
#include "bp_internal.h"
#include <stdatomic.h>

static atomic_int rectas, cambiadas, oblicuas, errores;

static void observar_caja(const bp_path *p, bp_mat m, const bp_pt *e) {
    const bool recta = m.b == 0.0 && m.c == 0.0, cambio = m.a == 0.0 && m.d == 0.0;
    if (!recta && !cambio) {
        atomic_fetch_add(&oblicuas, 1);
        if (e) atomic_fetch_add(&errores, 1);
    }
    if (!e) return;
    atomic_fetch_add(recta ? &rectas : &cambiadas, 1);
    bp_pt bajo = {1e300, 1e300}, alto = {-1e300, -1e300};
    for (int i = 0; i < p->pt_len; i++) {
        bajo.x = fmin(bajo.x, p->pts[i].x);
        bajo.y = fmin(bajo.y, p->pts[i].y);
        alto.x = fmax(alto.x, p->pts[i].x);
        alto.y = fmax(alto.y, p->pts[i].y);
    }
    if (bajo.x != e[0].x || bajo.y != e[0].y || alto.x != e[1].x || alto.y != e[1].y)
        atomic_fetch_add(&errores, 1);
}

#define EXTREMOS(eo, r, g, b, a, bm, w, h, nt, x0, x1, nada, e, ...) (e)
#define bp_ld_relleno_preparar(p, m, ...) \
    (observar_caja((p), (m), EXTREMOS(__VA_ARGS__, NULL, NULL)), bp_ld_relleno_preparar(p, m, __VA_ARGS__))
#include "contenido/bp_render.c"
#undef bp_ld_relleno_preparar
#undef EXTREMOS
#include "prueba.h"

int main(void) {
    static const char *const matrices[] = {
        "1 0 0 1 0 0", "-1 0 0 1 100 0", "0 1 -1 0 100 0", "0 -1 1 0 0 100",
        "1 0.125 0 1 0 0", "1 0 -0.00001 1 0 0", "0.8 -0.6 0.6 0.8 0 40"
    };
    enum { LAD = 620 };
    static uint8_t directa[4 * LAD * LAD], lista[4 * LAD * LAD];
    texto c = {0};
    for (size_t j = 0; j < sizeof(matrices) / sizeof(*matrices); j++) {
        poner(&c, "q %s cm BT /F 2 Tf\n", matrices[j]);
        for (int i = 0; i < 40; i++)
            poner(&c, "1 0 0 1 %d.375 %d.625 Tm (jOoilQXy %c) Tj\n", 8 * (i % 12) - 1, 2 * i + 4, 'A' + i % 26);
        poner(&c, "ET Q\n");
    }
    pdf p = {0};
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&p, "<< /Type /Pages /Count 1 /Kids [3 0 R] >>");
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R "
                   "/Resources << /Font << /F << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> >> >> >>");
    pdf_contenido(&p, c.b);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, LAD, LAD, 1, directa);
    for (int h = 2; h <= 8; h *= 2) {
        dibujar(d, 0, LAD, LAD, h, lista);
        COMPROBAR(!memcmp(directa, lista, sizeof(lista)), "dibujo distinto con %d hilos", h);
    }
    printf("%d rectas, %d con cambio de ejes, %d oblicuas, %d errores\n",
           atomic_load(&rectas), atomic_load(&cambiadas), atomic_load(&oblicuas), atomic_load(&errores));
    COMPROBAR(rectas > 0 && cambiadas > 0, "no se han aprovechado ambas orientaciones de la caja");
    COMPROBAR(oblicuas > 0 && errores == 0, "revisar los extremos o la vuelta al recorrido de todos los puntos");
    bp_close(d);
    pdf_liberar(&p);
    free(c.b);
    return resultado("caja_letras");
}
