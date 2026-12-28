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
 * 14. Una TrueType simbólica con (3,0) y con nombres en /Differences: manda el código (9.6.6.4). Por el nombre saldría de la
 *     (1,0) otro glifo, uno vacío.
 * 15. Letras japonesas sin incrustar: salen de la cara japonesa, por la colección de sus CID (Japan1) o, si no la dicen, por
 *     lo que diga /ToUnicode; una fuente que solo lleva a letras latinas no la usa. También los CID que el CMap horizontal de
 *     UTF-16 no menciona: las formas verticales y los que solo están en el de UCS-2.
 *     La letra que esa cara no tiene sale de otra: la A, de la latina; las demás, de las otras de Asia oriental.
 * 16. Una CIDFontType2 sin incrustar, de colección Identity y sin /ToUnicode, o con uno que no dice nada de ese código: el CID es
 *     el número del glifo en la cara que se llama como ella, y en Arial, el que tiene en Arial aunque la cara numere de otra
 *     forma. Nada, si la cara es otra, si la colección no es ésa, si hay /CIDToGIDMap o si no hay tal glifo.
 * 17. Lo que cuestan las letras que no tiene ninguna cara: se buscan una vez, aunque sean muchas y se repitan.
 * Cada página, igual con 1 y con 8 hilos. Sale con 0 si todo va bien. */
#include "coste.h"
#include "prueba.h"

enum { LADO = 100, NPAG = 27 };

static void be(texto *t, unsigned v, int bytes) {
    for (int i = bytes - 1; i >= 0; i--) anadir(t, &(uint8_t){(uint8_t)(v >> (8 * i))}, 1);
}

/* La TrueType: el glifo 1, la caja, con el nombre «greater»; el 2, compuesto de él, con el nombre «question». Sin
 * 'cmap', o con una subtabla de esa plataforma y codificación que lleva a la caja el carácter «primero» y a nada el
 * siguiente; con otra, la (1,0), si es romana, que lleva a la caja el código C1 y al glifo 3, vacío, el C2. En la cabecera, la caja del 2 empieza en 300 y su margen es 0.
 * Si «primero» pasa de 16 bits son dos caracteres, el menor en los de abajo, y los dos llevan a la caja. Con `con_vert`, el menor
 * lleva al glifo 3, y en vertical ése se cambia por la caja: 'GSUB', con la sustitución detrás de una de extensión. */
