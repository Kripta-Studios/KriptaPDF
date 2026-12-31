/* SPDX-License-Identifier: AGPL-3.0-only */
/* Los /JBIG2Globals guardados (Kripta Studios; kripta_jbig2_g, ITU-T T.88): una imagen descodificada a partir de los globales
 * que dejó otra tiene que dar los mismos bytes, y dejar el mismo trabajo, que descodificándolo todo, sea cual sea el trabajo
 * que se le dé: también cuando se acaba a medias, que entonces lo guardado no vale y se hace como siempre. No se guardan unos
 * globales cortados, ni los que dibujan en la página; lo guardado no cambia al usarlo, y al soltarlo no queda memoria pedida.
 * Tampoco se guardan si el sistema niega una reserva mientras se descodifican: se hace fallar cada una, y lo que quede guardado
 * tiene que ser lo mismo que sin fallos. Sale con 0 si todo va bien. */
#include "prueba.h"

/* El descodificador, contando los bytes que tiene pedidos. */
#define CUOTA ((size_t)64 << 20)
static size_t pedidos;
static long reservas, falla_en; /* las que van, y la que el sistema niega (0: ninguna) */

typedef union cabecera {
    size_t n;
    max_align_t alineada;
} cabecera;

static void *cuenta_malloc(size_t n) {
    if (++reservas == falla_en) return NULL;
    cabecera *c = (cabecera *)calloc(1, sizeof(cabecera) + n);
    if (!c) return NULL;
    c->n = n;
    pedidos += n;
    return c + 1;
}

static void *cuenta_calloc(size_t n, size_t tam) { return cuenta_malloc(n * tam); }

static void cuenta_free(void *p) {
    if (!p) return;
    cabecera *c = (cabecera *)p - 1;
    pedidos -= c->n;
    free(c);
}

#define kripta_jbig2 jbig2_de_prueba
#define kripta_jbig2_g jbig2_g_de_prueba
#define kripta_jbig2_glob_vale glob_vale_de_prueba
#define kripta_jbig2_glob_bytes glob_bytes_de_prueba
#define kripta_jbig2_glob_soltar glob_soltar_de_prueba
#define malloc cuenta_malloc
#define calloc cuenta_calloc
#define free cuenta_free
#include "imagen/kripta_jbig2.c"
#undef malloc
#undef calloc
#undef free

#include "jbig2_segmentos.h"

static bool iguales(const uint8_t *a, const uint8_t *b, size_t n) {
    return (!a && !b) || (a && b && memcmp(a, b, n) == 0);
}

/* La imagen d de w x h con los globales g. guarda: 1 si se espera que queden guardados, 0 si no, -1 si da igual. Devuelve cuántas cuotas han usado lo
 * guardado. */
