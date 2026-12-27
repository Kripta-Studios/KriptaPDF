/* SPDX-License-Identifier: AGPL-3.0-only */
/* Una imagen de más de 16 MiB, de las que se leen por filas, se ve como la misma en pequeño, también con /Decode: en CMYK,
 * en una indexada y en RGB fuera de [0, 1]. La de tres columnas y millones de filas no cuesta más que leerla, ni recta, ni
 * girada, ni oblicua. De un flujo roto sale lo que hay antes, y lo mismo con un hilo que con ocho. Con el predictor de PNG y
 * sus cinco filtros sale igual que sin él. Sale con 0 si todo va bien. */
#include <time.h>

#include "prueba.h"

#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define CON_ASAN 1
#endif
#endif
#if defined(__SANITIZE_ADDRESS__) || defined(CON_ASAN)
#define CPU_MAX 40.0
#else
#define CPU_MAX 4.0 /* sale en 0,3; sumando cada fila en todas las celdas, en más de 5 */
#endif

enum { LADO = 240 };

typedef struct imagen {
    int w, h, comps;
    const char *espacio;             /* /ColorSpace y /Decode */
    void (*muestra)(double, double, uint8_t *); /* de su sitio en la imagen, de 0 a 1 */
    size_t roto;                     /* desde este bloque el flujo no vale; 0, está bien */
    bool png;                        /* con predictor, cada fila con un filtro */
} imagen;

/* Las filas de PNG de esas muestras; suelta las que recibe. */
static uint8_t *filtrar(uint8_t *x, size_t fila, int h, size_t bpp) {
    uint8_t *s = (uint8_t *)malloc((fila + 1) * (size_t)h), *d = s;
    if (!s) exit(2);
    for (int y = 0; y < h; y++) {
        const uint8_t *f = x + (size_t)y * fila, *u = y ? f - fila : NULL;
        const int t = y * 7 % 5;
        *d++ = (uint8_t)t;
        for (size_t i = 0; i < fila; i++) {
            const int izq = i >= bpp ? f[i - bpp] : 0, arr = u ? u[i] : 0, esq = u && i >= bpp ? u[i - bpp] : 0;
            const int p = izq + arr - esq, pa = abs(p - izq), pb = abs(p - arr), pc = abs(p - esq);
            const int menos[5] = {0, izq, arr, (izq + arr) / 2, pa <= pb && pa <= pc ? izq : pb <= pc ? arr : esq};
            *d++ = (uint8_t)(f[i] - menos[t]);
        }
    }
    free(x);
    return s;
}

static void pintar(const imagen *im, const char *matriz, int hilos, uint8_t *px) {
    const size_t fila = (size_t)im->w * (size_t)im->comps;
    size_t n = fila * (size_t)im->h;
    uint8_t *llano = (uint8_t *)malloc(n);
    if (!llano) exit(2);
    for (int y = 0; y < im->h; y++)
        for (int x = 0; x < im->w; x++)
            im->muestra((x + 0.5) / im->w, (y + 0.5) / im->h, llano + (size_t)y * fila + (size_t)x * (size_t)im->comps);
    char parms[80] = "";
    if (im->png) {
        llano = filtrar(llano, fila, im->h, (size_t)im->comps);
        n += (size_t)im->h;
        snprintf(parms, sizeof(parms), "/DecodeParms << /Predictor 15 /Colors %d /Columns %d >>", im->comps, im->w);
    }
    texto z = zlib_sin_comprimir((const char *)llano, n);
    free(llano);
    if (im->roto) z.b[2 + im->roto * (5 + 65535)] = 7; /* un tipo de bloque que no existe */
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /XObject << /I 5 0 R >> >> >>",
               LADO, LADO);
    texto c = {0};
    poner(&c, "%s cm /I Do", matriz);
    pdf_flujo(&p, c.b, c.n, "%s", "");
    pdf_flujo(&p, z.b, z.n, "/Type /XObject /Subtype /Image /Width %d /Height %d %s /BitsPerComponent 8 /Filter /FlateDecode %s",
              im->w, im->h, im->espacio, parms);
    free(c.b);
    free(z.b);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, LADO, LADO, hilos, px);
    bp_close(d);
    pdf_liberar(&p);
}

