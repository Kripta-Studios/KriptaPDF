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
 *  6. Un CFF en /FontFile, y un Type 1 cuyo primer glifo no es .notdef.
 *  7. Un OpenType en una CIDFontType0: su /CIDToGIDMap vale.
 *  8. Un espacio llamado .notdef en /Differences, sin programa: ocupa lo que un espacio.
 *  9. Un OpenType con CFF en una fuente simple: sus glifos salen por el nombre.
 * 10. Sin incrustar y con una carpeta de fuentes propia, en la que Times New Roman es la caja: /TimesNewRoman la usa
 *     y /Times-Roman, que es otra fuente, no.
 * 11. Nombres de /Differences que son el índice del glifo, «g1» y «glyph00001», en una TrueType que no los tiene; ni un
 *     índice que el programa no tiene ni un nombre de solo cifras pintan nada.
 * 12. En esa carpeta, una cara que se llama como la fuente que pide el PDF, aunque su fichero separe las palabras; un
 *     nombre con una barra no sale de la carpeta. Es la fuente que se pide: unos /Widths casi iguales no la estrechan.
 * 13. Una TrueType con una sola subtabla de 'cmap': la (3,0), que va por códigos desde F000, aunque /Flags diga que no es
 *     simbólica y haya /Encoding, salvo el código al que /Differences llama .notdef; y las de plataforma 0, que son
 *     Unicode, con /Encoding y sin él, pero no una que no da ningún glifo de los corrientes. Con una (1,0) además, el código
 *     de un carácter que no está no se busca en ella.
 * Cada página, igual con 1 y con 8 hilos. Sale con 0 si todo va bien. */
#include "prueba.h"

enum { LADO = 100, NPAG = 26 };

static void be(texto *t, unsigned v, int bytes) {
    for (int i = bytes - 1; i >= 0; i--) anadir(t, &(uint8_t){(uint8_t)(v >> (8 * i))}, 1);
}

/* La TrueType: el glifo 1, la caja, con el nombre «greater»; el 2, compuesto de él, con el nombre «question». Sin
 * 'cmap', o con una subtabla de esa plataforma y codificación que lleva a la caja el carácter «primero» y a nada el
 * siguiente; con otra, la (1,0), si es romana, que lleva a la caja el código C1. En la cabecera, la caja del 2 empieza en 300 y su margen es 0. */
