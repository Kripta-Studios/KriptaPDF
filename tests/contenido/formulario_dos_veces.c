/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los formularios grandes que la página pinta dos veces (Kripta Studios): la segunda sale como la primera, dibujada donde va, y no por
 * una textura más grande que lo que se ve. Igual que con dos formularios de otro objeto, y con la misma CPU. */
#include <time.h>

#include "pares.h"

#define FORMULARIO "/Type /XObject /Subtype /Form /BBox [0 0 60 60] /Resources << /ExtGState << /M << /BM /Multiply /ca 0.8 >> >> " \
                   "/Shading << /S << /ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 60 30] /Function << /FunctionType 2 /Domain [0 1] /C0 [1 0.5 0] /C1 [0 0.5 1] /N 1 >> >> >> >> "
#define GRUPO "/Group << /S /Transparency /I true /CS /DeviceRGB >>"
#define PAGINA "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << /XObject << /A "
#define PIE " >> >> "
#define HEREDA "/Type /XObject /Subtype /Form /BBox [0 0 100 100] "
#define MASCARA(n, g) "/" n " << /SMask << /Type /Mask /S /Luminosity /G " g " 0 R >> >> "
#define NO_AISLADO "/Group << /S /Transparency /CS /DeviceRGB >>"
#define DE(x) " q 1 0 0 1 31.37 28.41 cm /" x " Do Q "

static double cpu(const char *recursos, const par_objeto *objetos, int nobj, const char *c) {
    const par p[] = {{"muchos", c, c, 1000, 0}};
    const clock_t t0 = clock();
    pares_correr("formulario_dos_veces, cpu", recursos, objetos, nobj, p, 1);
    return (double)(clock() - t0) / CLOCKS_PER_SEC;
}

/* Una página que ocupa esos bytes justos, en Flate si zlib, que lo pinta dos veces: desde cierto tamaño, con varios hilos se lee por otro camino. */
static void comprobar_larga(size_t ocupa, bool zlib, const char *dic, const char *letras) {
    enum { W = 1000, N = W * W * 4 };
    static const char antes[] = "/A Do\n", detras[] = DE("A");
    const size_t bytes = zlib ? ocupa - 326 : ocupa; /* 64 bloques de 5 bytes, y 6 */
    char *datos = (char *)malloc(bytes);
    uint8_t *uno = (uint8_t *)malloc(2u * (size_t)N);
    if (!datos || !uno) exit(2);
    memset(datos, '\n', bytes);
    memcpy(datos, antes, sizeof(antes) - 1);
    memcpy(datos + bytes - (sizeof(detras) - 1), detras, sizeof(detras) - 1);
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R /Resources << /XObject << /A 5 0 R >> >> >>");
    texto z = zlib ? zlib_sin_comprimir(datos, bytes) : (texto){0};
    COMPROBAR(!zlib || z.n == ocupa, "el contenido ocupa %zu bytes, y no %zu", (size_t)z.n, ocupa);
    pdf_flujo(&p, zlib ? z.b : datos, zlib ? z.n : bytes, "%s", zlib ? "/Filter /FlateDecode" : "");
    free(z.b);
    pdf_flujo(&p, letras, strlen(letras), "%s", dic);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, W, W, 1, uno);
    for (int hilos = 2; hilos <= 8; hilos *= 2) {
        dibujar(d, 0, W, W, hilos, uno + N);
        int n = 0;
        for (int i = 0; i < N; i++) n += uno[i] != uno[N + i];
        COMPROBAR(n == 0, "una pagina de %zu bytes%s: %d componentes distintas con 1 hilo y con %d", ocupa, zlib ? " en Flate" : "", n, hilos);
    }
    bp_close(d);
    pdf_liberar(&p);
    free(datos);
    free(uno);
}

