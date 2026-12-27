/* SPDX-License-Identifier: AGPL-3.0-only */
/* Páginas que repiten algo muchas veces: ni cuesta lo que no debe ni quita nada a lo que viene detrás.
 *  - muchos formularios que funden con recursos heredados, y detrás un grupo que también funde;
 *  - una capa oculta con un recorte dentro, abierta con más o menos q de los que caben en la pila;
 *  - miles de formularios de contenido largo y vacío, y detrás uno que pinta;
 *  - funciones del tipo 3 cuya lista /Functions es un objeto que se repite en cada nivel;
 *  - una malla del tipo 5 que se pisa muchas veces, con una función cara;
 *  - una malla que se dibuja cien veces, que sale igual que dibujada una;
 *  - un patrón de miles de celdas que se funden, con una malla larga en cada una, escrita de varias maneras;
 *  - un patrón que se funde con muchos degradados pequeños en cada celda, que no se quedan sin fundir;
 *  - patrones que se funden uno dentro de otro, y uno con una malla debajo de una máscara cara: la medida cuenta todo y no se repite
 *    en cada nivel;
 *  - un patrón con miles de figuras en la celda;
 *  - cientos de rellenos con un patrón que se funde, de contenido largo, y detrás un formulario;
 *  - miles de trazos con guiones de menos de un píxel, que gastan los de la página sin cambiar el tono de los demás;
 *  - dos mallas del tipo 5 dibujadas a la vez en varias páginas del mismo documento (con ASan, sin leer lo liberado);
 *  - un patrón que se funde y lleva una malla del tipo 5, a la vez que páginas con otra malla;
 *  - páginas con muchos grupos dibujadas a la vez, que no se quitan el presupuesto unas a otras.
 * Sale con 0 si todo va bien. */
#include <math.h>
#include <pthread.h>
#include <sys/resource.h>
#include <time.h>
#include <zlib.h>

#include "prueba.h"

/* Con un analizador no se comparan ni el tiempo ni la memoria. */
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

enum { LADO = 400, PAGINAS = 6 };
static const uint8_t rojo[3] = {255, 0, 0}, verde[3] = {0, 255, 0};
static uint8_t px[LADO * LADO * 4];

static texto repetir(const char *s, int n, const char *final) {
    texto t = {0};
    for (int i = 0; i < n; i++) anadir(&t, s, strlen(s));
    poner(&t, "%s", final);
    return t;
}

/* Dibuja la página, que en el centro tiene que ser de ese color (NULL: el que sea), en menos de esos segundos de CPU. */
static void ver(const char *caso, pdf *p, const uint8_t *color, double tope) {
    pdf_acabar(p);
    bp_doc *d = pdf_abrir(p);
    const clock_t t0 = clock();
    dibujar(d, 0, LADO, LADO, 4, px);
    const double t = (double)(clock() - t0) / CLOCKS_PER_SEC;
    const uint8_t *c = px + 4 * (LADO / 2 * LADO + LADO / 2);
    COMPROBAR(!color || memcmp(c, color, 3) == 0, "%s: el centro es %d,%d,%d", caso, c[0], c[1], c[2]);
    COMPROBAR(ANALIZADOR || t <= tope, "%s: %.2f s de CPU", caso, t);
    bp_close(d);
    pdf_liberar(p);
}

/* Lo que cuesta dibujar la página `cara` no pasa de `veces` lo que la otra, parecida pero sin lo que puede salir caro: la mejor de
 * tres, a vueltas alternas, para que la carga de la máquina no cuente. La décima es por los relojes que van a saltos. El `tope` son
 * segundos, muchos más de los que gasta: si salen caras las dos páginas, la comparación no lo ve. */
static void comparar(const char *caso, pdf *cara, pdf *otra, double veces, double tope) {
    pdf *const p[2] = {cara, otra};
    double t[2] = {0};
    for (int k = 0; k < 2; k++) pdf_acabar(p[k]);
    for (int v = 0; v < (ANALIZADOR ? 1 : 3); v++) {
        for (int k = 0; k < 2; k++) {
            bp_doc *d = pdf_abrir(p[k]);
            const clock_t t0 = clock();
            dibujar(d, 0, LADO, LADO, 4, px);
            const double s = (double)(clock() - t0) / CLOCKS_PER_SEC;
            if (v == 0 || s < t[k]) t[k] = s;
            bp_close(d);
        }
    }
    if (getenv("PRUEBA_VER")) printf("%s: %.3f s y %.3f, %.2f veces\n", caso, t[0], t[1], t[0] / t[1]);
    COMPROBAR(ANALIZADOR || (t[0] <= veces * t[1] + 0.1 && t[0] <= tope),
              "%s: %.2f s de CPU, y la página equivalente %.2f", caso, t[0], t[1]);
    for (int k = 0; k < 2; k++) pdf_liberar(p[k]);
}

