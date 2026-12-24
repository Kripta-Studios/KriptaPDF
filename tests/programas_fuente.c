/* SPDX-License-Identifier: AGPL-3.0-only */
/* Lo que se lee del programa de una fuente (Kripta Studios; ISO 32000-1, 9.6 y 9.7.4, y los formatos que cita). La caja
 * es de 200 x 200 unidades; con cuerpo 100, de 20 x 20 puntos.
 *  1. TrueType: componentes de un glifo compuesto colocados por puntos (sin ARGS_ARE_XY_VALUES), con escala y dentro de
 *     otro compuesto: el punto del componente cae en el del glifo que lo lleva.
 *  2. Puntos que no existen: sin desplazar. Un glifo que se lleva a sí mismo: acaba.
 *  3. TrueType no simbólica: el nombre /Euro va al código 219 del 'cmap' (1,0) (tabla 115), y /A, por Unicode, a un
 *     'cmap' (3,10) de formato 10.
 *  4. CFF CID con dos diccionarios en el FDArray, cada uno con su /FontMatrix, y sin charset propio: el CID es el glifo,
 *     también pasado el 228.
 *  5. Lo mismo con /FontMatrix en el Top DICT: se compone con la de cada diccionario.
 *  6. /MacExpertEncoding (D.4).
 *  7. Type 1 con su /Encoding escrita como una lista de nombres.
 * Cada página, igual con 1 y con 8 hilos. Sale con 0 si todo va bien. */
#include "prueba.h"

enum { LADO = 100, NPAG = 7, GLIFOS_CID = 300 };

static void be(texto *t, unsigned v, int bytes) {
    for (int i = bytes - 1; i >= 0; i--) anadir(t, &(uint8_t){(uint8_t)(v >> (8 * i))}, 1);
}
static void palabras(texto *t, const int *v, int n) {
    for (int i = 0; i < n; i++) be(t, (unsigned)v[i] & 0xFFFFu, 2);
}

/* Glifos: 1, la caja; 2, la caja en (100, 100) y otra del doble cuya esquina 0 va a la 2 de la primera; 3, el 2 y una
 * caja cuya esquina 1 va a la 2 de la grande (punto 6); 4, la caja y otra con un punto que no hay; 5, él mismo. */
static texto truetype(bool con_cmap) {
    static const char *const nombres[] = {"cmap", "glyf", "head", "hhea", "hmtx", "loca", "maxp"};
    enum { N = sizeof(nombres) / sizeof(nombres[0]), GLIFOS = 6 };
    texto tabla[N] = {{0}};
    texto *cmap = &tabla[0], *glyf = &tabla[1], *head = &tabla[2], *hhea = &tabla[3], *hmtx = &tabla[4];
    texto *loca = &tabla[5], *maxp = &tabla[6];
    static const int caja[] = {1, 0, 0, 200, 200, 3, 0, 0x0101, 0x0101, 0, 200, 0, -200, 0, 0, 200, 0};
    /* banderas: 1 argumentos de 16 bits, 2 son un desplazamiento, 8 con escala, 0x20 hay más */
    static const int g2[] = {-1, 0, 0, 0, 0, 0x23, 1, 100, 100, 0x08, 1, 0x0200, 0x7FFF};
    static const int g3[] = {-1, 0, 0, 0, 0, 0x22, 2, 0, 0x01, 1, 6, 1};
    static const int g4[] = {-1, 0, 0, 0, 0, 0x22, 1, 0, 0x01, 1, 99, 200};
    static const int g5[] = {-1, 0, 0, 0, 0, 0x00, 5, 0x0101};
    static const struct {
        const int *v;
        int n;
    } glifos[GLIFOS] = {{NULL, 0}, {caja, 17}, {g2, 13}, {g3, 12}, {g4, 12}, {g5, 8}};
    be(loca, 0, 4);
    for (int g = 0; g < GLIFOS; g++) {
        if (glifos[g].v) palabras(glyf, glifos[g].v, glifos[g].n);
        be(loca, (unsigned)glyf->n, 4);
    }
    static const int c[] = {0, 2, 1, 0, 0, 20, 3, 10, 0, 32, /* dos: (1,0) y (3,10) */
                            6, 12, 0, 219, 1, 1,             /* formato 6: el 219, al glifo 1 */
                            10, 0, 0, 22, 0, 0, 0, 65, 0, 1, 2}; /* formato 10: el 65, al 2 */
    if (con_cmap) palabras(cmap, c, (int)(sizeof(c) / sizeof(c[0])));
    be(head, 0x00010000u, 4);
    be(head, 0, 4);
    be(head, 0, 4);
    be(head, 0x5F0F3CF5u, 4);
    be(head, 0, 2);
    be(head, 1000, 2);
    for (int i = 0; i < 17; i++) be(head, i == 15, 2); /* indexToLocFormat: loca de 32 bits */
    be(hhea, 0x00010000u, 4);
    for (int i = 0; i < 15; i++) be(hhea, 0, 2);
    be(hhea, GLIFOS, 2);
    for (int i = 0; i < GLIFOS; i++) be(hmtx, 1000u << 16, 4);
    be(maxp, 0x00010000u, 4);
    be(maxp, GLIFOS, 2);
    for (int i = 0; i < 13; i++) be(maxp, 0, 2);

    texto t = {0};
    const int ini = con_cmap ? 0 : 1;
    be(&t, 0x00010000u, 4);
    be(&t, (unsigned)(N - ini), 2);
    be(&t, 0, 4);
    be(&t, 0, 2);
    unsigned pos = 12 + 16 * (unsigned)(N - ini);
    for (int i = ini; i < N; i++) {
        anadir(&t, nombres[i], 4);
        be(&t, 0, 4);
        be(&t, pos, 4);
        be(&t, (unsigned)tabla[i].n, 4);
        pos += ((unsigned)tabla[i].n + 3u) & ~3u;
    }
    for (int i = ini; i < N; i++) {
        anadir(&t, tabla[i].b, tabla[i].n);
        while (t.n & 3u) be(&t, 0, 1);
    }
    for (int i = 0; i < N; i++) free(tabla[i].b);
    return t;
}