static bool con_vert;
static texto truetype(bool cabecera_rota, unsigned plataforma, unsigned codificacion, unsigned primero,
                      bool romana) {
    static const char *const nombres[] = {"glyf", "head", "hhea", "hmtx", "loca", "maxp", "post", "cmap", "GSUB"};
    enum { MAX = sizeof(nombres) / sizeof(nombres[0]) };
    const int N = primero ? MAX - !con_vert : MAX - 2;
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
    const unsigned fines[] = {0, 0, fin1, (unsigned)glyf->n, (unsigned)glyf->n};
    for (int i = 0; i < 5; i++) be(loca, fines[i], 4);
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
    be(maxp, 4, 2);
    for (int i = 0; i < 13; i++) be(maxp, 0, 2);
    be(post, 0x00020000u, 4);
    for (int i = 0; i < 7; i++) be(post, 0, 4);
    static const unsigned indices[] = {4, 0, 33, 34, 1}; /* cuatro glifos: .notdef, greater, question y .null */
    for (int i = 0; i < 5; i++) be(post, indices[i], 2);
    const unsigned cmap[] = {0, 1, plataforma, codificacion, 0, 12, 6, 14, 0, primero, 2, 1, 0}; /* de formato 6 */
    const unsigned otra[] = {0, 2, plataforma, codificacion, 0, 20, 1, 0, 0, 34, 6, 14, 0, primero, 2, 1, 0, 6, 14, 0, 0xC1, 2, 1, 3};
    for (int i = 0; primero && i < (romana ? 24 : 13); i++) be(&tabla[7], romana ? otra[i] : cmap[i], 2);

    if (primero > 0xFFFFu) { /* de formato 4, con un tramo para cada uno */
        const unsigned a = primero & 0xFFFFu, b = primero >> 16;
        const unsigned dos[] = {0, 1, plataforma, codificacion, 0, 12, 4, 40, 0, 6, 4, 1, 2, a, b, 0xFFFF, 0, a, b, 0xFFFF,
                                ((con_vert ? 3 : 1) - a) & 0xFFFFu, (1 - b) & 0xFFFFu, 1, 0, 0, 0};
        tabla[7].n = 0;
        for (int i = 0; i < 26; i++) be(&tabla[7], dos[i], 2);
    }

    static const unsigned gsub[] = {1, 0, 0, 10, 24, 1, 0x7665, 0x7274, 8, 0, 1, 0,        /* un rasgo, 'vert' */
                                    1, 4, 7, 0, 1, 8, 1, 1, 0, 8, 2, 8, 1, 1, 2, 1, 3, 3, 0}; /* el 3 (tramo 3 a 3), por el 1 */
    for (int i = 0; con_vert && i < 31; i++) be(&tabla[8], gsub[i], 2);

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
        {"A", "/TrueType /BaseFont /Caja /Encoding << /BaseEncoding /WinAnsiEncoding /Differences [65 /logicalnot] >>", 29},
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
    static const unsigned cmap[][3] = {{3, 0, 0xF041}, {0, 1, 'A'}, {0, 6, 'A'}, {3, 0, 0xF041}, {0, 3, 0x3000}, {0, 3, 0x0410}, {3, 0, 0xF041}};
    for (int k = 0; k < 7; k++) {
        texto t = truetype(false, cmap[k][0], cmap[k][1], cmap[k][2], k == 3 || k == 6);
        pdf_objeto(&p, "<< /Type /FontDescriptor /FontName /Caja /Flags %d /FontFile2 %d 0 R >>", k == 6 ? 4 : 32, D + 17 + 2 * k);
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

/* Una colección con esas dos caras: el índice y las dos fuentes, con sus tablas contadas desde el principio del fichero. */
static texto coleccion(texto a, texto b) {
    texto t = {0};
    const unsigned base[2] = {20, 20 + (unsigned)a.n};
    anadir(&t, "ttcf", 4);
    be(&t, 0x00010000u, 4);
    be(&t, 2, 4);
    for (int i = 0; i < 2; i++) be(&t, base[i], 4);
    anadir(&t, a.b, a.n);
    anadir(&t, b.b, b.n);
    for (int i = 0; i < 2; i++) {
        uint8_t *f = (uint8_t *)t.b + base[i];
        for (int k = 0; k < f[5]; k++) {
            uint8_t *q = f + 12 + 16 * k + 8;
            const unsigned v = ((unsigned)q[0] << 24 | (unsigned)q[1] << 16 | (unsigned)q[2] << 8 | q[3]) + base[i];
            for (int j = 0; j < 4; j++) q[j] = (uint8_t)(v >> (24 - 8 * j));
        }
    }
    free(a.b);
    free(b.b);
    return t;
}

/* Los ficheros de las japonesas. En Windows fopen no entiende UTF-8: con el nombre de las suyas. */
#ifdef _WIN32
#define JAPONESA "YuGothR.ttc"
#define MINCHO "msmincho.ttc"
#else
#define JAPONESA "ヒラギノ角ゴシック W3.ttc"
#define MINCHO "ヒラギノ明朝 ProN.ttc"
#endif

/* Las de Asia oriental, en la carpeta de trabajo: la caja es cada uno de los caracteres de su fichero, que se llama como una
 * de las caras del sistema. */
static void asia_sin_incrustar(void) {
    static const struct {
        const char *nombre;
        unsigned caracteres, segunda; /* si hay segunda, colección: con estos en la cara 0 y ese en la 1 */
    } ficheros[] = {
        {JAPONESA, 0x30420041, 0},
        {MINCHO, 0x30443042, 0}, /* las hiraganas A e I */
        {"STHeiti Light.ttc", 0x0041, 0x752856FD},
        {"msjh.ttc", 0x570B2550, 0},
        {"AppleSDGothicNeo.ttc", 0xD55C3001, 0},
        {"msgothic.ttc", 0x2FE0, 0}, /* no es ningún carácter: no lo tiene ninguna cara del sistema */
        {"Arial.ttf", 0x0041, 0},
        {"arial.ttf", 0x0041, 0},
        {"LiberationSans-Regular.ttf", 0x0041, 0},
    };
    static const char fila[] = "3 beginbfrange <0000> <00FF> <0000> <3000> <30FF> <3000> <AC00> <ACFF> <AC00> endbfrange";
    static const struct {
        const char *fuente, *codificacion, *orden, *cadena, *a_unicode;
    } pag[] = {
        {"MS-Gothic", "UniJIS-UTF16-H", "Japan1", "3042", NULL},
        {"MS-Gothic", "90ms-RKSJ-H", "Japan1", "82A0", NULL},
        {"MS-Gothic", "Identity-H", "Identity", "0007", "1 beginbfchar <0007> <3042> endbfchar"},
        {"MS-Gothic", "Identity-H", "Identity", "0007", "1 beginbfchar <0007> <0041> endbfchar"},
        {"MS-Gothic", "90ms-RKSJ-H", "Japan1", "41", NULL},      /* de media anchura */
        {"ArialMT", "Identity-H", "Identity", "0041", fila},     /* filas enteras: no es coreana */
        {"HeiseiMin-W3", "UniJIS-UTF16-H", "Japan1", "3044", NULL}, /* solo está en la que lleva serifa */
        {"SimHei", "UniGB-UTF16-H", "GB1", "56FD", NULL},        /* en la segunda cara de la colección */
        {"MHei", "UniCNS-UTF16-H", "CNS1", "570B", NULL},        /* la primera colección no la tiene; la siguiente, sí */
        {"MHei", "UniCNS-UCS2-H", "CNS1", "2550", NULL},         /* su CID no está en UniCNS-UTF16-H */
        {"HYGoThic", "Identity-H", "Korea1", "1F78", NULL},      /* la coma, en su forma vertical ('vert') */
        {"SimHei", "UniGB-UTF16-H", "GB1", "7528", NULL},        /* su CID es también el del radical 2F64 */
        {"HYGoThic", "Identity-H", "Korea1", "0022", NULL},      /* la A, que su cara no tiene: de la latina */
        {"SimHei", "Identity-H", "Identity", "0007", "2 beginbfchar <0007> <2FE0> <0008> <56FD> endbfchar"}, /* de una japonesa */
    };
    enum { N = sizeof(pag) / sizeof(pag[0]), NF = sizeof(ficheros) / sizeof(ficheros[0]) };
    for (int i = 0; i < NF; i++) {
        con_vert = strncmp(ficheros[i].nombre, "Apple", 5) == 0;
        texto t = truetype(false, 3, 1, ficheros[i].caracteres, false);
        con_vert = false;
        if (ficheros[i].segunda) t = coleccion(t, truetype(false, 3, 1, ficheros[i].segunda, false));
        FILE *f = fopen(ficheros[i].nombre, "wb");
        COMPROBAR(f && fwrite(t.b, 1, t.n, f) == t.n, "no se puede escribir %s", ficheros[i].nombre);
        if (f) fclose(f);
        free(t.b);
    }
    pdf p = {0};
    pdf_arbol(&p, N, 3, 5);
    for (int i = 0; i < N; i++) {
        char c[256];
        snprintf(c, sizeof(c), "BT /F1 100 Tf <%s> Tj ET", pag[i].cadena);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R"
                       " /Resources << /Font << /F1 %d 0 R >> >> >>", 4 + 5 * i, 5 + 5 * i);
        pdf_contenido(&p, c);
        pdf_objeto(&p, "<< /Type /Font /Subtype /Type0 /BaseFont /%s /Encoding /%s /DescendantFonts [%d 0 R]%s%.0d%s >>",
                   pag[i].fuente, pag[i].codificacion, 6 + 5 * i, pag[i].a_unicode ? " /ToUnicode " : "",
                   pag[i].a_unicode ? 7 + 5 * i : 0, pag[i].a_unicode ? " 0 R" : "");
        pdf_objeto(&p, "<< /Type /Font /Subtype /CIDFontType2 /BaseFont /%s /CIDSystemInfo << /Registry (Adobe)"
                       " /Ordering (%s) /Supplement 2 >> >>", pag[i].fuente, pag[i].orden);
        snprintf(c, sizeof(c), "1 begincodespacerange <0000> <FFFF> endcodespacerange %s",
                 pag[i].a_unicode ? pag[i].a_unicode : "");
        pdf_contenido(&p, c);
    }
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    for (int i = 0; i < N; i++) {
        static uint8_t px[LADO * LADO * 4];
        bp_render_opts o;
        memset(&o, 0, sizeof(o));
        o.num_threads = 1;
        o.font_dir = ".";
        COMPROBAR(bp_render_page(d, i, LADO, LADO, &o, px) == 0, "bp_render_page de %s", pag[i].codificacion);
        int tinta = 0;
        for (int k = 0; k < LADO * LADO; k++) tinta += px[4 * k] < 128;
        COMPROBAR(tinta == LADO * LADO / 2, "la página %d de Asia (%s) no es la caja (%d píxeles)", i + 1, pag[i].fuente, tinta);
    }
    bp_close(d);
    pdf_liberar(&p);
    for (int i = 0; i < NF; i++) remove(ficheros[i].nombre);
}

/* Segundos de CPU, los mejores de tres, de una página que escribe quince veces 40.000 letras y otras 40.000, las mismas (otras = 4) o no
 * (5: es el plano de Unicode, sin asignar, así que no las tiene ninguna cara). */
static double letras_sin_cara(int otras) {
    enum { LETRAS = 40000, VECES = 15 };
    static uint8_t px[LADO * LADO * 4];
    char c[128];
    texto t = {0};
    pdf p = {0};
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&p, "<< /Type /Pages /Count 1 /Kids [3 0 R] >>");
    for (int i = 0; i < VECES; i++) anadir(&t, " 4 0 R 5 0 R", 12);
    anadir(&t, "", 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents [%s] /Resources << /Font << /F4 6 0 R /F5 9 0 R >> >> >>",
               (const char *)t.b);
    for (int k = 0; k < 2; k++) {
        t.n = 0;
        anadir(&t, c, (size_t)snprintf(c, sizeof(c), "BT /F%d 1 Tf 10 50 Td <", k ? otras : 4));
        for (int i = 0; i < LETRAS; i++) anadir(&t, c, (size_t)snprintf(c, sizeof(c), "%04X", i));
        anadir(&t, "> Tj ET", 7);
        pdf_flujo(&p, t.b, t.n, "%s", "");
    }
    for (int plano = 4; plano < 6; plano++) {
        const int o = plano == 4 ? 6 : 9;
        pdf_objeto(&p, "<< /Type /Font /Subtype /Type0 /BaseFont /SimHei /Encoding /Identity-H /DescendantFonts [%d 0 R] /ToUnicode %d 0 R >>", o + 1, o + 2);
        pdf_objeto(&p, "<< /Type /Font /Subtype /CIDFontType2 /BaseFont /SimHei /DW 0 /CIDSystemInfo << /Registry (Adobe) /Ordering (GB1) /Supplement 2 >> >>");
        t.n = 0;
        anadir(&t, c, (size_t)snprintf(c, sizeof(c), "1 begincodespacerange <0000> <FFFF> endcodespacerange\n"));
        for (int i = 0; i < LETRAS; i += 128) {
            const unsigned u = (unsigned)(plano - 1) * 0x10000u + (unsigned)i; /* sin los 0x10000 de UTF-16 */
            anadir(&t, c, (size_t)snprintf(c, sizeof(c), "1 beginbfrange <%04X> <%04X> <%04X%04X> endbfrange\n", i, i + 127, 0xD800u + (u >> 10), 0xDC00u + (u & 1023u)));
        }
        pdf_flujo(&p, t.b, t.n, "%s", "");
    }
    free(t.b);
    pdf_acabar(&p);
    double mejor = 1e9;
    for (int vez = 0; vez < 3; vez++) {
        bp_doc *d = pdf_abrir(&p);
        const double t0 = cpu_s();
        dibujar(d, 0, LADO, LADO, 1, px);
        const double dt = cpu_s() - t0;
        if (dt < mejor) mejor = dt;
        bp_close(d);
    }
    pdf_liberar(&p);
    return mejor;
}

