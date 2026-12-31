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
 * cinco, detrás de uno (de los suyos o no), con la lista llena desde antes, dentro de otra (/N), y repetida cuando ya se ha expulsado. Como cada página sola; al repetirla se
 * dibuja otra vez /O y nada más: la que llena la lista vale solo en ese dibujo, porque en otro la llenaría en otro sitio. */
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
            if (i == 14) COMPROBAR(n <= 1, "más formularios de los que se apuntan, con %d hilos: al repetir la página se dibujan %u texturas", hilos, n);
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

/* /O lleva `dentro` formularios de su tamaño, con el color de quien los pinta, tres veces cada uno; con `hondos`, son pequeños y cada uno lleva dentro uno de diez grandes, que va
 * directo la primera vez. Las texturas y los sucesos no caben en BP_MEMO_VALIDAS ni en BP_MEMO_SUCESOS. */
static void muchas_texturas(int dentro, bool hondos) {
    enum { PAGS = 2, GRANDES = 10 };
    static uint8_t sola[PAGS][BYTES];
    static const char *const contenido[PAGS] = {"q 1 0 0 1 3.3 4.6 cm /O Do Q", "/G1 Do /G7 Do q 1 0 0 1 3.3 4.6 cm /O Do Q /G5 Do"};
    const char *que = hondos ? "muchas texturas con grandes dentro" : "muchas texturas";
    pdf p = {0};
    pdf_arbol(&p, PAGS, 3, 1);
    const int obj = 3 + 2 * PAGS;
    texto xo = {0}, o = {0};
    poner(&xo, "/O %d 0 R ", obj);
    for (int i = 0; i < dentro; i++) poner(&xo, "/G%d %d 0 R ", i, obj + 1 + i);
    for (int i = 0; i < GRANDES; i++) poner(&xo, "/E%d %d 0 R ", i, obj + 1 + dentro + i);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 408 576] /Contents %d 0 R /Resources << /XObject << %s >> >> >>", 3 + PAGS, xo.b);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 408 576] /Contents %d 0 R /Resources << /XObject << %s >> >> >>", 4 + PAGS, xo.b);
    for (int i = 0; i < PAGS; i++) pdf_contenido(&p, contenido[i]);
    for (int v = 0; v < (hondos ? 2 : 3); v++)
        for (int i = 0; i < dentro; i++) {
            if (hondos) poner(&o, "q 1 0 0 1 %d.3 %d cm /G%d Do Q ", (i * 7 + v) % 60, i % 40, i);
            else poner(&o, "%d.%d .%d .%d rg /G%d Do ", v / 2, v * 5 % 10, i % 10, i / 10 % 10, i);
        }
    pdf_flujo(&p, o.b, o.n, "/Type /XObject /Subtype /Form /BBox [0 0 90 70] /Resources << /XObject << %s >> >>", xo.b);
    free(o.b);
    for (int i = 0; i < dentro + GRANDES; i++) {
        char g[200];
        int n = hondos ? snprintf(g, sizeof(g), "0 .%d .%d rg ", i % 10, i / 10 % 10) : 0;
        n += snprintf(g + n, sizeof(g) - (size_t)n, "%d.3 %d.4 3.1 2.7 re f ", i * 7 % (hondos ? 20 : 85), i * 13 % (hondos ? 20 : 65));
        if (hondos && i < dentro) snprintf(g + n, sizeof(g) - (size_t)n, "/E%d Do", i % GRANDES);
        pdf_flujo(&p, g, strlen(g), i >= dentro ? "/Type /XObject /Subtype /Form /BBox [0 0 24 530]" : hondos ?
                  "/Type /XObject /Subtype /Form /BBox [0 0 24 24] /Resources << /XObject << %s >> >>" : "/Type /XObject /Subtype /Form /BBox [0 0 90 70]",
                  hondos ? xo.b + strcspn(xo.b, "E") - 1 : "");
    }
    free(xo.b);
    pdf_acabar(&p);
    for (int i = 0; i < PAGS; i++) {
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, i, W, H, 1, sola[i]);
        bp_close(d);
    }
    for (int hilos = 1; hilos <= 4; hilos *= 4) {
        static const int orden[] = {0, 0, 1, 1, 0, 0};
        bp_doc *d = pdf_abrir(&p);
        for (int i = 0; i < 6; i++) {
            const unsigned antes = __atomic_load_n(&d->form_dibujadas, __ATOMIC_RELAXED);
            dibujar(d, orden[i], W, H, hilos, otra);
            const unsigned n = __atomic_load_n(&d->form_dibujadas, __ATOMIC_RELAXED) - antes;
            memcpy(una, sola[orden[i]], sizeof(una));
            iguales(que, hilos, "otra vez");
            if (i % 2) COMPROBAR(n <= 3, /* las tres sueltas de la segunda se han podido echar */ "%s, con %d hilos, paso %d: al repetir la página se dibujan %u texturas", que, hilos, i, n);
        }
        bp_close(d);
    }
    pdf_liberar(&p);
}

