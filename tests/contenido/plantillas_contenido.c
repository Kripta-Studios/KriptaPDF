/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las plantillas de registro (kripta_plantillas_contenido.inc, Kripta Studios): leer un trozo de contenido con
 * ellas da las mismas órdenes y los mismos números, bit a bit, que leerlo ficha a ficha.
 *  - Qué registros se aprenden y cuáles encajan en ellos.
 *  - El valor de los números de hasta 7 cifras a cada lado del punto, con y sin signo.
 *  - Contenidos escritos a mano: registros que se repiten y, entre ellos, lo que las plantillas no leen (más cifras,
 *    exponentes, cadenas con escapes, vectores, diccionarios, comentarios, imágenes en línea). Cortados en cada byte, en un
 *    búfer que acaba justo ahí.
 *  - Contenidos al azar, con semilla fija: registros que se repiten con otras cifras y, a veces, con un byte cambiado.
 * Sale con 0 si todo va bien. */
#include "prueba.h"
#include "contenido/bp_render.c"

static uint32_t azar_x = 20261224;
static uint32_t azar(uint32_t n) {
    azar_x ^= azar_x << 13;
    azar_x ^= azar_x >> 17;
    azar_x ^= azar_x << 5;
    return azar_x % n;
}

/* ---- Una plantilla ---- */

static void probar_encajes(void) {
    static const struct { const char *uno, *otro; int espera; } casos[] = { /* -1: no se aprende */
        {" 1.5 20 m 3 4 l h", " 9.0 77 m 8 1 l h", 1},
        {" 1.5 20 m 3 4 l h", " 9.0 77 m 8 1 l S", 0},
        {" 1.5 20 m 3 4 l h", " 9.0 77 m 8 .1 l h", 0},
        {" 1.5 20 m 3 4 l h", " 9.0 77 m 8 - l h", 0},
        {" 1.5 20 m 3 4 l h", "\n9.0 77 m 8 1 l h", 0},
        {" 1.5 20 m 3 4 l h", " 9.0 77 m 8 : l h", 0},
        {" 1.5 20 m 3 4 l h", " 9.0 77 m 8 1 l hf", 0},
        {" -1.5 +20 m .5 4. l h f", " -0.0 +00 m .0 9. l h f", 1},
        {" -1.5 20 m h", " +1.5 20 m h", 0},
        {" -1.5 20 m h", " 91.5 20 m h", 0},
        {" 1234567.7654321 0 m h", " 0000000.0000001 9 m h", 1},
        {" 12345678 0 m h", NULL, -1},
        {" 0.12345678 0 m h", NULL, -1},
        {" 1.5.2 0 m h", NULL, -1},
        {" 1e5 0 m h", NULL, -1},
        {" . 0 m h", NULL, -1},
        {" --1 0 m h", NULL, -1},
        {" BT /F1 9 Tf (aB1) Tj ET", " BT /F1 8 Tf (xY9) Tj ET", 1},
        {" BT /F1 9 Tf (aB1) Tj ET", " BT /F1 8 Tf (XY9) Tj ET", 0}, /* las minúsculas van aparte */
        {" BT /F1 9 Tf (abc) Tj ET", " BT /F2 8 Tf (xY9) Tj ET", 0},
        {" BT /F1 9 Tf (abc) Tj ET", " BT /F1 8 Tf (x)9) Tj ET", 0},
        {" BT /F1 9 Tf (a c) Tj ET", " BT /F1 8 Tf (x\\y) Tj ET", 0},
        {" BT /F1 9 Tf (abc) Tj ET", " BT /F1 8 Tf (x\r9) Tj ET", 0},
        {" BT /F1 9 Tf (a c) Tj ET", " BT /F1 8 Tf (x(9) Tj ET", 0},
        {" BT /F1 9 Tf (aBc) Tj ET", " BT /F1 8 Tf (x\\y) Tj ET", 0},
        {" BT [ (abc) ] TJ ET", " BT [ (\xE1\x7F\x1F) ] TJ ET", 0},
        {" BT [ (a\xE9 ) ] TJ ET", " BT [ (z\xFF!) ] TJ ET", 1},
        {" BT [(a) -5 (b)] TJ ET", NULL, -1},
        {" BT (a\\)b) Tj ET", NULL, -1},
        {" BT <41> Tj ET", NULL, -1},
        {" /A#42 gs 1 0 0 1 0 0 cm n", NULL, -1},
        {" 1 /P scn 0 0 m h", NULL, -1},
        {" /P <</MCID 1>> BDC 0 0 m h", NULL, -1},
        {" 1 0 m % nada\n h", NULL, -1},
        {" true 0 m h", NULL, -1},
        {" BI /W 1 ID x EI Q", NULL, -1},
        {" 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 scn h", NULL, -1},
        {" 1 w", NULL, -1}, /* no acaba */
    };
    static bp_plantilla t;
    for (size_t i = 0; i < sizeof(casos) / sizeof(casos[0]); i++) {
        uint8_t a[BP_PLANT_LARGO + 64], b[BP_PLANT_LARGO + 64];
        memset(a, ' ', sizeof(a));
        memset(b, ' ', sizeof(b));
        memcpy(a, casos[i].uno, strlen(casos[i].uno));
        const bool aprende = bp_plant_aprender(&t, a);
        COMPROBAR(aprende == (casos[i].espera >= 0), "«%s»: aprendida %d", casos[i].uno, aprende);
        if (!aprende || !casos[i].otro) continue;
        memcpy(b, casos[i].otro, strlen(casos[i].otro));
        COMPROBAR(bp_plant_encaja(&t, a), "«%s» no encaja en la suya", casos[i].uno);
        COMPROBAR(bp_plant_encaja(&t, b) == (casos[i].espera == 1), "«%s» y «%s»: se esperaba %d", casos[i].uno, casos[i].otro,
                  casos[i].espera);
    }
}

