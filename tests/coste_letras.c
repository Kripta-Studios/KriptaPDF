/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de lo que cuesta construir las letras de una página (Kripta Studios). Con la página 1, 72 letras muy caras, se acaban los
 * pasos que hay para ellas. La 2 usa después un millón de veces la que se ha quedado fuera, y la 3, dos millones de letras distintas
 * que cuestan casi tanto como la más barata de las caras. La 4 repite 3.000 veces un texto de 45 caras mientras otro hilo vacía las
 * cachés. Las tres tienen que tardar poco más que la 1. Sale con 0 si todo va bien. */
#include "bp_internal.h"
#include "prueba.h"
#include <pthread.h>
#include <time.h>
#include <unistd.h>

enum { PAG = 4, LADO = 100, CARAS = 72, BARATAS = 65000, FUENTES = 30, VECES = 1000000 };

static void be(texto *t, unsigned v, int bytes) {
    for (int i = bytes - 1; i >= 0; i--) anadir(t, &(uint8_t){(uint8_t)(v >> (8 * i))}, 1);
}
static void operando(texto *t, unsigned v) {
    be(t, 29, 1);
    be(t, v, 4);
}
static void indice(texto *a, const texto *t, const size_t *fin, int n) {
    be(a, (unsigned)n, 2);
    be(a, 4, 1);
    be(a, 1, 4);
    for (int i = 0; i < n; i++) be(a, (unsigned)fin[i] + 1u, 4);
    anadir(a, t->b, t->n);
}
static void llamar(texto *t, int subrutina, int veces) {
    for (int k = 0; k < veces; k++) be(t, (32u + (unsigned)subrutina) << 8 | 29u, 2); /* callgsubr */
}

/* Un CFF de n letras iguales. Las caras cuestan unos 4 millones de pasos (cuatro subrutinas metidas una en otra); las baratas, unos
 * 1.950 (30 veces una subrutina con 20 cajas diminutas). */
static texto fuente(int n, bool caras) {
    enum { SUBRUTINAS = 7 };
    static const int veces[4] = {4, 64, 64, 64};
    texto s = {0}, g = {0}, si = {0}, gi = {0}, t = {0};
    size_t sf[SUBRUTINAS], *gf = (size_t *)malloc(sizeof(size_t) * (size_t)(n + 1));
    if (!gf) exit(2);
    for (int i = 0; i < SUBRUTINAS; i++) {
        if (i < 4) llamar(&s, i + 1, veces[i]);
        if (i == 5) llamar(&s, 6, 30);
        for (int k = 0; i == 6 && k < 20; k++) { /* 101 1 hlineto -101 1 hlineto */
            be(&s, 240, 1);
            be(&s, 0x0C1A, 2);
            be(&s, 0x0C12, 2);
        }
        be(&s, 11, 1); /* return */
        sf[i] = s.n;
    }
    for (int i = 0; i <= n; i++) {
        if (i > 0) llamar(&g, caras ? 0 : 5, 1);
        be(&g, 14, 1); /* endchar */
        gf[i] = g.n;
    }
    indice(&si, &s, sf, SUBRUTINAS);
    indice(&gi, &g, gf, n + 1);
    const unsigned glifos = 4 + 6 + 5 + 17 + 2 + (unsigned)si.n;
    be(&t, 0x01000401u, 4); /* versión 1.0, cabecera de 4 bytes */
    be(&t, 0x00010101u, 4); /* nombres: uno, «P» */
    be(&t, 0x0250u, 2);
    be(&t, 0x00010101u, 4); /* Top DICT: uno, de 17 bytes */
    be(&t, 18, 1);
    operando(&t, glifos);
    be(&t, 17, 1); /* CharStrings */
    operando(&t, 4);
    operando(&t, glifos + (unsigned)gi.n);
    be(&t, 18, 1); /* Private */
    be(&t, 0, 2);  /* sin cadenas */
    anadir(&t, si.b, si.n);
    COMPROBAR(t.n == glifos, "los glifos están en %zu y no en %u", t.n, glifos);
    anadir(&t, gi.b, gi.n);
    be(&t, 0x1C03E814u, 4); /* defaultWidthX 1000 */
    free(s.b);
    free(g.b);
    free(si.b);
    free(gi.b);
    free(gf);
    return t;
}

static void letras(texto *c, int desde, int hasta) {
    poner(c, "<");
    for (int i = desde; i <= hasta; i++) poner(c, "%04X", i);
    poner(c, "> Tj ");
}

