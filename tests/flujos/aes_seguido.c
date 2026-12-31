/* SPDX-License-Identifier: AGPL-3.0-only */
/* AES-CBC de muchos bloques seguidos (Kripta Studios): con las instrucciones de la CPU, con la tabla y bloque a bloque sale
 * lo mismo, con claves de 128 y 256 bits, cualquier longitud y cualquier alineación; y descifrar lo cifrado devuelve el
 * original. Incluye kripta_cifra.c. Sale con 0 si todo va bien. */
#include "../../src/documento/kripta_cifra.c"
#include <stdio.h>

int main(void) {
    static uint8_t claro[5000], cif[5016], x[5016];
    uint64_t z = 197;
    int malas = 0, hechas = 0;
    for (int v = 0; v < 4000; v++) {
        uint8_t clave[32], iv[16], prev[16];
#define AZAR() ((uint32_t)((z = z * 6364136223846793005u + 1442695040888963407u) >> 33))
        for (int i = 0; i < 32; i++) clave[i] = (uint8_t)AZAR();
        for (int i = 0; i < 16; i++) iv[i] = (uint8_t)AZAR();
        const size_t n = (v & 7 ? AZAR() % 300 : AZAR() % 5000), des = AZAR() % 16, ent = n & ~(size_t)15;
        for (size_t i = 0; i < n; i++) claro[i] = (uint8_t)AZAR();
        bp_cf_aes a;
        if (!bp_cf_aes_clave(&a, clave, v & 1 ? 16 : 32)) return 2;
        memcpy(cif, claro, n);
        bp_cf_aes_cbc_cifra(&a, iv, cif, n);
        for (int modo = 0; modo < 3; modo++) {
            if (modo == 1 && !AES_CPU()) continue;
            memcpy(x + des, cif, n);
            memcpy(prev, iv, 16);
            if (modo == 0) bp_cf_aes_cbc_descifra(&a, iv, x + des, n);
            else if (modo == 1) aes_cbc_cpu(&a, prev, x + des, n);
            else aes_cbc_tabla(&a, prev, x + des, n);
            const bool ult = modo == 0 || memcmp(prev, ent ? cif + ent - 16 : iv, 16) == 0;
            hechas++;
            if (memcmp(x + des, claro, ent) || memcmp(x + des + ent, cif + ent, n - ent) || !ult) malas++;
        }
        /* bloque a bloque */
        for (size_t k = 0; k < ent; k += 16) {
            bp_cf_aes_descifra(&a, cif + k, x);
            for (int i = 0; i < 16; i++) x[i] ^= k ? cif[k - 16 + (size_t)i] : iv[i];
            if (memcmp(x, claro + k, 16)) malas++;
        }
    }
    printf("%s: %d descifrados, %d mal; instrucciones de la CPU: %s\n", malas ? "FALLA" : "bien", hechas, malas, AES_CPU() ? "sí" : "no");
    return malas != 0;
}