static texto truetype(bool cabecera_rota, unsigned plataforma, unsigned codificacion, unsigned primero,
                      bool romana) {
    static const char *const nombres[] = {"glyf", "head", "hhea", "hmtx", "loca", "maxp", "post", "cmap"};
    enum { MAX = sizeof(nombres) / sizeof(nombres[0]) };
    const int N = primero ? MAX : MAX - 1;
    texto tabla[MAX] = {{0}};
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
    const unsigned cmap[] = {0, 1, plataforma, codificacion, 0, 12, 6, 14, 0, primero, 2, 1, 0}; /* de formato 6 */
    const unsigned otra[] = {0, 2, plataforma, codificacion, 0, 20, 1, 0, 0, 34, 6, 14, 0, primero, 2, 1, 0, 6, 14, 0, 0xC1, 2, 1, 0};
    for (int i = 0; primero && i < (romana ? 24 : 13); i++) be(&tabla[7], romana ? otra[i] : cmap[i], 2);

    texto t = {0};
    be(&t, 0x00010000u, 4);
    be(&t, (unsigned)N, 2);
    be(&t, 0, 4);
    be(&t, 0, 2);
    unsigned pos = 12 + 16 * (unsigned)N;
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

/* Un Type 1 con dos glifos: el 0 es exclam, la caja de 500 x 1000, y el 1, .notdef, vacío. */
static texto type1(void) {
    static const char *const nombre[] = {"exclam", ".notdef"};
    static const char caja[] = "\x8b\xfa\x7c\x0d\x8b\x8b\x15\xf8\x88\x06\xfa\x7c\x07\xfc\x88\x06\x09\x0e";
    static const char vacio[] = "\x8b\xfa\x7c\x0d\x0e";
    texto privado = {0}, t = {0};
    poner(&privado, "dup /Private 8 dict dup begin /lenIV 4 def\n2 index /CharStrings 2 dict dup begin\n");
    for (int i = 0; i < 2; i++) {
        texto c = cifrar(i ? vacio : caja, i ? sizeof(vacio) - 1 : sizeof(caja) - 1, 4330);
        poner(&privado, "/%s %zu RD ", nombre[i], c.n);
        anadir(&privado, c.b, c.n);
        poner(&privado, " ND\n");
        free(c.b);
    }
    poner(&privado, "end end readonly put mark currentfile closefile\n");
    texto e = cifrar(privado.b, privado.n, 55665);
    poner(&t, "%%!PS-AdobeFont-1.0: Caja\n/FontMatrix [0.001 0 0 0.001 0 0] def\n/Encoding StandardEncoding def\n"
              "currentfile eexec\n");
    anadir(&t, e.b, e.n);
    free(privado.b);
    free(e.b);
    return t;
}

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
        {"M", "/TrueType /BaseFont /CajaEstrecha /FirstChar 77 /LastChar 77 /Widths [300]", 5},
        {"M", "/TrueType /BaseFont /Arial,Bold /FirstChar 77 /LastChar 77 /Widths [300]", 5},
        {"!", "/Type1 /BaseFont /Cajas", 9},
        {"!", "/Type1 /BaseFont /Caja", 10},
        {"\\000\\005", "/Type0 /BaseFont /Cajas /Encoding /Identity-H", 14},
        {" i", "/Type1 /BaseFont /Arial /Encoding << /Differences [32 /.notdef] >>", 5},
        {" i", "/Type1 /BaseFont /Arial", 5},
        {"!", "/Type1 /BaseFont /Cajas", 12},
        {"A", "/TrueType /BaseFont /Caja /Encoding << /Differences [65 /g1 /glyph00001 /g99999 /1] >>", 1},
        {"B", "/TrueType /BaseFont /Caja /Encoding << /Differences [65 /g1 /glyph00001 /g99999 /1] >>", 1},
        {"C", "/TrueType /BaseFont /Caja /Encoding << /Differences [65 /g1 /glyph00001 /g99999 /1] >>", 1},
        {"D", "/TrueType /BaseFont /Caja /Encoding << /Differences [65 /g1 /glyph00001 /g99999 /1] >>", 1},
        {"A", "/TrueType /BaseFont /Caja /Encoding /WinAnsiEncoding", 17},
        {"A", "/TrueType /BaseFont /Caja /Encoding /WinAnsiEncoding", 19},
        {"A", "/TrueType /BaseFont /Caja", 19},
        {"A", "/TrueType /BaseFont /Caja /Encoding /WinAnsiEncoding", 21},
        {"A", "/TrueType /BaseFont /Caja /Encoding << /Differences [65 /.notdef] >>", 17},
        {"\\001", "/TrueType /BaseFont /Caja", 19},
        {"\\301", "/TrueType /BaseFont /Caja /Encoding /WinAnsiEncoding", 23},
        {"\\001", "/TrueType /BaseFont /Caja", 25},
        {"\\001", "/TrueType /BaseFont /Caja", 27},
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
        const int o = D + pag[i].descriptor - 1; /* en la Type0, el de su CIDFont */
        pdf_objeto(&p, "<< /Type /Font /Subtype %s /FontDescriptor %d 0 R /DescendantFonts [%d 0 R] >>", pag[i].fuente, o, o);
    }
    for (int k = 0; k < 2; k++) {
        texto t = truetype(k == 1, 0, 0, 0, false);
        pdf_objeto(&p, "<< /Type /FontDescriptor /FontName /Caja /Flags 32 /FontFile2 %d 0 R >>", D + 2 * k + 1);
        pdf_flujo(&p, t.b, t.n, "/Length1 %zu", t.n);
        free(t.b);
    }
    pdf_objeto(&p, "<< /Type /FontDescriptor /FontName /Arial /Flags 32 >>");
    pdf_objeto(&p, "null");
    pdf_objeto(&p, "<< /Type /FontDescriptor /FontName /Cajas /Flags 4 /FontFile3 %d 0 R >>", D + 7);
    uint8_t cff[256];
    const size_t n = de_hex(cff_hex, cff, sizeof(cff));
    pdf_flujo(&p, cff, n, "/Subtype /Type1C");
    pdf_objeto(&p, "<< /Type /FontDescriptor /FontName /Cajas /Flags 4 /FontFile %d 0 R >>", D + 15);
    pdf_objeto(&p, "<< /Type /FontDescriptor /FontName /Caja /Flags 4 /FontFile %d 0 R >>", D + 10);
    texto t1 = type1();
    pdf_flujo(&p, t1.b, t1.n, "%s", "");
    free(t1.b);
    pdf_objeto(&p, "<< /Type /FontDescriptor /FontName /Cajas /Flags 4 /FontFile3 %d 0 R >>", D + 12);
    texto otf = {0};
    static const unsigned dir[] = {1, 16, 0, 0};
    anadir(&otf, "OTTO", 4);
    for (int i = 0; i < 4; i++) be(&otf, dir[i], 2);
    anadir(&otf, "CFF ", 4);
    be(&otf, 0, 4);
    be(&otf, 28, 4);
    be(&otf, (unsigned)n, 4);
    anadir(&otf, cff, n);
    pdf_flujo(&p, otf.b, otf.n, "/Subtype /OpenType");
    free(otf.b);
    pdf_objeto(&p, "<< /Type /Font /Subtype /CIDFontType0 /BaseFont /Cajas /FontDescriptor %d 0 R /CIDToGIDMap %d 0 R "
                   "/CIDSystemInfo << /Registry (Adobe) /Ordering (Identity) /Supplement 0 >> >>", D + 11, D + 14);
    pdf_flujo(&p, "\0\0\0\0\0\0\0\0\0\0\0\2", 12, "%s", "");
    pdf_flujo(&p, cff, n, "%s", "");
    static const unsigned cmap[][3] = {{3, 0, 0xF041}, {0, 1, 'A'}, {0, 6, 'A'}, {3, 0, 0xF041}, {0, 3, 0x3000}, {0, 3, 0x0410}};
    for (int k = 0; k < 6; k++) {
        texto t = truetype(false, cmap[k][0], cmap[k][1], cmap[k][2], k == 3);
        pdf_objeto(&p, "<< /Type /FontDescriptor /FontName /Caja /Flags 32 /FontFile2 %d 0 R >>", D + 17 + 2 * k);
        pdf_flujo(&p, t.b, t.n, "/Length1 %zu", t.n);
        free(t.b);
    }
    pdf_acabar(&p);
    return p;
}

