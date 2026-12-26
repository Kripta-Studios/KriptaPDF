/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las texturas de formularios que valen en otro dibujo del documento (Kripta Studios; bp_form_cache_lookup y
 * kripta_formulario_memo.inc): la página repetida, otra página o una ventana de ella salen como en un documento recién abierto, y no
 * dibujan otra vez lo que ya está. Se cuentan las texturas (bp_doc.form_dibujadas), no el tiempo. */
#include "bp_internal.h"
#include "prueba.h"

enum { W = 408, H = 576, BYTES = W * H * 4 };
static uint8_t una[BYTES], otra[BYTES];

static void iguales(const char *que, int hilos, const char *cuando) {
    int n = 0;
    for (int i = 0; i < BYTES; i++) n += una[i] != otra[i];
    COMPROBAR(n == 0, "%s, con %d hilos, %s: %d bytes distintos", que, hilos, cuando, n);
}

/* /O va por textura y lleva más formularios que BP_FORM_DIRECTOS y BP_FORM_REPETICIONES juntos, que no caben en una: sola, detrás de otros
 * cinco, detrás de uno (de los suyos o no), con la lista llena desde antes, dentro de otra (/N), y repetida cuando ya se ha expulsado. Como cada página sola, y la que se repite, sin dibujarla. */
static void mas_de_los_que_caben(void) {
    enum { DENTRO = 530, OTROS = 5, GRANDES = 10, PAGS = 8, MUCHOS = 300 };
    static const char *contenido[PAGS] = {"q 1 0 0 1 3.3 4.6 cm /O Do Q", "/H0 Do /H1 Do /H2 Do /H3 Do /H4 Do q 1 0 0 1 3.3 4.6 cm /O Do Q",
        "/G7 Do q 1 0 0 1 3.3 4.6 cm /O Do Q", "/H0 Do /H1 Do q 1 0 0 1 3.3 4.6 cm /O Do Q /E0 Do /E1 Do /E2 Do /E3 Do /E4 Do /E5 Do /E6 Do /E7 Do /E8 Do /E9 Do"
        " q 1 0 0 1 1.3 60.6 cm /O Do Q", "/H2 Do q 1 0 0 1 3.3 4.6 cm /O Do Q", NULL, "/H0 Do /H1 Do /H2 Do /H3 Do /H4 Do q 1 0 0 1 3.3 4.6 cm /N Do Q",
        "q 1 0 0 1 3.3 4.6 cm /N Do Q"};
    static uint8_t sola[PAGS][BYTES];
    pdf p = {0};
    pdf_arbol(&p, PAGS, 3, 1);
    const int obj = 3 + 2 * PAGS;
    texto xo = {0}, o = {0}, llena = {0};
    for (int i = 0; i < MUCHOS; i++) poner(&llena, "/G%d Do ", i);
    poner(&llena, "q 1 0 0 1 3.3 4.6 cm /O Do Q");
    contenido[5] = llena.b;
    poner(&xo, "/O %d 0 R /N %d 0 R ", obj, obj + 1 + DENTRO + OTROS + GRANDES);
    for (int i = 0; i < DENTRO; i++) poner(&xo, "/G%d %d 0 R ", i, obj + 1 + i);
    for (int i = 0; i < OTROS; i++) poner(&xo, "/H%d %d 0 R ", i, obj + 1 + DENTRO + i);
    for (int i = 0; i < GRANDES; i++) poner(&xo, "/E%d %d 0 R ", i, obj + 1 + DENTRO + OTROS + i);
    for (int i = 0; i < PAGS; i++)
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 408 576] /Contents %d 0 R /Resources << /XObject << %s >> >> >>", 3 + PAGS + i, xo.b);
    for (int i = 0; i < PAGS; i++) pdf_contenido(&p, contenido[i]);
    for (int i = 0; i < DENTRO; i++) poner(&o, "q 1 0 0 1 %d.%d %d cm /G%d Do Q ", i * 7 % 390, i % 10, i % 9 - 12, i);
    pdf_flujo(&p, o.b, o.n, "/Type /XObject /Subtype /Form /BBox [0 0 400 500] /Resources << /XObject << %s >> >>", xo.b);
    free(o.b);
    free(llena.b);
    for (int i = 0; i < DENTRO + OTROS + GRANDES; i++) {
        char g[160];
        const bool e = i >= DENTRO + OTROS;
        snprintf(g, sizeof(g), "0 .%d .%d rg 1.3 %d.4 3.1 7.7 re f .5 w 0 %d m 7 %d l S", i % 10, i / 10 % 10, i * 37 % 500, i * 53 % 490, i * 53 % 490 + 9);
        pdf_flujo(&p, g, strlen(g), "/Type /XObject /Subtype /Form /BBox [0 0 %d %d]", e ? 390 : 7, e ? 500 : 530);
    }
    pdf_flujo(&p, "/O Do .3 .2 .1 rg 9 9 30 20 re f", 32, "/Type /XObject /Subtype /Form /BBox [0 0 401 501] /Resources << /XObject << %s >> >>", xo.b);
    free(xo.b);
    pdf_acabar(&p);
    for (int i = 0; i < PAGS; i++) {
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, i, W, H, 1, sola[i]);
        bp_close(d);
    }
    for (int hilos = 1; hilos <= 4; hilos *= 4) {
        static const int orden[] = {5, 0, 1, 6, 7, 2, 4, 0, 3, 1, 4, 7, 2, 0, 0};
        bp_doc *d = pdf_abrir(&p);
        for (size_t i = 0; i < sizeof(orden) / sizeof(orden[0]); i++) {
            const unsigned antes = __atomic_load_n(&d->form_dibujadas, __ATOMIC_RELAXED);
            dibujar(d, orden[i], W, H, hilos, otra);
            const unsigned n = __atomic_load_n(&d->form_dibujadas, __ATOMIC_RELAXED) - antes;
            memcpy(una, sola[orden[i]], sizeof(una));
            char cuando[48];
            snprintf(cuando, sizeof(cuando), "la página %d, en el paso %d", orden[i], (int)i);
            iguales("más formularios de los que se apuntan", hilos, cuando);
            if (i == 14) COMPROBAR(n == 0, "más formularios de los que se apuntan, con %d hilos: al repetir la página se dibujan %u texturas", hilos, n);
        }
        bp_close(d);
    }
    pdf_liberar(&p);
}