static int caso(const char *nombre, const uint8_t *g, size_t ng, const uint8_t *d, size_t nd, int w, int h, int guarda) {
    const size_t bytes = ((size_t)w + 7u) / 8u * (size_t)h;
    const int64_t todo = (int64_t)1 << 30;
    int usados = 0;
    pedidos = 0;
    int64_t q0 = todo, q1 = todo;
    uint8_t *ref = jbig2_de_prueba(d, nd, g, ng, w, h, &q0);
    struct kripta_jbig2_glob *G = NULL;
    uint8_t *a = jbig2_g_de_prueba(d, nd, g, ng, w, h, &q1, NULL, &G);
    COMPROBAR(q1 == q0 && iguales(ref, a, bytes), "%s: al guardar los globales no sale lo mismo", nombre);
    cuenta_free(a);
    COMPROBAR(guarda < 0 || (G != NULL) == (guarda > 0), "%s: los globales %s", nombre, G ? "se han guardado" : "no se han guardado");
    if (G) {
        const int64_t wg = G->trabajo, total = todo - q0;
        COMPROBAR(wg > 0 && wg <= total, "%s: los globales cuestan %lld de %lld", nombre, (long long)wg, (long long)total);
        COMPROBAR(!glob_vale_de_prueba(G, wg) && glob_vale_de_prueba(G, wg + 1), "%s: lo guardado vale con el trabajo que no toca",
                  nombre);
        COMPROBAR(glob_bytes_de_prueba(G) == pedidos - (ref ? bytes : 0), "%s: lo guardado dice ocupar %zu y hay %zu pedidos", nombre,
                  glob_bytes_de_prueba(G), pedidos - (ref ? bytes : 0));
        /* Con cada trabajo: como siempre, y con lo guardado si vale. */
        int64_t cuotas[320];
        int n = 0;
        const int64_t sueltas[] = {1, 2, wg / 3, wg / 2, wg - 1, wg, (wg + total) / 2, total - 2, total - 1, total, total + 1, total + 64,
                                   2 * total, todo};
        for (size_t i = 0; i < sizeof(sueltas) / sizeof(sueltas[0]); i++) cuotas[n++] = sueltas[i];
        for (int i = 1; i <= 150; i++) cuotas[n++] = wg + i;                       /* justo al acabar los globales */
        for (int i = 1; i <= 150; i++) cuotas[n++] = wg + (total - wg) * i / 151; /* y a lo largo de los datos */
        for (int i = 0; i < n; i++) {
            const int64_t t = cuotas[i];
            if (t <= 0) continue;
            int64_t qa = t, qb = t;
            const bool vale = glob_vale_de_prueba(G, t);
            uint8_t *x = jbig2_de_prueba(d, nd, g, ng, w, h, &qa);
            uint8_t *y = vale ? jbig2_g_de_prueba(d, nd, NULL, 0, w, h, &qb, G, NULL) : jbig2_g_de_prueba(d, nd, g, ng, w, h, &qb, NULL, NULL);
            COMPROBAR(qa == qb, "%s, trabajo %lld: quedan %lld y con lo guardado %lld", nombre, (long long)t, (long long)qa, (long long)qb);
            COMPROBAR(iguales(x, y, bytes), "%s, trabajo %lld: con lo guardado no sale la misma imagen", nombre, (long long)t);
            usados += vale;
            cuenta_free(x);
            cuenta_free(y);
        }
        /* Otra vez con todo el trabajo: lo guardado sigue como estaba. */
        int64_t q2 = todo;
        uint8_t *z = jbig2_g_de_prueba(d, nd, NULL, 0, w, h, &q2, G, NULL);
        COMPROBAR(q2 == q0 && iguales(ref, z, bytes), "%s: lo guardado ha cambiado al usarlo", nombre);
        cuenta_free(z);
        /* Con otra cuota de memoria no vale. */
        j2_mem = CUOTA / 2;
        COMPROBAR(!glob_vale_de_prueba(G, todo), "%s: lo guardado vale con otra cuota de memoria", nombre);
        j2_mem = CUOTA;
        /* Y unos globales que se cortan no se guardan. */
        struct kripta_jbig2_glob *cortado = NULL;
        int64_t q3 = wg;
        cuenta_free(jbig2_g_de_prueba(d, nd, g, ng, w, h, &q3, NULL, &cortado));
        COMPROBAR(cortado == NULL, "%s: se guardan unos globales cortados a medias", nombre);
        glob_soltar_de_prueba(cortado);
        /* Ni los que se quedan sin una reserva del sistema: las de los globales son las primeras (las que hace sin datos), y
         * detrás van las dos de guardarlos. Si falla una de después, lo guardado es lo de siempre. */
        int64_t q4 = todo;
        reservas = 0;
        cuenta_free(jbig2_g_de_prueba((const uint8_t *)"", 0, g, ng, w, h, &q4, NULL, NULL));
        const long de_globales = reservas;
        reservas = 0;
        q4 = todo;
        cuenta_free(jbig2_g_de_prueba(d, nd, g, ng, w, h, &q4, NULL, NULL));
        const long todas = reservas, paso = todas > 600 ? todas / 300 : 1;
        COMPROBAR(de_globales > 0 && de_globales < todas, "%s: %ld reservas en los globales de %ld", nombre, de_globales, todas);
        for (long k = 1; k <= todas + 2; k += k < 200 || (k > de_globales - 100 && k < de_globales + 100) ? 1 : paso) {
            struct kripta_jbig2_glob *F = NULL;
            int64_t q5 = todo;
            reservas = 0;
            falla_en = k;
            uint8_t *f = jbig2_g_de_prueba(d, nd, g, ng, w, h, &q5, NULL, &F);
            falla_en = 0;
            cuenta_free(f);
            COMPROBAR(k > de_globales + 2 || F == NULL, "%s: se guardan los globales sin la reserva %ld de sus %ld", nombre, k,
                      de_globales);
            COMPROBAR(k <= de_globales + 2 || F != NULL, "%s: no se guardan los globales al fallar la reserva %ld, que no es suya",
                      nombre, k);
            if (F) {
                COMPROBAR(F->trabajo == G->trabajo && F->mem == G->mem && F->n_seg == G->n_seg && F->bytes == G->bytes,
                          "%s: sin la reserva %ld se guardan otros globales", nombre, k);
                int64_t q6 = todo;
                uint8_t *y = jbig2_g_de_prueba(d, nd, NULL, 0, w, h, &q6, F, NULL);
                COMPROBAR(q6 == q0 && iguales(ref, y, bytes), "%s: con lo guardado sin la reserva %ld no sale la misma imagen", nombre, k);
                cuenta_free(y);
            }
            glob_soltar_de_prueba(F);
        }
    }
    glob_soltar_de_prueba(G);
    cuenta_free(ref);
    COMPROBAR(pedidos == 0, "%s: %zu bytes sin soltar", nombre, pedidos);
    return usados;
}