static void pagina(pdf *p, const texto *c, const char *recursos) {
    pdf_arbol(p, 1, 3, 1);
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 400 400] /Contents 4 0 R /Resources << %s >> >>", recursos);
    pdf_flujo(p, c->b, c->n, "%s", "");
}

static void heredados(const char *grupo) {
    pdf p = {0};
    texto c = repetir("/X Do ", 40, "/T Do"), f = {0};
    poner(&f, "1 1 0 rg 0 0 400 400 re f %s", c.b);
    pagina(&p, &f, "/XObject << /X 5 0 R /T 6 0 R >> /ExtGState << /M << /BM /Multiply >> >>");
    pdf_flujo(&p, "/M gs 1 1 0 rg 0 0 40 40 re f", 29, "/Type /XObject /Subtype /Form /BBox [0 0 400 400] %s", grupo);
    pdf_flujo(&p, "/M gs 0 1 1 rg 100 100 200 200 re f", 35, "/Type /XObject /Subtype /Form /BBox [0 0 400 400]"
              " /Group << /S /Transparency >> /Resources << /ExtGState << /M << /BM /Multiply >> >> >>");
    ver("heredados que funden", &p, verde, 5.0);
    free(c.b);
    free(f.b);
}

static void capas(void) {
    for (int n = 58; n < 70; n++) {
        pdf p = {0};
        texto c = repetir("q ", n, "/OC /X BDC q 0 0 20 20 re W n 0 1 0 rg 0 0 400 400 re f Q EMC 1 0 0 rg 50 50 300 300 re f");
        pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R /OCProperties << /OCGs [5 0 R] /D << /OFF [5 0 R] >> >> >>");
        pdf_objeto(&p, "<< /Type /Pages /Count 1 /Kids [3 0 R] >>");
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 400 400] /Contents 4 0 R"
                       " /Resources << /Properties << /X 5 0 R >> >> >>");
        pdf_flujo(&p, c.b, c.n, "%s", "");
        pdf_objeto(&p, "<< /Type /OCG /Name (a) >>");
        char caso[64];
        snprintf(caso, sizeof(caso), "capa oculta con %d q", n);
        ver(caso, &p, rojo, 5.0);
        free(c.b);
    }
}

/* Una capa oculta que abre un q y no lo cierra, y otra con un recorte: lo de después sale igual con cualquier número de q
 * delante. */
static void capas_seguidas(void) {
    static uint8_t bien[sizeof(px)];
    for (int n = 57; n < 70; n++) {
        const int q = n == 57 ? 0 : n;
        pdf p = {0};
        texto c = repetir("q ", q, "/OC /X BDC q EMC /OC /X BDC 100 100 200 200 re W n EMC 1 0 0 rg 50 50 300 300 re f");
        pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R /OCProperties << /OCGs [5 0 R] /D << /OFF [5 0 R] >> >> >>");
        pdf_objeto(&p, "<< /Type /Pages /Count 1 /Kids [3 0 R] >>");
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 400 400] /Contents 4 0 R"
                       " /Resources << /Properties << /X 5 0 R >> >> >>");
        pdf_flujo(&p, c.b, c.n, "%s", "");
        pdf_objeto(&p, "<< /Type /OCG /Name (a) >>");
        ver("capas ocultas seguidas", &p, rojo, 5.0);
        if (q == 0) memcpy(bien, px, sizeof(px));
        COMPROBAR(memcmp(px, bien, sizeof(px)) == 0, "capas ocultas seguidas con %d q: distinta que sin ellos", q);
        free(c.b);
    }
}

