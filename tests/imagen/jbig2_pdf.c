/* SPDX-License-Identifier: AGPL-3.0-only */
/* Las imágenes JBIG2Decode dentro del PDF (Kripta Studios; ISO 32000-1, 7.4.7 y 8.9.5): cada página tiene que salir
 * igual, byte a byte, que la que pinta lo mismo sin comprimir. Unos /JBIG2Globals para varias imágenes, con filtro propio
 * y con los /DecodeParms en un object stream; /Decode invertido; /ImageMask; detrás de otro filtro; sin
 * /BitsPerComponent o con uno que no es 1; y una imagen dañada, que no quita lo que se pinta después. Sale con 0 si todo
 * va bien. */
#include "prueba.h"
#include <pthread.h>

enum { LADO = 40, FILAS = 32, BYTES = FILAS * LADO / 8 };

/* El dibujo de tests/imagen/jbig2.c: el diccionario de símbolos, la imagen que lo usa y otra que no necesita ninguno. */
static const char hex_globales[] =
    "000000020000000000002d000003fffdff02fefefe00000004000000044a7f4065ce8cc89ce6f176a4fa5a6591d295a035733dded39440b0";
static const char hex_local[] =
    "0000000130000100000013000000280000002000000000000000000000000000000306200201000000260000002800000020000000000000"
    "00000000100000000fa95a2a8559988622404a02b47ae2d7";
static const char hex_entera[] =
    "0000000130000100000013000000280000002000000000000000000000000000000226000100000073000000280000002000000000000000"
    "00000003fffdff02fefefefe954ceaac20d4ab293c980e7f2c136afd21cd2564f22a70fd4c6833044375c6e35bcf7146d4e8374342404cd5"
    "558809d4e5f706da06baf82904eaf7f3fef3db1f7fff7fff7fff70c86757fa143790a2fdbfc3e8e440d0e152";
static const char *const simbolos[4][8] = {
    {"00000000", "00000000", "00000000", "00000000", "00000000", "00000000", "00000000", "00000000"},
    {"11111111", "10000001", "10111101", "10100101", "10100101", "10111101", "10000001", "11111111"},
    {"00011000", "00111100", "01111110", "11111111", "00011000", "00011000", "00011000", "00011000"},
    {"10000000", "11000000", "11100000", "11110000", "11111000", "11111100", "11111110", "11111111"}};
static const int rejilla[4][5] = {{1, 2, 0, 3, 1}, {0, 3, 2, 2, 0}, {3, 1, 0, 1, 2}, {2, 2, 3, 0, 1}};

/* Lo que pinta cada página y con cuál se compara. */
typedef struct pagina {
    const char *nombre, *contenido;
    int como;
} pagina;

#define ENTERA(im) "q 40 0 0 32 0 0 cm /" im " Do Q"
#define DOS(a, b) "q 17 0 0 13 1 2 cm /" a " Do Q q 0 21 19 0 20 12 cm /" b " Do Q"
#define SOBRE_AMARILLO(im) "1 1 0 rg 0 0 40 40 re f 0.2 0 0.8 rg q 31 0 0 27 3 5 cm /" im " Do Q"
static const pagina paginas[] = {
    {"sin comprimir", ENTERA("Cruda"), 0},
    {"dos, sin comprimir", DOS("Cruda", "Cruda"), 1},
    {"invertida, sin comprimir", ENTERA("Invertida"), 2},
    {"máscara, sin comprimir", SOBRE_AMARILLO("MascaraCruda"), 3},
    {"dos con los mismos globales", DOS("A", "B"), 1},
    {"/Decode [1 0]", ENTERA("DecodeInvertido"), 2},
    {"/ImageMask", SOBRE_AMARILLO("Mascara"), 3},
    {"detrás de otro filtro", ENTERA("Cadena"), 0},
    {"globales con filtro", ENTERA("GlobalesHex"), 0},
    {"/DecodeParms en un object stream", ENTERA("Parms"), 0},
    {"sin /BitsPerComponent", ENTERA("SinBits"), 0},
    {"/BitsPerComponent 8", ENTERA("OchoBits"), 0},
    {"una dañada y otra encima", ENTERA("Danada") " " ENTERA("Hex"), 0},
};
enum { N = sizeof(paginas) / sizeof(paginas[0]) };

/* Los objetos: 1 catálogo, 2 páginas, 3 los recursos, y desde 4 cada página y su contenido. */
enum { PAGINA = 4, GLOB = PAGINA + 2 * N, GLOB_HEX, IMAGENES, PARMS = 90, XREF = 99 };

static void poner_hex(texto *t, const uint8_t *b, size_t n) {
    for (size_t i = 0; i < n; i++) poner(t, "%02x", b[i]);
    poner(t, ">");
}

static void entrada(texto *x, int tipo, size_t donde) {
    const uint8_t e[5] = {(uint8_t)tipo, (uint8_t)(donde >> 16), (uint8_t)(donde >> 8), (uint8_t)donde, 0};
    anadir(x, e, sizeof(e));
}