static void probar_numeros(void) {
    static bp_plantilla t;
    int distintos = 0;
    for (int k = 0; k < 40000; k++) {
        uint8_t a[BP_PLANT_LARGO + 64];
        memset(a, ' ', sizeof(a));
        int n = 1, nn = 1 + (int)azar(9);
        for (int i = 0; i < nn; i++) {
            const int ne = (int)azar(8), nd = ne == 0 ? 1 + (int)azar(7) : (int)azar(8);
            const uint32_t signo = azar(4);
            if (signo > 1) a[n++] = signo == 2 ? '-' : '+';
            for (int j = 0; j < ne; j++) a[n++] = (uint8_t)('0' + azar(10));
            if (nd > 0 || azar(2)) a[n++] = '.';
            for (int j = 0; j < nd; j++) a[n++] = (uint8_t)('0' + azar(k % 5 ? 10 : 1));
            n++;
        }
        a[n] = 'n';
        double v[10], w;
        if (!bp_plant_aprender(&t, a) || t.nn != nn) {
            distintos++;
            continue;
        }
        bp_plant_numeros(&t, a, 0, (size_t)nn, v);
        const uint8_t *q = a;
        for (int i = 0; i < nn; i++) {
            while (*q == ' ') q++;
            q = bp_num_corto(q, &w);
            if (!q || memcmp(&w, &v[i], sizeof(w)) != 0) distintos++;
            if (!q) break;
        }
    }
    COMPROBAR(distintos == 0, "%d números distintos de los de bp_num_corto", distintos);
}

/* ---- Un trozo entero ---- */

static bp_pbin_ctx *ctx;

/* Lee los n bytes de c sin y con plantillas, en un búfer que acaba en el último. */
static bool probar_trozo(const char *c, size_t n, uint64_t pos, const char *caso) {
    uint8_t *b = (uint8_t *)malloc(n);
    if (!b) exit(2);
    memcpy(b, c, n);
    const int e0 = bp_pbin_leer_trozo(0, pos, b, n, ctx, false), e1 = bp_pbin_leer_trozo(1, pos, b, n, ctx, true);
    const bp_pbin_slot *s = &ctx->slots[0], *r = &ctx->slots[1];
    bool igual = e0 == e1 && s->ok == r->ok && s->head_off == r->head_off && s->tail_off == r->tail_off;
    if (igual && s->ok) {
        igual = s->con_puntos == r->con_puntos && s->cmds_len == r->cmds_len && s->nums_len == r->nums_len &&
                memcmp(s->cmds, r->cmds, s->cmds_len * sizeof(*s->cmds)) == 0 &&
                memcmp(s->nums, r->nums, s->nums_len * sizeof(*s->nums)) == 0;
    }
    COMPROBAR(igual, "%s, %zu bytes desde %d: ok %d y %d, %zu y %zu órdenes, %zu y %zu números, hasta %zu y %zu", caso, n,
              (int)pos, s->ok, r->ok, s->cmds_len, r->cmds_len, s->nums_len, r->nums_len, s->tail_off, r->tail_off);
    free(b);
    return igual;
}

