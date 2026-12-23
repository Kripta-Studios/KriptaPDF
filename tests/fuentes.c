/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los programas de fuente poco habituales y de las caras sustitutas (Kripta Studios; ISO 32000-1, 9.6). Cada
 * página de 100 x 100 escribe un glifo de cuerpo 100 en (0, 0); los de los programas son cajas de 500 x 1000:
 *  1. Una TrueType sin 'cmap': el glifo sale por su nombre, que en 'post' es uno del orden estándar de Macintosh.
 *  2. Un glifo compuesto con USE_MY_METRICS: el margen izquierdo es el de su componente, no el suyo.
 *  3. Una TrueType con la cabecera descolocada (sin número mágico, 0 unidades por em): la cara del sistema, como si
 *     no hubiera programa.
 *  4. Un Type1C que repite el ancho en cada rmoveto: el segundo contorno va donde dicen los dos últimos argumentos.
 *  5. Una fuente estrecha sin incrustar: la M de la cara sustituta se estrecha a los 300 de /Widths. En una Arial, que
 *     la cara sustituta sirve tal cual, unos /Widths erróneos no la deforman.
 * Cada página, igual con 1 y con 8 hilos. Sale con 0 si todo va bien. */
#include "prueba.h"

enum { LADO = 100, NPAG = 7 };

static void be(texto *t, unsigned v, int bytes) {
    for (int i = bytes - 1; i >= 0; i--) anadir(t, &(uint8_t){(uint8_t)(v >> (8 * i))}, 1);
}

/* La TrueType: el glifo 1, la caja, con el nombre «greater»; el 2, compuesto de él, con el nombre «question». Sin
 * 'cmap'. En la cabecera, la caja del 2 empieza en 300 y su margen es 0. */
static texto truetype(bool cabecera_rota) {
    static const char *const nombres[] = {"glyf", "head", "hhea", "hmtx", "loca", "maxp", "post"};
    enum { N = sizeof(nombres) / sizeof(nombres[0]) };
    texto tabla[N] = {{0}};
    texto *glyf = &tabla[0], *head = &tabla[1], *hhea = &tabla[2], *hmtx = &tabla[3], *loca = &tabla[4];
    texto *maxp = &tabla[5], *post = &tabla[6];
    static const unsigned caja[] = {1, 0, 0, 500, 1000, 3, 0}; /* un contorno, la caja, su último punto, sin programa */
    for (int i = 0; i < 7; i++) be(glyf, caja[i], 2);
    be(glyf, 0x01010101u, 4); /* cuatro puntos de la curva: x e y con dos bytes */
    static const int dx[] = {0, 500, 0, -500}, dy[] = {0, 0, 1000, 0};
    for (int i = 0; i < 4; i++) be(glyf, (unsigned)dx[i] & 0xFFFFu, 2);
    for (int i = 0; i < 4; i++) be(glyf, (unsigned)dy[i] & 0xFFFFu, 2);
    be(glyf, 0, 2);
    const unsigned fin1 = (unsigned)glyf->n;
    static const unsigned compuesto[] = {0xFFFF, 300, 0, 800, 1000, 0x0202, 1, 0}; /* USE_MY_METRICS, el glifo 1 */
    for (int i = 0; i < 8; i++) be(glyf, compuesto[i], 2);
    const unsigned fines[] = {0, 0, fin1, (unsigned)glyf->n};
    for (int i = 0; i < 4; i++) be(loca, fines[i], 4);
    be(head, 0x00010000u, 4);
    be(head, 0, 4);
    be(head, 0, 4);
    be(head, cabecera_rota ? 0 : 0x5F0F3CF5u, 4);
    be(head, 0, 2);
    be(head, cabecera_rota ? 0 : 1000, 2);
    for (int i = 0; i < 17; i++) be(head, i == 15, 2); /* indexToLocFormat: loca de 32 bits */
    be(hhea, 0x00010000u, 4);
    for (int i = 0; i < 15; i++) be(hhea, 0, 2);
    be(hhea, 3, 2);
    for (int i = 0; i < 3; i++) be(hmtx, 1000u << 16, 4);
    be(maxp, 0x00010000u, 4);
    be(maxp, 3, 2);
    for (int i = 0; i < 13; i++) be(maxp, 0, 2);
    be(post, 0x00020000u, 4);
    for (int i = 0; i < 7; i++) be(post, 0, 4);
    static const unsigned indices[] = {3, 0, 33, 34}; /* tres glifos: .notdef, greater y question */
    for (int i = 0; i < 4; i++) be(post, indices[i], 2);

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

/* Un CFF con .notdef, space y exclam; exclam son dos cajas de 200 x 1000, en x = 0 y en x = 300. */
static const char cff_hex[] =
    "01000401"                 /* cabecera */
    "000101010241"             /* nombres: «A» */
    "00010101071d0000002511"   /* diccionario: CharStrings en 37 */
    "0000" "0000"              /* ni cadenas ni subrutinas */
    "000000000000000000000000" /* hasta 37 */
    "00030101020320" "0e" "0e" /* tres programas; los dos primeros, vacíos */
    "bd8b8b15" "f75c06" "fa7c07" "fb5c06"         /* 50 0 0 rmoveto; 200 hlineto; 1000 vlineto; -200 hlineto */
    "bdf7c0fe7c15" "f75c06" "fa7c07" "fb5c06" "0e"; /* 50 300 -1000 rmoveto y lo mismo */

static pdf pdf_de_prueba(void) {
    static const struct {
        const char *cadena, *fuente; /* la fuente, con el objeto de su descriptor si lo lleva */
        int descriptor;
    } pag[NPAG] = {
        {">", "/TrueType /BaseFont /Caja /Encoding /WinAnsiEncoding", 1},
        {"?", "/TrueType /BaseFont /Caja /Encoding /WinAnsiEncoding", 1},
        {">", "/TrueType /BaseFont /Arial /Encoding /WinAnsiEncoding", 3},
        {">", "/TrueType /BaseFont /Arial /Encoding /WinAnsiEncoding", 5}, /* sin programa: como la 3 */
        {"!", "/Type1 /BaseFont /Cajas", 7},
        {"M", "/TrueType /BaseFont /ArialNarrow /FirstChar 77 /LastChar 77 /Widths [300]", 5},
        {"M", "/TrueType /BaseFont /Arial,Bold /FirstChar 77 /LastChar 77 /Widths [300]", 5},
    };
    enum { D = 3 + 3 * NPAG }; /* primer descriptor */
    pdf p = {0};
    pdf_arbol(&p, NPAG, 3, 3);
    for (int i = 0; i < NPAG; i++) {
        char c[64];
        snprintf(c, sizeof(c), "BT /F1 100 Tf (%s) Tj ET", pag[i].cadena);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R"
                       " /Resources << /Font << /F1 %d 0 R >> >> >>", 4 + 3 * i, 5 + 3 * i);
        pdf_contenido(&p, c);
        pdf_objeto(&p, "<< /Type /Font /Subtype %s /FontDescriptor %d 0 R >>", pag[i].fuente,
                   D + pag[i].descriptor - 1);
    }
    for (int k = 0; k < 2; k++) {
        texto t = truetype(k == 1);
        pdf_objeto(&p, "<< /Type /FontDescriptor /FontName /Caja /Flags 32 /FontFile2 %d 0 R >>", D + 2 * k + 1);
        pdf_flujo(&p, t.b, t.n, "/Length1 %zu", t.n);
        free(t.b);
    }
    pdf_objeto(&p, "<< /Type /FontDescriptor /FontName /Arial /Flags 32 >>");
    pdf_objeto(&p, "null");
    pdf_objeto(&p, "<< /Type /FontDescriptor /FontName /Cajas /Flags 4 /FontFile3 %d 0 R >>", D + 7);
    uint8_t cff[256];
    pdf_flujo(&p, cff, de_hex(cff_hex, cff, sizeof(cff)), "/Subtype /Type1C");
    pdf_acabar(&p);
    return p;
}