static void operando(texto *t, unsigned v) {
    be(t, 29, 1);
    be(t, v, 4);
}
/* INDEX de n elementos iguales de k bytes, con desplazamientos de 2. */
static void indice(texto *t, const void *d, unsigned k, unsigned n) {
    be(t, n, 2);
    be(t, 2, 1);
    for (unsigned i = 0; i <= n; i++) be(t, 1 + i * k, 2);
    for (unsigned i = 0; i < n; i++) anadir(t, d, k);
}
/* [d 0 0 d 0 0] FontMatrix, con d = 0.00<cifra>, o 0.<cifra> si no es de milésimas */
static void matriz(texto *t, int cifra, bool milesimas) {
    const uint8_t mil[4] = {30, 0xA0, (uint8_t)cifra, 0xFF}, ent[3] = {30, (uint8_t)(0xA0 | cifra), 0xFF};
    for (int i = 0; i < 6; i++) {
        if (i != 0 && i != 3) be(t, 139, 1);
        else if (milesimas) anadir(t, mil, sizeof(mil));
        else anadir(t, ent, sizeof(ent));
    }
    be(t, 0x0C07, 2);
}

/* Un CFF con la caja en todos sus glifos menos el 0. CID: 300 glifos, el 2 con el segundo diccionario, de matriz doble que el
 * primero, y los demás con el primero. Simple: .notdef y onesuperior (SID 150). */