/* Con los recursos heredados del árbol de páginas, el formulario es de más páginas y la segunda copia sigue por la textura, que les sirve a todas;
 * da igual en qué orden se dibujen. Páginas 0 y 1, sin /Resources; 2 y 3, con los suyos; las impares, con otro objeto igual. */
static void comprobar_heredados(const char *dic, const char *letras) {
    enum { W = 1000, N = W * W * 4 };
#define DOS "<< /XObject << /A 11 0 R /B 12 0 R >> >>"
    uint8_t *v = (uint8_t *)malloc(5u * (size_t)N);
    if (!v) exit(2);
    pdf p = {0};
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&p, "<< /Type /Pages /Kids [3 0 R 4 0 R 5 0 R 6 0 R] /Count 4 /MediaBox [0 0 100 100] /Resources " DOS " >>");
    for (int i = 0; i < 4; i++) pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /Contents %d 0 R %s >>", 7 + i, i < 2 ? "" : "/Resources " DOS);
    for (int i = 0; i < 4; i++) pdf_contenido(&p, i % 2 ? "/A Do" DE("B") : "/A Do" DE("A"));
    for (int i = 0; i < 2; i++) pdf_flujo(&p, letras, strlen(letras), "%s", dic);
    pdf_acabar(&p);
    for (int hilos = 1; hilos <= 8; hilos *= 8) {
        bp_doc *d = pdf_abrir(&p);
        for (int i = 0; i < 4; i++) dibujar(d, i, W, W, hilos, v + (size_t)i * N);
        dibujar(d, 0, W, W, hilos, v + (size_t)4 * N);
        COMPROBAR(memcmp(v, v + (size_t)4 * N, N) == 0, "recursos heredados, %d hilos: la primera pagina cambia al volver a ella", hilos);
        COMPROBAR(memcmp(v, v + N, N) != 0, "recursos heredados, %d hilos: la segunda copia va directa", hilos);
        COMPROBAR(memcmp(v + (size_t)2 * N, v + (size_t)3 * N, N) == 0, "recursos de la pagina, %d hilos: la segunda copia no va directa", hilos);
        bp_close(d);
        d = pdf_abrir(&p);
        dibujar(d, 0, W, W, hilos, v + (size_t)4 * N);
        COMPROBAR(memcmp(v, v + (size_t)4 * N, N) == 0, "recursos heredados, %d hilos: depende de las paginas ya dibujadas", hilos);
        bp_close(d);
    }
    pdf_liberar(&p);
    free(v);
}