/* La caja es el glifo 1 y la letra A en todas las caras. */
static void por_numero(void) {
    static const char *const ficheros[] = {"Verdana.ttf", "Arial.ttf", "arial.ttf", "LiberationSans-Regular.ttf",
                                           JAPONESA, "STHeiti Light.ttc"};
    static const char suelto[] = "/ToUnicode 3 0 R", kana[] = "/ToUnicode 4 0 R", ideograma[] = "/ToUnicode 5 0 R",
                      mapa[] = "/CIDToGIDMap 3 0 R";
    static const struct {
        const char *fuente, *orden, *cadena, *fd, *cidf;
        bool caja;
    } pag[] = {
        {"Verdana", "Identity", "0001", "", "", true},
        {"ABCDEF+Verdana", "Identity", "0001", suelto, "", true}, /* lleva el 0001 a una letra que la cara no tiene */
        {"Verdana", "Identity", "0009", "", "", false},
        {"Verdana", "UCS", "0001", "", "", false},
        {"Verdana", "Identity", "0001", "", mapa, false},
        {"Verdana", "Identity", "0001", "", "/W [1 [999]]", true}, /* la cara da 1000 */
        {"Verdana", "Identity", "0001", "", "/W [1 [600]]", false}, /* no es el glifo del documento */
        {"Verdana", "Identity", "0001", "", "/DW 600", false},
        {"ArialMT", "Identity", "0024", "", "", true}, /* el 36 de Arial es la A */
        {"ArialMT", "Identity", "0001", "", "", false},
        {"ArialMT", "Identity", "FFFF", "", "", false},
        {"Helvetica", "Identity", "0024", "", "", false},
        {"NoEsta", "Identity", "0001", "", "", false},
        {"ArialMT", "Identity", "0400", kana, "", true}, /* por /ToUnicode, se dibuja con una cara japonesa */
        {"ArialMT", "Identity", "0024", kana, "", true}, /* y la A de Arial es la A */
        {"ArialMT", "Identity", "0001", kana, "", false},
        {"ArialMT", "Identity", "0400", ideograma, "", true},
        {"ArialMT", "Identity", "0024", ideograma, "", true},
        {"ArialMT", "Identity", "0003", kana, "", false}, /* con las del sistema: el espacio de Arial, y no el glifo 3 de la japonesa */
    };
    enum { N = sizeof(pag) / sizeof(pag[0]), NF = sizeof(ficheros) / sizeof(ficheros[0]) };
    for (int i = 0; i < NF; i++) {
        texto t = truetype(false, 3, 1, i < 4 ? 0x0041 : i == 4 ? 0x30420041 : 0x56FD0041, false);
        if (i == 5) t = coleccion(truetype(false, 3, 1, 0x0041, false), t);
        FILE *f = fopen(ficheros[i], "wb");
        COMPROBAR(f && fwrite(t.b, 1, t.n, f) == t.n, "no se puede escribir %s", ficheros[i]);
        if (f) fclose(f);
        free(t.b);
    }
    pdf p = {0};
    pdf_arbol(&p, N, 6, 3);
    pdf_contenido(&p, "1 begincodespacerange <0000> <FFFF> endcodespacerange 1 beginbfchar <0001> <03A9> endbfchar");
    pdf_contenido(&p, "1 begincodespacerange <0000> <FFFF> endcodespacerange 1 beginbfchar <0400> <3042> endbfchar");
    pdf_contenido(&p, "1 begincodespacerange <0000> <FFFF> endcodespacerange 1 beginbfchar <0400> <56FD> endbfchar");
    for (int i = 0; i < N; i++) {
        char c[64];
        snprintf(c, sizeof(c), "BT /F1 100 Tf <%s> Tj ET", pag[i].cadena);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R"
                       " /Resources << /Font << /F1 %d 0 R >> >> >>", 7 + 3 * i, 8 + 3 * i);
        pdf_contenido(&p, c);
        pdf_objeto(&p, "<< /Type /Font /Subtype /Type0 /BaseFont /%s /Encoding /Identity-H %s /DescendantFonts [<< /Type /Font"
                       " /Subtype /CIDFontType2 /BaseFont /%s %s /CIDSystemInfo << /Registry (Adobe) /Ordering (%s) /Supplement 0 >>"
                       " >>] >>", pag[i].fuente, pag[i].fd, pag[i].fuente, pag[i].cidf, pag[i].orden);
    }
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    for (int i = 0; i < N; i++) {
        static uint8_t px[LADO * LADO * 4];
        if (i == N - 1) { /* otro documento, que no se acuerde de las caras de la carpeta */
            bp_close(d);
            d = pdf_abrir(&p);
        }
        bp_render_opts o;
        memset(&o, 0, sizeof(o));
        o.num_threads = 1;
        o.font_dir = i < N - 1 ? "." : NULL;
        COMPROBAR(bp_render_page(d, i, LADO, LADO, &o, px) == 0, "bp_render_page de %s por número", pag[i].fuente);
        int tinta = 0;
        for (int k = 0; k < LADO * LADO; k++) tinta += px[4 * k] < 128;
        COMPROBAR(tinta == (pag[i].caja ? LADO * LADO / 2 : 0), "por número, página %d (%s <%s>): %d píxeles", i + 1, pag[i].fuente,
                  pag[i].cadena, tinta);
    }
    bp_close(d);
    pdf_liberar(&p);
    for (int i = 0; i < NF; i++) remove(ficheros[i]);
}

