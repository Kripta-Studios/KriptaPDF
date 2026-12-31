/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba del recorte con su cobertura en la página (Kripta Studios; kripta_recorte_suave.inc). Lo que se pinta dentro de un
 * trayecto y lo cubre entero tiene que verse como el trayecto relleno (ISO 32000-1, 8.5.4), también en el borde: imágenes,
 * trazos, sombreados, patrones, formularios y texto. Se prueban además los recortes anidados, los que se apuntan y no se usan,
 * las pilas hondas de q, las capas ocultas, las piezas contiguas, las que repiten el borde y las transparencias. Muchos recortes
 * grandes no pueden costar mucho más que repasar sus píxeles uno a uno. Sale con 0 si va bien. */
#include <time.h>

#include "prueba.h"

enum { LADO = 200, GRANDE = 1200 };

/* Lo que pueden costar cien recortes grandes, en repasos de sus píxeles. Sin optimizar o con sanitizadores se encarece el motor, y el
 * repaso no. */
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__) || !defined(__OPTIMIZE__)
#define VECES 20.0
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#define VECES 20.0
#endif
#endif
#ifndef VECES
#define VECES 2.0
#endif

#define GOTA "24 18 m 60 180 140 196 186 122 c 198 60 112 84 24 18 c h "
#define GOTA_2 "186 122 m 198 60 112 84 24 18 c 60 180 140 196 186 122 c h " /* la misma, empezada en otro punto */
#define ANILLO "100 20 m 150 60 170 150 100 180 c 30 150 50 60 100 20 c h 100 60 m 130 100 l 100 140 l 70 100 l h "
#define IZQUIERDA "0 0 m 63 0 l 117 200 l 0 200 l h W n "
#define DERECHA "63 0 m 260 0 l 260 200 l 117 200 l h W n "
#define AGUJEROS "0 0 200 200 re 40 40 m 70 20 90 50 60 80 c 30 90 20 60 40 40 c h 130 110 m 180 100 190 160 150 170 c 110 160 110 120 130 110 c h " \
    "60 130 m 80 120 90 160 70 180 c 40 170 40 140 60 130 c h "
#define ESTRELLA "100 192 m 46 12 l 190 128 l 10 128 l 154 12 l h "
#define REDONDO "100 1 m 154.6 1 199 45.4 199 100 c 199 154.6 154.6 199 100 199 c 45.4 199 1 154.6 1 100 c 1 45.4 45.4 1 100 1 c h "
#define AZUL "0.1 0.3 0.8 rg "
#define TODO "0 0 200 200 re f "
#define IMAGEN "q 200 0 0 200 0 0 cm BI /W 1 /H 1 /CS /RGB /BPC 8 /F /AHx ID 1A4DCC> EI Q "
#define CAJA "30.3 40.3 121.1 90.9 re "
#define REDUCIDO "0.8 0 0 0.8 3 3 cm "
#define TRAZO "0.1 0.3 0.8 RG 400 w 0 100 m 200 100 l S "

/* 64 rectas oblicuas que se tocan y cubren la página. */
#define CUATRO(x) x x x x
#define RECTAS "q 0.1 0.3 0.8 RG 5 w 0.96 0.28 -0.28 0.96 -10 -60 cm " \
    CUATRO(CUATRO(CUATRO("0 -100 m 0 300 l S 1 0 0 1 5 0 cm "))) "Q "
#define RECURSOS "/Resources << /Shading << /S 5 0 R /T 6 0 R >> /Pattern << /P << /PatternType 2 /Shading 5 0 R >> /M 9 0 R >>" \
    " /XObject << /F 7 0 R /R 10 0 R /N 11 0 R /H 12 0 R /I 13 0 R /D 14 0 R /L 15 0 R /U 16 0 R /V 17 0 R >> /Properties << /C 8 0 R >>" \
    " /ExtGState << /A << /ca 0.5 /CA 0.5 >> /X << /BM /Multiply >> >> >>"
static bool heredados; /* los recursos son del nodo de páginas: los formularios de su tamaño pueden ir por textura */

