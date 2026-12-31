/* SPDX-License-Identifier: AGPL-3.0-only */
/* Lo que admite la CPU, en Linux y Android con arm64 (Kripta Studios): ver kripta_arm.h. */
#include "sistema/kripta_arm.h"

#if defined(__aarch64__) && defined(__linux__)
#include <sys/auxv.h>
int bp_arm_nivel, bp_arm_aes;

__attribute__((constructor)) static void bp_arm_mira(void) {
    const unsigned long c = getauxval(AT_HWCAP);
    bp_arm_nivel = c >> 22 & 1; /* HWCAP_SVE, que no está en todas las cabeceras */
    bp_arm_aes = c >> 3 & 1;    /* HWCAP_AES */
}
#else
int bp_arm_nivel, bp_arm_aes = 1; /* solo se mira si el compilador ya cuenta con ellas */
#endif
