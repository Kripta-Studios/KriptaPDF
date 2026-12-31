/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las fuentes TrueType que montan sus letras con instrucciones (Kripta Studios, 2026-12-25; especificación de
 * OpenType, «The TrueType Instruction Set»). Todos los glifos son la misma caja, que en 'glyf' está en la mitad derecha y que las
 * instrucciones llevan a la izquierda:
 *  A. moviendo sus cuatro puntos dentro de una función;       B. moviendo uno, y los demás con IUP;
 *  C. un compuesto, con las suyas;                             D. igual que A, pero acaba en una instrucción que no existe: vale
 *  E. igual, pero acaba en un bucle sin fin;                      el contorno de 'glyf', sin mover;
 *  F. tras un IF falso, en su ELSE;                            G. en dos llamadas de LOOPCALL;
 *  H. con MIAP, a un valor de 'cvt';                           I. con MIAP, MIRP a un valor de otro signo, MDRP e IP.
 * La misma A en una fuente con un 'fpgm' pequeño, de las que solo ajustan: no se mueve. Y en una que tiene delante muchas letras
 * que no se montan, como las latinas de una china: se mueve. Igual con 1 y con 8 hilos.
 * Después, fuentes hechas para gastar: vueltas de SLOOP sin fin, miles de letras que no acaban, compuestos que copian una memoria
 * enorme en cada componente, cientos de fuentes que la piden, letras que no paran de meter en la pila, y miles que comparten un
 * compuesto larguísimo. Ninguna puede tardar segundos ni llevarse cientos de MB. Y dos páginas con cientos de esas fuentes salen
 * igual en los dos órdenes: lo que cabe no depende de lo que se haya dibujado antes; ni quitan su sitio a una que no monta. */
#include <sys/resource.h>
#include <time.h>

#include "prueba.h"

/* Con un analizador no se comparan ni el tiempo ni la memoria. */
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define ANALIZADOR 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#define ANALIZADOR 1
#endif
#endif
#ifndef ANALIZADOR
#define ANALIZADOR 0
#endif

enum { LADO = 100, NGLIFOS = 11, NPAG = 11, NLETRAS = 9 };

/* Una fuente; con todo a cero, la de las letras A a I. */
typedef struct tipo {
    bool poco;          /* 'fpgm' pequeño; si no, lleva delante 8 KB que se salta */
    const char *prog;   /* el programa de todas las letras */
    int n_prog, glifos;
    int quietas;        /* las primeras, que no se mueven, o que llevan `otro` */
    const char *otro;
    int n_otro;
    int iguales;        /* las primeras son la misma, una sí y una no (las otras, vacías): compuesta, y sin instrucciones */
    int componentes;    /* las demás, menos la última, son compuestas de tantas copias de ella, y sin programa propio */
    bool enorme;        /* pide toda la memoria que cabe en 'maxp', y 'cvt' la llena */
    bool vacia;         /* la pide, pero con el 'cvt' de siempre: poco fichero */
} tipo;

static void be(texto *t, unsigned v, int bytes) {
    for (int i = bytes - 1; i >= 0; i--) anadir(t, &(uint8_t){(uint8_t)(v >> (8 * i))}, 1);
}

static const char *const programa[NGLIFOS] = {
    NULL,
    "\x01\xB0\x04\x17\xB3\x03\x02\x01\x00\xB8\x80\x00\xB0\x00\x2B", /* SVTCA[x]; bucle 4; 3 2 1 0; -512 px; CALL 0 */
    "\x01\xB0\x00\xB8\x80\x00\x38\x31",                             /* SHPIX del punto 0; IUP[x] */
    "\x01\xB0\x04\x17\xB3\x03\x02\x01\x00\xB8\x80\x00\x38",
    "\x01\xB0\x04\x17\xB3\x03\x02\x01\x00\xB8\x80\x00\x38\x8F",
    "\x01\xB0\x04\x17\xB3\x03\x02\x01\x00\xB8\x80\x00\x38\xB8\xFF\xFD\x1C", /* JMPR a su PUSHW */
    "\xB0\x00\x58\x8F\x1B\x01\xB0\x04\x17\xB3\x03\x02\x01\x00\xB8\x80\x00\x38\x59",
    "\xB1\x02\x01\x2A", /* LOOPCALL de la función 1, dos veces */
    "\x01\xB1\x02\x01\x3E\x31",
    "\x01\xB1\x00\x00\x3E\xB1\x01\x02\xE0\xB0\x02\xC0\xB0\x03\x39",
    NULL, /* el componente de C */
};
static const int largo[NGLIFOS] = {0, 15, 8, 13, 14, 17, 19, 4, 6, 15, 0};

