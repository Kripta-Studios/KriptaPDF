/* SPDX-License-Identifier: AGPL-3.0-only */
/* PRUEBA_NIVEL: lo que el motor cree que admite la CPU (Kripta Studios). Es la variable con la que elige sus rutas al
 * ejecutar (kripta_arm.h, kripta_x86.h); 0 es lo que admiten todas. EN_CADA_NIVEL ORDEN; repite la orden con cada nivel, del de la CPU
 * al 0, y lo deja como estaba. Donde no hay nada que elegir, la ejecuta una vez. */
#ifndef KRIPTA_NIVEL_H
#define KRIPTA_NIVEL_H

#if defined(__aarch64__) && defined(__linux__)
extern int bp_arm_nivel;
#define PRUEBA_NIVEL bp_arm_nivel
#elif defined(__x86_64__) && defined(__GNUC__)
extern int bp_x86_nivel;
#define PRUEBA_NIVEL bp_x86_nivel
#endif

#ifdef PRUEBA_NIVEL
#include <stdlib.h>
/* Con la variable de entorno PRUEBA_NIVEL, la prueba entera va con ese nivel como mucho. */
__attribute__((constructor)) static void nivel_del_entorno(void) {
    const char *s = getenv("PRUEBA_NIVEL");
    if (s && atoi(s) < PRUEBA_NIVEL) PRUEBA_NIVEL = atoi(s);
}
#define EN_CADA_NIVEL for (int tope_ = PRUEBA_NIVEL, n_ = tope_; n_ >= 0; n_--, PRUEBA_NIVEL = n_ < 0 ? tope_ : n_)
#else
#define PRUEBA_NIVEL 0
#define EN_CADA_NIVEL for (int n_ = 0; n_ < 1; n_++)
#endif

#endif /* KRIPTA_NIVEL_H */