/* La página pasa de 512 texturas que dependen de lo que ya ha salido, /T se expulsa y se vuelve a pedir: su copia sale como la primera, aunque /K, que
 * lleva dentro y va directo la primera vez, ya haya salido. Y la página repetida, igual. */
static void expulsada(void) {
    enum { VARIAS = 600, FORMAS = 20, GRANDES = 14, VECES = 300, X0 = 10, X1 = 210, ANCHO = 90, OBJ = 5, G0 = OBJ + 7 };
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    texto xo = {0}, c = {0};
    poner(&xo, "/T %d 0 R /K %d 0 R /L %d 0 R /Y %d 0 R /U %d 0 R /X %d 0 R /J %d 0 R ", OBJ, OBJ + 1, OBJ + 2, OBJ + 3, OBJ + 4, OBJ + 5, OBJ + 6);
    for (int i = 0; i < FORMAS; i++) poner(&xo, "/G%d %d 0 R ", i, G0 + i);
    for (int i = 0; i < GRANDES; i++) poner(&xo, "/E%d %d 0 R ", i, G0 + FORMAS + i);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 408 576] /Contents 4 0 R /Resources << /XObject << %s >> >> >>", xo.b);
    for (int k = 0; k < VECES; k++) poner(&c, "/L Do ");
    for (int i = 0; i < VARIAS; i++) { /* una textura por forma y color, y pocas formas: la lista de directos no se llena */
        const int color = i / FORMAS;
        poner(&c, "q 0 .%d .%d rg 1 0 0 1 %d.3 %d.6 cm /G%d Do Q ", color % 10, color / 10, 5 + i % 38 * 10, 380 + i / 38 * 10, i % FORMAS);
    }
    poner(&c, "q 1 0 0 1 310.3 20.6 cm /U Do Q q 1 0 0 1 %d.3 20.6 cm /T Do Q ", X0);
    for (int i = 0; i < GRANDES; i++) poner(&c, "q 1 0 0 1 .4 .3 cm /E%d Do Q ", i);
    poner(&c, "q 1 0 0 1 %d.3 20.6 cm /T Do Q", X1);
    pdf_contenido(&p, c.b);
    free(c.b);
    static const char t[] = ".8 .9 .7 rg 2 2 80 280 re f q 1 0 0 1 11.3 3.2 cm /K Do Q q 1 0 0 1 31.3 3.2 cm /X Do Q q 1 0 0 1 58.3 3.2 cm /J Do Q",
                      u[] = "q 1 0 0 1 31.3 3.2 cm /X Do Q", k[] = "0 .3 .6 rg 1.3 37.4 23.1 37.7 re f .5 w 0 53 m 27 162 l 0 274 l S";
    pdf_flujo(&p, t, sizeof(t) - 1, "/Type /XObject /Subtype /Form /BBox [0 0 88 300] /Resources << /XObject << %s >> >>", xo.b);
    pdf_flujo(&p, k, sizeof(k) - 1, "/Type /XObject /Subtype /Form /BBox [0 0 30 %d]", 530);
    pdf_flujo(&p, "0 0 1 1 re f", 12, "/Type /XObject /Subtype /Form /BBox [0 0 7 %d]", 1100);
    pdf_flujo(&p, ".6 g 1 1 3 3 re f", 17, "/Type /XObject /Subtype /Form /BBox [0 0 7 %d]", 530);
    /* /T lleva /X con la textura que hizo /U, y dentro de esa /J va directo; suelto, después, /J ya había salido. */
    pdf_flujo(&p, u, sizeof(u) - 1, "/Type /XObject /Subtype /Form /BBox [0 0 88 300] /Resources << /XObject << %s >> >>", xo.b);
    pdf_flujo(&p, "/J Do", 5, "/Type /XObject /Subtype /Form /BBox [0 0 27 290] /Resources << /XObject << %s >> >>", xo.b);
    pdf_flujo(&p, k, sizeof(k) - 1, "/Type /XObject /Subtype /Form /BBox [0 0 27 %d]", 530);
    for (int i = 0; i < FORMAS + GRANDES; i++) {
        char g[80];
        snprintf(g, sizeof(g), "%d.3 1.4 3.1 %d.7 re f %s", i % 5, 1 + i / 5, i < FORMAS ? "/Y Do" : "");
        if (i < FORMAS) pdf_flujo(&p, g, strlen(g), "/Type /XObject /Subtype /Form /BBox [0 0 9 9] /Resources << /XObject << /Y %d 0 R >> >>", OBJ + 3);
        else pdf_flujo(&p, g, strlen(g), "/Type /XObject /Subtype /Form /BBox [0 0 %d 500]", 390);
    }
    free(xo.b);
    pdf_acabar(&p);
    for (int hilos = 1; hilos <= 4; hilos *= 4) {
        bp_doc *d = pdf_abrir(&p);
        for (int vez = 0; vez < 3; vez++) {
            dibujar(d, 0, W, H, hilos, vez ? otra : una);
            if (vez) iguales("una textura expulsada", hilos, "al repetir la página");
            const uint8_t *px = vez ? otra : una;
            int n = 0;
            for (int y = H - 340; y < H; y++) n += memcmp(px + (y * W + X0) * 4, px + (y * W + X1) * 4, ANCHO * 4) != 0;
            COMPROBAR(n == 0, "una textura expulsada, con %d hilos, vez %d: %d filas de su copia no salen como la primera", hilos, vez + 1, n);
        }
        bp_close(d);
    }
    pdf_liberar(&p);
}