int main(void) {
    static const char letras[] = "0.9 0.2 0.1 rg 6.3 5.2 m 56.7 7.2 l 53.7 53.8 l 8.3 50.8 l f 0 0 0.4 RG 0.7 w 3 9 m 57 31 l S";
    texto caro = {0};
    poner(&caro, "/M gs\n");
    for (int i = 0; i < 150; i++) poner(&caro, "0.%d 0.9 0.8 rg %d.3 %d.7 50 47 re f\n", 5 + i % 5, i % 9, i % 11);
    const par_objeto objetos[] = {
        {FORMULARIO, letras}, {FORMULARIO, letras}, /* 3 y 4 */
        {FORMULARIO GRUPO, "/M gs 0.9 0.8 0.2 rg 0 0 60 60 re f /S sh 0.2 0.3 0.9 rg 9 9 m 50 20 l 30 55 l f"}, /* 5 */
        {FORMULARIO GRUPO, "/M gs 0.9 0.8 0.2 rg 0 0 60 60 re f /S sh 0.2 0.3 0.9 rg 9 9 m 50 20 l 30 55 l f"}, /* 6 */
        {FORMULARIO GRUPO, caro.b}, {FORMULARIO GRUPO, caro.b}, /* 7 y 8 */
        {PAGINA "3 0 R /B 4 0 R" PIE, "/A Do" DE("A")}, {PAGINA "3 0 R /B 4 0 R" PIE, "/A Do" DE("B")}, /* 9 y 10: los pinta otro formulario */
        {PAGINA "5 0 R /B 6 0 R" PIE NO_AISLADO, "/A Do" DE("A")}, {PAGINA "5 0 R /B 6 0 R" PIE NO_AISLADO, "/A Do" DE("B")}, /* 11 y 12: un grupo */
        {PAGINA "5 0 R /B 6 0 R" PIE NO_AISLADO, "/A Do" DE("A")}, {PAGINA "5 0 R /B 6 0 R" PIE NO_AISLADO, "/A Do" DE("B")}, /* 13 y 14: de una máscara */
        {HEREDA NO_AISLADO, "/C Do" DE("C")}, {HEREDA NO_AISLADO, "/C Do" DE("D")}, /* 15 y 16: igual, con los recursos de la página */
    };
    const int nobj = (int)(sizeof(objetos) / sizeof(objetos[0]));
    static const char recursos[] = "/ExtGState << /T << /ca 0.7 >> /L << /SMask << /Type /Mask /S /Luminosity /G 5 0 R >> >> " MASCARA("MA", "13") MASCARA("MB", "14") MASCARA("HA", "15") MASCARA("HB", "16") ">> "
                                   "/XObject << /A 3 0 R /B 4 0 R /C 5 0 R /D 6 0 R /V 7 0 R /P 8 0 R /E 9 0 R /F 10 0 R /G 11 0 R /H 12 0 R >>";
    static const par pares[] = {
        {"dos veces", "/A Do" DE("A"), "/A Do" DE("B"), 1000, 0},
        {"dos veces en el mismo sitio", "/A Do /T gs /A Do", "/A Do /T gs /B Do", 1000, 0},
        {"un grupo, con opacidad", "/T gs /C Do" DE("C"), "/T gs /C Do" DE("D"), 1000, 0},
        {"con mascara", "/L gs /A Do" DE("A"), "/L gs /A Do" DE("B"), 1000, 0},
        {"de dos tamanos", "/C Do q 0.9 0 0 0.9 5 38 cm /C Do Q", "/C Do q 0.9 0 0 0.9 5 38 cm /D Do Q", 1000, 0},
        {"dentro de otro formulario", "/E Do", "/F Do", 1000, 0},
        {"dentro de un grupo", "/G Do", "/H Do", 1000, 0},
        {"dentro de una mascara", "/MA gs 0 g 0 0 100 100 re f", "/MB gs 0 g 0 0 100 100 re f", 1000, 0},
        {"dentro de una mascara con los recursos de la pagina", "/HA gs 0 g 0 0 100 100 re f", "/HB gs 0 g 0 0 100 100 re f", 1000, 0},
        {"con un comentario y una cadena que no cuentan", "/A Do % /A Do\n(/A Do) Tj" DE("A"), "/A Do" DE("B"), 1000, 0},
    };
    texto suyos = {0}; /* de cada página: con los del árbol no van directas */
    poner(&suyos, "/Resources << %s >>", recursos);
    pares_pagina = suyos.b;
    pares_correr("formulario_dos_veces", recursos, objetos, nobj, pares, (int)(sizeof(pares) / sizeof(pares[0])));
    for (size_t b = 0; b < 6; b++) comprobar_larga(((size_t)4 << 20) - 1 + b / 2, b & 1, objetos[2].dic, objetos[2].datos);
    comprobar_heredados(objetos[2].dic, objetos[2].datos);
    const double otros = cpu(recursos, objetos, nobj, "/T gs /V Do" DE("P")), dos = cpu(recursos, objetos, nobj, "/T gs /V Do" DE("V"));
    fprintf(stderr, "de dos objetos, %.2f s de CPU; dos veces el mismo, %.2f\n", otros, dos);
    COMPROBAR(dos < 1.3 * otros + 0.05, "%.2f s de CPU dos veces el mismo y %.2f con dos objetos", dos, otros);
    free(caro.b);
    free(suyos.b);
    return fallos != 0;
}