/* Los segundos de CPU en dibujarlo; en grande, con un hilo. */
static double dibujar_contenido(const char *contenido, int lado, uint8_t *px) {
    pdf p = {0};
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&p, "<< /Type /Pages /Count 1 /Kids [3 0 R] %s >>", heredados ? RECURSOS : "");
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R %s >>", LADO, LADO, heredados ? "" : RECURSOS);
    pdf_flujo(&p, contenido, strlen(contenido), " ");
    static const char *const color[2] = {"0.1 0.3 0.8", "0.9 0.2 0.1"};
    for (int i = 0; i < 2; i++) {
        pdf_objeto(&p, "<< /ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 200 0] /Extend [true true]"
                       " /Function << /FunctionType 2 /Domain [0 1] /C0 [%s] /C1 [%s] /N 1 >> >>", color[i], color[i]);
    }
    static const char forma[] = AZUL TODO;
    pdf_flujo(&p, forma, sizeof forma - 1, "/Type /XObject /Subtype /Form /BBox [0 0 200 200]");
    pdf_objeto(&p, "<< /Type /OCG /Name (oculta) >>");
    static const char celda[] = AZUL "0 0 20 20 re f";
    pdf_flujo(&p, celda, sizeof celda - 1, "/PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 20 20] /XStep 20 /YStep 20 /Resources << >>");
    /* Un rectángulo recortado con él mismo, el rectángulo solo y un sombreado recortado con él. */
    static const char *const recto[3] = {CAJA "W n " AZUL CAJA "f", AZUL CAJA "f", CAJA "W n /S sh"};
    for (int i = 0; i < 3; i++) {
        pdf_flujo(&p, recto[i], strlen(recto[i]), "/Type /XObject /Subtype /Form /BBox [0 0 200 200] /Group << /S /Transparency >>"
                                                  " /Resources << /Shading << /S 5 0 R >> >>");
    }
    static const char *const mitad[2] = {IZQUIERDA AZUL TODO, DERECHA AZUL TODO};
    for (int i = 0; i < 2; i++) pdf_flujo(&p, mitad[i], strlen(mitad[i]), "/Type /XObject /Subtype /Form /BBox [0 0 200 200]");
    static const char rectas[] = GOTA "W n " RECTAS; /* sin Q: se pintan al acabar */
    pdf_flujo(&p, rectas, sizeof rectas - 1, "/Type /XObject /Subtype /Form /BBox [0 0 200 200]");
    pdf_flujo(&p, "\032\115\314", 3, "/Type /XObject /Subtype /Image /Width 1 /Height 1 /ColorSpace /DeviceRGB /BitsPerComponent 8");
    pdf_flujo(&p, "/U Do", 5, "/Type /XObject /Subtype /Form /BBox [-9 -9 9 9] /Resources << /XObject << /U 16 0 R >> >>");
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    const clock_t antes = clock();
    if (lado == LADO) dibujar_igual(d, 0, lado, px);
    else dibujar(d, 0, lado, lado, 1, px);
    const double cpu = (double)(clock() - antes) / CLOCKS_PER_SEC;
    bp_close(d);
    pdf_liberar(&p);
    return cpu;
}

/* Los segundos de CPU en hacer n veces la suma de control de los píxeles de px, de GRANDE x GRANDE. Cada paso espera al anterior, así
 * que cuesta lo mismo con cualquier compilador; y no llama al motor: no cambia cuando el motor mejora. */
static double repasar(const uint8_t *px, int n) {
    static volatile uint32_t suma;
    uint32_t h = suma;
    const clock_t antes = clock();
    for (int i = 0; i < n; i++) {
        for (size_t j = 0; j < (size_t)GRANDE * GRANDE * 4; j += 4) {
            uint32_t v;
            memcpy(&v, px + j, 4);
            h = h * 16777619u + v;
        }
    }
    suma = h;
    return (double)(clock() - antes) / CLOCKS_PER_SEC;
}