/* Muchas texturas usadas por turnos: GRUPOS formularios con las mismas COLORES copias de otro, cada una de su color. La que se expulsa es la que
 * hace falta después, así que si no caben todas se dibujan una vez por formulario. */
static void por_turnos(void) {
    enum { COLORES = 1000, GRUPOS = 6 };
    pdf p = {0};
    texto t = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 408 576] /Contents 4 0 R /Resources 5 0 R >>");
    for (int v = 0; v < 2; v++)
        for (int i = 0; i < GRUPOS; i++) poner(&t, "q 1 0 0 1 %d %d cm /A%d Do Q\n", i % 3 * 130, i / 3 * 200 + v * 20, i);
    pdf_contenido(&p, t.b);
    free(t.b);
    t = (texto){0};
    poner(&t, "<< /XObject << /B 6 0 R");
    for (int i = 0; i < GRUPOS; i++) poner(&t, " /A%d %d 0 R", i, 7 + i);
    poner(&t, " >> >>");
    pdf_objeto(&p, "%s", t.b);
    free(t.b);
    pdf_flujo(&p, "0 0 3 3 re f", 12, "/Type /XObject /Subtype /Form /BBox [0 0 3 3]");
    t = (texto){0};
    for (int i = 0; i < COLORES; i++) poner(&t, "q .%02d .%02d .7 rg 1 0 0 1 %d %d cm /B Do Q\n", i % 100, i / 100, i % 40 * 3, i / 40 * 4);
    for (int i = 0; i < GRUPOS; i++) pdf_flujo(&p, t.b, strlen(t.b), "/Type /XObject /Subtype /Form /BBox [0 0 120 160] /Resources 5 0 R");
    free(t.b);
    pdf_acabar(&p);
    for (int h = 1; h <= 4; h += 3) {
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, 0, W, H, h, una);
        const unsigned n = __atomic_load_n(&d->form_dibujadas, __ATOMIC_RELAXED);
        COMPROBAR(n < 2 * COLORES, "por turnos, con %d hilos: %u texturas dibujadas, y hay %d distintas", h, n, COLORES + GRUPOS);
        dibujar(d, 0, W, H, h, otra);
        iguales("por turnos", h, "repetida");
        bp_close(d);
    }
    pdf_liberar(&p);
}

/* Formularios grandes uno dentro de otro, cada uno dos veces en el siguiente y con unas copias de otro (colores), que llegan al tope de lo que
 * hereda la página (kripta_herencia_cuenta.inc): al repetirla hay que rehacer los de debajo, que ya se han expulsado porque no caben. La que
 * se rehace no puede ser la primera que se expulse después, o se rehace por cada copia. Con un patrón delante: uno que está dentro de otro va suelto
 * después, y dentro, un patrón y diez formularios, el último de menos de un píxel; ninguno se lleva a sí mismo, y la torre no puede ir más despacio. */
static void torre(int niveles, int colores, int copias, size_t memoria, bool patron, int hilos) {
    enum { LADO = 1000 };
    const size_t bytes = (size_t)LADO * LADO * 4;
    uint8_t *a = (uint8_t *)malloc(bytes), *b = (uint8_t *)malloc(bytes);
    if (!a || !b) exit(2);
    pdf p = {0};
    texto t = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 600 560] /Contents 4 0 R /Resources 5 0 R >>");
    if (patron) poner(&t, "/G Do q .5 0 0 .5 0 0 cm /F Do Q\n");
    for (int i = 0; i < copias; i++) poner(&t, "q 1 0 0 1 %d %d cm /T%d Do Q\n", 7 * i, 3 * i, niveles - 1 - i % 3);
    pdf_contenido(&p, t.b);
    free(t.b);
    t = (texto){0};
    poner(&t, "<< /XObject << /B 6 0 R");
    for (int i = 0; i < niveles; i++) poner(&t, " /T%d %d 0 R", i, 7 + i);
    const int otros = 7 + niveles;
    for (int i = 0; i < 10; i++) poner(&t, " /H%d %d 0 R", i, otros + 3 + i);
    poner(&t, " /G %d 0 R /F %d 0 R >> /Pattern << /P %d 0 R >> >>", otros, otros + 1, otros + 2);
    pdf_objeto(&p, "%s", t.b);
    free(t.b);
    pdf_flujo(&p, "1 1 4 4 re f", 12, "/Type /XObject /Subtype /Form /BBox [0 0 8 8]");
    for (int k = 0; k < niveles; k++) {
        t = (texto){0};
        for (int i = 0; i < colores; i++) poner(&t, "0 .%d%05d 0 rg /B Do\n", i % 9, k * colores + i);
        if (k) poner(&t, "/T%d Do q 1 0 0 1 9 9 cm /T%d Do Q", k - 1, k - 1);
        pdf_flujo(&p, t.b, strlen(t.b), "/Type /XObject /Subtype /Form /BBox [0 0 200 200] /Resources 5 0 R");
        free(t.b);
    }