static void tintas(double u, double v, uint8_t *d) {
    for (int c = 0; c < 4; c++) d[c] = (uint8_t)(((int)(u * 4) == c ? 200 : 40) + (v < 0.5 ? 30 : 0));
}
static void indices(double u, double v, uint8_t *d) { d[0] = (uint8_t)((int)(u * 4) + (v < 0.5 ? 0 : 252)); }
static void colores(double u, double v, uint8_t *d) {
    d[0] = (uint8_t)(u * 4) * 60;
    d[1] = v < 0.5 ? 90 : 200;
    d[2] = 128;
}
static void gris(double u, double v, uint8_t *d) { d[0] = (uint8_t)(20 + (int)(u * 3) * 50 + (int)(v * 4) * 20); }
static void trama(double u, double v, uint8_t *d) { d[0] = (uint8_t)(((int)(u * 4000) * 37 + (int)(v * 5000) * 91) % 200); }

static uint8_t a[LADO * LADO * 4], b[LADO * LADO * 4];

/* Píxeles que se alejan más de tol, quitando los bordes de las franjas: donde b es distinta de su vecino. */
static int distintos(int tol, int *llanos) {
    int malos = 0;
    *llanos = 0;
    for (int y = 2; y < LADO - 2; y++)
        for (int x = 2; x < LADO - 2; x++) {
            const uint8_t *q = b + 4 * (y * LADO + x);
            bool llano = true;
            for (int j = -2; j <= 2 && llano; j++) llano = memcmp(q - 8, q + 4 * (j * LADO) - 8, 20) == 0;
            for (int i = -2; i <= 2 && llano; i++) llano = memcmp(q, q + 4 * i, 4) == 0;
            if (!llano) continue;
            (*llanos)++;
            for (int k = 0; k < 3; k++)
                if (abs(q[k] - a[4 * (y * LADO + x) + k]) > tol) {
                    malos++;
                    break;
                }
        }
    return malos;
}

