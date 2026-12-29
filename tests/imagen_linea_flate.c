/* SPDX-License-Identifier: AGPL-3.0-only */
/* Imágenes en línea con FlateDecode (Kripta Studios; ISO 32000-1, 8.9.7). Sus datos los acaba el último bloque del flujo (RFC 1951, 3.2.3),
 * no el primer « EI » que lleven dentro, estén como estén los bloques, sean lo largos que sean y en cualquier página. Se dibujan como con /L,
 * que dice lo que ocupan. Las rotas y las cortadas acaban en su EI, y lo de detrás se dibuja; saberlo no cuesta releer lo que sigue. */
#include <zlib.h>

#include "coste.h"

#define FALSO " EI Q q 1 0 0 rg 0 0 100 100 re f % ---------------------------------------- \n"
#define DETRAS " Q 0 0 1 rg 0 0 30 30 re f\n"

enum { LADO = 60 };
enum { GUARDADO, FIJO, DINAMICO }; /* cómo va un bloque (RFC 1951, 3.2.3) */

/* Los datos de una imagen, tal cual y comprimidos. */
typedef struct flujo {
    texto crudo, z;
} flujo;

static void bloque(flujo *f, const char *d, size_t n, int como) {
    if (f->z.n == 0) anadir(&f->z, "\x78\x9c", 2);
    anadir(&f->crudo, d, n);
    if (como == GUARDADO) {
        for (size_t i = 0; i < n; i += 40000) {
            const size_t k = n - i < 40000 ? n - i : 40000;
            const uint8_t cab[5] = {0, (uint8_t)k, (uint8_t)(k >> 8), (uint8_t)~k, (uint8_t)(~k >> 8)};
            anadir(&f->z, cab, sizeof(cab));
            anadir(&f->z, d + i, k);
        }
        return;
    }
    z_stream s;
    memset(&s, 0, sizeof(s));
    if (deflateInit2(&s, 9, Z_DEFLATED, -15, 9, como == FIJO ? Z_FIXED : Z_DEFAULT_STRATEGY) != Z_OK) exit(2);
    const size_t cabe = deflateBound(&s, (uLong)n) + 64;
    hacer_sitio(&f->z, cabe);
    s.next_in = (Bytef *)(uintptr_t)d;
    s.avail_in = (uInt)n;
    s.next_out = (Bytef *)f->z.b + f->z.n;
    s.avail_out = (uInt)cabe;
    if (deflate(&s, Z_FULL_FLUSH) != Z_OK || s.avail_in > 0) exit(2);
    f->z.n += cabe - s.avail_out;
    deflateEnd(&s);
}

/* n bytes que no se comprimen, sin ningún EI, o n ceros. */
static void relleno(flujo *f, size_t n, bool ruido, int como) {
    char *d = (char *)calloc(n + 1, 1);
    if (!d) exit(2);
    uint32_t x = 2463534242u;
    for (size_t i = 0; ruido && i < n; i++) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        d[i] = (char)(128 + (x >> 9) % 128);
    }
    bloque(f, d, n, como);
    free(d);
}

/* El último bloque, vacío, y la suma. */
static void acabar(flujo *f) {
    const uLong a = adler32(1, (const Bytef *)f->crudo.b, (uInt)f->crudo.n);
    const uint8_t fin[6] = {3, 0, (uint8_t)(a >> 24), (uint8_t)(a >> 16), (uint8_t)(a >> 8), (uint8_t)a};
    anadir(&f->z, fin, sizeof(fin));
}

static void soltar(flujo *f) {
    free(f->crudo.b);
    free(f->z.b);
    *f = (flujo){0};
}

/* La imagen, de ancho 100 y las filas que den los datos, y detrás un cuadro azul. */
static void linea(texto *t, const flujo *f, size_t n, bool con_largo) {
    poner(t, "q 100 0 0 100 0 0 cm BI /W 100 /H %zu /BPC 8 /CS /G /F /Fl ", f->crudo.n / 100);
    if (con_largo) poner(t, "/L %zu ", n);
    poner(t, "ID ");
    anadir(t, f->z.b, n);
    poner(t, "\nEI" DETRAS);
}

enum { EN_PAGINA, COMPRIMIDO, EN_FORMULARIO, MANERAS }; /* el contenido se lee por trozos en los dos primeros, y entero en el otro */

