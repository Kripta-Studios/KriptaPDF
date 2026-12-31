/* SPDX-License-Identifier: AGPL-3.0-only */
/* P6 (Kripta Studios, 2026-12-18). Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie). Se incluye tras
 * bp_internal.h, solo con KRIPTA_P6. La implementación está en src/sistema/kripta_hilos_trozos.inc (unidad bp_rast.c).
 *
 *   bp_p_repartir(fn, ctx, m, nt): ejecuta fn(ctx, k) para k = 0..m-1, cada trozo exactamente
 *   una vez, con hasta nt hilos (el llamador incluido) que toman el trozo siguiente de un
 *   contador atómico. Vuelve cuando han terminado todos. Las tareas no pueden esperarse entre sí.
 *   Los hilos son los del grupo persistente de V4P (bp_v4_lanzar). Si el grupo está ocupado
 *   (llamada anidada o de otro documento), bp_v4_lanzar crea un hilo por tarea, como K0.
 *
 *   bp_p_trozos(len, nt): cuántos trozos usar para len filas con nt hilos: uno por hilo, como las
 *   bandas de K0, sin pasar de len (y siempre 1 al menos).
 *   bp_p_trozos_finos(len, nt): el doble, para filas que cuesta poco empezar. Con núcleos rápidos y lentos en la misma
 *   máquina, un trozo por hilo acaba cuando acaba el del más lento; con dos, los rápidos toman más.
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

static inline int bp_p_trozos_finos(int len, int nt) { return bp_p_trozos(len, nt > 1 && nt <= 64 ? 2 * nt : nt); }

static inline void bp_p_banda(int a, int len, int m, int k, int *y0, int *y1) {
    *y0 = a + (int)((int64_t)len * k / m);
    *y1 = a + (int)((int64_t)len * (k + 1) / m);
}

#endif /* KRIPTA_P_H */