/* Añade el registro f con las cifras de cada # al azar. */
static void registro(texto *t, const char *f) {
    for (; *f; f++) {
        const char c = *f == '#' ? (char)('0' + azar(10)) : *f;
        anadir(t, &c, 1);
    }
}

static void probar_escritos(void) {
    static const char *const formas[] = {
        "0.### 0.### 0.### rg ###.## ###.## m ###.## ###.## l ###.## ###.## l h\nf\n",
        "##.# ##.# m 30 ##.# l 30 40 l ##.# 40 l h S\n",
        "10 10 m 20 10 l 20 20 l 10 20 l h\n",          /* una caja */
        "10 10 m 15 10 l 20 10 l 20 20 l 10 20 l h\n", /* con un vértice de más */
        "10 10 m 10 10 l S\n",                         /* un punto */
        "##.1 10 m ##.2 10 l S\n",
        "# # m # # # # # # c 5 5 5 5 5 5 c # # # # v # # # # y h B\n",
        "1 1 m 1 1 4 4 4 4 c 4 4 5 # y 6 9 6 9 v h f*\n", /* curvas rectas */
        "q 1 0 0 1 ##.# -##.# cm /X1 Do Q\n", "/G gs ## ## # # re W n\n", "## ## # # re\n", "## ## -# # re f\n",
        "BT /F1 9.# Tf 1 0 0 1 ###.# ###.# Tm (T#-##) Tj ET\n", "BT /F1 9 Tf ## ## Td [ (T #) ]TJ\nET Q\n",
        "BT /F1 9 Tf 3 Tr (x) Tj T* (y#) ' ET\n", "/Cs1 cs # # # sc /P1 SCN 0 0 # # re b*\n",
        "0 0 m 1 1 l n\n", "n n n S h h Q\n", "# w\n",
        /* lo que se deja al lector de siempre */
        "########## #.########## m 1 1 l h\n", "1e# 2 m 3 3 l S\n", "--# 2 m 3 3 l S\n", "#.#.# 2 m 3 3 l S\n",
        "BT (a\\)#) Tj (a(b)#) Tj <4#> Tj [(a) -# (b)] TJ ET\n", "[# #] 0 d 0 0 m 5 5 l S\n",
        "/Span <</MCID #>> BDC 0 0 m 5 5 l S EMC\n", "/A#4# gs 0 0 m 5 5 l h f\n", "0 0 m % h f S ##\n 5 5 l S\n",
        "1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 # scn 1 1 1 1 re f\n", "true null 1 1 1 1 re f\n",
        "BT /F1 9 Tf (una cadena de casi sesenta caracteres, más de los que caben #) Tj ET\n",
    };
    enum { N = sizeof(formas) / sizeof(formas[0]) };
    for (int i = 0; i < N; i++) { /* cada una con otra */
        for (int j = 0; j < N; j++) {
            texto t = {0};
            for (int k = 0; k < 60; k++) registro(&t, formas[k % 20 == 19 || (k > 40 && k % 2) ? j : i]);
            char caso[64];
            snprintf(caso, sizeof(caso), "formas %d y %d", i, j);
            for (uint64_t pos = 0; pos < 2; pos++) probar_trozo(t.b, t.n, pos, caso);
            free(t.b);
        }
    }
    texto t = {0};
    for (int k = 0; k < 40; k++) registro(&t, formas[k / 8 % 5 == 4 ? 12 : k / 8 % 5]);
    for (size_t n = 1; n <= t.n; n++) {
        if (!probar_trozo(t.b, n, n & 1, "cortado")) break;
    }
    registro(&t, "BI /W 1 /H 1 /BPC 8 /CS /G ID x EI\n");
    for (int k = 0; k < 40; k++) registro(&t, formas[0]);
    probar_trozo(t.b, t.n, 0, "imagen en línea");
    free(t.b);
    texto g = {0}; /* más de lo que cabe de primeras en las ranuras, y registros más largos que una plantilla */
    for (int k = 0; g.n < 3u << 20; k++) {
        if (k % 1000 == 0) for (int j = 0; j < 60; j++) registro(&g, "##.# ##.# l\n");
        registro(&g, formas[k / 100 % 19]);
    }
    probar_trozo(g.b, g.n, 0, "largo");
    free(g.b);
}