static texto fuente(const tipo *t0) {
    const int nglifos = t0->prog ? t0->glifos : NGLIFOS, ncod = nglifos - 2 < 190 ? nglifos - 2 : 190;
    static const char *const nombres[] = {"cmap", "cvt ", "fpgm", "glyf", "head", "hhea", "hmtx", "loca", "maxp", "prep"};
    enum { N = sizeof(nombres) / sizeof(nombres[0]) };
    texto tabla[N] = {{0}};
    texto *cmap = &tabla[0], *cvt = &tabla[1], *fpgm = &tabla[2], *glyf = &tabla[3], *head = &tabla[4], *hhea = &tabla[5];
    texto *hmtx = &tabla[6], *loca = &tabla[7], *maxp = &tabla[8], *prep = &tabla[9];
    const unsigned sub[] = {0, 1, 3, 0, 0, 12, 6, 10 + 2 * (unsigned)ncod, 0, 0xF041, (unsigned)ncod}; /* A es el glifo 1, B el 2... */
    for (int i = 0; i < 11; i++) be(cmap, sub[i], 2);
    for (int i = 1; i <= ncod; i++) be(cmap, (unsigned)i, 2);
    for (int i = 0; i < (t0->enorme ? 65535 : 3); i++) be(cvt, i == 1 ? 500 : i == 2 ? 0x10000 - 500 : 0, 2);
    if (!t0->poco) {
        be(fpgm, 0xB820011Cu, 4); /* PUSHW 0x2001; JMPR */
        for (int i = 4; i < 0x2004; i++) be(fpgm, 0, 1);
    }
    anadir(fpgm, "\xB0\x00\x2C\x38\x2D", 5); /* función 0: SHPIX */
    anadir(fpgm, "\xB0\x01\x2C\x01\xB0\x04\x17\xB3\x03\x02\x01\x00\xB8\xC0\x00\x38\x2D", 17); /* 1: los cuatro, -256 px */
    anadir(prep, "\xB0\x00\x21", 3);
    for (int g = 0; g < nglifos; g++) {
        const bool ultima = g == nglifos - 1, junta = t0->prog ? t0->componentes > 0 && !ultima && (!t0->iguales || g == 1) : g == 3;
        const bool quieta = t0->prog && g <= t0->quietas;
        const char *const pr = !t0->prog ? programa[g] : !quieta ? t0->prog : t0->otro ? t0->otro : "\x22";
        const int n_pr = !t0->prog ? largo[g] : !quieta ? t0->n_prog : t0->otro ? t0->n_otro : 1;
        be(loca, g > 1 && g < t0->iguales ? (g & 1 ? 0u : 0x7FFFFFFFu) : (unsigned)glyf->n, 4);
        if (g == 0 || (g > 1 && g <= t0->iguales)) continue;
        const unsigned caja[] = {junta ? 0xFFFF : 1, 500, 0, 1000, 1000};
        for (int i = 0; i < 5; i++) be(glyf, caja[i], 2);
        for (int k = 1; junta && t0->prog && k <= t0->componentes; k++) {
            be(glyf, k < t0->componentes ? 0x0022 : 0x0002, 2);
            be(glyf, (unsigned)(nglifos - 1), 2);
            be(glyf, 0, 2);
        }
        if (junta && !t0->prog) { /* desplazamientos de un byte; WE_HAVE_INSTRUCTIONS */
            be(glyf, 0x0102, 2);
            be(glyf, NGLIFOS - 1, 2);
            be(glyf, 0, 2);
        } else if (!junta) {
            be(glyf, 3, 2);
        }
        if (!junta || !t0->prog) {
            be(glyf, (unsigned)n_pr, 2);
            if (n_pr) anadir(glyf, pr, (size_t)n_pr);
        }
        if (!junta) {
            static const int d[] = {500, 500, 0, -500, 0, 0, 1000, 0};
            be(glyf, 0x01010101u, 4);
            for (int i = 0; i < 8; i++) be(glyf, (unsigned)d[i] & 0xFFFFu, 2);
        }
        while (glyf->n & 3u) be(glyf, 0, 1);
    }
    be(loca, (unsigned)glyf->n, 4);
    be(head, 0x00010000u, 4);
    be(head, 0, 4);
    be(head, 0, 4);
    be(head, 0x5F0F3CF5u, 4);
    be(head, 0, 2);
    be(head, 1000, 2);
    for (int i = 0; i < 17; i++) be(head, i == 15, 2);
    be(hhea, 0x00010000u, 4);
    for (int i = 0; i < 15; i++) be(hhea, 0, 2);
    be(hhea, (unsigned)nglifos, 2);
    for (int i = 0; i < nglifos; i++) be(hmtx, 1000u << 16 | (i ? 500u : 0u), 4);
    be(maxp, 0x00010000u, 4);
    const bool pide = t0->enorme || t0->vacia;
    const unsigned mucho = pide ? 65535u : 4u;
    const unsigned topes[] = {(unsigned)nglifos, 4, 1, 4, 1, 2, mucho, mucho, mucho, 0, pide ? 65535u : 300u, 64, 1, 1};
    for (int i = 0; i < 14; i++) be(maxp, topes[i], 2);

    texto t = {0};
    be(&t, 0x00010000u, 4);
    be(&t, N, 2);
    be(&t, 0, 4);
    be(&t, 0, 2);
    unsigned pos = 12 + 16 * N;
    for (int i = 0; i < N; i++) {
        anadir(&t, nombres[i], 4);
        be(&t, 0, 4);
        be(&t, pos, 4);
        be(&t, (unsigned)tabla[i].n, 4);
        pos += ((unsigned)tabla[i].n + 3u) & ~3u;
    }
    for (int i = 0; i < N; i++) {
        anadir(&t, tabla[i].b, tabla[i].n);
        while (t.n & 3u) be(&t, 0, 1);
        free(tabla[i].b);
    }
    return t;
}