static void vacios(void) {
    pdf p = {0};
    texto c = repetir("/X Do ", 2200, "/Y Do");
    const uLong n = 1u << 20;
    uint8_t *llano = (uint8_t *)malloc(n), z[8192];
    uLongf largo = sizeof(z);
    if (!llano) exit(2);
    memset(llano, ' ', n);
    if (compress2(z, &largo, llano, n, 9) != Z_OK) exit(2);
    free(llano);
    pagina(&p, &c, "/XObject << /X 5 0 R /Y 6 0 R >> /ExtGState << /M << /BM /Multiply >> >>");
    pdf_flujo(&p, z, largo, "/Type /XObject /Subtype /Form /BBox [0 0 4 4] /Filter /FlateDecode");
    pdf_flujo(&p, "1 0 0 rg 50 50 300 300 re f", 27, "/Type /XObject /Subtype /Form /BBox [0 0 400 400]");
    ver("formularios largos y vacíos", &p, rojo, 5.0);
    free(c.b);
}

static void funciones(void) {
    enum { NIVELES = 7, HIJAS = 10 }; /* diez millones de copias, leyendo la lista cada vez */
    pdf p = {0};
    texto c = repetir("/S sh", 1, "");
    pagina(&p, &c, "/Shading << /S << /ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 400 0] /Extend [true true]"
                   " /Function << /FunctionType 3 /Domain [0 1] /Functions 5 0 R"
                   " /Bounds [.1 .2 .3 .4 .5 .6 .7 .8 .9] /Encode [0 1 0 1 0 1 0 1 0 1 0 1 0 1 0 1 0 1 0 1] >> >> >>");
    for (int k = 0; k < NIVELES; k++) {
        texto f = {0};
        for (int i = 0; i < HIJAS; i++) {
            if (k + 1 < NIVELES) {
                poner(&f, "<< /FunctionType 3 /Domain [0 1] /Functions %d 0 R /Bounds [.1 .2 .3 .4 .5 .6 .7 .8 .9]"
                          " /Encode [0 1 0 1 0 1 0 1 0 1 0 1 0 1 0 1 0 1 0 1] >> ", 6 + k);
            } else {
                poner(&f, "<< /FunctionType 2 /Domain [0 1] /N 1 /C0 [1 0 0] /C1 [1 0 0] >> ");
            }
        }
        pdf_objeto(&p, "[ %s ]", f.b);
        free(f.b);
    }
    ver("listas de funciones", &p, rojo, 2.0);
    struct rusage r;
    getrusage(RUSAGE_SELF, &r);
#if defined(__APPLE__)
    const double mb = (double)r.ru_maxrss / 1048576.0;
#else
    const double mb = (double)r.ru_maxrss / 1024.0;
#endif
    COMPROBAR(ANALIZADOR || mb < 700.0, "listas de funciones: %.0f MB", mb);
    free(c.b);
}

static void malla(pdf *p, int lado, const char *funcion) {
    texto t = {0};
    uint32_t s = 7;
    for (int i = 0; i < lado * lado; i++) {
        uint8_t v[3];
        for (int k = 0; k < 3; k++) {
            s = s * 1664525u + 1013904223u;
            v[k] = (uint8_t)(s >> 24);
        }
        anadir(&t, v, 3);
    }
    pdf_flujo(p, t.b, t.n, "/ShadingType 5 /ColorSpace /DeviceRGB /BitsPerCoordinate 8 /BitsPerComponent 8 /VerticesPerRow %d"
                           " /Decode [0 400 0 400 0 1] /Function %s", lado, funcion);
    free(t.b);
}

static void mallas(void) {
    pdf p = {0}, barata = {0};
    texto c = repetir("/S sh", 1, ""), f = repetir("dup 360 mul sin dup mul add 1 add ln 2 mul ", 60, "0 exch dup 1 exch sub exch }");
    pagina(&p, &c, "/Shading << /S 5 0 R >>");
    malla(&p, 48, "6 0 R");
    texto g = {0};
    poner(&g, "{ %s", f.b);
    pdf_flujo(&p, g.b, g.n, "/FunctionType 4 /Domain [0 1] /Range [0 1 0 1 0 1]");
    pagina(&barata, &c, "/Shading << /S 5 0 R >>"); /* la misma malla con una función que no cuesta */
    malla(&barata, 48, "6 0 R");
    pdf_flujo(&barata, "{ dup 1 exch sub 0 exch }", 25, "/FunctionType 4 /Domain [0 1] /Range [0 1 0 1 0 1]");
    comparar("malla que se pisa", &p, &barata, 3.0, 20.0);
    free(c.b);
    free(f.b);
    free(g.b);
}