/* 17. Una carpeta de fuentes sin las caras que hacen falta: valen las del sistema o las propias, y no sale en blanco. */
static void sin_cara(void) {
    static const char *const fuentes[] = {"Helvetica", "Times-Bold", "Courier"};
    pdf p = {0};
    pdf_arbol(&p, 3, 3, 3);
    for (int i = 0; i < 3; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R"
                       " /Resources << /Font << /F1 %d 0 R >> >> >>", 4 + 3 * i, 5 + 3 * i);
        pdf_contenido(&p, "BT /F1 100 Tf 10 10 Td (A) Tj ET");
        pdf_objeto(&p, "<< /Type /Font /Subtype /Type1 /BaseFont /%s >>", fuentes[i]);
    }
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    for (int i = 0; i < 3; i++) {
        static uint8_t px[LADO * LADO * 4];
        bp_render_opts o;
        memset(&o, 0, sizeof(o));
        o.num_threads = 1;
        o.font_dir = ".";
        COMPROBAR(bp_render_page(d, i, LADO, LADO, &o, px) == 0, "bp_render_page de %s sin su cara", fuentes[i]);
        int tinta = 0;
        for (int k = 0; k < LADO * LADO; k++) tinta += px[4 * k] < 128;
        COMPROBAR(tinta > LADO * LADO / 50, "%s sin su cara en la carpeta: %d píxeles", fuentes[i], tinta);
    }
    bp_close(d);
    pdf_liberar(&p);
}