static pdf documento(void) {
    enum { FUENTE = 3 + 2 * PAG, FORMA = FUENTE + 4 * (FUENTES + 1) };
    pdf p = {0};
    texto r = {0}, c = {0}, cara = fuente(CARAS, true), barata = fuente(BARATAS, false);
    pdf_arbol(&p, PAG, 3, 1);
    for (int i = 0; i <= FUENTES; i++) poner(&r, "/F%d %d 0 R ", i, FUENTE + 4 * i);
    for (int i = 0; i < PAG; i++)
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R /Resources << /Font << %s>> /XObject << /X %d 0 R >> >> >>",
                   3 + PAG + i, r.b, FORMA);
    poner(&c, "BT /F0 1 Tf 1 50 Td ");
    letras(&c, 1, CARAS);
    pdf_contenido(&p, c.b);
    texto muchas = {0};
    poner(&muchas, "%s<", c.b);
    for (int i = 0; i < VECES; i++) anadir(&muchas, "0048", 4); /* CARAS */
    poner(&muchas, "> Tj");
    pdf_contenido(&p, muchas.b);
    c.n = 0;
    for (int i = 1; i <= FUENTES; i++) poner(&c, "BT /F%d 1 Tf 1 50 Td /X Do ET ", i);
    pdf_contenido(&p, c.b);
    c.n = 0;
    poner(&c, "BT /F0 1 Tf 1 50 Td ");
    for (int i = 0; i < 3000; i++) letras(&c, 1, 45);
    pdf_contenido(&p, c.b);
    for (int i = 0; i <= FUENTES; i++) {
        const texto *f = i ? &barata : &cara;
        const int o = FUENTE + 4 * i;
        pdf_objeto(&p, "<< /Type /Font /Subtype /Type0 /BaseFont /P /Encoding /Identity-H /DescendantFonts [%d 0 R] >>", o + 1);
        pdf_objeto(&p, "<< /Type /Font /Subtype /CIDFontType0 /BaseFont /P /CIDSystemInfo << /Registry (Adobe) /Ordering (Identity) "
                       "/Supplement 0 >> /DW 0 /FontDescriptor %d 0 R >>", o + 2);
        pdf_objeto(&p, "<< /Type /FontDescriptor /FontName /P /Flags 4 /FontBBox [0 0 1000 1000] /ItalicAngle 0 /Ascent 1000 /Descent 0 "
                       "/CapHeight 1000 /StemV 80 /FontFile3 %d 0 R >>", o + 3);
        pdf_flujo(&p, f->b, f->n, "/Subtype /CIDFontType0C");
    }
    c.n = 0;
    letras(&c, 1, BARATAS);
    pdf_flujo(&p, c.b, c.n, "/Type /XObject /Subtype /Form /BBox [0 0 100 100]");
    pdf_acabar(&p);
    free(r.b);
    free(c.b);
    free(muchas.b);
    free(cara.b);
    free(barata.b);
    return p;
}

static _Atomic bool sigue;
static void *vaciar(void *d) {
    while (sigue) {
        bp_trim_caches((bp_doc *)d);
        usleep(100);
    }
    return NULL;
}

int main(void) {
    static uint8_t px[LADO * LADO * 4];
    pdf doc = documento();
    double t[PAG];
    for (int i = 0; i < PAG; i++) {
        bp_doc *d = pdf_abrir(&doc);
        pthread_t h;
        sigue = i == 3;
        const bool otro = sigue && pthread_create(&h, NULL, vaciar, d) == 0;
        const clock_t t0 = clock();
        dibujar(d, i, LADO, LADO, 1, px);
        t[i] = (double)(clock() - t0) / CLOCKS_PER_SEC;
        sigue = false;
        if (otro) pthread_join(h, NULL);
        bp_close(d);
    }
    printf("coste_letras: %.2f, %.2f, %.2f y %.2f s\n", t[0], t[1], t[2], t[3]);
    COMPROBAR(t[1] < 3.0 * t[0] + 0.3, "una letra que ya no cabe cuesta cada vez que se usa: %.2f s, y sin ella %.2f", t[1], t[0]);
    COMPROBAR(t[2] < 5.0 * t[0] + 0.3, "las letras baratas no tienen tope: %.2f s, y las caras %.2f", t[2], t[0]);
    COMPROBAR(t[3] < 5.0 * t[0] + 0.3, "vaciar las cachés no tiene tope: %.2f s, y sin vaciarlas %.2f", t[3], t[0]);
    pdf_liberar(&doc);
    return resultado("coste_letras");
}