int main(void) {
    static const char paleta[] = "/ColorSpace [/Indexed /DeviceRGB 5 <ff0000 00ff00 0000ff ffff00 00ffff 804020>]";
    char indexada[2][200];
    snprintf(indexada[0], sizeof(indexada[0]), "%s /Decode [255 0]", paleta);
    snprintf(indexada[1], sizeof(indexada[1]), "%s", paleta); /* los índices que pasan de /hival son el último */
    const struct {
        int comps;
        const char *espacio;
        void (*muestra)(double, double, uint8_t *);
    } color[] = {{4, "/ColorSpace /DeviceCMYK /Decode [1 0 1 0 1 0 1 0]", tintas},
                 {4, "/ColorSpace /DeviceCMYK /Decode [0 .5 0 1 1 0 -1 1]", tintas},
                 {4, "/ColorSpace /DeviceCMYK", tintas},
                 {1, indexada[0], indices},
                 {1, indexada[1], indices},
                 {3, "/ColorSpace /DeviceRGB /Decode [1 0 -1 1 0 2]", colores},
                 {3, "/ColorSpace /DeviceRGB /Decode [1 0 .2 .7 0 1]", colores}};
    static const char *const matrices[] = {"240 0 0 240 0 0", "0 240 -240 0 240 0", "260 60 -60 260 10 -40", "1500 0 0 9000 -600 -4400"};
    for (int i = 0; i < (int)(sizeof(color) / sizeof(color[0])); i++)
        for (int m = 0; m < 4; m++) {
            const int c = color[i].comps;
            const imagen grande = {c == 1 ? 4400 : 2400, c == 4 ? 2000 : c == 3 ? 2600 : 4000, c, color[i].espacio, color[i].muestra, 0, false};
            const imagen chica = {400, 400, c, color[i].espacio, color[i].muestra, 0, false};
            pintar(&grande, matrices[m], i % 2 ? 8 : 1, a);
            pintar(&chica, matrices[m], 1, b);
            int llanos;
            const int malos = distintos(2, &llanos);
            COMPROBAR(llanos > 1000 && malos == 0, "%s, %s: %d píxeles de %d no son como en pequeño", color[i].espacio, matrices[m],
                      malos, llanos);
        }

    /* Tres columnas y 5,7 millones de filas. */
    static const char *const largas[] = {"240 0 0 240 0 0", "0 240 -240 0 240 0", "230 90 -90 230 40 -30"};
    for (int m = 0; m < 3; m++) {
        const imagen larga = {3, 5700000, 1, "/ColorSpace /DeviceGray", gris, 0, false}, chica = {300, 400, 1, "/ColorSpace /DeviceGray", gris, 0, false};
        const clock_t t1 = clock();
        pintar(&larga, largas[m], 8, a);
        const double t = (double)(clock() - t1) / CLOCKS_PER_SEC;
        COMPROBAR(t < CPU_MAX, "%s: %.2f s de CPU", largas[m], t);
        pintar(&chica, largas[m], 1, b);
        int llanos;
        const int malos = distintos(2, &llanos);
        COMPROBAR(llanos > 1000 && malos == 0, "larga, %s: %d píxeles de %d no son como en pequeño", largas[m], malos, llanos);
    }

    /* Un bloque roto a la mitad: recta, girada, oblicua y ampliada. */
    static const char *const rotas[] = {"240 0 0 240 0 0", "0 240 -240 0 240 0", "260 60 -60 260 10 -40", "2600 600 -700 5400 -846 -2756",
                                        "1500 0 0 9000 -600 -4173"};
    for (int m = 0; m < 5; m++) {
        const imagen rota = {4000, 5000, 1, "/ColorSpace /DeviceGray", trama, 160, false}; /* de 306 */
        pintar(&rota, rotas[m], 1, a);
        pintar(&rota, rotas[m], 8, b);
        int quedan = 0;
        for (int k = 0; k < LADO * LADO; k++) quedan += a[4 * k] != 255;
        COMPROBAR(quedan > LADO * LADO / 5 && quedan < LADO * LADO * 9 / 10, "rota, %s: %d píxeles", rotas[m], quedan);
        COMPROBAR(memcmp(a, b, sizeof(a)) == 0, "rota, %s: distinta con 1 y con 8 hilos", rotas[m]);
    }

    /* Con /Decode fuera de [0, 1] la imagen la infla siempre un solo hilo; sin él, depende del flujo. */
    static const char *const rectas[] = {"240 0 0 240 0 0", "200 0 0 -230 20 235", "1500 0 0 9000 -600 -4400"};
    for (int i = 0; i < 4; i++)
        for (int m = 0; m < (i ? 1 : 3); m++) {
            imagen im = {i < 2 ? 2300 : 5100, i < 2 ? 2600 : 3500, i < 2 ? 3 : 1, i == 0 ? "/ColorSpace /DeviceRGB /Decode [1 0 -1 1 0 2]" :
                         i == 1 ? "/ColorSpace /DeviceRGB" : i == 2 ? "/ColorSpace /DeviceGray /Decode [-.5 1]" : "/ColorSpace /DeviceGray",
                         i < 2 ? colores : trama, 0, false};
            pintar(&im, rectas[m], 1, a);
            im.png = true;
            for (int hilos = 1; hilos <= 8; hilos += 7) {
                pintar(&im, rectas[m], hilos, b);
                COMPROBAR(memcmp(a, b, sizeof(a)) == 0, "%s, %s: distinta con predictor, %d hilos", im.espacio, rectas[m], hilos);
            }
        }
    return resultado("imagen_enorme");
}