/* Los tres objetos de la fuente, que es el primero. */
static void pdf_fuente(pdf *p, int num, const tipo *t0) {
    texto t = fuente(t0);
    pdf_objeto(p, "<< /Type /Font /Subtype /TrueType /BaseFont /Caja /FontDescriptor %d 0 R >>", num + 1);
    pdf_objeto(p, "<< /Type /FontDescriptor /FontName /Caja /Flags 4 /FontFile2 %d 0 R >>", num + 2);
    pdf_flujo(p, t.b, t.n, "/Length1 %zu", t.n);
    free(t.b);
}

static size_t pico_mb(void) {
    struct rusage r;
    getrusage(RUSAGE_SELF, &r);
#ifdef __APPLE__
    return (size_t)r.ru_maxrss >> 20;
#else
    return (size_t)r.ru_maxrss >> 10;
#endif
}

/* Una página con `fuentes` como esa, y de cada una sus primeras `letras`: en menos de esos segundos de CPU y de esos MB. Los segundos. */
static double gastar(const char *caso, const tipo *t0, int fuentes, int letras, double tope_s, size_t tope_mb) {
    static uint8_t px[LADO * LADO * 4];
    pdf p = {0};
    texto r = {0}, c = {0};
    pdf_arbol(&p, 1, 3, 1);
    for (int i = 0; i < fuentes; i++) {
        poner(&r, " /F%d %d 0 R", i, 5 + 3 * i);
        poner(&c, "BT /F%d 10 Tf -5 Tc 10 50 Td <", i); /* todas en el mismo sitio, para que ninguna caiga fuera */
        for (int k = 0; k < letras; k++) poner(&c, "%02X", 0x41 + k);
        poner(&c, "> Tj ET\n");
    }
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R /Resources << /Font <<%s >> >> >>", r.b);
    pdf_contenido(&p, c.b);
    for (int i = 0; i < fuentes; i++) pdf_fuente(&p, 5 + 3 * i, t0);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    const size_t antes = pico_mb();
    const clock_t t = clock();
    dibujar(d, 0, LADO, LADO, 1, px);
    const double seg = (double)(clock() - t) / CLOCKS_PER_SEC;
    const size_t mas = pico_mb() - antes;
    COMPROBAR(ANALIZADOR || seg <= tope_s, "%s: %.2f s (tope %.1f)", caso, seg, tope_s);
    COMPROBAR(ANALIZADOR || mas <= tope_mb, "%s: %zu MB más (tope %zu)", caso, mas, tope_mb);
    if (getenv("PRUEBA_VER")) printf("%s: %.2f s, %zu MB\n", caso, seg, mas);
    bp_close(d);
    pdf_liberar(&p);
    free(r.b);
    free(c.b);
    return seg;
}