/* Lo que cuesta una malla no se le quita a la siguiente. */
static void malla_repetida(void) {
    static uint8_t una[sizeof(px)];
    for (int veces = 1; veces <= 100; veces += 99) {
        pdf p = {0};
        texto c = repetir("/S sh ", veces, "");
        pagina(&p, &c, "/Shading << /S 5 0 R >>");
        pdf_flujo(&p, "\0\0\0\0\0\377\0\125\0\0\377\252\0\377\0\125\0\0\377\252\0\377\377\377", 24, "/ShadingType 4 /ColorSpace /DeviceRGB"
                      " /BitsPerCoordinate 8 /BitsPerComponent 8 /BitsPerFlag 8 /Decode [20 380 20 380 0 1] /Function 6 0 R");
        pdf_objeto(&p, "<< /FunctionType 3 /Domain [0 1] /Bounds [.3 .6] /Encode [0 1 0 1 0 1] /Functions ["
                       "<< /FunctionType 2 /Domain [0 1] /N 1 /C0 [1 0 0] /C1 [0 1 0] >>"
                       "<< /FunctionType 2 /Domain [0 1] /N 1 /C0 [0 0 1] /C1 [0 0 1] >>"
                       "<< /FunctionType 2 /Domain [0 1] /N 1 /C0 [1 1 0] /C1 [0 1 1] >>] >>");
        ver("malla repetida", &p, (const uint8_t[3]){0, 0, 255}, 5.0);
        if (veces == 1) memcpy(una, px, sizeof(px));
        COMPROBAR(memcmp(px, una, sizeof(px)) == 0, "una malla dibujada %d veces sale distinta que una", veces);
        free(c.b);
    }
}

static void patron_caro(const char *celda) {
    enum { VERTICES = 30000 };
    pdf p = {0};
    texto c = repetir("1 1 0 rg 0 0 400 400 re f /Pattern cs /P scn 0 0 400 400 re f", 1, ""), v = {0};
    uint32_t s = 7;
    for (int i = 0; i < VERTICES; i++) {
        uint8_t b[4] = {0};
        for (int k = 1; k < 4; k++) {
            s = s * 1664525u + 1013904223u;
            b[k] = (uint8_t)(s >> 24);
        }
        anadir(&v, b, 4);
    }
    pagina(&p, &c, "/Pattern << /P 5 0 R >>");
    pdf_flujo(&p, celda, strlen(celda), "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 8 8] /XStep 8 /YStep 8"
              " /Matrix [1.01 0 0 1.01 0 0] /Resources << /ExtGState << /M << /BM /Multiply >> >> /Shading << /S 6 0 R >>"
              " /Pattern << /Q << /PatternType 2 /Shading 6 0 R >> >> >>");
    pdf_flujo(&p, v.b, v.n, "/ShadingType 4 /ColorSpace /DeviceRGB /BitsPerCoordinate 8 /BitsPerComponent 8 /BitsPerFlag 8"
              " /Decode [0 8 0 8 0 1] /Function << /FunctionType 2 /Domain [0 1] /N 1 /C0 [0 1 1] /C1 [0 1 1] >>");
    ver("patrón que se funde con una malla larga", &p, NULL, 5.0);
    free(c.b);
    free(v.b);
}

/* Cada degradado cuesta lo que deja ver su recorte, no la celda entera: con muchos, el patrón se sigue fundiendo. */
static void patron_degradados(void) {
    pdf p = {0};
    texto c = repetir("1 1 0 rg 0 0 400 400 re f /Pattern cs /P scn 0 0 400 400 re f", 1, ""), f = {0};
    poner(&f, "/M gs ");
    for (int i = 0; i < 25; i++) poner(&f, "q %d %d 4 4 re W n /S sh Q ", i % 5 * 4, i / 5 * 4);
    pagina(&p, &c, "/Pattern << /P 5 0 R >>");
    pdf_flujo(&p, f.b, f.n, "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 20 20] /XStep 20 /YStep 20"
              " /Matrix [1.01 0 0 1.01 0 0] /Resources << /ExtGState << /M << /BM /Multiply >> >> /Shading << /S <<"
              " /ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 20 0] /Extend [true true]"
              " /Function << /FunctionType 2 /Domain [0 1] /N 1 /C0 [0 1 1] /C1 [0 1 1] >> >> >> >>");
    ver("patrón que se funde con muchos degradados", &p, verde, 5.0);
    free(c.b);
    free(f.b);
}

