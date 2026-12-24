/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los predictores PNG y TIFF en imágenes de más de 16 MiB (Kripta Studios).
 *  1. bp_png_tramo da los bytes de las definiciones de la norma con cualquier tamaño de píxel, en su sitio o desde unos
 *     bytes más adelante, de una vez o a tramos.
 *  2. Cada imagen con predictor se dibuja igual, byte a byte, que la misma sin él, y con 1 y con 8 hilos: filtros al azar,
 *     todos iguales, sin ninguno que corte la cadena, tipos que no existen, filas más largas que una parte de la tubería,
 *     gris, CMYK, indexada, girada, a medio tapar y con el Adler-32 mal.
 *     Una de tres columnas y millones de filas, girada, no cuesta más que leerla.
 *  3. Un flujo cortado o dañado da lo mismo con 1 y con 8 hilos.
 * Sale con 0 si todo va bien. */
#include <time.h>
#include <zlib.h>

#include "prueba.h"
#include "kripta_predictor_png.inc"

#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define CON_ASAN 1
#endif
#endif
#if defined(__SANITIZE_ADDRESS__) || defined(CON_ASAN)
#define CPU_MAX 40.0
#else
#define CPU_MAX 6.0 /* sale en menos de 1; volcando la columna en cada fila, en más de 20 */
#endif

enum { LADO = 100 };
enum { AZAR = -1, SIN_CORTE = -2, TIFF = -3 };              /* si no, el filtro de todas las filas */
enum { ENTERO, ADLER, CORTADO, DANADO };

typedef struct caso {
    const char *nombre, *cs;
    int w, h, comps, filtros, estado;
    const char *cm, *ca;
} caso;

static const char derecha[] = "81.37 0 0 77.71 7.23 12.61", girada[] = "0 77.71 -81.37 0 90.3 12.61";
static const caso casos[] = {
    {"RGB, filtros al azar", "/DeviceRGB", 2600, 2500, 3, AZAR, ENTERO, derecha, "1"},
    {"RGB, Arriba", "/DeviceRGB", 2600, 2500, 3, 2, ENTERO, derecha, "1"},
    {"RGB, Paeth", "/DeviceRGB", 2600, 2500, 3, 4, ENTERO, derecha, "1"},
    {"RGB, todas dependen", "/DeviceRGB", 2600, 2500, 3, SIN_CORTE, ENTERO, derecha, "0.5"},
    {"RGB, TIFF", "/DeviceRGB", 2600, 2500, 3, TIFF, ENTERO, derecha, "1"},
    {"RGB, girada", "/DeviceRGB", 2600, 2500, 3, AZAR, ENTERO, girada, "1"},
    {"RGB, se sale de la página", "/DeviceRGB", 2600, 2500, 3, SIN_CORTE, ENTERO, "321.7 0 0 283.9 -101.3 -77.7", "1"},
    {"RGB, filas de 1,2 MB", "/DeviceRGB", 400000, 15, 3, AZAR, ENTERO, "81.37 0 0 6.5 7.23 12.61", "1"},
    {"RGB, filas de 120 bytes", "/DeviceRGB", 40, 150000, 3, SIN_CORTE, ENTERO, "25.3 0 0 77.71 7.23 12.61", "1"},
    {"gris, filtros al azar", "/DeviceGray", 4400, 4300, 1, AZAR, ENTERO, derecha, "1"},
    {"CMYK, filtros al azar", "/DeviceCMYK", 2300, 2200, 4, AZAR, ENTERO, derecha, "1"},
    {"CMYK, girada", "/DeviceCMYK", 2300, 2200, 4, SIN_CORTE, ENTERO, girada, "1"},
    {"indexada", "[/Indexed /DeviceRGB 3 <10F020 FF0080 0040C0 F0F0A0>]", 4400, 4300, 1, AZAR, ENTERO, derecha, "1"},
    {"gris, tres columnas y girada", "/DeviceGray", 3, 5700000, 1, SIN_CORTE, ENTERO, girada, "1"},
    {"RGB, Adler-32 mal", "/DeviceRGB", 2600, 2500, 3, AZAR, ADLER, derecha, "1"},
    {"RGB, flujo cortado", "/DeviceRGB", 2600, 2500, 3, AZAR, CORTADO, derecha, "0.5"},
    {"RGB, flujo dañado", "/DeviceRGB", 2600, 2500, 3, SIN_CORTE, DANADO, derecha, "0.5"},
};
enum { NCASOS = sizeof(casos) / sizeof(casos[0]) };

static uint32_t semilla = 2463534242u;
static uint32_t azar(void) {
    semilla ^= semilla << 13;
    semilla ^= semilla >> 17;
    semilla ^= semilla << 5;
    return semilla;
}

static uint8_t *reservar(size_t n) {
    uint8_t *p = (uint8_t *)calloc(n, 1);
    if (!p) {
        fprintf(stderr, "FALLO: sin memoria\n");
        exit(1);
    }
    return p;
}

/* Lo que predice el filtro f a partir del byte de la izquierda, el de arriba y el de arriba a la izquierda. */
static int prediccion(int f, int a, int b, int c) {
    const int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
    switch (f) {
        case 1: return a;
        case 2: return b;
        case 3: return (a + b) / 2;
        case 4: return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
        default: return 0;
    }
}

