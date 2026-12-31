/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los contenidos que pasan de lo que se deja inflar (Kripta Studios; ver src/contenido/kripta_contenido_largo.inc): lo que es de
 * blancos y comentarios no cuenta, y lo que va detrás se dibuja, con el lector en serie y con el de varios hilos. Entre un relleno rojo
 * y otro verde van cientos de megas de líneas de comentario, de un comentario solo, o de blancos en dos flujos: tiene que quedar el
 * verde. Con más de dos gigas se deja de leer, y queda el rojo. Lo mismo dentro de un formulario puesto dos veces: las dos copias, en
 * la página y en la ventana de cada una. Los flujos son repeticiones de Deflate escritas a mano, así que ocupan
 * unos megas. Sale con 0 si todo va bien. */
#include "prueba.h"

enum { LADO = 40, MEGA = 1 << 20 };

typedef struct bits {
    texto t;
    uint32_t v;
    int n;
} bits;

/* n bits de v, el de menos peso primero. */
static void meter(bits *b, uint32_t v, int n) {
    b->v |= v << b->n;
    b->n += n;
    for (; b->n >= 8; b->n -= 8, b->v >>= 8) {
        const uint8_t c = (uint8_t)b->v;
        anadir(&b->t, &c, 1);
    }
}

/* Un código Huffman, que va al revés. */
static void codigo(bits *b, uint32_t c, int n) {
    uint32_t r = 0;
    for (int i = 0; i < n; i++) r |= (c >> i & 1u) << (n - 1 - i);
    meter(b, r, n);
}

static void empezar(bits *b) {
    anadir(&b->t, "\x78\x01", 2);
    meter(b, 1u | 1u << 1, 3); /* el último bloque, con los códigos fijos */
}

static void literal(bits *b, const char *s) {
    for (; *s; s++) codigo(b, 0x30u + (uint8_t)*s, 8);
}

/* Los últimos `atras` bytes, 1 o 128, una y otra vez hasta dar n. */
static void repetir(bits *b, int atras, size_t n) {
    for (size_t i = 0; i < n; i += 258) {
        codigo(b, 0xC5u, 8);
        if (atras == 1) {
            codigo(b, 0, 5);
        } else {
            codigo(b, 13, 5);
            meter(b, 31, 5);
        }
    }
}

static void acabar(bits *b) {
    codigo(b, 0, 7);
    meter(b, 0, (8 - b->n) & 7);
}

typedef enum relleno { LINEAS, COMENTARIO, BLANCOS } relleno;

/* El flujo f de los `flujos` en que se reparte un contenido. */
static bits relleno_largo(relleno que, int megas, int f, int flujos) {
    bits z = {0};
    empezar(&z);
    if (f == 0) literal(&z, "1 0 0 rg 0 0 40 40 re f\n");
    if (que == LINEAS) {
        char linea[129];
        memset(linea, '.', 128);
        linea[0] = '%';
        linea[127] = '\n';
        linea[128] = '\0';
        literal(&z, linea);
    } else {
        literal(&z, que == COMENTARIO ? "%." : " ");
    }
    repetir(&z, que == LINEAS ? 128 : 1, (size_t)megas * MEGA / (size_t)flujos);
    if (f == flujos - 1) literal(&z, "\n0 1 0 rg 0 0 40 40 re f\n");
    acabar(&z);
    return z;
}

static bool es(const uint8_t *px, int ancho, int x, int y, bool verde) {
    const uint8_t *c = px + (y * ancho + x) * 4;
    return c[0] == (verde ? 0 : 255) && c[1] == (verde ? 255 : 0) && c[2] == 0;
}

static void probar(const char *caso, relleno que, int megas, int flujos, bool llega, int n_hilos) {
    static const int hilos[3] = {1, 4, 8};
    static uint8_t px[LADO * LADO * 4];
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %s >>", LADO, LADO, flujos == 1 ? "4 0 R" : "[4 0 R 5 0 R]");
    for (int f = 0; f < flujos; f++) {
        bits z = relleno_largo(que, megas, f, flujos);
        pdf_flujo(&p, z.t.b, z.t.n, "/Filter /FlateDecode");
        free(z.t.b);
    }
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    for (int h = 0; h < n_hilos; h++) {
        dibujar(d, 0, LADO, LADO, hilos[h], px);
        COMPROBAR(es(px, LADO, LADO / 2, LADO / 2, llega), "%s, con %d hilos: sale del otro color", caso, hilos[h]);
    }
    bp_close(d);
    pdf_liberar(&p);
}

/* La página mide dos veces LADO de ancho, y en cada mitad va una copia. */
static void probar_copias(const char *caso, const char *recursos, const char *contenido, const char *dic) {
    static uint8_t px[2 * LADO * LADO * 4];
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Resources << %s >> /Contents 4 0 R >>", 2 * LADO, LADO, recursos);
    pdf_flujo(&p, contenido, strlen(contenido), " ");
    bits z = relleno_largo(LINEAS, 600, 0, 1);
    pdf_flujo(&p, z.t.b, z.t.n, "/Filter /FlateDecode /BBox [0 0 40 40] /Resources << >> %s", dic);
    free(z.t.b);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, 2 * LADO, LADO, 4, px);
    for (int k = 0; k < 2; k++) {
        COMPROBAR(es(px, 2 * LADO, LADO / 2 + k * LADO, LADO / 2, true), "%s: la copia %d de la página sale del otro color", caso, k + 1);
    }
    bp_close(d); /* lo que guarda un documento de lo leído no hace falta en el otro */
    d = pdf_abrir(&p);
    for (int k = 0; k < 2; k++) {
        bp_render_opts o = {0};
        o.num_threads = 4;
        o.use_viewport = 1;
        o.vx0 = k * 0.5;
        o.vx1 = o.vx0 + 0.5;
        o.vy1 = 1.0;
        COMPROBAR(bp_render_page(d, 0, LADO, LADO, &o, px) == 0 && es(px, LADO, LADO / 2, LADO / 2, true),
                  "%s: la ventana de la copia %d sale del otro color", caso, k + 1);
    }
    bp_close(d);
    pdf_liberar(&p);
}

int main(void) {
    probar("líneas de comentario", LINEAS, 600, 1, true, 3);
    probar("un comentario", COMENTARIO, 700, 1, true, 3);
    probar("blancos en dos flujos", BLANCOS, 600, 2, true, 3);
    probar("más de dos gigas", BLANCOS, 2100, 1, false, 2);
    probar_copias("formulario puesto dos veces", "/XObject << /X 5 0 R >>", "/X Do 1 0 0 1 40 0 cm /X Do", "/Type /XObject /Subtype /Form");
    return resultado("contenido_largo");
}