/* Un registro al azar, con # donde van las cifras. */
static void forma_al_azar(texto *f) {
    static const struct { const char *op; int n; } ops[] = {
        {"m", 2}, {"l", 2}, {"l", 2}, {"l", 2}, {"c", 6}, {"v", 4}, {"y", 4}, {"re", 4}, {"rg", 3}, {"cm", 6}, {"w", 1}, {"q", 0},
        {"BT", 0}, {"Tm", 6}, {"Td", 2}, {"h", 0}, {"W", 0}, {"n", 0}, {"scn", 4}, {"l", 3}, {"BMC", 0}, {"EMC", 0}};
    static const char *const otros[] = {
        "/F1 # Tf ", "(a#) Tj ", "(##) Tj ET ", "[(a#)] TJ ", "[(a) # (b)] TJ ", "/G gs ", "/X Do ", "(\\##) Tj ", "<#> Tj ",
        "%c\n", "/N#n gs ", "/P <</A #>> BDC ", "[#] 0 d ", "null ", "(a) ", "/N ", "0 0 m 1 0 l 1 1 l 0 1 l ", "5 5 m 5 5 l S "};
    static const char *const fines[] = {"h", "f", "S", "h f", "h S", "Q", "ET", "n", "f*", "B", "re", "s", "ET Q", "F", "b*"};
    static const char *const blancos[] = {" ", " ", " ", "\n", "  ", "\r\n", "\t"};
    f->n = 0;
    for (int k = 1 + (int)azar(7); k > 0; k--) {
        if (azar(4) == 0) {
            poner(f, "%s", otros[azar(sizeof(otros) / sizeof(otros[0]))]);
            continue;
        }
        const uint32_t o = azar(sizeof(ops) / sizeof(ops[0]));
        for (int j = 0; j < ops[o].n; j++) {
            const int ne = (int)azar(azar(20) ? 5 : 10), nd = (int)azar(azar(20) ? 4 : 10);
            poner(f, "%s%.*s%s%.*s%s", azar(6) ? "" : azar(3) ? "-" : "+", ne, "##########",
                         nd || azar(8) == 0 ? "." : "", nd, "##########", blancos[azar(7)]);
        }
        poner(f, "%s%s", ops[o].op, blancos[azar(7)]);
    }
    poner(f, "%s%s", fines[azar(15)], blancos[azar(7)]);
}

static void probar_al_azar(void) {
    static const char raros[] = "()[]<>{}/%\\#+-. \r\n09hfSQE";
    for (int k = 0; k < 20000; k++) {
        texto t = {0};
        static texto f[3];
        const uint32_t nf = 1 + azar(3), cambios = azar(3) ? 0 : 1 + azar(4), junto = 1 + azar(12);
        for (uint32_t i = 0; i < nf; i++) forma_al_azar(&f[i]);
        const size_t n = 128 + azar(k % 50 ? 6000 : 90000);
        for (uint32_t j = 0; t.n < n; j++) registro(&t, f[j / junto % nf].b);
        for (uint32_t i = 0; i < cambios; i++) {
            t.b[azar((uint32_t)t.n)] = azar(4) ? raros[azar(sizeof(raros) - 1)] : (char)azar(256);
        }
        ctx->doc->oc_n_off = (int)azar(2);
        char caso[32];
        snprintf(caso, sizeof(caso), "al azar, %d", k);
        const bool igual = probar_trozo(t.b, n, azar(2), caso);
        free(t.b);
        if (!igual) break;
    }
}

int main(void) {
    ctx = (bp_pbin_ctx *)calloc(1, sizeof(*ctx));
    if (!ctx || !(ctx->doc = (bp_doc *)calloc(1, sizeof(*ctx->doc)))) return 2;
    probar_encajes();
    probar_numeros();
    probar_escritos();
    probar_al_azar();
    for (int t = 0; t < 2; t++) {
        free(ctx->slots[t].cmds);
        free(ctx->slots[t].nums);
    }
    free(ctx->doc);
    free(ctx);
    return resultado("plantillas_contenido");
}
