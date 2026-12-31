/* SPDX-License-Identifier: AGPL-3.0-only */
/* Codificaciones y charsets predefinidos de CFF (Kripta Studios; nota técnica 5176 de Adobe, apartados 12 y 13 y
 * apéndices B y C). Una fuente simple sin /Encoding usa la codificación de su programa (ISO 32000-1, 9.6.6.1), y un
 * CFF puede decir la suya, y su charset, con un número en vez de con una tabla:
 *  1. Codificación Expert (1) y charset Expert (1): cada código pinta el glifo de su SID.
 *  2. Codificación Expert y charset ExpertSubset (2): los códigos cuyo SID no está en el charset no pintan nada.
 *  3. Codificación Expert y un charset propio, el Expert al revés: la codificación va de código a SID, sea cual sea el
 *     orden de los glifos.
 *  4. Charset Expert y nombres en /Differences: el nombre da el SID y el charset, el glifo.
 *  5. Codificación Standard (0) y charset ISOAdobe (0), que es SID = glifo.
 * Las tablas de aquí están escritas por tramos, como se leen en los apéndices; el glifo g de cada fuente es una caja de
 * 50 · (g mod 16 + 1) por 50 · (g / 16 + 1) unidades, y el .notdef no pinta. Cada página lleva los 256 códigos en una
 * rejilla de 16 x 16 casillas de 100 puntos, con cuerpo 100. Sale con 0 si todo va bien. */
#include "prueba.h"

enum { CASILLA = 100, LADO = 16 * CASILLA, N_EXPERT = 166, N_SUBSET = 87, N_ISO = 229, PAGINAS = 5 };

typedef struct tramo {
    int sid, n;
} tramo;
/* Apéndice C: los SID de los glifos, en orden. */
static const tramo expert[] = {{0, 2}, {229, 10}, {13, 3}, {99, 1}, {239, 10}, {27, 2}, {249, 18}, {109, 2}, {267, 52},
                               {158, 1}, {155, 1}, {163, 1}, {319, 8}, {150, 1}, {164, 1}, {169, 1}, {327, 52}, {0, 0}};
static const tramo subset[] = {{0, 2}, {231, 2}, {235, 4}, {13, 3}, {99, 1}, {239, 10}, {27, 2}, {249, 3},
                               {253, 14}, {109, 2}, {267, 4}, {272, 1}, {300, 3}, {305, 1}, {314, 2}, {158, 1},
                               {155, 1}, {163, 1}, {320, 7}, {150, 1}, {164, 1}, {169, 1}, {327, 20}, {0, 0}};
static const tramo isoadobe[] = {{0, N_ISO}, {0, 0}};

typedef struct tramo_cod {
    int cod, sid, n;
} tramo_cod;
/* Apéndice B: el SID de cada código; los que no están son .notdef. */
static const tramo_cod cod_expert[] = {
    {32, 1, 1}, {33, 229, 2}, {36, 231, 8}, {44, 13, 3}, {47, 99, 1}, {48, 239, 10}, {58, 27, 2}, {60, 249, 4},
    {65, 253, 5}, {73, 258, 1}, {76, 259, 4}, {82, 263, 3}, {86, 266, 1}, {87, 109, 2}, {89, 267, 3}, {93, 270, 34},
    {161, 304, 3}, {166, 307, 5}, {172, 312, 1}, {175, 313, 1}, {178, 314, 2}, {182, 316, 3}, {188, 158, 1},
    {189, 155, 1}, {190, 163, 1}, {191, 319, 7}, {200, 326, 1}, {201, 150, 1}, {202, 164, 1}, {203, 169, 1},
    {204, 327, 52}, {0, 0, 0}};
static const tramo_cod cod_standard[] = {
    {32, 1, 95}, {161, 96, 15}, {177, 111, 4}, {182, 115, 8}, {191, 123, 1}, {193, 124, 8}, {202, 132, 2},
    {205, 134, 4}, {225, 138, 1}, {227, 139, 1}, {232, 140, 4}, {241, 144, 1}, {245, 145, 1}, {248, 146, 4}, {0, 0, 0}};
/* 4: nombres de las cadenas estándar con su SID (apéndice A), desde el código 65. */
static const char *const nombres[] = {"Asmall", "fi", "Macronsmall", "onequarter", "zerooldstyle", "Ydieresissmall"};
static const int sid_nombres[] = {274, 109, 313, 158, 239, 378};
enum { N_NOMBRES = sizeof(nombres) / sizeof(nombres[0]), PRIMER_NOMBRE = 65 };

