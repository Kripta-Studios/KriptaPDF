/* SPDX-License-Identifier: AGPL-3.0-only */
/* Una imagen grande dibujada a trozos, cada uno con su recorte (una hoja de iconos): sale igual que entera, y cada trozo
 * cuesta lo que el trozo y no la imagen. Sola, con /SMask y como plantilla con un patrón, y también con poca memoria. */
#include "prueba.h"
#include <time.h>

/* Con un analizador no se comparan tiempos. */
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define ANALIZADOR 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#define ANALIZADOR 1
#endif
#endif
#ifndef ANALIZADOR
#define ANALIZADOR 0
#endif

enum { LADO = 512, IMAGEN = 1024, TROZO = 16, ENTERAS = 32 };

/* Los segundos de CPU de abrir y dibujar una página de lado x lado, con la imagen a mide puntos. Entera cuesta unos milisegundos, y hay
 * relojes que van a saltos de quince: se dibuja ENTERAS veces y se reparte. */
static double pagina(int tipo, bool a_trozos, int lado, int mide, uint8_t *px) {
    texto c = {0};
    static const char *const antes = "/Pattern cs /P scn ";
    if (tipo == 2) anadir(&c, antes, strlen(antes));
    const int n = a_trozos ? lado / TROZO : 1, t = lado / n;
    for (int y = 0; y < n; y++) {
        for (int x = 0; x < n; x++) {
            char o[96];
            const int k = snprintf(o, sizeof(o), "q %d %d %d %d re W n %d 0 0 %d 0 0 cm /I Do Q\n", x * t, y * t, t, t, mide, mide);
            anadir(&c, o, (size_t)k);
        }
    }
    const size_t fila = tipo == 2 ? IMAGEN / 8 : IMAGEN * 3, bytes = fila * IMAGEN;
    char *d = (char *)malloc(bytes), *m = (char *)malloc((size_t)IMAGEN * IMAGEN);
    if (!d || !m) exit(2);
    for (size_t i = 0; i < bytes; i++) d[i] = (char)(tipo == 1 ? i * 2654435769u >> 13 : (i * 7u + i / fila * 13u) >> 3);
    for (size_t i = 0; i < (size_t)IMAGEN * IMAGEN; i++) m[i] = (char)((i / IMAGEN + i % IMAGEN) >> 3);
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /XObject << /I 5 0 R >>"
                   " /Pattern << /P << /PatternType 2 /Shading << /ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 %d 0]"
                   " /Function << /FunctionType 2 /Domain [0 1] /C0 [1 0 0] /C1 [0 0 1] /N 1 >> >> >> >> >> >>",
               lado, lado, lado);
    pdf_flujo(&p, c.b, c.n, "%s", "");
    pdf_flujo(&p, d, bytes, "/Type /XObject /Subtype /Image /Width %d /Height %d %s", IMAGEN, IMAGEN,
              tipo == 0 ? "/BitsPerComponent 8 /ColorSpace /DeviceRGB" :
              tipo == 1 ? "/BitsPerComponent 8 /ColorSpace /DeviceRGB /SMask 6 0 R" : "/BitsPerComponent 1 /ImageMask true");
    pdf_flujo(&p, m, (size_t)IMAGEN * IMAGEN, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8"
              " /ColorSpace /DeviceGray", IMAGEN, IMAGEN);
    pdf_acabar(&p);
    const int veces = a_trozos || ANALIZADOR ? 1 : ENTERAS;
    const clock_t t0 = clock();
    for (int i = 0; i < veces; i++) {
        bp_doc *doc = pdf_abrir(&p);
        dibujar(doc, 0, lado, lado, 1, px);
        bp_close(doc);
    }
    const double cpu = (double)(clock() - t0) / CLOCKS_PER_SEC / veces;
    pdf_liberar(&p);
    free(c.b);
    free(d);
    free(m);
    return cpu;
}

int main(void) {
    static uint8_t entera[LADO * LADO * 4], trozos[LADO * LADO * 4];
    for (int vuelta = 0; vuelta < 6; vuelta++) {
        const int tipo = vuelta % 3;
        if (vuelta == 3) {
#ifdef _WIN32
            _putenv_s("KRET_PDF_MEM_MB", "32");
#else
            setenv("KRET_PDF_MEM_MB", "32", 1);
#endif
        }
        /* Con poca memoria, sin que a cada píxel le toquen muestras enteras. */
        const int lado = vuelta < 3 ? LADO : 400, mide = vuelta < 3 ? LADO : 387;
        const size_t bytes = (size_t)lado * (size_t)lado * 4u;
        double una = 0.0, todos = 0.0; /* la mejor de tres, a vueltas alternas */
        for (int v = 0; v < (ANALIZADOR ? 1 : 3); v++) {
            const double s = pagina(tipo, false, lado, mide, entera), t = pagina(tipo, true, lado, mide, trozos);
            if (v == 0 || s < una) una = s;
            if (v == 0 || t < todos) todos = t;
        }
        if (getenv("PRUEBA_VER")) printf("tipo %d: %.4f s y %.4f, %.1f veces\n", tipo, todos, una, todos / una);
        COMPROBAR(memcmp(entera, trozos, bytes) == 0, "tipo %d: a trozos no sale como entera%s", tipo, vuelta < 3 ? "" : " con 32 MB");
        bool hay = false;
        for (size_t i = 0; i < bytes && !hay; i++) hay = entera[i] != 255;
        COMPROBAR(hay, "tipo %d: página en blanco", tipo);
        /* 1024 trozos; cuando cada uno pintaba la imagen entera, de 350 a mil veces más que una */
        COMPROBAR(ANALIZADOR || todos <= 240 * una + 0.2, "tipo %d: %.2f s de CPU a trozos y %.4f entera", tipo, todos, una);
    }
    return resultado("imagen_recorte");
}