/* Un sombreado del tipo 1 cuya función tarda. */
static void sombreado_lento(pdf *p, int pasos) {
    texto f = repetir("360 mul sin 1 add 2 div ", pasos, "dup 1 exch sub 1 }"), t = {0};
    poner(&t, "{ add %s", f.b);
    pdf_flujo(p, t.b, t.n, "/FunctionType 4 /Domain [0 400 0 400] /Range [0 1 0 1 0 1]");
    free(f.b);
    free(t.b);
}

#define PATRON "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /Matrix [1.01 0 0 1.01 2.3 2]"

static void patrones_anidados(void) {
    enum { NIVELES = 6 };
    pdf p[2] = {0};
    texto c = repetir("1 1 0 rg 0 0 400 400 re f /Pattern cs /P scn 0 0 400 400 re f", 1, "");
    for (int k = 0; k < 2; k++) { /* los seis, y solo el último */
        pagina(&p[k], &c, "/Pattern << /P 6 0 R >>");
        sombreado_lento(&p[k], 600);
        double lado = 390.0;
        for (int i = 0; i < NIVELES; i++, lado /= 2.0) {
            const bool hondo = i == NIVELES - 1;
            const char *q = hondo ? "/M gs /S sh" : "/M gs /Pattern cs /Q scn 0 0 400 400 re f";
            if (k && !hondo) continue;
            pdf_flujo(&p[k], q, strlen(q), PATRON " /BBox [0 0 %g %g] /XStep %g /YStep %g /Resources << /ExtGState << /M << /BM /Multiply >> >>"
                      " /Pattern << /Q %d 0 R >> /Shading << /S << /ShadingType 1 /ColorSpace /DeviceRGB /Domain [0 400 0 400]"
                      " /Function 5 0 R >> >> >>", lado, lado, lado, lado, hondo ? 5 : 7 + i);
        }
    }
    comparar("patrones que se funden uno dentro de otro", &p[0], &p[1], 40.0, 20.0);
    free(c.b);
}

static void patron_malla_mascara(void) {
    pdf p = {0};
    texto c = repetir("1 1 0 rg 0 0 400 400 re f /Pattern cs /P scn 0 0 400 400 re f", 1, "");
    pagina(&p, &c, "/Pattern << /P 6 0 R >>");
    sombreado_lento(&p, 1500);
    pdf_flujo(&p, "/M gs /K gs /S sh", 17, PATRON " /BBox [0 0 20 20] /XStep 20 /YStep 20 /Resources << /Shading << /S 8 0 R >>"
              " /ExtGState << /M << /BM /Multiply >> /K << /SMask << /S /Luminosity /G 7 0 R >> >> >> >>");
    pdf_flujo(&p, "/S sh", 5, "/Type /XObject /Subtype /Form /BBox [0 0 40 40] /Group << /S /Transparency /CS /DeviceRGB >>"
              " /Resources << /Shading << /S << /ShadingType 1 /ColorSpace /DeviceRGB /Domain [0 400 0 400] /Function 5 0 R >> >> >>");
    malla(&p, 4, "<< /FunctionType 2 /Domain [0 1] /N 1 /C0 [0 1 1] /C1 [0 .5 1] >>");
    ver("patrón que se funde con una malla debajo de una máscara", &p, NULL, 2.5);
    free(c.b);
}

/* La malla que llena [0, 400] x [0, 400] de cian, por filas. */
static void malla_cian(pdf *p) {
    static uint8_t v[1020][2][3];
    for (int i = 0; i < 1020; i++) {
        v[i][1][0] = 255;
        v[i][0][1] = v[i][1][1] = (uint8_t)(i * 255 / 1019);
    }
    pdf_flujo(p, v, sizeof(v), "/ShadingType 5 /ColorSpace /DeviceRGB /BitsPerCoordinate 8"
              " /BitsPerComponent 8 /VerticesPerRow 2 /Decode [0 400 0 400 0 1]"
              " /Function << /FunctionType 2 /Domain [0 1] /N 1 /C0 [0 1 1] /C1 [0 1 1] >>");
}