static pdf pdf_de_prueba(void) {
    pdf p = {0};
    texto rec = {0}, t = {0};
    uint8_t g[128], b[256], cruda[BYTES], invertida[BYTES];
    const size_t ng = de_hex(hex_globales, g, sizeof(g)), n = de_hex(hex_local, b, sizeof(b));
    memset(cruda, 0, sizeof(cruda));
    for (int y = 0; y < FILAS; y++)
        for (int x = 0; x < LADO; x++)
            if (simbolos[rejilla[y / 8][x / 8]][y % 8][x % 8] == '0')
                cruda[(y * LADO + x) / 8] |= (uint8_t)(0x80 >> (x % 8));
    for (int i = 0; i < BYTES; i++) invertida[i] = (uint8_t)~cruda[i];

    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R >>");
    for (int i = 0; i < N; i++) poner(&t, "%d 0 R ", PAGINA + 2 * i);
    pdf_objeto(&p, "<< /Type /Pages /Count %d /Kids [%s] /MediaBox [0 0 %d %d] /Resources 3 0 R >>", N, t.b, LADO, LADO);
    /* Los nombres se saben al escribir las imágenes, que van seguidas y en este orden. */
    static const char *const nombres[] = {"Cruda", "Invertida", "MascaraCruda", "A", "B", "DecodeInvertido", "Mascara",
                                          "Cadena", "GlobalesHex", "Parms", "SinBits", "OchoBits", "Danada", "Hex"};
    for (int i = 0; i < (int)(sizeof(nombres) / sizeof(nombres[0])); i++)
        poner(&rec, "/%s %d 0 R ", nombres[i], IMAGENES + i);
    pdf_objeto(&p, "<< /XObject << %s >> >>", rec.b);
    for (int i = 0; i < N; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /Contents %d 0 R >>", PAGINA + 2 * i + 1);
        pdf_contenido(&p, paginas[i].contenido);
    }
    pdf_flujo(&p, g, ng, "%s", "");
    t.n = 0;
    poner_hex(&t, g, ng);
    pdf_flujo(&p, t.b, t.n, "/Filter /ASCIIHexDecode");

#define IMAGEN "/Type /XObject /Subtype /Image /Width 40 /Height 32 "
#define GRIS IMAGEN "/ColorSpace /DeviceGray "
#define UNO "/BitsPerComponent 1 "
#define JB "/Filter /JBIG2Decode "
#define CON "/DecodeParms << /JBIG2Globals %d 0 R >> "
    pdf_flujo(&p, cruda, BYTES, GRIS UNO "%s", "");
    pdf_flujo(&p, invertida, BYTES, GRIS UNO "%s", "");
    pdf_flujo(&p, cruda, BYTES, IMAGEN "/ImageMask true%s", "");
    pdf_flujo(&p, b, n, GRIS UNO JB CON, GLOB);
    pdf_flujo(&p, b, n, GRIS UNO JB CON, GLOB);
    pdf_flujo(&p, b, n, GRIS UNO JB CON "/Decode [1 0]", GLOB);
    pdf_flujo(&p, b, n, IMAGEN "/ImageMask true " JB CON, GLOB);
    t.n = 0;
    poner_hex(&t, b, n);
    pdf_flujo(&p, t.b, t.n, GRIS UNO "/Filter [/ASCIIHexDecode /JBIG2Decode] /DecodeParms [null << /JBIG2Globals %d 0 R >>]",
              GLOB);
    pdf_flujo(&p, b, n, GRIS UNO JB CON, GLOB_HEX);
    pdf_flujo(&p, b, n, GRIS UNO JB "/DecodeParms %d 0 R", PARMS);
    pdf_flujo(&p, b, n, GRIS JB CON, GLOB);
    pdf_flujo(&p, b, n, GRIS JB CON "/BitsPerComponent 8", GLOB);
    /* La región dice medir 64 x 16777215: no cabe en el trabajo de una página. */
    const size_t nd = de_hex(hex_entera, b, sizeof(b));
    static const uint8_t medidas[8] = {0, 0, 0, 64, 0, 0xFF, 0xFF, 0xFF};
    memcpy(b + 41, medidas, sizeof(medidas));
    pdf_flujo(&p, b, nd, GRIS UNO JB "%s", "");
    t.n = 0;
    poner_hex(&t, cruda, BYTES);
    pdf_flujo(&p, t.b, t.n, GRIS UNO "/Filter /ASCIIHexDecode%s", "");

    /* El object stream, con los /DecodeParms, y la tabla de referencias. */
    t.n = 0;
    poner(&t, "%d 0 ", PARMS);
    const size_t cabecera = t.n;
    poner(&t, "<< /JBIG2Globals %d 0 R >>", GLOB);
    pdf_flujo(&p, t.b, t.n, "/Type /ObjStm /N 1 /First %zu", cabecera);
    const int objstm = p.n;
    const size_t xref = p.t.n;
    poner(&p.t, "%d 0 obj\n", XREF);
    t.n = 0;
    for (int i = 0; i <= XREF; i++) {
        if (i >= 1 && i <= p.n) entrada(&t, 1, p.pos[i - 1]);
        else if (i == PARMS) entrada(&t, 2, (size_t)objstm);
        else if (i == XREF) entrada(&t, 1, xref);
        else entrada(&t, 0, 0);
    }
    poner(&p.t, "<< /Type /XRef /Size %d /W [1 3 1] /Root 1 0 R /Length %zu >>\nstream\n", XREF + 1, t.n);
    anadir(&p.t, t.b, t.n);
    poner(&p.t, "\nendstream\nendobj\nstartxref\n%zu\n%%%%EOF\n", xref);
    free(rec.b);
    free(t.b);
    return p;
}

