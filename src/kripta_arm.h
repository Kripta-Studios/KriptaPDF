/* SPDX-License-Identifier: AGPL-3.0-only */
/* arm64: lo que se elige al ejecutar (Kripta Studios). Lo de x86-64, en kripta_x86.h.
 *
 * bp_arm_nivel, que se mira una vez antes de main (kripta_arm.c): 0, NEON, como todas; 1, además SVE, que
 * solo usa el motor compilado con GCC (con clang no gana nada). tests/nivel.h lo baja para comparar las rutas.
 * bp_arm_aes: si hay instrucciones de AES (kripta_cifra.c).
 * FEAT_RDM (sqrdmlah) no se elige aquí: en un Neoverse-V3, con dos copias de cada cadena de 16 bits,
 * clang empata con sqrdmulh y una suma, y GCC 13 pierde un 6 %. */
#pragma once

extern int bp_arm_nivel, bp_arm_aes;