/* Con más de BP_FORM_REPETICIONES repeticiones, uno grande dentro de una textura va directo si no ha salido y, si ha salido o la lista
 * está llena, por la suya. /T lleva seis (/K): con la lista llena desde antes; sin llenar; con sitio para uno (ella también se apunta), y uno de los suyos ya ha salido o no.
 * Suelta o dentro de otra (/N, /M), y repetida cuando ya se ha expulsado. Cada página, tras cualquier otra, como sola. */
static void lista_llena(void) {
    enum { APUNTADOS = 256, LARGOS = 260, SUYOS = 6, GRANDES = 12, PARES = 6, PAGS = PARES + 2, VECES = 300 };
    static const struct { int largos; const char *antes, *despues; } hoja[PAGS] = {
        {LARGOS, "", "/T Do"}, {1, "", "/T Do"}, {LARGOS, "", "/N Do"}, {1, "", "/N Do"}, {APUNTADOS - 2, "", "/T Do"},
        {APUNTADOS - 3, "/K0 Do ", "/T Do"}, {LARGOS, "", "/M Do"}, {1, "", "/M Do"}};
    static uint8_t sola[PAGS][BYTES];
    pdf p = {0};
    pdf_arbol(&p, PAGS, 3, 1);
    const int obj = 3 + 2 * PAGS;
    texto xo = {0}, t = {0};
    poner(&xo, "/T %d 0 R /N %d 0 R /M %d 0 R ", obj, obj + 1, obj + 2);
    for (int i = 0; i < SUYOS; i++) poner(&xo, "/K%d %d 0 R ", i, obj + 3 + i);
    for (int i = 0; i < LARGOS; i++) poner(&xo, "/L%d %d 0 R ", i, obj + 3 + SUYOS + i);
    for (int i = 0; i < GRANDES; i++) poner(&xo, "/E%d %d 0 R ", i, obj + 3 + SUYOS + LARGOS + i);
    for (int i = 0; i < PAGS; i++)
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 408 576] /Contents %d 0 R /Resources << /XObject << %s >> >> >>", 3 + PAGS + i, xo.b);
    for (int i = 0; i < PAGS; i++) {
        texto c = {0};
        poner(&c, "%s", hoja[i].antes);
        for (int k = 0; k < hoja[i].largos; k++) poner(&c, "/L%d Do ", k);
        for (int k = 0; k < VECES; k++) poner(&c, "/L0 Do ");
        poner(&c, "q 1 0 0 1 3.3 4.6 cm %s Q ", hoja[i].despues);
        for (int k = 0; i % 3 == 1 && k < GRANDES; k++) poner(&c, "q 1 0 0 1 .4 .3 cm /E%d Do Q ", k);
        poner(&c, "q 1 0 0 1 1.3 60.6 cm %s Q", hoja[i].despues);
        pdf_contenido(&p, c.b);
        free(c.b);
    }
    for (int i = 0; i < SUYOS; i++) poner(&t, "q 1 0 0 1 %d.%d %d cm /K%d Do Q ", 20 + i * 61, i, i % 9 - 12, i);
    pdf_flujo(&p, t.b, t.n, "/Type /XObject /Subtype /Form /BBox [0 0 400 500] /Resources << /XObject << %s >> >>", xo.b);
    free(t.b);
    for (int i = 0; i < 2; i++) pdf_flujo(&p, i ? "/T Do .1 .5 .1 rg 9 9 20 30 re f" : "/T Do .3 .2 .1 rg 9 9 30 20 re f", 32, "/Type /XObject /Subtype /Form /BBox [0 0 401 501] /Resources << /XObject << %s >> >>", xo.b);
    free(xo.b);
    for (int i = 0; i < SUYOS + LARGOS + GRANDES; i++) {
        char g[160];
        const int que = i < SUYOS ? 0 : i < SUYOS + LARGOS ? 1 : 2;
        snprintf(g, sizeof(g), "0 .%d .%d rg 1.3 %d.4 3.1 7.7 re f .5 w 0 %d m 7 %d l 0 %d l S", i % 10, i / 10 % 10, i * 37 % 500, i * 53 % 490, i * 53 % 490 + 9, i * 53 % 490 + 21);
        pdf_flujo(&p, g, strlen(g), "/Type /XObject /Subtype /Form /BBox [0 0 %d %d]", que == 2 ? 390 : 7, que == 2 ? 500 : que ? 1100 : 530);
    }
    pdf_acabar(&p);
    for (int i = 0; i < PAGS; i++) {
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, i, W, H, 1, sola[i]);
        bp_close(d);
    }
    /* Cada par, en un documento recién abierto; y una serie, que con /T ya hecha dentro de /N dibuja /M llena y luego la pide sin llenar. */
    static const int serie[] = {0, 2, 6, 7, 3, 1, 5, 4, 3, 2, 0, 5, 1, 4};
    for (int k = 0; k <= PARES * PARES + 1; k++) {
        const bool par = k < PARES * PARES;
        const int hilos = k > PARES * PARES ? 4 : 1;
        bp_doc *d = pdf_abrir(&p);
        for (int j = 0; j < (par ? 2 : (int)(sizeof(serie) / sizeof(serie[0]))); j++) {
            const int cual = !par ? serie[j] : j ? k % PARES : k / PARES;
            dibujar(d, cual, W, H, hilos, otra);
            memcpy(una, sola[cual], sizeof(una));
            char cuando[64];
            snprintf(cuando, sizeof(cuando), "la página %d, la %d.ª de la serie %d", cual, j + 1, k);
            iguales("la lista llena", hilos, cuando);
        }
        bp_close(d);
    }
    pdf_liberar(&p);
}

int main(void) {
    mas_de_los_que_caben();
    lista_llena();
    return resultado("formularios_repetidos");
}