static pdf con_contenido(const texto *t, int manera) {
    pdf p = {0};
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&p, "<< /Type /Pages /Count 1 /Kids [3 0 R] >>");
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R /Resources << /XObject << /X 5 0 R >> >> >>");
    if (manera == EN_FORMULARIO) {
        pdf_contenido(&p, "/X Do");
        pdf_flujo(&p, t->b, t->n, "/Type /XObject /Subtype /Form /BBox [0 0 100 100]");
    } else if (manera == COMPRIMIDO) {
        uLongf n = compressBound((uLong)t->n);
        Bytef *z = (Bytef *)malloc(n);
        if (!z || compress2(z, &n, (const Bytef *)t->b, (uLong)t->n, 1) != Z_OK) exit(2);
        pdf_flujo(&p, z, n, "/Filter /FlateDecode");
        free(z);
    } else {
        pdf_flujo(&p, t->b, t->n, "%s", "");
    }
    pdf_acabar(&p);
    return p;
}

static void ver(const texto *t, int manera, uint8_t *px) {
    pdf p = con_contenido(t, manera);
    bp_doc *d = pdf_abrir(&p);
    dibujar_hilos(d, 0, LADO, px);
    bp_close(d);
    pdf_liberar(&p);
}

/* La imagen sola se dibuja igual sin /L que con ella, y también la segunda de dos seguidas. */
static void entera(const char *caso, flujo *f) {
    static uint8_t px[2][LADO * LADO * 4];
    acabar(f);
    for (int manera = 0; manera < MANERAS; manera++) {
        for (int k = 0; k < 2; k++) {
            texto t = {0};
            linea(&t, f, f->z.n, k == 1);
            linea(&t, f, f->z.n, k == 1);
            ver(&t, manera, px[k]);
            free(t.b);
        }
        const uint8_t *const c = px[0] + ((LADO - 5) * LADO + 5) * 4;
        COMPROBAR(c[2] == 255 && c[0] == 0, "%s, manera %d: no se dibuja lo de detrás", caso, manera);
        COMPROBAR(memcmp(px[0], px[1], sizeof(px[0])) == 0, "%s, manera %d: distinta con /L y sin ella", caso, manera);
    }
    soltar(f);
}

static void enteras(void) {
    static const char falso[] = FALSO;
    const size_t lf = sizeof(falso) - 1;
    flujo f = {0};
    bloque(&f, falso, lf, GUARDADO);
    relleno(&f, 9000, false, FIJO);
    entera("sin comprimir y fijo", &f);
    relleno(&f, 900, false, FIJO);
    bloque(&f, falso, lf, GUARDADO);
    relleno(&f, 9000, true, DINAMICO);
    entera("fijo, sin comprimir y dinámico", &f);
    relleno(&f, 3000, true, DINAMICO);
    bloque(&f, falso, lf, GUARDADO);
    entera("dinámico y sin comprimir", &f);
    bloque(&f, falso, lf, GUARDADO);
    relleno(&f, 5000, true, GUARDADO);
    entera("sin comprimir y el último vacío", &f);
    /* Más largas que lo que se mira por delante, con el EI al principio, en medio y casi al final. */
    static const size_t antes[] = {0, 700000, 1990000};
    for (int i = 0; i < 3; i++) {
        relleno(&f, 2000, true, DINAMICO);
        relleno(&f, antes[i], true, GUARDADO);
        bloque(&f, falso, lf, GUARDADO);
        relleno(&f, 2000000 - antes[i], true, GUARDADO);
        entera("larga", &f);
    }
    texto t = {0};
    for (int i = 0; i < 400000; i++) anadir(&t, " EI", 3);
    bloque(&f, t.b, t.n, GUARDADO);
    entera("400.000 EI", &f);
    free(t.b);
}

/* La segunda página, detrás de otra con muchos megas de imágenes. */
static void segunda_pagina(void) {
    static uint8_t px[2][LADO * LADO * 4];
    flujo f = {0}, g = {0};
    bloque(&g, FALSO, sizeof(FALSO) - 1, GUARDADO);
    relleno(&g, 3000000, false, DINAMICO);
    acabar(&g);
    bloque(&f, FALSO, sizeof(FALSO) - 1, GUARDADO);
    relleno(&f, 9000, true, DINAMICO);
    acabar(&f);
    for (int k = 0; k < 2; k++) {
        texto a = {0}, b = {0};
        for (int i = 0; i < 20; i++) linea(&a, &g, g.z.n, k == 1);
        linea(&b, &f, f.z.n, k == 1);
        pdf p = {0};
        pdf_arbol(&p, 2, 3, 2);
        for (int i = 0; i < 2; i++) {
            pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R >>", 4 + 2 * i);
            pdf_flujo(&p, i ? b.b : a.b, i ? b.n : a.n, "%s", "");
        }
        pdf_acabar(&p);
        bp_doc *d = pdf_abrir(&p);
        dibujar_hilos(d, 0, LADO, px[k]);
        dibujar_hilos(d, 1, LADO, px[k]);
        bp_close(d);
        pdf_liberar(&p);
        free(a.b);
        free(b.b);
    }
    COMPROBAR(memcmp(px[0], px[1], sizeof(px[0])) == 0, "la segunda página, distinta con /L y sin ella");
    soltar(&f);
    soltar(&g);
}

