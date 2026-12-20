/* SPDX-License-Identifier: AGPL-3.0-only */
/* P6 (Kripta Studios, 2026-12-18). Obra derivada de
 * Kret-PDF-Engine v0.1.0 (no0bie). bp_rast.c, bp_render.c y bp_mesh_pat.c incluyen esta cabecera tras bp_internal.h, solo si
 * KRIPTA_P6 está definida. La implementación está en src/kripta_p_hilos.inc
 * (unidad bp_rast.c).
 *
 *   bp_p_repartir(fn, ctx, m, nt): ejecuta fn(ctx, k) para k = 0..m-1, cada trozo exactamente
 *   una vez, con hasta nt hilos (el llamador incluido) que toman el trozo siguiente de un
 *   contador atómico. Vuelve cuando han terminado todos. Las tareas no pueden esperarse entre sí.
 *     - Con KRIPTA_P6 los hilos son de un grupo persistente (se crean una vez por proceso). Si el
 *       grupo está ocupado (llamada anidada o de otro documento), se usa la ruta de abajo.
 *     - Sin P6 (o grupo ocupado): nt-1 hilos nuevos por llamada, como K0 (bp_pthread_create_small);
 *       si alguno no se crea, los demás (y el llamador) se quedan sus trozos: no se pierde ninguno.
 *
 *   bp_p_trozos(len, nt): cuántos trozos usar para len filas con nt hilos: nt, la partición de
 *   K0 (banda k = trozo k).
 *   bp_p_banda(a, len, m, k, &y0, &y1): filas del trozo k, con la fórmula de K0. */
#ifndef KRIPTA_P_H
#define KRIPTA_P_H

#include <stdint.h>

typedef void (*bp_p_trozo_fn)(void *ctx, int trozo);
void bp_p_repartir(bp_p_trozo_fn fn, void *ctx, int m, int nt);

static inline int bp_p_trozos(int len, int nt) {
    if (nt < 1) nt = 1;
    return nt < len ? nt : (len > 0 ? len : 1);
}

static inline void bp_p_banda(int a, int len, int m, int k, int *y0, int *y1) {
    *y0 = a + (int)((int64_t)len * k / m);
    *y1 = a + (int)((int64_t)len * (k + 1) / m);
}

#endif /* KRIPTA_P_H */