/* 18. Sin incrustar, una letra a la que /Differences llama por su Unicode (uni0414) sale igual que por su nombre (afii10021), también en
 * las caras propias, que la conocen solo por uno de los dos; un Unicode que la cara no tiene no pinta nada. */
static void por_unicode(void) {
    static const char *const fuentes[] = {"Times-Roman", "Helvetica", "Courier-Bold"};
    static const char *const nombres[][2] = {{"uni0414", "afii10021"}, {"u0414", "afii10021"}, {"uni0391", "Alpha"}, {"uni0141", "Lslash"},
                                             {"uni03A3", "Sigma"}, {"uni4E2D", ".notdef"}};
    enum { NF = sizeof(fuentes) / sizeof(fuentes[0]), NN = sizeof(nombres) / sizeof(nombres[0]) };
    pdf p = {0};
    pdf_arbol(&p, 2 * NF * NN, 3, 3);
    for (int i = 0; i < 2 * NF * NN; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R"
                       " /Resources << /Font << /F1 %d 0 R >> >> >>", 4 + 3 * i, 5 + 3 * i);
        pdf_contenido(&p, "BT /F1 100 Tf 10 20 Td (A) Tj ET");
        pdf_objeto(&p, "<< /Type /Font /Subtype /Type1 /BaseFont /%s /Encoding << /Differences [65 /%s] >> >>", fuentes[i / (2 * NN)],
                   nombres[i / 2 % NN][i % 2]);
    }
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    for (int i = 0; i < NF * NN; i++) {
        static uint8_t px[2][LADO * LADO * 4];
        for (int k = 0; k < 2; k++) dibujar_igual(d, 2 * i + k, LADO, px[k]);
        int tinta = 0;
        for (int k = 0; k < LADO * LADO; k++) tinta += px[0][4 * k] < 128;
        COMPROBAR(memcmp(px[0], px[1], sizeof(px[0])) == 0, "%s: /%s no sale como /%s", fuentes[i / NN], nombres[i % NN][0], nombres[i % NN][1]);
        COMPROBAR((tinta > LADO * LADO / 50) == (i % NN != NN - 1), "%s: /%s pinta %d píxeles", fuentes[i / NN], nombres[i % NN][0], tinta);
    }
    bp_close(d);
    pdf_liberar(&p);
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
        comprobar_punto(px[i], LADO, i, 5, 95, i < 21 || i == 24 || i == 26 ? negro : blanco, 0); /* una esquina de la caja: no es una letra */
        comprobar_punto(px[i], LADO, i, 25, 50, i < 21 || i == 24 || i == 26 ? negro : blanco, 0);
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
    asia_sin_incrustar();
    const double mismas = letras_sin_cara(4), otras = letras_sin_cara(5);
    COMPROBAR(ANALIZADOR || otras < 4.0 * mismas + 0.1, "80.000 letras sin cara: %.3f s, y %.3f si son 40.000", otras, mismas);
    printf("letras_sin_cara: %.3f y %.3f s\n", mismas, otras);
    por_numero();
    sin_cara();
    por_unicode();
    return resultado("fuentes");
}
