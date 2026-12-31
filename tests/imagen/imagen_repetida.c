/* SPDX-License-Identifier: AGPL-3.0-only */
/* Una imagen dibujada muchas veces a trozos, cada uno con su recorte, como una hoja de iconos: sale igual que entera aunque entre todos los
 * trozos sume más de lo que una página puede descodificar, y no se descodifica en cada uno. Con y sin /SMask, en paleta, sin comprimir, de
 * las que se leen a trozos, con predictor y cortada; con 1 y 8 hilos, por ventanas y después de otras páginas. Y varias que juntas no caben
 * guardadas salen igual en cualquier orden. Con poca memoria se guardan menos, y sale lo mismo. */
#include <time.h>
#include <zlib.h>

#include "prueba.h"

enum { LADO = 512 };
typedef enum { RGB, PALETA, CRUDA } clase;

/* Los octetos de n filas de fila bytes, distintos en cada sitio; con predictor, cada fila lleva delante el filtro Up. */
static char *muestras(size_t fila, size_t n, bool predictor, unsigned semilla, size_t *largo) {
    const size_t paso = fila + predictor;
    char *d = (char *)malloc(paso * n);
    if (!d) exit(2);
    for (size_t y = 0; y < n; y++) {
        char *f = d + y * paso;
        if (predictor) *f++ = 2;
        for (size_t x = 0; x < fila; x++) f[x] = predictor ? (char)(y % 97 == 0 ? x / 64 : (x / 3 + y) % 211 == 0) : (char)((x / 48 * 5 + y / 16 * 3 + semilla) & 255u);
    }
    *largo = paso * n;
    return d;
}

static void flujo_imagen(pdf *p, clase que, int w, int h, bool predictor, unsigned semilla, double parte, const char *mas) {
    const size_t fila = (size_t)w * (que == PALETA ? 1u : 3u);
    size_t n;
    char *d = muestras(fila, (size_t)h, predictor, semilla, &n);
    char filtro[160] = "";
    if (que != CRUDA) {
        uLongf m = compressBound((uLong)n);
        char *z = (char *)malloc(m);
        if (!z || compress2((Bytef *)z, &m, (const Bytef *)d, (uLong)n, 1) != Z_OK) exit(2);
        free(d);
        d = z;
        n = (size_t)((double)m * parte);
        const int k = snprintf(filtro, sizeof(filtro), "/Filter /FlateDecode");
        if (predictor) snprintf(filtro + k, sizeof(filtro) - (size_t)k, " /DecodeParms << /Predictor 15 /Colors 3 /Columns %d >>", w);
    }
    pdf_flujo(p, d, n, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 /ColorSpace %s %s %s", w, h,
              que == PALETA ? "[/Indexed /DeviceRGB 255 4 0 R]" : "/DeviceRGB", filtro, mas);
    free(d);
}

static void trozos(texto *c, int n) {
    const int t = LADO / n;
    for (int i = 0; i < n * n; i++)
        poner(c, "q %d %d %d %d re W n %d 0 0 %d 0 0 cm /I Do Q\n", i % n * t, i / n * t, t, t, LADO, LADO);
}