/* Los SID de los n primeros glifos de un charset escrito por tramos; devuelve cuántos hay. */
static int desplegar(const tramo *t, int *sids, int cap) {
    int n = 0;
    for (; t->n; t++) {
        for (int k = 0; k < t->n && n < cap; k++) sids[n++] = t->sid + k;
    }
    return n;
}
static int sid_de_codigo(const tramo_cod *t, int c) {
    for (; t->n; t++) {
        if (c >= t->cod && c < t->cod + t->n) return t->sid + (c - t->cod);
    }
    return 0;
}
static int glifo_de_sid(const int *sids, int n, int sid) {
    for (int g = 1; g < n && sid > 0; g++) {
        if (sids[g] == sid) return g;
    }
    return 0;
}

static void be(texto *t, unsigned v, int bytes) {
    for (int i = bytes - 1; i >= 0; i--) anadir(t, &(uint8_t){(uint8_t)(v >> (8 * i))}, 1);
}
static void entero(texto *t, int v) { /* un operando de 16 bits de un charstring o de un DICT */
    be(t, 28, 1);
    be(t, (unsigned)v & 0xFFFFu, 2);
}
static void operando32(texto *t, unsigned v) {
    be(t, 29, 1);
    be(t, v, 4);
}

/* Un CFF de n glifos con ese charset y esa codificación (los números del Top DICT). Con sids, el charset es propio,
 * con el formato 0. */
static texto cff(int n, int charset, int codificacion, const int *sids) {
    enum { CABEZA = 4 + 6 + 5 + 29 + 2 + 2, PRIVADO = 4 };
    texto glifos = {0}, fin = {0}, t = {0};
    be(&fin, 0, 2); /* el .notdef: solo endchar */
    be(&glifos, 14, 1);
    for (int g = 1; g < n; g++) {
        const int w = 50 * (g % 16 + 1), h = 50 * (g / 16 + 1);
        be(&fin, (unsigned)glifos.n, 2);
        entero(&glifos, 0);
        entero(&glifos, 0);
        be(&glifos, 21, 1); /* rmoveto */
        entero(&glifos, w);
        entero(&glifos, h);
        entero(&glifos, -w);
        be(&glifos, 6, 1);  /* hlineto: a la derecha, arriba y a la izquierda */
        be(&glifos, 14, 1); /* endchar */
    }
    be(&fin, (unsigned)glifos.n, 2);
    const unsigned propio = sids ? 1u + 2u * (unsigned)(n - 1) : 0u;
    const unsigned charstrings = CABEZA + propio, privado = charstrings + 3u + (unsigned)fin.n + (unsigned)glifos.n;
    be(&t, 0x01000401u, 4); /* versión 1.0, cabecera de 4 bytes */
    be(&t, 0x00010101u, 4); /* INDEX de nombres: uno, «P» */
    be(&t, 0x0250u, 2);
    be(&t, 0x00010101u, 4); /* INDEX del Top DICT: uno, de 29 bytes */
    be(&t, 30, 1);
    operando32(&t, sids ? CABEZA : (unsigned)charset);
    be(&t, 15, 1); /* charset */
    operando32(&t, (unsigned)codificacion);
    be(&t, 16, 1); /* Encoding */
    operando32(&t, charstrings);
    be(&t, 17, 1); /* CharStrings */
    operando32(&t, PRIVADO);
    operando32(&t, privado);
    be(&t, 18, 1); /* Private */
    be(&t, 0, 2);  /* INDEX de cadenas, vacío */
    be(&t, 0, 2);  /* INDEX de subrutinas globales, vacío */
    COMPROBAR(t.n == CABEZA, "la cabecera del CFF mide %zu y no %d", t.n, (int)CABEZA);
    if (sids) {
        be(&t, 0, 1);
        for (int g = 1; g < n; g++) be(&t, (unsigned)sids[g], 2);
    }
    be(&t, (unsigned)n, 2); /* INDEX de CharStrings: desplazamientos de 2 bytes, desde 1 */
    be(&t, 2, 1);
    for (size_t i = 0; i < fin.n; i += 2) be(&t, (((unsigned)(uint8_t)fin.b[i] << 8) | (uint8_t)fin.b[i + 1]) + 1u, 2);
    anadir(&t, glifos.b, glifos.n);
    entero(&t, 1000); /* Private: defaultWidthX */
    be(&t, 20, 1);
    free(glifos.b);
    free(fin.b);
    return t;
}

typedef struct fuente {
    int n, charset, codificacion;
    const tramo *glifos;      /* los SID de sus glifos */
    bool al_reves;            /* con charset propio: esos mismos SID, del último al primero */
    const tramo_cod *codigos; /* la codificación de su programa */
    bool nombres;             /* con /Differences */
} fuente;
static const fuente fuentes[PAGINAS] = {
    {N_EXPERT, 1, 1, expert, false, cod_expert, false},
    {N_SUBSET, 2, 1, subset, false, cod_expert, false},
    {N_EXPERT, 0, 1, expert, true, cod_expert, false},
    {N_EXPERT, 1, 1, expert, false, cod_expert, true},
    {N_ISO, 0, 0, isoadobe, false, cod_standard, false},
};