/* Una malla o dos en la celda, sola o en un patrón dentro de otro: la primera se vuelve a pintar en cada celda, salvo que
 * también sea la última. Si no caben ampliadas, a la resolución de la página, pero se funden. */
static void patron_mallas(int mallas, bool dentro, double lado) {
    pdf p = {0};
    texto c = repetir("1 1 0 rg 0 0 400 400 re f /Pattern cs /P scn 0 0 400 400 re f", 1, "");
    char d[512];
    pagina(&p, &c, dentro ? "/Pattern << /P 5 0 R >>" : "/Pattern << /P 6 0 R >>");
    pdf_flujo(&p, "/M gs /Pattern cs /Q scn 0 0 400 400 re f", 41, PATRON " /BBox [0 0 100 100] /XStep 100 /YStep 100"
              " /Resources << /ExtGState << /M << /BM /Multiply >> >> /Pattern << /Q 6 0 R >> >>");
    const char *q = mallas == 2 ? "/M gs /S sh /N gs /T sh" : "/M gs /S sh";
    snprintf(d, sizeof(d), PATRON " /BBox [0 0 %g %g] /XStep %g /YStep %g /Resources << /ExtGState << /M << /BM /Multiply >>"
             " /N << /BM /Darken >> >> /Shading << /S 7 0 R /T 8 0 R >> >>", lado, lado, lado, lado);
    pdf_flujo(&p, q, strlen(q), "%s", d);
    malla_cian(&p);
    malla_cian(&p);
    const char *caso = dentro ? "patrón de mallas dentro de otro" : "patrón de mallas";
    ver(caso, &p, verde, 5.0);
    int otros = 0;
    for (int i = 0; i < LADO * LADO; i++) otros += px[4 * i] > 3 || px[4 * i + 1] < 252 || px[4 * i + 2] > 3;
    COMPROBAR(otros == 0, "%s (%d de lado %g): %d píxeles sin fundir", caso, mallas, lado, otros);
    free(c.b);
}

/* Miles de figuras en la celda, y ninguna donde se mira: cada muestra las recorrería todas. */
static void patron_piezas(void) {
    pdf p = {0};
    texto c = repetir("/Pattern cs /P scn 0 0 400 400 re f", 1, ""), f = {0};
    poner(&f, "0 1 0 rg 0 0 100 100 re f ");
    for (int i = 0; i < 20000; i++) {
        const double x = i % 141 * 0.69, y = i / 141 * 0.69;
        poner(&f, "%.2f %.2f m %.2f %.2f l %.2f %.2f l f ", x, y, x + 0.5, y, x + 0.25, y + 0.5);
    }
    pagina(&p, &c, "/Pattern << /P 5 0 R >>");
    pdf_flujo(&p, f.b, f.n, PATRON " /BBox [0 0 100 100] /XStep 100 /YStep 100");
    ver("patrón con miles de figuras", &p, verde, 2.0);
    free(c.b);
    free(f.b);
}

/* Lo de detrás sale, aunque los patrones hayan leído mucho. */
static void patron_y_detras(void) {
    enum { LARGO = 3 << 20 };
    pdf p = {0};
    texto c = {0}, f = {0};
    poner(&c, "1 1 0 rg 0 0 400 400 re f /Pattern cs /P scn ");
    for (int i = 0; i < 900; i++) poner(&c, "%d %d 12 12 re f ", i % 30 * 13, i / 30 * 13);
    poner(&c, "/Z Do");
    while (f.n < LARGO) poner(&f, "5 5 m 9 9 l S %*s", 1000, "");
    pagina(&p, &c, "/XObject << /Z 7 0 R >> /Pattern << /P 5 0 R >>");
    pdf_flujo(&p, "/M gs /X Do", 11, "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 10 10] /XStep 10 /YStep 10"
              " /Resources << /ExtGState << /M << /BM /Multiply >> >> /XObject << /X 6 0 R >> >>");
    pdf_flujo(&p, f.b, f.n, "/Type /XObject /Subtype /Form /BBox [0 0 10 10]");
    pdf_flujo(&p, "1 0 0 rg 100 100 200 200 re f", 29, "/Type /XObject /Subtype /Form /BBox [0 0 400 400]");
    ver("lo que va detrás de muchos patrones", &p, rojo, 8.0);
    free(c.b);
    free(f.b);
}