/* La página 0 pinta la imagen entera y la 1, a n x n trozos. */
static void hoja(const char *que, clase cl, int w, int h, bool predictor, bool mascara, double parte, int n) {
    pdf p = {0};
    pdf_arbol(&p, 2, 5, 2);
    texto paleta = {0};
    for (int i = 0; i < 256; i++) {
        const char rgb[3] = {(char)i, (char)(255 - i), (char)(i * 7)};
        anadir(&paleta, rgb, 3);
    }
    pdf_objeto(&p, "%s", "<< /Type /ExtGState >>"); /* 3: no se usa */
    pdf_flujo(&p, paleta.b, paleta.n, "%s", "");
    free(paleta.b);
    for (int i = 0; i < 2; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << /XObject << /I 9 0 R >> >> >>", LADO, LADO, 6 + 2 * i);
        texto c = {0};
        trozos(&c, i ? n : 1);
        pdf_contenido(&p, c.b);
        free(c.b);
    }
    flujo_imagen(&p, cl, w, h, predictor, 0, parte, mascara ? "/SMask 10 0 R" : "");
    size_t m;
    char *a = muestras((size_t)w, (size_t)h, false, 90, &m);
    pdf_flujo(&p, a, m, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 /ColorSpace /DeviceGray", w, h);
    free(a);
    pdf_acabar(&p);
    static uint8_t una[LADO * LADO * 4], todos[LADO * LADO * 4];
    for (int hilos = 1; hilos <= 8; hilos += 7) {
        bp_doc *d = pdf_abrir(&p);
        const clock_t t0 = clock();
        dibujar(d, 0, LADO, LADO, hilos, una);
        const clock_t t1 = clock();
        dibujar(d, 1, LADO, LADO, hilos, todos);
        const double sola = (double)(t1 - t0) / CLOCKS_PER_SEC, cpu = (double)(clock() - t1) / CLOCKS_PER_SEC;
        if (getenv("PRUEBA_VER")) printf("%s, %d hilos: %.3f s y a trozos %.3f\n", que, hilos, sola, cpu);
        COMPROBAR(memcmp(una, todos, sizeof(una)) == 0, "%s, %d hilos: a trozos no sale como entera", que, hilos);
        /* leyéndola en cada trozo serían unas n * n veces más; con 4 x 4 puede que toque leerla en todos, pero no de más */
        COMPROBAR(parte < 1.0 || cpu <= n * n / (n > 4 ? 8.0 : 1.0) * sola + 0.5, "%s, %d hilos: %.2f s de CPU a trozos y %.3f entera", que, hilos, cpu, sola);
        dibujar(d, 0, LADO, LADO, hilos, todos); /* otra vez, con lo que haya quedado guardado */
        COMPROBAR(memcmp(una, todos, sizeof(una)) == 0, "%s, %d hilos: después de la otra página sale distinta", que, hilos);
        bp_close(d);
        d = pdf_abrir(&p);
        dibujar(d, 1, LADO, LADO, hilos, todos); /* sin haber pintado antes la entera */
        COMPROBAR(memcmp(una, todos, sizeof(una)) == 0, "%s, %d hilos: en un documento recién abierto sale distinta", que, hilos);
        if (hilos == 1) comprobar_ventanas(d, 1, LADO, LADO);
        bp_close(d);
    }
    bool hay = false;
    for (size_t i = 0; i < sizeof(una) && !hay; i++) hay = una[i] != 255;
    COMPROBAR(hay, "%s: en blanco", que);
    pdf_liberar(&p);
}

/* Seis imágenes de 12 MB, que no caben todas guardadas, por turnos y muchas veces, en dos páginas con distinto orden: cada página sale igual
 * sola, después de la otra y con cualquier número de hilos. */
static void memoria(const char *mb) {
#ifdef _WIN32
    _putenv_s("KRET_PDF_MEM_MB", mb);
#else
    if (*mb) setenv("KRET_PDF_MEM_MB", mb, 1);
    else unsetenv("KRET_PDF_MEM_MB");
#endif
}

static void varias(void) {
    enum { IMAGENES = 6, VUELTAS = SEGUN_SANEADOR(20, 4, 2) };
    pdf p = {0};
    pdf_arbol(&p, 2, 3, 2);
    for (int i = 0; i < 2; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << /XObject << /I0 7 0 R /I1 8 0 R"
                       " /I2 9 0 R /I3 10 0 R /I4 11 0 R /I5 12 0 R >> >> >>", LADO, LADO, 4 + 2 * i);
        texto c = {0};
        for (int v = 0; v < VUELTAS * IMAGENES; v++) {
            const int k = i ? IMAGENES - 1 - v % IMAGENES : v % IMAGENES;
            poner(&c, "q %d %d 40 40 re W n 500 0 0 500 0 0 cm /I%d Do Q\n", v % 12 * 42, v / 12 % 12 * 42, k);
        }
        pdf_contenido(&p, c.b);
        free(c.b);
    }
    for (int i = 0; i < IMAGENES; i++) flujo_imagen(&p, RGB, 2000, 2000, false, 40u * (unsigned)i, 1.0, "");
    pdf_acabar(&p);
    static uint8_t sola[2][LADO * LADO * 4], px[LADO * LADO * 4];
    for (int i = 0; i < 2; i++) {
        bp_doc *d = pdf_abrir(&p);
        dibujar_igual(d, i, LADO, sola[i]);
        bp_close(d);
    }
    for (int hilos = 1; hilos <= 8; hilos += 7) {
        memoria(hilos == 1 ? "32" : ""); /* solo sola[] se ha pintado con toda */
        for (int antes = 0; antes < 2; antes++) {
            bp_doc *d = pdf_abrir(&p);
            for (int i = 0; i < 3; i++) {
                const int pagina = antes ^ (i & 1);
                dibujar(d, pagina, LADO, LADO, hilos, px);
                COMPROBAR(memcmp(px, sola[pagina], sizeof(px)) == 0, "varias: la página %d, la %d.ª con %d hilos, sale distinta", pagina + 1, i + 1, hilos);
            }
            bp_close(d);
        }
    }
    pdf_liberar(&p);
}

