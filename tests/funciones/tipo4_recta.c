/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de kripta_ps_recta.inc (Kripta Studios): programas de tipo 4 sin saltos, al azar, por ps_recta_eval y por el intérprete. Las
 * salidas han de ser iguales bit a bit (dos NaN cuentan como iguales), también si faltan valores en la pila, si se llena o si sobran.
 * Uso: kripta_tipo4_recta [PROGRAMAS [SEMILLA]]; sale con 0 si va bien. */
#include "funciones/bp_ps.c"
#include "nivel.h"
#include "prueba.h"

enum { PUNTOS = 24 };

static uint64_t semilla;
static int entre(int a, int b) {
    semilla ^= semilla >> 12;
    semilla ^= semilla << 25;
    semilla ^= semilla >> 27;
    return a + (int)((uint32_t)((semilla * 0x2545F4914F6CDD1Dull) >> 32) % (uint32_t)(b - a + 1));
}

static double entrada(void) {
    static const double raros[] = {0.0, -0.0, 1.0, .5, 1e300, -1e300, 1e-310, 3.0000000000000004, INFINITY};
    return entre(0, 5) ? entre(0, 1 << 20) / 1048576.0 : raros[entre(0, 8)];
}

/* ps_recta_hacer y el intérprete, con las mismas entradas. Devuelve las cuentas que quedan, o -1 si no se puede seguir. */
static int comparar(const char *texto, int n_in, int n_out) {
#if defined(KRIPTA_E1)
    double limites[64]; /* de -1000 a 1000; solo los mira E1, que con estos programas no entra */
    for (int i = 0; i < 64; i++) limites[i] = i & 1 ? 1000.0 : -1000.0;
    bp_ps_func fn;
    memset(&fn, 0, sizeof fn);
    fn.kind = BP_FUNC_TYPE4;
    fn.n_in = n_in;
    fn.n_out = n_out;
    fn.domain = fn.range = limites;
    bp_ps_prog *p = e1_ps_compile_bytes((const uint8_t *)texto, strlen(texto), &fn, 0);
#else
    bp_ps_prog *p = ps_compile_bytes((const uint8_t *)texto, strlen(texto));
#endif
    COMPROBAR(p != NULL, "no compila: %s", texto);
    if (!p) return -1;
    ps_recta *r = ps_recta_hacer(p, n_in, n_out);
    for (int k = 0; r && k < PUNTOS; k++) {
        double in[32], a[16], b[16];
        for (int i = 0; i < n_in; i++) in[i] = entrada();
        ps_prog_exec(p, in, n_in, a, n_out);
        ps_recta_eval(r, in, b);
        for (int i = 0; i < n_out; i++) {
            uint64_t x, y;
            memcpy(&x, &a[i], sizeof(x));
            memcpy(&y, &b[i], sizeof(y));
            const bool nan = (x & INT64_MAX) > 0x7FF0000000000000u && (y & INT64_MAX) > 0x7FF0000000000000u;
            COMPROBAR(x == y || nan, "salida %d de %d: %.17g y %.17g con %d entradas: %s", i, n_out, a[i], b[i], n_in, texto);
        }
    }
    const int quedan = r ? r->n_op : -1;
    free(r);
    ps_prog_free(p);
    return quedan;
}

int main(int argc, char **argv) {
    const int programas = argc > 1 ? atoi(argv[1]) : 20000;
    semilla = argc > 2 ? strtoull(argv[2], NULL, 10) * 2u + 1u : 20261227u;
    /* la tinta de tres componentes que escriben los programas de maquetación: casi todo pila, y siete restas que cuentan */
    const int tinta = comparar("{2 index 1.000000 cvr exch sub 4 1 roll 1 index 1.000000 cvr exch sub 4 1 roll 0 index 1.000000 cvr exch sub 4 1 roll "
                               "1.000000 4 1 roll 7 -1 roll 1.000000 cvr exch sub 7 1 roll 6 -1 roll 1.000000 cvr exch sub 6 1 roll 5 -1 roll 1.000000 "
                               "cvr exch sub 5 1 roll 4 -1 roll 1.000000 cvr exch sub 4 1 roll pop pop pop }", 3, 4);
    COMPROBAR(tinta == 7, "la tinta lleva %d cuentas", tinta);
    COMPROBAR(comparar("{ dup 0.5 gt { pop 1 } if }", 1, 1) == -1, "un programa con saltos no es recto");
    COMPROBAR(comparar("{ dup 3 mul cvi index }", 1, 1) == -1, "el sitio depende de la entrada");
    COMPROBAR(comparar("{ sqrt }", 1, 1) == -1, "sqrt no se sigue");
    int rectos = 0;
    for (int k = 0; k < programas; k++) {
        char t[2048];
        int n = snprintf(t, sizeof t, "{");
        const int largo = entre(1, k % 50 ? 30 : 180), quita = entre(0, 3);
        for (int i = 0; i < largo; i++) {
            static const char *const cuenta[] = {"add", "sub", "mul", "neg", "abs", "cvr", "exch", "dup"};
            const int que = entre(0, 13);
            if (que < 8) n += snprintf(t + n, sizeof t - (size_t)n, " %s", cuenta[que]);
            else if (que == 8) n += snprintf(t + n, sizeof t - (size_t)n, quita ? " %d index" : " pop", entre(-1, 5));
            else if (que == 9) n += snprintf(t + n, sizeof t - (size_t)n, " %d copy", entre(-1, 5));
            else if (que == 10) n += snprintf(t + n, sizeof t - (size_t)n, " %d %d roll", entre(-1, 7), entre(-9, 9));
            else if (que == 11) n += snprintf(t + n, sizeof t - (size_t)n, " roll");
            else n += snprintf(t + n, sizeof t - (size_t)n, " %.6f", entre(-3000, 3000) / 1000.0);
        }
        snprintf(t + n, sizeof t - (size_t)n, " }");
        rectos += comparar(t, entre(0, 6), entre(1, 8)) >= 0;
    }
    COMPROBAR(programas < 100 || rectos > programas / 4, "solo %d de %d programas son rectos", rectos, programas);
    printf("%d de %d programas, sin la pila\n", rectos, programas);
    return resultado("tipo4_recta");
}