static texto cff(bool cid, bool con_matriz) {
    static const uint8_t caja[] = {139, 139, 21, 247, 92, 247, 92, 251, 92, 6, 14}; /* 0 0 rmoveto 200 200 -200 hlineto */
    texto t = {0}, top = {0}, fds = {0}, dato = {0};
    unsigned charstrings = 0, resto = 0, fdarray = 0, privado = 0;
    for (int vuelta = 0; vuelta < 2; vuelta++) { /* la primera, para saber dónde cae cada cosa */
        t.n = top.n = 0;
        if (cid) {
            operando(&top, 391);
            operando(&top, 392);
            operando(&top, 0);
            be(&top, 0x0C1E, 2); /* ROS */
            if (con_matriz) matriz(&top, 1, true);
            operando(&top, resto);
            be(&top, 0x0C25, 2); /* FDSelect */
            operando(&top, fdarray);
            be(&top, 0x0C24, 2);
        } else {
            operando(&top, resto);
            be(&top, 15, 1); /* charset */
            operando(&top, 0);
            operando(&top, privado);
            be(&top, 18, 1);
        }
        operando(&top, charstrings);
        be(&top, 17, 1);
        be(&t, 0x01000402u, 4);
        indice(&t, "P", 1, 1);
        indice(&t, top.b, (unsigned)top.n, 1);
        if (cid) indice(&t, "Adobe", 5, 2);
        else be(&t, 0, 2);
        be(&t, 0, 2); /* sin subrutinas globales */
        charstrings = (unsigned)t.n;
        const unsigned glifos = cid ? GLIFOS_CID : 2;
        indice(&t, caja, sizeof(caja), glifos);
        t.b[charstrings + 3 + 2 * (glifos + 1)] = 14; /* el .notdef, vacío: empieza por endchar */
        resto = (unsigned)t.n;
        if (cid) {
            static const int rangos[] = {3, 0}, fin[] = {GLIFOS_CID};
            be(&t, 3, 1); /* FDSelect de formato 3: desde el 0, el primero; el 2, el segundo; desde el 3, el primero */
            palabras(&t, rangos, 1);
            for (int i = 0; i < 3; i++) {
                be(&t, (unsigned)(i ? i + 1 : 0), 2);
                be(&t, i == 1, 1);
            }
            palabras(&t, fin, 1);
        } else {
            be(&t, 0, 1);
            be(&t, 150, 2);
        }
        privado = fdarray = (unsigned)t.n;
        if (cid) { /* los dos diccionarios miden lo mismo */
            be(&t, 2, 2);
            be(&t, 2, 1);
            fds.n = 0;
            for (int i = 0; i < 2; i++) {
                dato.n = 0;
                if (con_matriz) { /* con la de arriba: 0.5 y 1, y el resultado, 0.0005 y 0.001 */
                    static const uint8_t uno[] = {30, 0x1F, 0xFF}, medio[] = {30, 0xA5, 0xFF};
                    for (int k = 0; k < 6; k++) {
                        if (k == 0 || k == 3) anadir(&dato, i ? uno : medio, 3);
                        else be(&dato, 139, 1);
                    }
                    be(&dato, 0x0C07, 2);
                } else {
                    matriz(&dato, i + 1, true);
                }
                operando(&dato, 0);
                operando(&dato, 0);
                be(&dato, 18, 1);
                anadir(&fds, dato.b, dato.n);
            }
            for (unsigned i = 0; i < 3; i++) be(&t, 1 + i * (unsigned)dato.n, 2);
            anadir(&t, fds.b, fds.n);
        }
    }
    free(top.b);
    free(fds.b);
    free(dato.b);
    return t;
}

/* bytes cifrados como en un Type 1, con cuatro ceros delante (Adobe Type 1 Font Format, 7.3). */
static texto cifrar(const void *datos, size_t n, unsigned r) {
    texto claro = {0}, t = {0};
    be(&claro, 0, 4);
    anadir(&claro, datos, n);
    for (size_t i = 0; i < claro.n; i++) {
        const unsigned c = ((uint8_t)claro.b[i] ^ (r >> 8)) & 0xFFu;
        r = ((c + r) * 52845u + 22719u) & 0xFFFFu;
        be(&t, c, 1);
    }
    free(claro.b);
    return t;
}

/* Un Type 1 con la caja, /caja, en el código 2 de su /Encoding, que es una lista. */
static texto type1(void) {
    static const uint8_t caja[] = {139, 247, 92, 13, 139, 139, 21, 247, 92, 6, 247, 92, 7, 251, 92, 6, 9, 14};
    static const uint8_t vacio[] = {139, 247, 92, 13, 14};
    texto privado = {0}, t = {0};
    poner(&privado, "dup /Private 8 dict dup begin /lenIV 4 def\n2 index /CharStrings 2 dict dup begin\n");
    for (int i = 0; i < 2; i++) {
        texto c = i ? cifrar(vacio, sizeof(vacio), 4330) : cifrar(caja, sizeof(caja), 4330);
        poner(&privado, "/%s %zu RD ", i ? ".notdef" : "caja", c.n);
        anadir(&privado, c.b, c.n);
        poner(&privado, " ND\n");
        free(c.b);
    }
    poner(&privado, "end end readonly put mark currentfile closefile\n");
    texto e = cifrar(privado.b, privado.n, 55665);
    poner(&t, "%%!PS-AdobeFont-1.0: Caja\n/FontMatrix [0.001 0 0 0.001 0 0] def\n"
              "/Encoding [ /.notdef /otra /caja /.notdef ] readonly def\ncurrentfile eexec\n");
    anadir(&t, e.b, e.n);
    free(privado.b);
    free(e.b);
    return t;
}

static const struct {
    const char *cadena, *simple; /* lo que lleva el diccionario de fuente; NULL, una Type 0 */
    int banderas;
    const char *clave;
} pag[NPAG] = {
    {"<03>", "/TrueType", 4, "/FontFile2"},
    {"<04> Tj 0 50 Td <05>", "/TrueType", 4, "/FontFile2"},
    {"<4142>", "/TrueType /Encoding << /Type /Encoding /BaseEncoding /WinAnsiEncoding /Differences [65 /Euro /A] >>"
               " /FirstChar 65 /LastChar 66 /Widths [250 250]", 32, "/FontFile2"},
    {"<0001000200FA>", NULL, 4, "/FontFile3"},
    {"<0001000200FA>", NULL, 4, "/FontFile3"},
    {"<DA>", "/Type1 /Encoding /MacExpertEncoding", 4, "/FontFile3"},
    {"<0102>", "/Type1 /FirstChar 1 /LastChar 2 /Widths [300 300]", 4, "/FontFile"},
};