/* Todas las páginas, cada hilo empezando por una distinta, con un hilo del motor. */
typedef struct a_la_vez {
    bp_doc *d;
    int desde;
    uint8_t (*px)[LADO * LADO * 4];
} a_la_vez;

static void *dibujar_todas(void *arg) {
    const a_la_vez *v = (const a_la_vez *)arg;
    for (int k = 0; k < N; k++) {
        const int p = (v->desde * 3 + k) % N;
        dibujar(v->d, p, LADO, LADO, 1, v->px[p]);
    }
    return NULL;
}

int main(void) {
    pdf doc = pdf_de_prueba();
    bp_doc *d = pdf_abrir(&doc);
    static uint8_t px[N][LADO * LADO * 4];
    for (int p = 0; p < N; p++) {
        dibujar_igual(d, p, LADO, px[p]);
        COMPROBAR(memcmp(px[p], px[paginas[p].como], sizeof(px[p])) == 0, "%s (página %d): no sale como la página %d",
                  paginas[p].nombre, p + 1, paginas[p].como + 1);
        COMPROBAR(p == 0 || paginas[p].como != p || memcmp(px[p], px[0], sizeof(px[p])) != 0, "%s: sale como la primera",
                  paginas[p].nombre);
    }
    /* La primera, contra el dibujo. */
    for (int y = 0; y < FILAS; y++)
        for (int x = 0; x < LADO; x++) {
            const uint8_t e = simbolos[rejilla[y / 8][x / 8]][y % 8][x % 8] == '0' ? 255 : 0;
            comprobar_punto(px[0], LADO, 0, x, FILAS - y, (const uint8_t[3]){e, e, e}, 1);
        }
    /* Los /JBIG2Globals quedan guardados de una imagen a la siguiente (bp_jbig2). Las páginas otra vez, hacia atrás y
     * salteadas, que alternan los dos flujos de globales, con 1, 2 y 4 hilos: como la primera vez. */
    static uint8_t otra[LADO * LADO * 4];
    for (int vuelta = 0; vuelta < 3; vuelta++)
        for (int k = 0; k < N; k++) {
            const int p = vuelta == 0 ? N - 1 - k : (k * 5 + vuelta) % N;
            dibujar(d, p, LADO, LADO, 1 << vuelta, otra);
            COMPROBAR(memcmp(otra, px[p], sizeof(otra)) == 0, "%s (página %d), repetida con %d hilos: no sale como la primera vez",
                      paginas[p].nombre, p + 1, 1 << vuelta);
        }
    /* Varios hilos del programa dibujando a la vez el mismo documento: unos guardan los globales mientras otros los usan. */
    enum { A_LA_VEZ = 4 };
    static uint8_t suyas[A_LA_VEZ][N][LADO * LADO * 4];
    a_la_vez v[A_LA_VEZ];
    pthread_t hilo[A_LA_VEZ];
    bool lanzado[A_LA_VEZ] = {false};
    for (int i = 0; i < A_LA_VEZ; i++) {
        v[i] = (a_la_vez){d, i, suyas[i]};
        lanzado[i] = pthread_create(&hilo[i], NULL, dibujar_todas, &v[i]) == 0;
        if (!lanzado[i]) dibujar_todas(&v[i]);
    }
    for (int i = 0; i < A_LA_VEZ; i++)
        if (lanzado[i]) pthread_join(hilo[i], NULL);
    for (int i = 0; i < A_LA_VEZ; i++)
        for (int p = 0; p < N; p++)
            COMPROBAR(memcmp(suyas[i][p], px[p], sizeof(otra)) == 0, "%s (página %d), con %d dibujando a la vez: no sale igual",
                      paginas[p].nombre, p + 1, A_LA_VEZ);
    /* Y al soltar lo guardado (bp_trim_caches) se vuelve a hacer. */
    bp_trim_caches(d);
    for (int p = N - 1; p >= 0; p--) {
        dibujar(d, p, LADO, LADO, 8, otra);
        COMPROBAR(memcmp(otra, px[p], sizeof(otra)) == 0, "%s (página %d), tras soltar lo guardado: no sale igual", paginas[p].nombre,
                  p + 1);
    }
    bp_close(d);
    pdf_liberar(&doc);
    return resultado("jbig2_pdf");
}