/* La mayor diferencia entre los dos contenidos y cuántos píxeles pasan de tope niveles. */
static int comparar(const char *a, const char *b, int tope, int *peor) {
    static uint8_t A[LADO * LADO * 4], B[LADO * LADO * 4];
    dibujar_contenido(a, LADO, A);
    dibujar_contenido(b, LADO, B);
    int n = 0;
    *peor = 0;
    for (int i = 0; i < LADO * LADO; i++) {
        int m = 0;
        for (int c = 0; c < 3; c++) {
            const int d = abs(A[4 * i + c] - B[4 * i + c]);
            if (d > m) m = d;
        }
        if (m > *peor) *peor = m;
        n += m > tope;
    }
    return n;
}

/* antes, q tantas veces y luego. */
static char *repetir(const char *antes, const char *q, int veces, const char *luego) {
    const size_t na = strlen(antes), nq = strlen(q), nl = strlen(luego);
    char *s = (char *)malloc(na + nq * (size_t)veces + nl + 1), *t = s;
    if (!s) abort();
    memcpy(t, antes, na);
    t += na;
    for (int i = 0; i < veces; i++, t += nq) memcpy(t, q, nq);
    memcpy(t, luego, nl + 1);
    return s;
}

/* Una imagen girada en tiras, cada una recortada con su propio cuadro: en línea, con Do, tras un trazo y dentro de un
 * formulario. Se compara con la misma imagen entera: entre las tiras no asoma el fondo.
 * En un formulario recortado con el cuadro de la imagen, el borde de fuera va por centros (kripta_imagen_borde.inc): la entera, igual,
 * y el redondeo puede mover alguno. */
static void probar_tiras(void) {
    static const char *const como[] = {"0 0 1 1 re W n %s ", "0 0 m 1 0 l 1 1 l 0 1 l h W* n q %s Q ", "q 0 0 1 1 re W n %s Q ",
                                       "0 0 1 1 re 0 0 .5 1 re W n %s "};
    static const char *const que[] = {"BI /W 1 /H 1 /CS /RGB /BPC 8 /F /AHx ID 1A4DCC> EI", "/U Do", "BT ET 0.1 0.3 0.8 RG .1 w .1 .5 m .9 .5 l S /U Do", "/V Do"};
    static const double m[2][6] = {{75, 27.5, -20.5, 56.5, 70.15, 40.35}, {80, 1.4, -1, 60, 60, 60}};
    enum { TIRAS = 8 };
    for (int k = 0; k < 32; k++) {
        if (k % 4 == 3 && k / 4 % 4 >= 2) continue; /* si no es un rectángulo, tras un trazo o en un formulario sí asoma */
        const double *q = m[k / 16];
        char s[4096], entera[256], c[256];
        int l = 0, peor;
        snprintf(entera, sizeof entera, "q %.5f %.5f %.5f %.5f %.5f %.5f cm %s Q", q[0], q[1], q[2], q[3], q[4], q[5],
                 k / 4 % 4 == 3 ? "0 0 1 1 re W n /V Do" : que[0]);
        for (int i = 0; i < TIRAS; i++) {
            const double v = (double)i / TIRAS;
            snprintf(c, sizeof c, como[k % 4], que[k / 4 % 4]);
            l += snprintf(s + l, sizeof s - (size_t)l, "q %.5f %.5f %.5f %.5f %.5f %.5f cm %sQ ", q[0], q[1], q[2] / TIRAS, q[3] / TIRAS,
                          q[4] + v * q[2], q[5] + v * q[3], c);
        }
        const int n = comparar(s, entera, 4, &peor);
        COMPROBAR(n <= 4, "tiras %d: %d píxeles distintos de la imagen entera, el peor por %d niveles", k, n, peor);
    }
}