#define FORMA "/Type /XObject /Subtype /Form /BBox [0 0 200 200] /Resources 5 0 R"
    pdf_flujo(&p, "/F Do", 5, FORMA);
    pdf_flujo(&p, "/Pattern cs /P scn 0 0 150 150 re f", 35, FORMA);
    pdf_flujo(&p, ".2 .5 .7 rg 9 9 60 60 re f /H0 Do", 33,
              "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 100 100] /XStep 100 /YStep 100 /Resources 5 0 R");
    for (int i = 0; i < 10; i++) {
        char g[60];
        snprintf(g, sizeof(g), "2 3 4 5 re f q %s 1 1 cm /H%d Do Q", i < 8 ? ".9 0 0 .9" : ".00001 0 0 .00001", i + 1);
        pdf_flujo(&p, g, i < 9 ? strlen(g) : 12, FORMA);
    }
#undef FORMA
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    if (memoria) d->mem_budget_bytes = memoria;
    dibujar(d, 0, LADO, LADO, hilos, a);
    const unsigned n = __atomic_load_n(&d->form_dibujadas, __ATOMIC_RELAXED);
    dibujar(d, 0, LADO, LADO, hilos, b);
    const unsigned m = __atomic_load_n(&d->form_dibujadas, __ATOMIC_RELAXED) - n;
    COMPROBAR(m <= n + n / 50, "torre de %d%s, %u MB, %d hilos: %u texturas la primera vez y %u al repetir", niveles, patron ? " con un patrón" : "", (unsigned)(memoria >> 20), hilos, n, m);
    COMPROBAR(memcmp(a, b, bytes) == 0, "torre de %d%s, %u MB, %d hilos: repetida sale distinta", niveles, patron ? " con un patrón" : "", (unsigned)(memoria >> 20), hilos);
    bp_close(d);
    pdf_liberar(&p);
    free(a);
    free(b);
}

/* Tres formularios que se llevan unos a otros y a sí mismos: se cortan a los 48 niveles, y la textura guardada no dice en cuál empezó. Al volver a la
 * página quedan unas u otras según cuáles se expulsaron; tienen que quedar las mismas, con uno y con ocho hilos. */
static void ciclo(int hilos, int lado) {
#define CICLO "/Type /XObject /Subtype /Form /Resources 5 0 R /BBox "
#define PON(contenido, caja) pdf_flujo(&p, contenido, sizeof(contenido) - 1, "%s", CICLO caja)
    const size_t bytes = (size_t)lado * (size_t)lado * 4;
    uint8_t *a = (uint8_t *)malloc(bytes), *b = (uint8_t *)malloc(bytes);
    if (!a || !b) exit(2);
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R /Resources 5 0 R >>");
    pdf_contenido(&p, ".84 .72 .18 rg 34 18 29 28 re f q /A gs .5 0 0 .5 10 1 cm /F0 Do Q q .98 .2 -.2 .98 7 3 cm /F1 Do Q "
                      "q /A gs .88 .18 -.18 .88 11 8 cm /F0 Do Q");
    pdf_objeto(&p, "<< /XObject << /F0 6 0 R /F1 7 0 R /F2 8 0 R >> /ExtGState << /A << /ca .5 >> "
                   "/M << /SMask << /Type /Mask /S /Alpha /G 7 0 R >> >> >> >>");
    PON(".73 .71 .48 rg 45 36 42 44 re f q .98 .2 -.2 .98 3 6 cm /F0 Do Q q .98 .2 -.2 .98 13 6 cm /F2 Do Q "
        ".9 0 .6 rg 48 26 m 13 1 l 73 62 l f", "[-1 10 100 98] /Group << /S /Transparency /I true >>");
    PON(".85 .39 .12 rg 17 46 46 35 re f q /A gs .83 -.35 .35 .83 12 3 cm /F0 Do Q q /A gs .98 .2 -.2 .98 7 2 cm /F2 Do Q", "[14 2 62 66]");
    PON(".2 .37 .45 rg 28 43 32 54 re f /M gs .75 .1 .4 rg 1 28 m 18 81 l 80 60 l f", "[8 -2 110 107]");
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, lado, lado, hilos, a);
    for (int vez = 2; vez <= 3; vez++) {
        dibujar(d, 0, lado, lado, hilos, b);
        COMPROBAR(memcmp(a, b, bytes) == 0, "formularios que se llevan a sí mismos a %d, %d hilos: sale distinta la vez %d", lado, hilos, vez);
    }
    bp_close(d);
    pdf_liberar(&p);
    free(a);
    free(b);