/* Los SID de los glifos de la fuente i, en su orden. */
static int sids_de(int i, int *sids) {
    const fuente *f = &fuentes[i];
    const int n = desplegar(f->glifos, sids, N_ISO);
    COMPROBAR(n == f->n, "fuente %d: el charset tiene %d glifos y no %d", i + 1, n, f->n);
    for (int a = 1, b = n - 1; f->al_reves && a < b; a++, b--) {
        const int x = sids[a];
        sids[a] = sids[b];
        sids[b] = x;
    }
    return n;
}

static pdf pdf_de_prueba(void) {
    pdf p = {0};
    texto c = {0}, anchos = {0};
    pdf_arbol(&p, PAGINAS, 4, 4);
    for (int k = 0; k < 256; k++) {
        poner(&c, "BT /F 100 Tf %d %d Td <%02X> Tj ET\n", CASILLA * (k % 16), LADO - CASILLA * (k / 16 + 1), (unsigned)k);
        poner(&anchos, "1000 ");
    }
    pdf_contenido(&p, c.b);
    for (int i = 0; i < PAGINAS; i++) {
        const fuente *f = &fuentes[i];
        int sids[N_ISO];
        const int n = sids_de(i, sids);
        texto prog = cff(n, f->charset, f->codificacion, f->al_reves ? sids : NULL), dif = {0};
        hacer_sitio(&dif, 1);
        dif.b[0] = '\0';
        if (f->nombres) {
            poner(&dif, " /Encoding << /Type /Encoding /Differences [%d", (int)PRIMER_NOMBRE);
            for (int k = 0; k < N_NOMBRES; k++) poner(&dif, " /%s", nombres[k]);
            poner(&dif, "] >>");
        }
        const int pag = 4 + 4 * i;
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 3 0 R"
                       " /Resources << /Font << /F %d 0 R >> >> >>", (int)LADO, (int)LADO, pag + 1);
        pdf_objeto(&p, "<< /Type /Font /Subtype /Type1 /BaseFont /P /FirstChar 0 /LastChar 255 /Widths [%s]"
                       " /FontDescriptor %d 0 R%s >>", anchos.b, pag + 2, dif.b);
        pdf_objeto(&p, "<< /Type /FontDescriptor /FontName /P /Flags 4 /FontBBox [0 0 1000 1000] /ItalicAngle 0"
                       " /Ascent 1000 /Descent 0 /CapHeight 1000 /StemV 80 /FontFile3 %d 0 R >>", pag + 3);
        pdf_flujo(&p, prog.b, prog.n, "/Subtype /Type1C");
        free(prog.b);
        free(dif.b);
    }
    free(c.b);
    free(anchos.b);
    pdf_acabar(&p);
    return p;
}

int main(void) {
    pdf p = pdf_de_prueba();
    bp_doc *d = pdf_abrir(&p);
    static uint8_t px[LADO * LADO * 4];
    for (int i = 0; i < PAGINAS; i++) {
        const fuente *f = &fuentes[i];
        int sids[N_ISO], pintan = 0;
        const int n = sids_de(i, sids);
        dibujar_igual(d, i, LADO, px);
        for (int c = 0; c < 256; c++) {
            int sid = sid_de_codigo(f->codigos, c);
            if (f->nombres && c >= PRIMER_NOMBRE && c < PRIMER_NOMBRE + N_NOMBRES) sid = sid_nombres[c - PRIMER_NOMBRE];
            const int g = glifo_de_sid(sids, n, sid);
            /* la caja sale de la esquina de abajo a la izquierda de la casilla: su ancho y su alto, en píxeles */
            const int x0 = CASILLA * (c % 16), y0 = CASILLA * (c / 16 + 1) - 1;
            int w = 0, h = 0;
            for (int k = 0; k < CASILLA; k++) {
                w += px[((size_t)y0 * LADO + (size_t)(x0 + k)) * 4] < 128;
                h += px[((size_t)(y0 - k) * LADO + (size_t)x0) * 4] < 128;
            }
            const int ew = g ? 5 * (g % 16 + 1) : 0, eh = g ? 5 * (g / 16 + 1) : 0;
            pintan += g != 0;
            COMPROBAR(w == ew && h == eh, "fuente %d, código %d (SID %d): sale una caja de %d x %d y no la del glifo %d, de %d x %d",
                      i + 1, c, sid, w, h, g, ew, eh);
        }
        const int esperados[PAGINAS] = {165, 86, 165, 166, 149}; /* en la 4, un nombre va a un código sin glifo */
        COMPROBAR(pintan == esperados[i], "fuente %d: pintan %d códigos y no %d", i + 1, pintan, esperados[i]);
    }
    bp_close(d);
    pdf_liberar(&p);
    return resultado("cff_predefinidos");
}