int main(void) {
    static const struct { const char *que, *a, *b; } casos[] = {
        {"sombreado", "q " GOTA "W n /S sh Q", AZUL GOTA "f"},
        {"sombreado, par-impar", "q " ESTRELLA "W* n /S sh Q", AZUL ESTRELLA "f*"},
        {"imagen", "q " GOTA "W n " IMAGEN "Q", AZUL GOTA "f"},
        {"trazo", "q " GOTA "W n " TRAZO "Q", AZUL GOTA "f"},
        {"formulario", "q " GOTA "W n /F Do Q", AZUL GOTA "f"},
        {"patrón de sombreado", "/Pattern cs /P scn " GOTA "f", AZUL GOTA "f"},
        {"patrón de mosaico", "/Pattern cs /M scn " GOTA "f", AZUL GOTA "f"},
        {"patrón dentro de un recorte", "q " GOTA "W n /Pattern cs /P scn " TODO "Q", AZUL GOTA "f"},
        {"sombreado en un rectángulo girado", "q 40 20 m 180 60 l 150 170 l 10 130 l h W n /S sh Q", AZUL "40 20 m 180 60 l 150 170 l 10 130 l h f"},
        {"formulario en un rectángulo girado", "q 40 20 m 180 60 l 150 170 l 10 130 l h W n /F Do Q", AZUL "40 20 m 180 60 l 150 170 l 10 130 l h f"},
        {"sin q", GOTA "W n /S sh", AZUL GOTA "f"},
        {"varios objetos", "q " GOTA "W n /T sh " TRAZO IMAGEN "/T sh /F Do Q", AZUL GOTA "f"},
        {"un relleno liso después de una imagen", "q " GOTA "W n /T sh " AZUL TODO "Q", AZUL GOTA "f"},
        {"el mismo recorte dos veces", "q " GOTA "W n /T sh Q q " GOTA "W n /S sh Q", AZUL GOTA "f"},
        {"el mismo recorte, anidado", "q " GOTA "W n q " GOTA "W n /S sh Q Q", AZUL GOTA "f"},
        {"un rectángulo que no quita nada, dentro", "q " GOTA "W n q 0 0 200 200 re W n /S sh Q Q", AZUL GOTA "f"},
        {"un rectángulo que no quita nada, fuera", "q 0 0 200 200 re W n q " GOTA "W n /S sh Q Q", AZUL GOTA "f"},
        {"un rectángulo, fuera y en el mismo nivel", "q 0 0 100 200 re W n " GOTA "W n /S sh Q", "q 0 0 100 200 re W n " AZUL GOTA "f Q"},
        {"un rectángulo, después", "q " GOTA "W n 0 0 100 200 re W n /S sh Q", "q 0 0 100 200 re W n " AZUL GOTA "f Q"},
        {"recorte sin usar", "q " GOTA "W n Q /S sh", AZUL TODO},
        {"recorte y nada dentro", "/T sh q " GOTA "W n q 0 0 1 1 re W n /S sh Q Q", "/T sh q 0 0 1 1 re W n " GOTA "W n Q"},
        {"lo de después de Q no se recorta", "q " GOTA "W n /T sh Q /S sh", AZUL TODO},
        {"recorte que se vacía", "/S sh q " GOTA "W n 500 500 10 10 re W n /T sh Q", "/S sh"},
        {"transparencia", "/T sh q /A gs " GOTA "W n /S sh Q", "/T sh /A gs " AZUL GOTA "f"},
        {"multiplicar", "/T sh q /X gs " GOTA "W n /S sh Q", "/T sh /X gs " AZUL GOTA "f"},
        {"capa oculta dentro", "q " GOTA "W n /OC /C BDC /T sh EMC /S sh Q", AZUL GOTA "f"},
        {"recorte en una capa oculta", "/OC /C BDC " GOTA "W n /T sh EMC /S sh", AZUL GOTA "f"},
        {"recorte en una capa oculta, y un relleno liso", "/OC /C BDC " ESTRELLA "W n EMC " AZUL TODO, AZUL ESTRELLA "f"},
        {"el mismo borde, empezado en otro punto", "q " GOTA "W n /T sh Q q " GOTA_2 "W n /S sh Q", AZUL GOTA "f"},
        {"el mismo borde, con la otra regla", "q " GOTA "W n /T sh Q q " GOTA "W* n " IMAGEN "Q", AZUL GOTA "f"},
        {"el mismo borde, un poco corrido", "q " GOTA "W n /T sh Q q 1 0 0 1 0.001 0 cm " GOTA "W n /S sh Q", AZUL GOTA "f"},
        {"un relleno liso, con varios tramos", "q " ESTRELLA "W n " AZUL TODO "Q", AZUL ESTRELLA "f"},
        {"un relleno liso, con un agujero", "q " ANILLO "W* n " AZUL "0 0 m 200 0 l 200 200 l 0 200 l f Q", AZUL ANILLO "f*"},
        {"una imagen después de un relleno liso", "q " ESTRELLA "W n 1 0 0 rg " TODO IMAGEN "Q", AZUL ESTRELLA "f"},
        {"un relleno y trazo después de un relleno liso", "q " ANILLO "W* n 1 0 0 rg " TODO AZUL "0.1 0.3 0.8 RG 0 0 200 200 re B Q", AZUL ANILLO "f*"},
        {"un relleno liso de una caja y una imagen", "q " GOTA "W n 1 0 0 rg " TODO IMAGEN "Q", AZUL GOTA "f"},
        {"blanco y una imagen, con agujeros y algo debajo", "/T sh q " AGUJEROS "W* n q 1 1 1 rg " TODO "Q " IMAGEN "Q", "/T sh " AZUL AGUJEROS "f*"},
        {"blanco y rellenos lisos, con agujeros y algo debajo", "/T sh q " AGUJEROS "W* n q 1 1 1 rg " TODO "Q 0 g 0 0 200 150 re f " AZUL TODO "Q",
         "/T sh " AZUL AGUJEROS "f*"},
        {"blanco, liso, trazo y formulario, con agujeros y algo debajo", "/T sh q " AGUJEROS "W* n q 1 1 1 rg " TODO "Q 0 g 0 0 200 150 re f " TRAZO "/F Do Q",
         "/T sh " AZUL AGUJEROS "f*"},
        {"rectas que se tocan", "/T sh q " GOTA "W n " RECTAS "Q", "/T sh " AZUL GOTA "f"},
        {"rectas que se tocan, sin Q", "/T sh " GOTA "W n " RECTAS, "/T sh " AZUL GOTA "f"},
        {"rectas que se tocan, sobre blanco y con agujeros", "/T sh q " AGUJEROS "W* n q 1 1 1 rg " TODO "Q " RECTAS "Q", "/T sh " AZUL AGUJEROS "f*"},
        {"rectas que se tocan, y otro recorte", "/T sh q " GOTA "W n " RECTAS ESTRELLA "W n /T sh Q", "/T sh q " GOTA "W n /S sh " ESTRELLA "W n /T sh Q"},
        {"rectas que se tocan, en un formulario", "/T sh /L Do", "/T sh " AZUL GOTA "f"},
        {"rectas en una capa oculta y fuera", "/T sh q " GOTA "W n /OC /C BDC " RECTAS "EMC " RECTAS "Q", "/T sh " AZUL GOTA "f"},
        {"piezas contiguas", "q " IZQUIERDA IMAGEN "Q q " DERECHA "/S sh Q", AZUL TODO},
        {"piezas contiguas sobre algo", "/T sh q " IZQUIERDA "/S sh Q q " DERECHA "/F Do Q", AZUL TODO},
        {"piezas que se pisan un poco", "/T sh q " IZQUIERDA "/S sh Q q 1 0 0 1 -0.1 0 cm " DERECHA "/S sh Q", AZUL TODO},
        {"piezas contiguas en formularios", "/T sh /I Do /D Do", AZUL TODO},
        {"una pieza en la página y otra en un formulario", "q " IZQUIERDA "/S sh Q /D Do", AZUL TODO},
    };
    for (size_t i = 0; i < sizeof casos / sizeof casos[0]; i++) {
        int peor;
        const int n = comparar(casos[i].a, casos[i].b, 4, &peor);
        COMPROBAR(n == 0, "%s: %d píxeles distintos, el peor por %d niveles", casos[i].que, n, peor);
    }
    /* El relleno liso del mismo trayecto que recorta lleva la cobertura dos veces: c² en lugar de c. Son 255 c (1 - c) niveles por
     * lo que el color se aparta del blanco, 0,9: 58 como mucho. */
    int gota, estrella;
    comparar("q " GOTA "W n " AZUL GOTA "f Q", AZUL GOTA "f", 4, &gota);
    comparar("q " ESTRELLA "W n " AZUL ESTRELLA "f Q", AZUL ESTRELLA "f", 4, &estrella);
    COMPROBAR(gota <= 58 && estrella <= 58, "el relleno del mismo trayecto que recorta: por %d y %d niveles", gota, estrella);
    probar_tiras();
    heredados = true;
    int junta;
    COMPROBAR(comparar("/T sh /I Do /D Do", AZUL TODO, 4, &junta) == 0, "contiguas, con los recursos heredados: por %d niveles", junta);
    heredados = false;
    /* En una textura, el borde de un rectángulo recortado con él mismo no cuenta dos veces, y un sombreado lleva el del recorte. */
    int doble, solo;
    comparar("q " REDUCIDO "/R Do Q", "q " REDUCIDO "/N Do Q", 3, &doble);
    comparar("q " REDUCIDO "/H Do Q", "q " REDUCIDO "/N Do Q", 3, &solo);
    COMPROBAR(doble <= 8 && solo <= 30, "en una textura: el rectángulo, por %d niveles, y el sombreado, por %d", doble, solo);
    /* Un recorte curvo dentro de otro: donde se cruzan sus bordes la cobertura es el producto, y no el área exacta. */
    int peor;
    int n = comparar("q " GOTA "W n q " ESTRELLA "W n /S sh Q Q", "q " GOTA "W n " AZUL ESTRELLA "f Q", 3, &peor);
    COMPROBAR(n < 120 && peor < 90, "dos curvos: %d píxeles distintos, el peor por %d", n, peor);
    /* Pilas de q que no caben, recortes que no se apuntan (el borde sale a escalones: medio píxel) y series largas. */
    static const struct { const char *que, *antes, *q, *luego; int veces, tope; } hondos[] = {
        {"q hondos antes", "", "q ", GOTA "W n /S sh", 300, 3},
        {"q hondos después", GOTA "W n ", "q ", "/S sh", 300, 3},
        {"q hondos con el recorte activo", GOTA "W n /T sh ", "q ", "/S sh", 300, 3},
        {"cuarenta recortes iguales", "", "q " GOTA "W n ", "/S sh", 40, 130},
        {"cuarenta recortes iguales sin q", "", GOTA "W n ", "/S sh", 40, 130},
        {"cuarenta recortes, con el primero activo", GOTA "W n /T sh ", "q " GOTA "W n ", "/S sh", 40, 130},
        {"trescientos recortes seguidos", "", "q " GOTA "W n /T sh Q ", "q " GOTA "W n /S sh Q", 300, 3},
    };
    for (size_t i = 0; i < sizeof hondos / sizeof hondos[0]; i++) {
        char *s = repetir(hondos[i].antes, hondos[i].q, hondos[i].veces, hondos[i].luego);
        n = comparar(s, AZUL GOTA "f", hondos[i].tope, &peor);
        COMPROBAR(n == 0, "%s: %d píxeles distintos, el peor por %d", hondos[i].que, n, peor);
        free(s);
    }
    /* Q de más y sin cerrar. */
    n = comparar("Q Q q " GOTA "W n /S sh Q Q Q Q", AZUL GOTA "f", 3, &peor);
    COMPROBAR(n == 0, "Q de más: %d píxeles distintos, el peor por %d", n, peor);
    /* Recortar con la cobertura no cuesta mucho más que repasar los píxeles de la página. */
    static uint8_t grande[GRANDE * GRANDE * 4];
    double cpu[2] = {1e9, 1e9};
    char *cien = repetir("", "q " REDONDO "W n 99 99 m 103 101 l S Q ", 100, "");
    for (int i = 0; i < 20; i++) {
        const double t = i % 2 ? repasar(grande, 100) : dibujar_contenido(cien, GRANDE, grande);
        if (t < cpu[i % 2]) cpu[i % 2] = t;
    }
    free(cien);
    COMPROBAR(cpu[0] <= VECES * cpu[1], "cien recortes grandes: %.3f s de CPU, y repasar sus píxeles, %.3f", cpu[0], cpu[1]);
    return resultado("recorte_suave");
}