int main(void) {
    static const uint8_t negro[3] = {0, 0, 0}, blanco[3] = {255, 255, 255};
    static uint8_t px[NPAG][LADO * LADO * 4];
    pdf p = pdf_de_prueba();
    bp_doc *d = pdf_abrir(&p);
    for (int i = 0; i < NPAG; i++) dibujar_igual(d, i, LADO, px[i]);
    for (int i = 0; i < 2; i++) {
        comprobar_punto(px[i], LADO, i, 5, 50, negro, 0);
        comprobar_punto(px[i], LADO, i, 45, 50, negro, 0);
        comprobar_punto(px[i], LADO, i, 55, 50, blanco, 0);
    }
    COMPROBAR(memcmp(px[2], px[3], sizeof(px[2])) == 0, "la cabecera rota no sale como sin programa");
    static const int xs[] = {10, 25, 40, 60};
    for (int i = 0; i < 4; i++) comprobar_punto(px[4], LADO, 4, xs[i], 50, (i & 1) ? blanco : negro, 0);
    int dentro[2] = {0}, fuera[2] = {0};
    for (int k = 0; k < 2; k++) {
        for (int i = 0; i < LADO * LADO; i++) *(i % LADO < 30 ? &dentro[k] : &fuera[k]) += px[5 + k][4 * i] < 128;
    }
    COMPROBAR(dentro[0] > 0 && fuera[0] == 0, "la M estrecha tiene %d píxeles dentro de su ancho y %d fuera", dentro[0],
              fuera[0]);
    COMPROBAR(dentro[1] > 0 && fuera[1] > dentro[1], "la M de Arial se ha estrechado: %d píxeles dentro y %d fuera",
              dentro[1], fuera[1]);
    bp_close(d);
    pdf_liberar(&p);
    return resultado("fuentes");
}
