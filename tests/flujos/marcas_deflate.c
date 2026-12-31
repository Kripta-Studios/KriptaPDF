/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de pf_sin_marcas (Kripta Studios): el Deflate en paralelo deja cada byte en 16 bits, y los que dependen de la ventana
 * anterior, con el bit alto puesto. Se resuelven con una tabla; los bloques sin ninguna marca se empaquetan de golpe. Tiene que
 * dar lo mismo que la tabla con cualquier nivel de instrucciones, cualquier longitud y las marcas en cualquier sitio, también
 * escribiendo encima de la entrada, como en el motor, y sin tocar nada detrás. Sale con 0 si va bien. */
#include "flujos/bp_par_flate.c"
#include "prueba.h"

enum { N = 700, DETRAS = 64 };

static uint32_t azar(void) {
    static uint64_t g = 20261225u;
    g ^= g >> 12;
    g ^= g << 25;
    g ^= g >> 27;
    return (uint32_t)((g * 0x2545F4914F6CDD1DULL) >> 32);
}

int main(void) {
    static uint8_t tabla[65536];
    static uint16_t entrada[N + DETRAS], sitio[N + DETRAS];
    static uint8_t aparte[N + DETRAS];
    for (int i = 0; i < 65536; i++) tabla[i] = i < 256 ? (uint8_t)i : (uint8_t)azar();
    long hechos = 0;
    EN_CADA_NIVEL {
        for (int v = 0; v < 20000; v++) {
            const size_t n = azar() % (N + 1);
            const uint32_t una_de = (const uint32_t[4]){0, 1, 9, 200}[v & 3];      /* marcas: ninguna, todas, una de cada tantas */
            for (size_t i = 0; i < N + DETRAS; i++) {
                entrada[i] = una_de && azar() % una_de == 0 ? (uint16_t)(0x8000u | (azar() & 0x7FFFu)) : (uint16_t)(azar() & 0xFFu);
                aparte[i] = 0xA5;
            }
            memcpy(sitio, entrada, sizeof(sitio));
            const size_t a = pf_sin_marcas(entrada, aparte, n, tabla), b = pf_sin_marcas(sitio, (uint8_t *)sitio, n, tabla);
            bool bien = a <= n && a == b;
            for (size_t i = 0; bien && i < a; i++) bien = aparte[i] == tabla[entrada[i]] && ((uint8_t *)sitio)[i] == aparte[i];
            for (size_t i = a; bien && i < N + DETRAS; i++) bien = aparte[i] == 0xA5;
            for (size_t i = (a + 1) / 2; bien && i < N + DETRAS; i++) bien = sitio[i] == entrada[i];
            COMPROBAR(bien, "nivel %d, %zu elementos, marcas de tipo %d", PRUEBA_NIVEL, n, v & 3);
            if (!bien) return resultado("marcas_deflate");
            hechos += (long)a;
        }
    }
    printf("%ld elementos en bloques\n", hechos);
    return resultado("marcas_deflate");
}