int main(void) {
    j2_mem = CUOTA;
    uint8_t g[128], b[256];
    const size_t ng = de_hex(hex_globales, g, sizeof(g)), nb = de_hex(hex_local, b, sizeof(b));

    /* Un diccionario aritmético y la región de texto que pone sus símbolos. */
    int usados = caso("texto", g, ng, b, nb, 40, 32, 1);
    COMPROBAR(usados > 150, "texto: lo guardado solo se ha usado con %d cuotas", usados);
    /* Los mismos globales para una imagen de otras medidas. */
    caso("otras medidas", g, ng, b, nb, 64, 48, 1);

    /* Diccionarios grandes, uno que exporta los de otro; en la imagen, otro que los cita, regiones de texto y una genérica. */
    enum { LADO = 600, SIMBOLOS = 65808 };
    texto G = {0}, D = {0};
    diccionario(&G, 2, 0, SIMBOLOS);
    diccionario(&G, 3, 2, SIMBOLOS);
    pagina(&D, LADO, LADO);
    diccionario(&D, 4, 3, SIMBOLOS);
    texto_vacio(&D, 5, 4, LADO, LADO);
    generica(&D, 6, LADO, LADO);
    texto_vacio(&D, 7, 2, LADO / 2, LADO / 2);
    usados = caso("diccionarios", (const uint8_t *)G.b, G.n, (const uint8_t *)D.b, D.n, LADO, LADO, 1);
    COMPROBAR(usados > 150, "diccionarios: lo guardado solo se ha usado con %d cuotas", usados);

    /* Los globales rotos: cortados por la mitad, y con basura detrás. */
    caso("globales cortados", (const uint8_t *)G.b, G.n / 2, (const uint8_t *)D.b, D.n, LADO, LADO, -1);
    texto R = {0};
    diccionario(&R, 2, 0, SIMBOLOS);
    for (int i = 0; i < 64; i++) entero(&R, 0xA5C3F00Fu + (uint32_t)i * 0x01010101u, 4);
    caso("globales con basura", (const uint8_t *)R.b, R.n, (const uint8_t *)D.b, D.n, LADO, LADO, -1);

    /* Unos globales que dibujan en la página (no deberían): no se guardan, y sale lo de siempre. */
    texto P = {0};
    diccionario(&P, 2, 0, SIMBOLOS);
    generica(&P, 8, LADO, LADO / 4);
    caso("globales que dibujan", (const uint8_t *)P.b, P.n, (const uint8_t *)D.b, D.n, LADO, LADO, 0);

    /* Sin nada que guardar. */
    caso("globales vacíos", (const uint8_t *)"", 0, (const uint8_t *)D.b, D.n, LADO, LADO, 0);

    free(G.b);
    free(D.b);
    free(R.b);
    free(P.b);
    return resultado("jbig2_globales");
}