#undef PON
#undef CICLO
}

/* /T lleva /X, que hizo /W; /X lleva /Z, que hizo /V, y suelto el largo /J, que dentro de /Z va directo y cuando sale suelto ya no. /M sale
 * por primera vez en /X: en /T vale la /X de antes. Los /E expulsan las tres: al rehacer /T hay que rehacer /X, y dentro /Z, aunque /T no la lleve. */
static void cadena_expulsada(void) {
    enum { GRANDES = 14, VECES = 300, X0 = 10, X1 = 210, ANCHO = 90, OBJ = 5 };
    static const char *const formas[] = {
        ".8 .9 .7 rg 2 2 80 280 re f q 1 0 0 1 31.3 3.2 cm /X Do Q", "q 1 0 0 1 31.3 3.2 cm /X Do Q", "q 1 0 0 1 31.3 3.2 cm /U Do Q",
        "/Z Do q 1 0 0 1 14.2 0 cm /J Do Q q 1 0 0 1 27.4 0 cm /M Do Q", "/Z Do", "/J Do",
        "0 .3 .6 rg 1.3 37.4 9.1 37.7 re f .5 w 0 53 m 13 162 l 0 274 l S", "0 0 1 1 re f",
        ".6 .2 .1 rg 1.3 57.4 7.1 97.7 re f"};
    static const char *const nombres[] = {"T", "W", "V", "X", "U", "Z", "J", "L", "M"};
    static const int ancho[] = {88, 88, 88, 40, 40, 13, 13, 7, 13}, alto[] = {300, 300, 300, 290, 290, 290, 530, 1100, 530};
    enum { FORMAS = sizeof(formas) / sizeof(formas[0]) };
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    texto xo = {0}, c = {0};
    for (int i = 0; i < FORMAS; i++) poner(&xo, "/%s %d 0 R ", nombres[i], OBJ + i);
    for (int i = 0; i < GRANDES; i++) poner(&xo, "/E%d %d 0 R ", i, OBJ + FORMAS + i);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 408 576] /Contents 4 0 R /Resources << /XObject << %s >> >> >>", xo.b);
    for (int k = 0; k < VECES; k++) poner(&c, "/L Do ");
    poner(&c, "q 1 0 0 1 310.3 20.6 cm /V Do Q q 1 0 0 1 110.3 20.6 cm /W Do Q q 1 0 0 1 %d.3 20.6 cm /T Do Q ", X0);
    for (int i = 0; i < GRANDES; i++) poner(&c, "q 1 0 0 1 .4 .3 cm /E%d Do Q ", i);
    poner(&c, "q 1 0 0 1 %d.3 20.6 cm /T Do Q", X1);
    pdf_contenido(&p, c.b);
    free(c.b);
    for (int i = 0; i < FORMAS; i++)
        pdf_flujo(&p, formas[i], strlen(formas[i]), "/Type /XObject /Subtype /Form /BBox [0 0 %d %d] /Resources << /XObject << %s >> >>", ancho[i],
                  alto[i], xo.b);
    for (int i = 0; i < GRANDES; i++) {
        char g[40];
        snprintf(g, sizeof(g), "%d.3 1.4 3.1 2.7 re f", i % 5);
        pdf_flujo(&p, g, strlen(g), "/Type /XObject /Subtype /Form /BBox [0 0 390 500]");
    }
    free(xo.b);
    pdf_acabar(&p);
    for (int hilos = 1; hilos <= 4; hilos *= 4) {
        bp_doc *d = pdf_abrir(&p);
        for (int vez = 0; vez < 2; vez++) {
            dibujar(d, 0, W, H, hilos, vez ? otra : una);
            if (vez) iguales("una cadena expulsada", hilos, "al repetir la página");
            const uint8_t *px = vez ? otra : una;
            int n = 0;
            for (int y = H - 340; y < H; y++) n += memcmp(px + (y * W + X0) * 4, px + (y * W + X1) * 4, ANCHO * 4) != 0;
            COMPROBAR(n == 0, "una cadena expulsada, con %d hilos, vez %d: %d filas de su copia no salen como la primera", hilos, vez + 1, n);
        }
        bp_close(d);
    }
    pdf_liberar(&p);
}

/* /A lleva el largo /J, que con BP_FORM_REPETICIONES repeticiones de /L sale de una forma la primera vez en la página y de otra después, y /B lleva /A. En la primera página /J ya ha
 * salido cuando se dibuja /B; en la segunda sale antes /A, y /B tiene que llevar esa misma, no la de la primera página. */
