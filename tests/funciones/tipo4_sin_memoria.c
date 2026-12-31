/* SPDX-License-Identifier: AGPL-3.0-only */
/* Funciones de tipo 4 cuando falta memoria al compilarlas (Kripta Studios; dag_intern y sym_exec_items, bp_ps.c). Los nodos que no se
 * pueden crear no entran en la pila simbólica: la función no se compila, o se queda sin sus atajos y da los mismos números. Falla una
 * reserva, o doscientas seguidas, empezando en cada una de las que hace bp_func_compile; después, con memoria, sale lo de siempre. Vale
 * también con los saneadores: las reservas que fallan son las de bp_ps.c, que se incluye aquí. */
#include <errno.h>
#include <stdlib.h>
#include "prueba.h"

static int activo, cuenta, cual, seguidas;
static bool falla(void) {
    if (!activo) return false;
    const int i = cuenta++;
    if (i < cual || i >= cual + seguidas) return false;
    errno = ENOMEM;
    return true;
}
static void *falla_malloc(size_t n) { return falla() ? NULL : malloc(n); }
static void *falla_calloc(size_t a, size_t b) { return falla() ? NULL : calloc(a, b); }
static void *falla_realloc(void *p, size_t n) { return falla() ? NULL : realloc(p, n); }
#define malloc falla_malloc
#define calloc falla_calloc
#define realloc falla_realloc
#include "funciones/bp_ps.c"

enum { PUNTOS = 12 };

/* Bloques seguidos, que se resumen para juntarlos: cada uno empieza por lo que mira los nodos de la pila. %d, su número. */
static const struct { const char *nombre, *bloque; int veces; } CASOS[] = {
    {"index", " 1 index 0.7 lt { 0.01 add } if", 40},
    {"copy", " 2 copy lt { 0.01 add } if", 40},
    {"roll", " 2 1 roll 2 1 roll dup 0.9 lt { 0.01 add } if", 40},
    {"cvr", " cvr dup 0.9 lt { 0.01 add } if", 40},
    {"not", " not not dup 9 lt { 1 add } if", 40},
    {"and", " dup dup and 9 lt { 1 add } if", 40},
    {"or", " dup dup or 9 lt { 1 add } if", 40},
    {"xor", " dup dup xor 9 lt { 1 add } if", 40},
    {"booleanos", " true { 0.01 add } if dup 0.9 lt true and { 0.01 add } if", 20},
    {"ifelse", " dup 0.5 lt { 0.01 add } { exch 0.02 add exch } ifelse", 40},
    {"dos pasos", " dup 0.9 lt { 0.01 add } if 1 index 0.8 lt { exch 0.02 add exch } if", 20},
    {"muchos nodos", " 1 index 0.%03d lt { 0.0%03d add } if", 200},
    {"muchos nodos, con copy", " 2 copy 0.%03d add lt { 0.0%03d add 12 index pop } if", 200},
};
enum { N = sizeof(CASOS) / sizeof(CASOS[0]) };

static bool valores(const bp_ps_func *f, double v[PUNTOS]) {
    bool bien = true;
    for (int i = 0; i < PUNTOS; i++) {
        const double in[2] = {(double)(i * 5 % PUNTOS) / (PUNTOS - 1), (double)i / (PUNTOS - 1)};
        v[i] = -1.0;
        bp_func_eval(f, in, 2, &v[i], 1);
        bien &= isfinite(v[i]) != 0;
    }
    return bien;
}

int main(void) {
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 9 9] >>");
    for (int c = 0; c < N; c++) {
        texto t = {0};
        poner(&t, "{");
        for (int k = 0; k < 14; k++) poner(&t, " 0"); /* fondo para que ninguno se quede sin pila */
        poner(&t, " 16 -2 roll");
        for (int k = 0; k < CASOS[c].veces; k++) poner(&t, CASOS[c].bloque, k + 1, k + 1);
        poner(&t, " 16 1 roll");
        for (int k = 0; k < 15; k++) poner(&t, " pop");
        poner(&t, " }");
        pdf_flujo(&p, t.b, t.n, "/FunctionType 4 /Domain [0 1 0 1] /Range [-1000 1000]");
        free(t.b);
    }
    pdf_acabar(&p);
    const char *solo = getenv("PRUEBA_CASO");
    for (int c = solo ? atoi(solo) : 0; c < (solo ? atoi(solo) + 1 : N); c++) {
        double bueno[PUNTOS], v[PUNTOS];
        int total = 0, sin = 0, distintas = 0, despues = 0;
        for (int modo = 0; modo < 2; modo++) {
            seguidas = modo ? 200 : 1;
            for (cual = modo ? 0 : -1; cual < total || cual < 0; cual++) { /* la primera, sin fallos */
                bp_doc *d = pdf_abrir(&p);
                bp_arena a;
                bp_arena_init(&a, 0);
                bp_val *fv = d ? bp_load_obj(d, &a, 4 + c) : NULL;
                if (cual < 0) seguidas = 0;
                cuenta = 0;
                activo = 1;
                bp_ps_func *f = fv ? bp_func_compile(d, &a, fv) : NULL;
                activo = 0;
                if (cual < 0) {
                    total = cuenta;
                    seguidas = 1;
                    COMPROBAR(f && valores(f, bueno), "%s: no se compila", CASOS[c].nombre);
                } else {
                    if (!f) sin++;
                    else if (!valores(f, v) || memcmp(v, bueno, sizeof(v)) != 0) distintas++;
                    bp_ps_func *g = bp_func_compile(d, &a, fv);
                    if (!g || !valores(g, v) || memcmp(v, bueno, sizeof(v)) != 0) despues++;
                    bp_func_free(g);
                }
                bp_func_free(f);
                bp_arena_free(&a);
                bp_close(d);
            }
        }
        if (getenv("PRUEBA_VER")) printf("%s: %d reservas, sin compilar %d, primer valor %g\n", CASOS[c].nombre, total, sin, bueno[3]);
        COMPROBAR(total > 10, "%s: solo %d reservas", CASOS[c].nombre, total);
        COMPROBAR(distintas == 0, "%s: con fallos, %d veces da otros números", CASOS[c].nombre, distintas);
        COMPROBAR(despues == 0, "%s: ya con memoria, %d veces da otros números", CASOS[c].nombre, despues);
    }
    pdf_liberar(&p);
    return resultado("tipo4_sin_memoria");
}