/* Cortadas por cualquier sitio, sin suma o con otra: el cuadro de detrás se ve. */
static void rotas(void) {
    static uint8_t px[LADO * LADO * 4];
    for (int como = GUARDADO; como <= DINAMICO; como++) {
        flujo f = {0};
        relleno(&f, 7000, true, como);
        acabar(&f);
        const size_t quita[] = {2, 4, 5, 6, 7, 300, 3000, f.z.n - 3};
        for (size_t i = 0; i <= sizeof(quita) / sizeof(quita[0]); i++) {
            const bool mala = i == sizeof(quita) / sizeof(quita[0]);
            if (mala) memcpy(f.z.b + f.z.n - 4, "abcd", 4);
            for (int manera = 0; manera < MANERAS; manera++) {
                texto t = {0};
                linea(&t, &f, mala ? f.z.n : f.z.n - quita[i], false);
                for (int k = 0; k < 3000; k++) poner(&t, "q 1 0 0 1 0 0 cm 0 1 0 rg 60 60 9 9 re f Q\n");
                ver(&t, manera, px);
                free(t.b);
                const uint8_t *const c = px + ((LADO - 5) * LADO + 5) * 4;
                COMPROBAR(c[2] == 255 && c[0] == 0, "bloque %d, rota %zu, manera %d: no se dibuja lo de detrás", como, i, manera);
            }
        }
        soltar(&f);
    }
}

/* Una cortada, y detrás más de lo que se mira, siempre lo mismo: leído como si fuera del flujo no da ningún error. */
static void repetido(void) {
    static uint8_t px[LADO * LADO * 4];
    static const char orden[] = "q 9 0 0 9 5 5 cm BI /W 9 /H 9 /BPC 8 /CS /G /F /Fl ID \x78\x01\0\xff\xff\0\0 abc\nEI Q\n";
    texto t = {0};
    for (int i = 0; i < 20000; i++) {
        if (i == 1) poner(&t, "%-*s", (int)sizeof(orden) - 1, "0 0 1 rg 0 0 30 30 re f"); /* lo mismo de largo, para que no cambie el paso */
        anadir(&t, orden, sizeof(orden) - 1);
    }
    for (int manera = 0; manera < MANERAS; manera++) {
        ver(&t, manera, px);
        const uint8_t *const c = px + ((LADO - 15) * LADO + 15) * 4;
        COMPROBAR(c[2] == 255 && c[0] == 0, "cortada y repetida, manera %d: no se dibuja lo de detrás", manera);
    }
    free(t.b);
}

/* n imágenes cortadas cuyo bloque sigue por las de detrás, contra otras iguales que no son Flate, y lo que se infla en vano. */
static double lo_que_cuesta(int n, bool flate) {
    static uint8_t px[LADO * LADO * 4];
    texto t = {0};
    for (int i = 0; i < n; i++) {
        poner(&t, "BI /W 9 /H 9 /BPC 8 /CS /G /F /Fl ID ");
        anadir(&t, flate ? "\x78\x9c\x02\0\0\xff\xff\0\xff\xff\0\0\n" : "\x79\x9c\x02\0\0\xff\xff\0\xff\xff\0\0\n", 13);
        poner(&t, "EI q Q\n");
    }
    for (int i = 0; i < 100000; i++) anadir(&t, "\0\0\0\xff\xff", 5);
    pdf p = con_contenido(&t, EN_PAGINA);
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
    free(t.b);
    return mejor;
}

int main(void) {
    enteras();
    segunda_pagina();
    rotas();
    repetido();
    const double otra = lo_que_cuesta(20000, false), flate = lo_que_cuesta(20000, true);
    COMPROBAR(ANALIZADOR || flate < 4.0 * otra + 0.5, "20.000 cortadas: %.3f s, y %.3f si no se inflan", flate, otra);
    printf("20.000 cortadas: %.3f s, y %.3f si no se inflan\n", flate, otra);
    return resultado("imagen_linea_flate");
}