static void dos_versiones(void) {
    static const char *const paginas[] = {"q 1 0 0 1 200.3 5.6 cm /J Do Q q 1 0 0 1 10.3 20.6 cm /B Do Q",
                                          "q 1 0 0 1 200.3 20.6 cm /A Do Q q 1 0 0 1 10.3 20.6 cm /B Do Q"};
    static const char *const formas[] = {"0 .3 .6 rg 1.3 37.4 9.1 37.7 re f .5 w 0 53 m 13 162 l 0 274 l S",
                                         ".6 .2 .1 rg 3 3 7 200 re f q .93 0 0 .93 14.37 3.61 cm /J Do Q",
                                         ".8 .9 .7 rg 2 2 20 280 re f q 1 0 0 1 31.3 3.2 cm /A Do Q"};
    enum { VECES = 300 };
    static const int ancho[] = {13, 40, 88}, alto[] = {530, 290, 300};
    static const char recursos[] = "/Resources << /XObject << /J 7 0 R /A 8 0 R /B 9 0 R /L 10 0 R >> >>";
    pdf p = {0};
    pdf_arbol(&p, 2, 3, 1);
    for (int i = 0; i < 2; i++) pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 408 576] /Contents %d 0 R %s >>", 5 + i, recursos);
    for (int i = 0; i < 2; i++) {
        texto c = {0};
        for (int k = 0; k < VECES; k++) poner(&c, "/L Do ");
        poner(&c, "%s", paginas[i]);
        pdf_contenido(&p, c.b);
        free(c.b);
    }
    for (int i = 0; i < 3; i++)
        pdf_flujo(&p, formas[i], strlen(formas[i]), "/Type /XObject /Subtype /Form /BBox [0 0 %d %d] %s", ancho[i], alto[i], recursos);
    pdf_flujo(&p, "0 0 1 1 re f", 12, "/Type /XObject /Subtype /Form /BBox [0 0 7 1100]");
    pdf_acabar(&p);
    for (int hilos = 1; hilos <= 4; hilos *= 4) {
        bp_doc *d = pdf_abrir(&p);
        for (int i = 0; i < 4; i++) {
            bp_doc *solo = pdf_abrir(&p);
            dibujar(solo, i & 1, W, H, 1, una);
            bp_close(solo);
            dibujar(d, i & 1, W, H, hilos, otra);
            iguales("una textura con dos versiones", hilos, i & 1 ? "la página en que sale antes la de dentro" : "la primera página");
        }
        bp_close(d);
    }
    pdf_liberar(&p);
}

/* /T lleva copias del largo /L, que van directas hasta BP_FORM_REPETICIONES en la página y después por su textura, y /O lleva /T. En la página 0 ya
 * se ha llegado: /T sale entera de texturas, y /O la usa. En la 1 se llega a la mitad de /T, y /O lleva esa otra versión, no la de la página 0. */
static void otra_version(void) {
    enum { PAGS = 2, COPIAS = 20, OBJ = 3 + 2 * PAGS };
    static const char l[] = "0 .3 .6 rg 1.3 37.4 3.1 37.7 re f .5 w 0 53 m 7 62 l 0 274 l S";
    pdf p = {0};
    pdf_arbol(&p, PAGS, 3, 1);
    texto t = {0};
    char xo[80];
    snprintf(xo, sizeof(xo), "/XObject << /T %d 0 R /O %d 0 R /L %d 0 R >>", OBJ, OBJ + 1, OBJ + 2);
    for (int i = 0; i < PAGS; i++)
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 408 576] /Contents %d 0 R /Resources << %s >> >>", 3 + PAGS + i, xo);
    for (int i = 0; i < PAGS; i++) {
        texto c = {0};
        for (int k = 0; k < (i ? 256 - COPIAS / 2 : 300); k++) poner(&c, "/L Do ");
        poner(&c, "q 1 0 0 1 3.3 4.6 cm /T Do Q q 1 0 0 1 9.3 60.6 cm /O Do Q");
        pdf_contenido(&p, c.b);
        free(c.b);
    }
    for (int i = 0; i < COPIAS; i++) poner(&t, "q 1 0 0 1 %d.%d %d cm /L Do Q ", 12 + 18 * i, i % 10, i % 9 - 12);
    pdf_flujo(&p, t.b, t.n, "/Type /XObject /Subtype /Form /BBox [0 0 390 500] /Resources << %s >>", xo);
    free(t.b);
    pdf_flujo(&p, "/T Do .3 .2 .1 rg 9 9 30 20 re f", 32, "/Type /XObject /Subtype /Form /BBox [0 0 391 501] /Resources << %s >>", xo);
    pdf_flujo(&p, l, sizeof(l) - 1, "/Type /XObject /Subtype /Form /BBox [0 0 7 %d]", 1100);
    pdf_acabar(&p);
    for (int hilos = 1; hilos <= 4; hilos *= 4) {
        bp_doc *d = pdf_abrir(&p);
        for (int i = 0; i < 2 * PAGS; i++) {
            const unsigned antes = __atomic_load_n(&d->form_dibujadas, __ATOMIC_RELAXED);
            dibujar(d, i % PAGS, W, H, hilos, otra);
            const unsigned n = __atomic_load_n(&d->form_dibujadas, __ATOMIC_RELAXED) - antes;
            bp_doc *solo = pdf_abrir(&p);
            dibujar(solo, i % PAGS, W, H, 1, una);
            bp_close(solo);
            iguales("otra versión de la de dentro", hilos, i % PAGS ? "la página 1" : "la página 0");
            if (i >= PAGS) COMPROBAR(n == 0, "otra versión de la de dentro, con %d hilos: al repetir la página %d se dibujan %u texturas", hilos, i % PAGS, n);
        }
        bp_close(d);
    }
    pdf_liberar(&p);
}