/* El tono medio de dos trozos de una trama de guiones finos, con antes trazos blancos por delante. */
static void trama(int antes, double tono[2]) {
    pdf p = {0};
    texto c = {0};
    poner(&c, ".9 w [.3 .8] 0 d 1 1 1 RG ");
    for (int i = 0; i < antes; i++) poner(&c, "0 %d m 400 %d l S ", i % 400, i % 397);
    poner(&c, "0 0 0 RG ");
    for (int i = 0; i < 780; i++) poner(&c, "0 %g m 400 %g l S ", i * .5, i * .5 + 14);
    pagina(&p, &c, "");
    ver("trama de guiones finos", &p, NULL, 10.0);
    for (int k = 0; k < 2; k++) {
        double s = 0.0;
        for (int y = 60 + 180 * k; y < 160 + 180 * k; y++) {
            for (int x = 0; x < LADO; x++) s += px[4 * (y * LADO + x)];
        }
        tono[k] = s / (100.0 * LADO);
    }
    free(c.b);
}

static void tramas(void) {
    double sola[2], tras[2];
    trama(0, sola);
    COMPROBAR(fabs(sola[0] - sola[1]) <= 2.0, "trama de guiones finos: el tono cambia de %.1f a %.1f", sola[1], sola[0]);
    trama(4000, tras);
    for (int k = 0; k < 2; k++) COMPROBAR(fabs(tras[k] - sola[k]) <= 6.0, "trama con el cupo gastado: %.1f, y sola %.1f", tras[k], sola[k]);
}

static void guiones_muchos(void) {
    pdf p[2] = {0};
    for (int k = 0; k < 2; k++) { /* 4000 trazos, y 400, que ya gastan los guiones de la página */
        texto c = {0};
        poner(&c, "30 w [.4] 0 d ");
        for (int i = 0; i < (k ? 400 : 4000); i++) poner(&c, "0 %g m 400 %g l S ", i % 2000 * .17, i % 2000 * .17 + 7);
        pagina(&p[k], &c, "");
        free(c.b);
    }
    comparar("muchos trazos de guiones finos", &p[0], &p[1], 3.0, 40.0);
}

typedef struct a_la_vez {
    bp_doc *d;
    const uint8_t *bien;
    int primera, distintas;
} a_la_vez;

static void *dibujar_varias(void *v) {
    a_la_vez *a = (a_la_vez *)v;
    enum { N = 100 };
    uint8_t *mio = (uint8_t *)malloc(N * N * 4);
    if (!mio) exit(2);
    for (int i = 0; i < 3 * PAGINAS; i++) {
        const int k = (a->primera + i) % PAGINAS;
        dibujar(a->d, k, N, N, 1, mio);
        a->distintas += memcmp(mio, a->bien + (size_t)k * N * N * 4, N * N * 4) != 0;
    }
    free(mio);
    return NULL;
}

/* Las páginas del documento salen igual con varios hilos dibujándolas que una detrás de otra. */
static void igual_a_la_vez(pdf *p, const char *caso, bool distintas) {
    enum { N = 100, HILOS = 4 };
    pdf_acabar(p);
    static uint8_t bien[PAGINAS * N * N * 4];
    bp_doc *d = pdf_abrir(p);
    for (int i = 0; i < PAGINAS; i++) dibujar(d, i, N, N, 1, bien + (size_t)i * N * N * 4);
    bp_close(d);
    COMPROBAR(!distintas || memcmp(bien, bien + N * N * 4, N * N * 4) != 0, "%s: las dos primeras páginas salen iguales", caso);
    d = pdf_abrir(p);
    pthread_t h[HILOS];
    a_la_vez a[HILOS];
    for (int i = 0; i < HILOS; i++) {
        a[i] = (a_la_vez){d, bien, i, 0};
        if (pthread_create(&h[i], NULL, dibujar_varias, &a[i]) != 0) exit(2);
    }
    for (int i = 0; i < HILOS; i++) {
        pthread_join(h[i], NULL);
        COMPROBAR(a[i].distintas == 0, "%s: hilo %d: %d páginas distintas a la vez que las demás", caso, i, a[i].distintas);
    }
    bp_close(d);
    pdf_liberar(p);
}