/* Dos páginas, cada una con sus 120 fuentes enormes: los mismos píxeles si va antes la primera que si va antes la segunda. */
static void en_los_dos_ordenes(const tipo *t0) {
    enum { FUENTES = 120 };
    static uint8_t px[2][2][LADO * LADO * 4];
    pdf p = {0};
    pdf_arbol(&p, 2, 3, 2);
    for (int i = 0; i < 2; i++) {
        texto r = {0}, c = {0};
        for (int k = 0; k < FUENTES; k++) {
            poner(&r, " /F%d %d 0 R", k, 7 + 3 * (i * FUENTES + k));
            poner(&c, "BT /F%d 8 Tf %d %d Td <41> Tj ET\n", k, 8 * (k % 12), 8 * (k / 12));
        }
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R /Resources << /Font <<%s >> >> >>",
                   4 + 2 * i, r.b);
        pdf_contenido(&p, c.b);
        free(r.b);
        free(c.b);
    }
    for (int k = 0; k < 2 * FUENTES; k++) pdf_fuente(&p, 7 + 3 * k, t0);
    pdf_acabar(&p);
    for (int v = 0; v < 2; v++) {
        bp_doc *d = pdf_abrir(&p);
        for (int i = 0; i < 2; i++) dibujar(d, i ^ v, LADO, LADO, 1, px[v][i ^ v]);
        bp_close(d);
    }
    for (int i = 0; i < 2; i++) COMPROBAR(memcmp(px[0][i], px[1][i], sizeof(px[0][i])) == 0, "la página %d cambia con el orden", i + 1);
    COMPROBAR(memcmp(px[0][0], px[0][1], sizeof(px[0][0])) == 0, "dos páginas iguales no salen iguales");
    pdf_liberar(&p);
}

/* Cientos de fuentes que montan en la primera página y una que no en la segunda, que sale igual vaya antes o después: la memoria
 * de aquellas no le quita el sitio a las demás. */
static void sin_quitar_sitio(const tipo *t0, int fuentes) {
    static const uint8_t negro[3] = {0, 0, 0};
    static uint8_t px[2][LADO * LADO * 4];
    pdf p = {0};
    texto r = {0}, c = {0};
    pdf_arbol(&p, 2, 3, 2);
    for (int k = 0; k < fuentes; k++) {
        poner(&r, " /F%d %d 0 R", k, 10 + 3 * k);
        poner(&c, "BT /F%d 8 Tf 10 10 Td <41> Tj ET\n", k);
    }
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R /Resources << /Font <<%s >> >> >>", r.b);
    pdf_contenido(&p, c.b);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 6 0 R /Resources << /Font << /F1 7 0 R >> >> >>");
    pdf_contenido(&p, "BT /F1 100 Tf <41> Tj ET");
    pdf_fuente(&p, 7, &(tipo){.poco = true});
    for (int k = 0; k < fuentes; k++) pdf_fuente(&p, 10 + 3 * k, t0);
    pdf_acabar(&p);
    for (int v = 0; v < 2; v++) {
        bp_doc *d = pdf_abrir(&p);
        if (v) dibujar(d, 0, LADO, LADO, 1, px[v]);
        dibujar(d, 1, LADO, LADO, 1, px[v]);
        comprobar_punto(px[v], LADO, 1, 75, 50, negro, 0);
        bp_close(d);
    }
    COMPROBAR(memcmp(px[0], px[1], sizeof(px[0])) == 0, "la página de la fuente normal cambia si van antes las otras");
    pdf_liberar(&p);
    free(r.b);
    free(c.b);
}

#define A_LA_IZQUIERDA "\x01\xB0\x04\x17\xB3\x03\x02\x01\x00\xB8\x80\x00\x38"