/* La página se empieza a grabar, y al llegar a /B, que lleva un grupo, lo grabado se descarta y se dibuja desde el principio. /T lleva más
 * formularios de los BP_FORM_DIRECTOS que se apuntan y ya está hecha: vale, pero si los apuntara otra vez llenaría la lista antes de tiempo y
 * los que salen después irían por su textura, borrosos. La página se queda cerca de la misma sin formularios (página 1), y repetirla no la cambia. */
static void descartada(void) {
    enum { DENTRO = 257, NL = DENTRO + 6, T = NL, B, OBJ = 7 };
    pdf p = {0};
    texto xo = {0}, f[NL + 2] = {{0}}, en[NL + 2] = {{0}}, c[2] = {{0}};
    pdf_arbol(&p, 2, 3, 1);
    for (int i = 0; i < NL + 2; i++) poner(&xo, "/F%d %d 0 R ", i, OBJ + i);
    for (int i = 0; i < 2; i++)
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 408 576] /Contents %d 0 R /Resources << /XObject << %s >> >> >>", 5 + i, xo.b);
    for (int i = 0; i < NL; i++) {
        const int y = 5 + i * 37 % 470;
        poner(&f[i], ".%d .%d .4 rg 1.3 %d.4 3.1 7.7 re f .5 w 0 %d m 7 %d l 0 %d l S", i % 10, i / 10 % 10, y, y + 9, y + 20, y + 31);
        poner(&en[i], "0 0 7 1500 re W n %s", f[i].b);
        texto *de = i < DENTRO ? f : f + 1, *a = i < DENTRO ? en : en + 1;
        if (i == DENTRO + 5) continue; /* ese, solo en la página */
        const int x = i * 97 % 3890, dy = i % 9 - 4;
        poner(&de[NL], "q 1 0 0 1 %d.%d %d cm /F%d Do Q ", x / 10, x % 10, dy, i);
        poner(&a[NL], "q 1 0 0 1 %d.%d %d cm %s Q ", x / 10, x % 10, dy, en[i].b);
    }
    poner(&f[B], "/F%d Do", T);
    poner(&en[B], "q 0 0 397 560 re W n %s Q", en[T].b);
    const int va[3] = {T, B, T};
    static const char *const donde[3] = {"3.3 4.6", "0 0", "1.3 60.6"};
    poner(&c[0], "q 1 0 0 1 116.3 5 cm /F%d Do Q ", NL - 1);
    poner(&c[1], "q 1 0 0 1 116.3 5 cm %s Q ", en[NL - 1].b);
    for (int k = 0; k < 3; k++) {
        poner(&c[0], "q 1 0 0 1 %s cm /F%d Do Q ", donde[k], va[k]);
        poner(&c[1], "q 1 0 0 1 %s cm 0 0 %d 560 re W n %s Q ", donde[k], va[k] == T ? 397 : 396, en[va[k]].b);
    }
    for (int i = 0; i < 2; i++) pdf_contenido(&p, c[i].b);
    for (int i = 0; i < NL + 2; i++) {
        if (i < NL) pdf_flujo(&p, f[i].b, f[i].n, "/Type /XObject /Subtype /Form /BBox [0 0 7 1500]");
        else pdf_flujo(&p, f[i].b, f[i].n, "/Type /XObject /Subtype /Form /BBox [0 0 %d 560] /Resources << /XObject << %s >> >>%s", i == T ? 397 : 396, xo.b,
                       i == B ? " /Group << /S /Transparency >>" : "");
        free(f[i].b);
        free(en[i].b);
    }
    free(xo.b);
    free(c[0].b);
    free(c[1].b);
    pdf_acabar(&p);
    for (int hilos = 1; hilos <= 4; hilos *= 4) {
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, 1, W, H, hilos, otra);
        dibujar(d, 0, W, H, hilos, una);
        double lejos = 0;
        for (int i = 0; i < BYTES; i++) lejos += abs(una[i] - otra[i]);
        lejos /= W * H * 3.0;
        COMPROBAR(lejos < 4.8, "la que llena la lista en algo descartado, con %d hilos: a %.2f niveles de la página sin formularios", hilos, lejos);
        dibujar(d, 0, W, H, hilos, otra);
        iguales("la que llena la lista en algo descartado", hilos, "repetida");
        bp_close(d);
    }
    pdf_liberar(&p);
}