/* Las fuentes sin incrustar que se buscan en una carpeta (font_dir): la de trabajo, con la caja como única cara. */
static void sin_incrustar(void) {
    static const char *const ficheros[] = {"Times New Roman.ttf", "times.ttf", "LiberationSerif-Regular.ttf",
                                           "Caja Suelta Bold.ttf"};
    static const struct {
        const char *fuente;
        bool caja;
    } pag[] = {
        {"/TimesNewRoman", true},
        {"/Times-Roman", false},
        {"/CajaSuelta-Bold", true},
        {"/ABCDEF+CajaSuelta,Bold", true},
        /* es la que se pide: por una diferencia pequeña no se estrecha; por una grande, sí, o se montaría en la siguiente */
        {"/CajaSuelta-Bold /FirstChar 62 /LastChar 62 /Widths [985]", true},
        {"/CajaSuelta-Bold /FirstChar 62 /LastChar 62 /Widths [300]", false},
        {"/.#2FCajaSuelta-Bold", false},
    };
    enum { N = sizeof(pag) / sizeof(pag[0]), NF = sizeof(ficheros) / sizeof(ficheros[0]) };
    texto t = truetype(false, 0, 0, 0, false);
    for (int i = 0; i < NF; i++) {
        FILE *f = fopen(ficheros[i], "wb");
        COMPROBAR(f && fwrite(t.b, 1, t.n, f) == t.n, "no se puede escribir %s", ficheros[i]);
        if (f) fclose(f);
    }
    free(t.b);
    pdf p = {0};
    pdf_arbol(&p, N, 3, 3);
    for (int i = 0; i < N; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R"
                       " /Resources << /Font << /F1 %d 0 R >> >> >>", 4 + 3 * i, 5 + 3 * i);
        pdf_contenido(&p, "BT /F1 100 Tf (>) Tj ET");
        pdf_objeto(&p, "<< /Type /Font /Subtype /TrueType /BaseFont %s /Encoding /WinAnsiEncoding >>", pag[i].fuente);
    }
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    for (int i = 0; i < N; i++) {
        static uint8_t px[LADO * LADO * 4];
        bp_render_opts o;
        memset(&o, 0, sizeof(o));
        o.num_threads = 1;
        o.font_dir = ".";
        COMPROBAR(bp_render_page(d, i, LADO, LADO, &o, px) == 0, "bp_render_page de %s", pag[i].fuente);
        int tinta = 0;
        for (int k = 0; k < LADO * LADO; k++) tinta += px[4 * k] < 128;
        COMPROBAR((tinta == LADO * LADO / 2) == pag[i].caja, "%s %s la caja (%d píxeles)", pag[i].fuente,
                  pag[i].caja ? "no es" : "es", tinta);
        COMPROBAR(tinta > 0 || i != 1, "%s sale en blanco", pag[i].fuente);
    }
    bp_close(d);
    pdf_liberar(&p);
    for (int i = 0; i < NF; i++) remove(ficheros[i]);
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
    static const int cajas[] = {4, 7, 9, 12};
    for (int k = 0; k < 4; k++) {
        for (int i = 0; i < 4; i++) comprobar_punto(px[cajas[k]], LADO, cajas[k], xs[i], 50, (i & 1) ? blanco : negro, 0);
    }
    comprobar_punto(px[8], LADO, 8, 25, 50, negro, 0);
    comprobar_punto(px[8], LADO, 8, 60, 50, blanco, 0);
    COMPROBAR(memcmp(px[10], px[11], sizeof(px[10])) == 0, "un espacio llamado .notdef no ocupa lo que un espacio");
    for (int i = 13; i < 17; i++) {
        comprobar_punto(px[i], LADO, i, 25, 50, i < 15 ? negro : blanco, 0);
        comprobar_punto(px[i], LADO, i, 60, 50, blanco, 0);
    }
    for (int i = 17; i < NPAG; i++) {
        comprobar_punto(px[i], LADO, i, 5, 95, i < 21 || i == 24 ? negro : blanco, 0); /* una esquina de la caja: no es una letra */
        comprobar_punto(px[i], LADO, i, 25, 50, i < 21 || i == 24 ? negro : blanco, 0);
        comprobar_punto(px[i], LADO, i, 60, 50, blanco, 0);
    }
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
    sin_incrustar();
    return resultado("fuentes");
}