/* 8200 x 8200 en paleta y con máscara, una vez: la cuenta de con cuántos bytes sobra pasa de 4 GiB, y en 32 bits se cortaba en 16 MiB, que son
 * las 2.000 primeras filas. */
static void grande(void) {
    enum { L = 8200 };
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 5 0 R /Resources << /XObject << /I 6 0 R >> >> >>", LADO, LADO);
    texto paleta = {0};
    for (int i = 0; i < 256; i++) {
        const char rgb[3] = {(char)(i / 2), (char)(i / 3), 0};
        anadir(&paleta, rgb, 3);
    }
    pdf_flujo(&p, paleta.b, paleta.n, "%s", "");
    free(paleta.b);
    texto c = {0};
    trozos(&c, 1);
    pdf_contenido(&p, c.b);
    free(c.b);
    flujo_imagen(&p, PALETA, L, L, false, 0, 1.0, "/SMask 7 0 R");
    pdf_flujo(&p, "\377", 1, "%s", "/Type /XObject /Subtype /Image /Width 1 /Height 1 /BitsPerComponent 8 /ColorSpace /DeviceGray");
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    static uint8_t px[LADO * LADO * 4];
    dibujar(d, 0, LADO, LADO, 1, px);
    bp_close(d);
    pdf_liberar(&p);
    int faltan = 0;
    for (int i = 0; i < LADO * LADO; i++) faltan += px[4 * i] > 130; /* la paleta no pasa de 127 */
    COMPROBAR(faltan == 0, "grande: %d píxeles sin pintar", faltan);
}

int main(void) {
    const int n = SEGUN_SANEADOR(32, 8, 4);
    hoja("RGB", RGB, 2048, 2048, false, false, 1.0, n); /* 1.024 veces 12 MB son 12 GiB */
    hoja("con máscara", RGB, 2048, 2048, false, true, 1.0, n);
    hoja("en paleta", PALETA, 4000, 4000, false, false, 1.0, n);
    hoja("sin comprimir", CRUDA, 2048, 2048, false, false, 1.0, n);
    hoja("a trozos", RGB, 3000, 2400, false, false, 1.0, SEGUN_SANEADOR(16, 8, 4));
    hoja("a trozos, con predictor", RGB, 3000, 2400, true, false, 1.0, SEGUN_SANEADOR(16, 8, 4));
    hoja("a trozos, sin comprimir", CRUDA, 3000, 2400, false, false, 1.0, SEGUN_SANEADOR(16, 8, 4));
    hoja("a trozos y cortada", RGB, 3000, 2400, false, false, 0.6, 4);
    hoja("cortada", RGB, 2048, 2048, false, false, 0.6, 4);
    memoria("32");
    hoja("RGB, con 32 MB", RGB, 2048, 2048, false, false, 1.0, n);
    hoja("con máscara y 32 MB", RGB, 2048, 2048, false, true, 1.0, n);
    hoja("a trozos, con 32 MB", RGB, 3000, 2400, false, false, 1.0, 4);
    memoria("");
    varias();
    if (SEGUN_SANEADOR(1, 0, 0)) grande();
    return resultado("imagen_repetida");
}