static void probar_tramos(void) {
    for (int v = 0; v < 60000 && !fallos; v++) {
        uint8_t arriba[96], x[96], sucio[128], bien[96];
        const size_t n = 1 + azar() % 96, bpp = 1 + azar() % 9, hueco = azar() % 3 ? azar() % 32 : 0;
        const int f = (int)(azar() % 6), primera = azar() % 8 == 0, suave = azar() % 2 != 0;
        for (size_t i = 0; i < n; i++) {
            arriba[i] = (uint8_t)(suave ? 100 + azar() % 9 : azar() >> 24);
            x[i] = (uint8_t)(suave ? azar() % 5 : azar() >> 24);
            const int a = i >= bpp ? bien[i - bpp] : 0, b = primera ? 0 : arriba[i];
            bien[i] = (uint8_t)(x[i] + prediccion(f, a, b, i >= bpp && !primera ? arriba[i - bpp] : 0));
        }
        memcpy(sucio + hueco, x, n);
        for (size_t i = 0, fin; i < n; i = fin) {
            fin = i + (1 + azar() % 12) * bpp;
            if (fin > n || azar() % 3 == 0) fin = n;
            bp_png_tramo((uint8_t)f, sucio + hueco, primera ? NULL : arriba, sucio, i, fin, bpp);
        }
        COMPROBAR(memcmp(sucio, bien, n) == 0, "filtro %d, %zu bytes por píxel, %zu bytes, a %zu", f, bpp, n, hueco);
    }
}

/* Ruido sobre calles, para que comprima poco. */
static uint8_t *imagen(const caso *k) {
    const size_t fila = (size_t)k->w * (size_t)k->comps;
    uint8_t *px = reservar(fila * (size_t)k->h), *p = px;
    const unsigned bits = k->cs[0] == '[' ? 2 : 6;
    for (int j = 0; j < k->h; j++)
        for (size_t i = 0; i < fila; i++) {
            const int calle = bits > 2 && (i % 97 < 5 || j % 89 < 5);
            *p++ = (uint8_t)((azar() >> (32 - bits)) + (calle ? 190 : 0));
        }
    return px;
}

static uint8_t *filtrar(const caso *k, const uint8_t *px, size_t *n) {
    const size_t c = (size_t)k->comps, fila = (size_t)k->w * c;
    const int png = k->filtros != TIFF;
    uint8_t *sal = reservar((fila + 1) * (size_t)k->h), *d = sal;
    for (int j = 0; j < k->h; j++, px += fila) {
        int f = png ? k->filtros : 1;
        if (f == AZAR) f = (int)(azar() % 7);
        if (f == SIN_CORTE) f = 2 + (int)(azar() % 3);
        if (png) *d++ = (uint8_t)f;
        for (size_t i = 0; i < fila; i++) {
            const int a = i >= c ? px[i - c] : 0, b = j ? px[(ptrdiff_t)i - (ptrdiff_t)fila] : 0;
            *d++ = (uint8_t)(px[i] - prediccion(f, a, b, i >= c && j ? px[(ptrdiff_t)(i - c) - (ptrdiff_t)fila] : 0));
        }
    }
    *n = (size_t)(d - sal);
    return sal;
}

static void pintar(const caso *k, const uint8_t *datos, size_t n, int predictor, int estado, uint8_t *sal) {
    uLongf nz = compressBound((uLong)n);
    uint8_t *z = reservar(nz);
    COMPROBAR(compress2(z, &nz, datos, (uLong)n, 1) == Z_OK, "compress2");
    if (estado == ADLER) z[nz - 1] ^= 0x55;
    if (estado == CORTADO) nz = nz * 2 / 3;
    if (estado == DANADO) memset(z + nz / 2, 0xA5, 64);
    char contenido[256];
    snprintf(contenido, sizeof(contenido), "0.2 0.4 0.8 rg 0 0 100 100 re f /G gs q %s cm /Im Do Q", k->cm);
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R"
                   " /Resources << /ExtGState << /G << /ca %s >> >> /XObject << /Im 5 0 R >> >> >>", k->ca);
    pdf_contenido(&p, contenido);
    pdf_flujo(&p, z, nz, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 /ColorSpace %s"
                         " /Filter /FlateDecode /DecodeParms << /Predictor %d /Colors %d /BitsPerComponent 8 /Columns %d >>",
              k->w, k->h, k->cs, predictor, k->comps, k->w);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    const clock_t t0 = clock();
    dibujar_igual(d, 0, LADO, sal);
    const double t = (double)(clock() - t0) / CLOCKS_PER_SEC;
    COMPROBAR(t < CPU_MAX, "%.2f s de CPU", t);
    bp_close(d);
    pdf_liberar(&p);
    free(z);
}

int main(void) {
    static uint8_t con[LADO * LADO * 4], sin[LADO * LADO * 4];
    probar_tramos();
    for (int i = 0; i < NCASOS; i++) {
        const caso *k = &casos[i];
        const int antes = fallos;
        size_t n;
        uint8_t *px = imagen(k), *filtrada = filtrar(k, px, &n);
        pintar(k, filtrada, n, k->filtros == TIFF ? 2 : 15, k->estado, con);
        if (k->estado == ENTERO || k->estado == ADLER) {
            pintar(k, px, (size_t)k->w * (size_t)k->h * (size_t)k->comps, 1, ENTERO, sin);
            COMPROBAR(memcmp(con, sin, sizeof(con)) == 0, "distinta con predictor y sin él");
        }
        if (fallos != antes) fprintf(stderr, "  en el caso «%s»\n", k->nombre);
        free(filtrada);
        free(px);
    }
    return resultado("predictores");
}