static void mallas_a_la_vez(void) {
    pdf p = {0};
    pdf_arbol(&p, PAGINAS, 5, 1);
    malla(&p, 4, "<< /FunctionType 2 /Domain [0 1] /N 1 /C0 [1 0 0] /C1 [0 1 0] >>");
    malla(&p, 5, "<< /FunctionType 2 /Domain [0 1] /N 1 /C0 [0 0 1] /C1 [1 1 0] >>");
    for (int i = 0; i < PAGINAS; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 400 400] /Contents %d 0 R"
                       " /Resources << /Shading << /A %d 0 R /B %d 0 R >> >> >>", 5 + PAGINAS, 3 + i % 2, 4 - i % 2);
    }
    pdf_contenido(&p, "/A sh /B sh /A sh");
    igual_a_la_vez(&p, "mallas", true);
}

static void patron_y_mallas_a_la_vez(void) {
    pdf p = {0};
    texto c = repetir("/A sh ", 40, "");
    pdf_arbol(&p, PAGINAS, 6, 1);
    malla(&p, 4, "<< /FunctionType 2 /Domain [0 1] /N 1 /C0 [1 0 0] /C1 [0 1 0] >>");
    malla(&p, 40, "<< /FunctionType 2 /Domain [0 1] /N 1 /C0 [0 1 1] /C1 [0 .5 1] >>");
    pdf_flujo(&p, "/M gs .05 0 0 .05 0 0 cm /B sh", 30, "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 20 20]"
              " /XStep 20 /YStep 20 /Matrix [1.01 0 0 1.01 0 0]"
              " /Resources << /ExtGState << /M << /BM /Multiply >> >> /Shading << /B 4 0 R >> >>");
    for (int i = 0; i < PAGINAS; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 400 400] /Contents %d 0 R"
                       " /Resources << /Shading << /A 3 0 R >> /Pattern << /P 5 0 R >> >> >>", 6 + PAGINAS + i % 2);
    }
    pdf_contenido(&p, "1 1 0 rg 0 0 400 400 re f /Pattern cs /P scn 0 0 400 400 re f");
    pdf_contenido(&p, c.b);
    igual_a_la_vez(&p, "patrón con malla y otras mallas", true);
    free(c.b);
}

static void grupos_a_la_vez(void) {
    pdf p = {0};
    texto c = repetir("/T Do ", 90, ""), f = {0};
    poner(&f, "1 1 0 rg 0 0 400 400 re f %s", c.b);
    pdf_arbol(&p, PAGINAS, 5, 1);
    pdf_flujo(&p, "/M gs 0 1 1 rg 0 0 400 400 re f", 31, "/Type /XObject /Subtype /Form /BBox [0 0 400 400]"
              " /Group << /S /Transparency >> /Resources << /ExtGState << /M << /BM /Multiply >> >> >>");
    pdf_objeto(&p, "null");
    for (int i = 0; i < PAGINAS; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 400 400] /Contents %d 0 R"
                       " /Resources << /XObject << /T 3 0 R >> >> >>", 5 + PAGINAS);
    }
    pdf_flujo(&p, f.b, f.n, "%s", "");
    igual_a_la_vez(&p, "grupos", false);
    free(c.b);
    free(f.b);
}

int main(void) {
    funciones(); /* la primera: mira la memoria máxima del proceso */
    heredados("");
    heredados("/Group << /S /Otro >>"); /* no es de transparencia */
    capas();
    capas_seguidas();
    vacios();
    mallas();
    malla_repetida();
    patron_caro("/M gs /S sh");
    patron_caro("/M gs /S % x\nsh");
    patron_caro("/M gs /Pattern cs /Q scn 0 0 8 8 re f");
    patron_degradados();
    patrones_anidados();
    patron_malla_mascara();
    patron_mallas(1, false, 20.0);
    patron_mallas(2, false, 31.0);
    patron_mallas(1, true, 6.0);
    patron_piezas();
    patron_y_detras();
    tramas();
    guiones_muchos();
    mallas_a_la_vez();
    patron_y_mallas_a_la_vez();
    grupos_a_la_vez();
    return resultado("limites_repetidos");
}
