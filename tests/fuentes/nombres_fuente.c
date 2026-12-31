/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de la tabla de nombres de una fuente (kfp_indexar, en src/fuentes/kripta_fnt_prog.c). Incluye ese fichero. Con fuentes de nombres
 * al azar, repetidos, vacíos, largos y hechos para que choquen todos:
 *  1. Buscar un nombre con la tabla, u ordenados si chocan demasiado, da lo mismo que recorrerlos: el valor menor o -1.
 *  2. Lo mismo con el GID de cada clave, también si son pocas y grandes, y entonces no se reserva una tabla hasta la mayor.
 *  3. Los nombres de la AGL y de la codificación de Macintosh se encuentran todos.
 *  4. Los nombres de las letras de los campos (kripta_anot_letras.inc) dan su Unicode.
 * Sale con 0 si todo va bien. */
#include "fuentes/kripta_fnt_prog.c"
#include "contenido/kripta_anot_letras.inc"

#include <stdio.h>

static uint32_t semilla = 2463534242u;
static uint32_t azar(void) {
    semilla ^= semilla << 13;
    semilla ^= semilla >> 17;
    semilla ^= semilla << 5;
    return semilla;
}
static int fallos;

/* Un nombre de la clase dada, de menos de 64 bytes. */
static uint32_t nombre(char *s, int clase, uint32_t k) {
    switch (clase) {
    case 0: return (uint32_t)sprintf(s, "%s", kfd_agl[k % KFD_N_AGL].nombre);
    case 1: return (uint32_t)sprintf(s, "g%u", k % 97u);
    case 2: return (uint32_t)sprintf(s, "%.*s", (int)(k % 5u), "aaaa");
    default: return (uint32_t)sprintf(s, "un_mismo_comienzo%06uel_mismo_final", k % 5000u); /* la huella no ve lo de en medio */
    }
}

/* Una TrueType con n nombres propios en su post de formato 2.0; o, con t1, una Type 1 con esos nombres. */
static void probar(int n, int clase, bool t1, bool chocan, bool lejos) {
    uint8_t *d = (uint8_t *)calloc((size_t)n + 1u, 72);
    kfp_fuente f = {0};
    f.t1_cs = calloc((size_t)n + 1u, sizeof(*f.t1_cs));
    if (!d || !f.t1_cs) exit(2);
    size_t p = 34 + 2u * (size_t)n;
    d[1] = 2;
    d[32] = (uint8_t)(n >> 8);
    d[33] = (uint8_t)n;
    for (int i = 0; i < n; i++) {
        const uint32_t idx = lejos && azar() % 2u ? 65535u - azar() % 9u : azar() % (300u + (uint32_t)n);
        d[34 + 2 * i] = (uint8_t)(idx >> 8);
        d[35 + 2 * i] = (uint8_t)idx;
        char s[64];
        const uint32_t l = nombre(s, clase, azar());
        d[p] = (uint8_t)l;
        memcpy(d + p + 1, s, l);
        f.t1_cs[i].nom_off = (uint32_t)p + 1u;
        f.t1_cs[i].nom_len = (uint16_t)l;
        p += 1u + l;
    }
    f.clase = t1 ? KFP_TYPE1 : KFP_GLYF;
    f.n_glifos = n;
    f.t1_priv = d;
    f.post = (kfp_buf){d, p};
    kfp_indice *ix = kfp_indexar(&f);
    if (!ix) exit(2);
    uint32_t nc[2] = {0, 0};
    kfp_recorrer_claves(&f, kfp_contar_clave, nc);
    if (ix->n_claves > 2u * nc[0] + 512u || (lejos && n >= 64 && n < 3000 && !t1 && !ix->sueltas)) fprintf(stderr, "mal: %u claves para %d glifos\n", ix->n_claves, n), fallos++;
    if (!ix->tabla != chocan) fprintf(stderr, "mal: %d nombres de la clase %d, %s tabla\n", n, clase, ix->tabla ? "con" : "sin"), fallos++;
    for (int k = 0; k < 4000; k++) {
        char s[64];
        s[nombre(s, k % 8 ? clase : 1, azar())] = 0;
        kfp_nom q = {(const uint8_t *)s, (uint32_t)strlen(s), -1};
        kfp_busca_clave c = {lejos && k % 2 ? 65535u - azar() % 12u : azar() % (400u + (uint32_t)n), -1};
        kfp_recorrer_nombres(&f, kfp_igual_nom, &q);
        kfp_recorrer_claves(&f, kfp_igual_clave, &c);
        f.ind = ix;
        const int v = kfp_nom_buscar(&f, s), g = kfp_clave_gid(&f, c.clave);
        f.ind = NULL;
        if (v != q.v || g != c.gid) fprintf(stderr, "mal: %s, %d y es %d; clave %u, %d y es %d\n", s, v, q.v, c.clave, g, c.gid), fallos++;
    }
    kfp_indice_liberar(ix);
    free(f.t1_cs);
    free(d);
}

int main(void) {
    static const int cuantos[] = {0, 1, 7, 64, 300, 3000};
    for (size_t i = 0; i < sizeof(cuantos) / sizeof(cuantos[0]); i++)
        for (int clase = 0; clase < 4; clase++)
            for (int t1 = 0; t1 < 4; t1++) probar(cuantos[i], clase, t1 % 2 != 0, clase == 3 && cuantos[i] >= 64, t1 >= 2);
    for (size_t i = 0; i < KFD_N_AGL; i++) {
        char s[96];
        snprintf(s, sizeof(s), "%s%s", kfd_agl[i].nombre, i % 2 ? ".alt" : "");
        if (kfp_unicode_de_nombre(s) != kfd_agl[i].cp) fprintf(stderr, "mal: %s\n", s), fallos++;
    }
    for (size_t i = 0; i < sizeof(bp_campo_letras) / sizeof(bp_campo_letras[0]); i++)
        if (kfp_unicode_de_nombre(bp_campo_letras[i].nombre) != bp_campo_letras[i].u) fprintf(stderr, "mal: %s\n", bp_campo_letras[i].nombre), fallos++;
    for (int c = 0; c < 256; c++) {
        int g = 0;
        while (strcmp(kfd_macroman[g], kfd_macroman[c]) != 0) g++;
        if (kfp_codigo_mac(kfd_macroman[c]) != g) fprintf(stderr, "mal: codigo %d de Macintosh\n", c), fallos++;
    }
    printf("%d fallos\n", fallos);
    return fallos != 0;
}