/* La caché se vacía de golpe mientras otra página lee una de cada LEIDAS texturas, que se quedan. Un formulario de cada dos lleva otro dentro: su ficha
 * se queda sin textura, y la de los demás se borra; las que quedan se mueven a mitad de la vuelta. Si el índice se corrige entonces en su sitio, el
 * dibujo no acaba (lo corta el tope de tiempo de CTest). */
static void leidas_al_vaciar(void) {
    enum { FORMAS = 2000, GRANDES = 10, LEIDAS = 7, OBJ = 5 };
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    texto xo = {0}, c = {0}, e = {0};
    for (int i = 0; i < FORMAS; i++) poner(&xo, "/G%d %d 0 R ", i, OBJ + GRANDES + i);
    for (int i = 0; i < GRANDES; i++) poner(&e, "/E%d %d 0 R ", i, OBJ + i);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 408 576] /Contents 4 0 R /Resources << /XObject << %s >> >> >>", xo.b);
    for (int i = 0; i < FORMAS; i++) poner(&c, "q 1 0 0 1 %d.3 %d.%d cm /G%d Do Q ", i * 7 % 340, i * 11 % 510, i % 10, i);
    pdf_contenido(&p, c.b);
    for (int i = 0; i < GRANDES; i++) {
        char g[60];
        snprintf(g, sizeof(g), ".%d .4 .7 rg %d.3 1.4 3.1 12.7 re f", i, i * 2);
        pdf_flujo(&p, g, strlen(g), "/Type /XObject /Subtype /Form /BBox [0 0 24 1100]");
    }
    for (int i = 0; i < FORMAS; i++) {
        char g[100];
        const int n = snprintf(g, sizeof(g), "0 .%d .%d rg %d.3 %d.4 3.1 2.7 re f", i % 10, i / 10 % 10, i * 7 % 55, i * 13 % 55);
        if (i & 1) snprintf(g + n, sizeof(g) - (size_t)n, " /E%d Do", i % GRANDES);
        pdf_flujo(&p, g, strlen(g), "/Type /XObject /Subtype /Form /BBox [0 0 60 60] /Resources << /XObject << %s >> >>", e.b);
    }
    free(xo.b);
    free(c.b);
    free(e.b);
    pdf_acabar(&p);
    for (int hilos = 1; hilos <= 4; hilos *= 4) {
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, 0, W, H, hilos, otra);
        int n = 0, leidas = 0;
        for (int i = 0; i < d->form_cache_len; i++) {
            bp_form_cache_entry *x = &d->form_cache[i];
            if (!x->rgba || n++ % LEIDAS) continue;
            x->usos = 1;
            leidas++;
            d->form_leidas_bytes += bp_form_bytes(x);
        }
        d->form_leidas = leidas;
        const size_t bytes = d->form_leidas_bytes;
        const int llenas = d->form_llenas;
        /* Caben muchas menos: la primera que se guarde echa casi todas. Con otro tope la página se dibuja de otra forma, siempre la misma. */
        d->mem_budget_bytes = 100u << 20;
        for (int vez = 0; vez < 2; vez++) {
            dibujar(d, 0, W, H, hilos, hilos == 1 && vez == 0 ? una : otra);
            if (hilos > 1 || vez) iguales("con texturas que otra página lee", hilos, vez ? "la segunda vez" : "la primera vez");
        }
        int hay = 0, en_uso = 0;
        for (int i = 0; i < d->form_cache_len; i++) {
            hay += d->form_cache[i].rgba != NULL;
            en_uso += d->form_cache[i].usos > 0;
        }
        COMPROBAR(leidas > 50 && hay < llenas, "con %d hilos no se ha vaciado nada: %d leídas, %d texturas de %d", hilos, leidas, hay, llenas);
        COMPROBAR(hay == d->form_llenas && en_uso == leidas && d->form_leidas == leidas && d->form_leidas_bytes == bytes,
                  "con %d hilos la cuenta no cuadra: %d texturas y dice %d; %d leídas de %d y dice %d", hilos, hay, d->form_llenas, en_uso, leidas, d->form_leidas);
        bp_close(d);
    }
    pdf_liberar(&p);
}

int main(void) {
    leidas_al_vaciar();
    descartada();
    mas_de_los_que_caben();
    lista_llena();
    otra_version();
    dos_versiones();
    muchas_texturas(400, false);
    muchas_texturas(900, true);
    expulsada();
    cadena_expulsada();
    por_turnos();
    torre(40, 400, 9, 0, false, 1);
    torre(12, 300, 32, 0, false, 1);
    torre(30, 200, 9, 0, false, 1);
    torre(100, 100, 5, 0, false, 1);
    torre(12, 100, 6, (size_t)200 << 20, false, 1);
    for (int h = 1; h <= 8; h *= 2) torre(12, 300, 32, 0, true, h);
    ciclo(1, 1000);
    ciclo(1, 600);
    ciclo(8, 1000);
    ciclo(8, 600);
    return resultado("formularios_repetidos");
}