int main(void) {
    enum { F = 3 + 2 * NPAG }; /* las tres fuentes, cada una con su descriptor y su programa */
    static const uint8_t negro[3] = {0, 0, 0}, blanco[3] = {255, 255, 255};
    static uint8_t px[LADO * LADO * 4];
    static const tipo tipos[] = {{0}, {.poco = true}, {.prog = A_LA_IZQUIERDA, .n_prog = 13, .glifos = 40, .quietas = 20}};
    pdf p = {0};
    pdf_arbol(&p, NPAG, 3, 2);
    for (int i = 0; i < NPAG; i++) {
        char c[64];
        snprintf(c, sizeof(c), "BT /F1 100 Tf (%c) Tj ET", i < NLETRAS ? 'A' + i : i == NLETRAS ? 'A' : '`');
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R"
                       " /Resources << /Font << /F1 %d 0 R >> >> >>", 4 + 2 * i, i < NLETRAS ? F : F + 3 * (i - NLETRAS + 1));
        pdf_contenido(&p, c);
    }
    for (int k = 0; k < 3; k++) pdf_fuente(&p, F + 3 * k, &tipos[k]);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    for (int i = 0; i < NPAG; i++) {
        const bool montada = i != 3 && i != 4 && i != NLETRAS;
        dibujar_igual(d, i, LADO, px);
        comprobar_punto(px, LADO, i, 5, 50, montada ? negro : blanco, 0);
        comprobar_punto(px, LADO, i, 45, 50, montada ? negro : blanco, 0);
        comprobar_punto(px, LADO, i, 55, 50, montada ? blanco : negro, 0);
        comprobar_punto(px, LADO, i, 95, 50, montada ? blanco : negro, 0);
    }
    bp_close(d);
    pdf_liberar(&p);

    static const char vueltas[] = "\xB8\x7F\xFF\x17\x38\xB8\xFF\xF8\x1C"; /* SLOOP 32767; SHPIX; JMPR al principio */
    gastar("vueltas de SLOOP", &(tipo){.prog = vueltas, .n_prog = 9, .glifos = 9}, 1, 1, 1.0, 100);
    gastar("letras que no acaban", &(tipo){.prog = "\xB8\xFF\xFD\x1C", .n_prog = 4, .glifos = 65000}, 1, 1, 1.0, 100);
    gastar("componentes", &(tipo){.prog = A_LA_IZQUIERDA, .n_prog = 13, .glifos = 192, .componentes = 500, .enorme = true}, 3, 190, 3.0, 150);
    gastar("fuentes enormes", &(tipo){.prog = A_LA_IZQUIERDA, .n_prog = 13, .glifos = 4, .enorme = true}, 300, 1, 3.0, 250);
    static char pila[262] = "\x40\xFF"; /* NPUSHB con 255 ceros; CLEAR; JMPR al principio */
    memcpy(pila + 257, "\x22\xB8\xFE\xFB\x1C", 5);
    double sin_fin[2] = {0}; /* metiendo 255 números en cada vuelta y sin meter ninguno: la mejor de tres, a vueltas alternas */
    for (int v = 0; v < (ANALIZADOR ? 1 : 3); v++) {
        for (int k = 0; k < 2; k++) {
            const tipo t = {.prog = A_LA_IZQUIERDA, .n_prog = 13, .glifos = 60, .quietas = 40,
                            .otro = k ? "\xB8\xFF\xFD\x1C" : pila, .n_otro = k ? 4 : 262};
            const double s = gastar(k ? "saltos sin fin" : "NPUSHB sin fin", &t, 1, 40, 8.0, 100);
            if (v == 0 || s < sin_fin[k]) sin_fin[k] = s;
        }
    }
    if (getenv("PRUEBA_VER")) printf("NPUSHB: %.2f veces\n", sin_fin[0] / sin_fin[1]);
    COMPROBAR(ANALIZADOR || sin_fin[0] <= 10.0 * sin_fin[1] + 0.1, "NPUSHB sin fin: %.2f s, y saltos sin fin %.2f", sin_fin[0], sin_fin[1]);
    gastar("un compuesto para todas", &(tipo){.prog = A_LA_IZQUIERDA, .n_prog = 13, .glifos = 60010, .componentes = 60000, .iguales = 60000}, 1, 1, 0.5, 100);
    en_los_dos_ordenes(&(tipo){.prog = A_LA_IZQUIERDA, .n_prog = 13, .glifos = 4, .enorme = true});
    sin_quitar_sitio(&(tipo){.prog = A_LA_IZQUIERDA, .n_prog = 13, .glifos = 4, .vacia = true}, 1850);
    return resultado("instrucciones_ttf");
}