static pdf pdf_de_prueba(void) {
    pdf p = {0};
    pdf_arbol(&p, NPAG, 3, 6);
    for (int i = 0; i < NPAG; i++) {
        texto c = {0}, prog;
        const char *tipo = "";
        poner(&c, "BT /F 100 Tf %s Tj ET", pag[i].cadena);
        if (i < 3) {
            prog = truetype(i == 2);
        } else if (i == 6) {
            prog = type1();
        } else {
            prog = cff(i < 5, i == 4);
            tipo = i < 5 ? "/Subtype /CIDFontType0C" : "/Subtype /Type1C";
        }
        const int o = 3 + 6 * i;
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R"
                       " /Resources << /Font << /F %d 0 R >> >> >>", (int)LADO, (int)LADO, o + 1, o + 2);
        pdf_contenido(&p, c.b);
        if (pag[i].simple) {
            pdf_objeto(&p, "<< /Type /Font /BaseFont /P /FontDescriptor %d 0 R /Subtype %s >>", o + 4, pag[i].simple);
        } else {
            pdf_objeto(&p, "<< /Type /Font /Subtype /Type0 /BaseFont /P /Encoding /Identity-H /DescendantFonts [%d 0 R] >>", o + 3);
        }
        pdf_objeto(&p, "<< /Type /Font /Subtype /CIDFontType0 /BaseFont /P /DW 350 /FontDescriptor %d 0 R"
                       " /CIDSystemInfo << /Registry (Adobe) /Ordering (Identity) /Supplement 0 >> >>", o + 4);
        pdf_objeto(&p, "<< /Type /FontDescriptor /FontName /P /Flags %d /FontBBox [0 0 1000 1000] /ItalicAngle 0"
                       " /Ascent 1000 /Descent 0 /CapHeight 1000 /StemV 80 %s %d 0 R >>", pag[i].banderas, pag[i].clave, o + 5);
        pdf_flujo(&p, prog.b, prog.n, "%s", tipo);
        free(c.b);
        free(prog.b);
    }
    pdf_acabar(&p);
    return p;
}

/* Las cajas de cada página, en puntos: el resto queda blanco. */
typedef struct caja {
    int pag, x0, y0, x1, y1;
} caja;
static const caja cajas[] = {
    {0, 10, 10, 30, 30}, {0, 30, 30, 70, 70}, {0, 50, 70, 70, 90},
    {1, 0, 0, 20, 20},
    {2, 0, 0, 20, 20}, {2, 35, 10, 55, 30}, {2, 55, 30, 95, 70},
    {3, 0, 0, 20, 20}, {3, 35, 0, 75, 40}, {3, 70, 0, 90, 20},
    {4, 0, 0, 10, 10}, {4, 35, 0, 55, 20}, {4, 70, 0, 80, 10},
    {5, 0, 0, 20, 20},
    {6, 30, 0, 50, 20},
};

int main(void) {
    pdf p = pdf_de_prueba();
    bp_doc *d = pdf_abrir(&p);
    static uint8_t px[LADO * LADO * 4];
    for (int i = 0; i < NPAG; i++) {
        dibujar_igual(d, i, LADO, px);
        int mal = 0, mx = 0, my = 0;
        for (int y = 0; y < LADO; y++) {
            for (int x = 0; x < LADO; x++) {
                bool dentro = false, borde = false;
                for (size_t k = 0; k < sizeof(cajas) / sizeof(cajas[0]); k++) {
                    const caja *c = &cajas[k];
                    if (c->pag != i || x < c->x0 - 1 || x > c->x1 || y < c->y0 - 1 || y > c->y1) continue;
                    if (x > c->x0 && x < c->x1 - 1 && y > c->y0 && y < c->y1 - 1) dentro = true;
                    else borde = true; /* la fila de píxeles de cada lado del borde */
                }
                if (borde && !dentro) continue;
                if ((px[((size_t)(LADO - 1 - y) * LADO + (size_t)x) * 4] < 128) != dentro) {
                    mal++;
                    mx = x;
                    my = y;
                }
            }
        }
        COMPROBAR(mal == 0, "página %d: %d puntos mal; uno, (%d, %d)", i + 1, mal, mx, my);
    }
    bp_close(d);
    pdf_liberar(&p);
    return resultado("programas_fuente");
}
