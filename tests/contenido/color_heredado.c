/* SPDX-License-Identifier: AGPL-3.0-only */
/* Formularios que se pintan con el color de quien los llama (ISO 32000-1, 8.10.1; Kripta Studios; bp_heredar, bp_ld_capturar_grupo). Lo que
 * cuesta dibujarlos tiene un tope por página, y pasado el tope no heredan: eso acota los que se repiten unos dentro de otros. Uno que sale por
 * primera vez no gasta de él, así que una página con muchos formularios distintos sale entera de su color. Y los que se repiten gastan lo
 * mismo con la lista de dibujo que sin ella: con 2, 4 y 8 hilos, lo mismo que con 1, byte a byte. Tampoco importa cuántas texturas lleve dentro
 * la que se repite, ni que la página llegue al máximo de las que apunta (kripta_herencia_cuenta.inc). */
#include "prueba.h"

enum { ANCHO = 600, ALTO = 560, W = 900, H = 840, FORMAS = 100, PAGINAS = 3 };

/* n rectángulos pequeños al azar, cada uno de su color. */
static void menudos(texto *t, int n, uint32_t s) {
    unsigned v[7];
    for (int i = 0; i < n; i++) {
        for (int k = 0; k < 7; k++) {
            s = s * 1664525u + 1013904223u;
            v[k] = s >> 9;
        }
        poner(t, ".%02u .%02u .%02u rg %u.%u %u.%u %u %u re f\n", v[0] % 100, v[1] % 100, v[2] % 100, v[3] % 1000, v[3] / 1000 % 10,
              v[4] % 1000, v[4] / 1000 % 10, 1 + v[5] % 9, 1 + v[6] % 9);
    }
}

/* Un formulario de muchos rellenos y, entre copia y copia, otro distinto con un grupo aislado que funde. Con el gasto de los que salen por
 * primera vez el tope se agotaba a media página, y no en el mismo sitio al repetirla: las texturas que ya estaban guardadas no
 * gastaban igual. opaco: el estado con que se llaman los otros. Ni repetir la página ni los hilos cambian nada. */
static void rellenos_y_grupos(bool opaco) {
    enum { LADO = 1000, PAREJAS = 30 };
    const size_t bytes = (size_t)LADO * LADO * 4;
    uint8_t *primero = (uint8_t *)malloc(bytes), *otro = (uint8_t *)malloc(bytes);
    if (!primero || !otro) exit(2);
    pdf p = {0};
    texto t = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 1000 1000] /Contents 4 0 R /Resources 5 0 R >>");
    poner(&t, "1 .95 .9 rg 0 0 1000 1000 re f\n");
    for (int i = 0; i < PAREJAS; i++) poner(&t, "q %s1 0 0 1 %d %d cm /F Do Q\nq /A gs /G%d Do Q\n", opaco ? "" : "/A gs ", i % 17, i % 11, i);
    pdf_contenido(&p, t.b);
    free(t.b);
    t = (texto){0};
    poner(&t, "<< /ExtGState << /A << /ca .5 /CA .5 >> >> /XObject << /F 6 0 R");
    for (int i = 0; i < PAREJAS; i++) poner(&t, " /G%d %d 0 R", i, 7 + 2 * i);
    poner(&t, " >> >>");
    pdf_objeto(&p, "%s", t.b);
    free(t.b);
    t = (texto){0};
    menudos(&t, 20000, 1);
    pdf_flujo(&p, t.b, strlen(t.b), "/Type /XObject /Subtype /Form /BBox [0 0 1000 1000]");
    free(t.b);
    for (int i = 0; i < PAREJAS; i++) {
        t = (texto){0};
        for (int k = 0; k < 12; k++) poner(&t, "0 .%d .5 rg %d %d 60 40 re f\n", k % 10, (i * 50 + k * 70) % 900, k * 80);
        poner(&t, "/N gs /H Do");
        pdf_flujo(&p, t.b, strlen(t.b), "/Type /XObject /Subtype /Form /BBox [0 0 1000 1000] /Resources << /ExtGState << /N << /ca 1 /CA 1 /BM /Normal >> >> "
                  "/XObject << /H %d 0 R >> >>", 8 + 2 * i);
        free(t.b);
        t = (texto){0};
        menudos(&t, 1900, 100u + (uint32_t)i);
        poner(&t, "/M gs .9 .6 .3 rg %d 200 500 300 re f", i * 20 % 500);
        pdf_flujo(&p, t.b, strlen(t.b), "/Type /XObject /Subtype /Form /BBox [0 0 1000 1000] /Group << /S /Transparency /I true >> "
                  "/Resources << /ExtGState << /M << /BM /Multiply >> >> >>");
        free(t.b);
    }
    pdf_acabar(&p);
    static const int hilos[] = {1, 1, 8, 8, 2, 4};
    for (int v = 0; v < 2; v++) { /* el segundo documento empieza con ocho hilos */
        bp_doc *d = pdf_abrir(&p);
        for (int j = v ? 2 : 0; j < 6; j++) {
            uint8_t *b = v || j ? otro : primero;
            dibujar(d, 0, LADO, LADO, hilos[j], b);
            int mal = 0;
            for (size_t i = 0; b == otro && i < bytes; i += 4) mal += memcmp(primero + i, otro + i, 4) != 0;
            COMPROBAR(mal == 0, "%s, documento %d, dibujo %d con %d hilos: %d píxeles distintos", opaco ? "opaco" : "con alfa", v + 1, j + 1, hilos[j], mal);
        }
        bp_close(d);
    }
    pdf_liberar(&p);
    free(primero);
    free(otro);
}

/* Un formulario con COLORES copias de otro, cada una de su color, dentro de n distintos: cada uno apunta todas. Los que caben en el máximo de la
 * página salen de color; los demás, sin heredar, en negro. Devuelve cuántos salen de color, y deja en b el dibujo con un hilo. */
static int apuntadas(int n, uint8_t *b, uint8_t *otro) {
    enum { LADO = 800, COLORES = 2500, CELDA = 40 };
    pdf p = {0};
    texto t = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources 5 0 R >>", LADO, LADO);
    for (int i = 0; i < n; i++) poner(&t, "q 1 0 0 1 760 760 cm /N%d Do Q\n", i); /* al repetirse, cada uno va por textura */
    for (int i = 0; i < n; i++) poner(&t, "q 1 0 0 1 %d %d cm /N%d Do Q\n", i % 20 * CELDA, i / 20 * CELDA, i);
    pdf_contenido(&p, t.b);
    free(t.b);
    t = (texto){0};
    poner(&t, "<< /XObject << /A 6 0 R /B 7 0 R");
    for (int i = 0; i < n; i++) poner(&t, " /N%d %d 0 R", i, 8 + i);
    poner(&t, " >> >>");
    pdf_objeto(&p, "%s", t.b);
    free(t.b);
    t = (texto){0};
    for (int i = 0; i < COLORES; i++) poner(&t, "q .%02d .%02d .9 rg 1 0 0 1 %d %d cm /B Do Q\n", 20 + i % 50, 20 + i / 50, i % 20 * 2, i / 20 % 20 * 2);
    pdf_flujo(&p, t.b, strlen(t.b), "/Type /XObject /Subtype /Form /BBox [0 0 40 40] /Resources 5 0 R");
    free(t.b);
    pdf_flujo(&p, "0 0 2 2 re f", 12, "/Type /XObject /Subtype /Form /BBox [0 0 2 2]");
    for (int i = 0; i < n; i++) pdf_flujo(&p, "/A Do", 5, "/Type /XObject /Subtype /Form /BBox [0 0 40 40] /Resources 5 0 R");
    pdf_acabar(&p);
    int de_color = 0, mezclas = 0;
    static const int hilos[] = {1, 1, 8, 8, 1, 4};
    for (int v = 0; v < 2; v++) { /* el segundo documento empieza con ocho hilos */
        bp_doc *d = pdf_abrir(&p);
        for (int j = v ? 2 : 0; j < 6; j++) {
            uint8_t *x = v || j ? otro : b;
            dibujar(d, 0, LADO, LADO, hilos[j], x);
            if (x == otro) COMPROBAR(memcmp(b, otro, (size_t)LADO * LADO * 4) == 0, "%d iguales por dentro, documento %d, dibujo %d con %d hilos: distinto", n, v + 1, j + 1, hilos[j]);
        }
        bp_close(d);
    }
    for (int i = 0; i < n; i++) {
        const uint8_t *q = b + 4 * ((size_t)(LADO - 1 - (i / 20 * CELDA + CELDA / 2)) * LADO + (size_t)(i % 20 * CELDA + CELDA / 2));
        if (q[2] > 200) {
            mezclas += de_color != i;
            de_color++;
        } else {
            COMPROBAR(q[0] == 0 && q[1] == 0 && q[2] == 0, "el %d de %d ni hereda ni sale negro: (%d, %d, %d)", i, n, q[0], q[1], q[2]);
        }
    }
    COMPROBAR(mezclas == 0, "de %d, alguno hereda detrás de otro que ya no", n);
    pdf_liberar(&p);
    return de_color;
}

/* Justo por debajo del máximo y justo por encima. */
static void maximo_apuntadas(void) {
    const size_t bytes = 800u * 800u * 4u;
    uint8_t *b = (uint8_t *)malloc(bytes), *otro = (uint8_t *)malloc(bytes);
    if (!b || !otro) exit(2);
    const int caben = apuntadas(240, b, otro);
    COMPROBAR(caben > 150 && caben < 240, "de 240 iguales por dentro salen de color %d", caben);
    if (caben > 0 && caben < 240) {
        const int justos = apuntadas(caben, b, otro), uno_mas = apuntadas(caben + 1, b, otro);
        COMPROBAR(justos == caben && uno_mas == caben, "caben %d: con esos salen %d, y con uno más %d", caben, justos, uno_mas);
    }
    free(b);
    free(otro);
}

int main(void) {
    static uint8_t uno[W * H * 4], varios[W * H * 4];
    pdf p = {0};
    texto t = {0};
    pdf_arbol(&p, PAGINAS, 3, 2);
    for (int i = 0; i < PAGINAS; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources %d 0 R >>", ANCHO, ALTO, 4 + 2 * i, 3 + 2 * PAGINAS);
        t = (texto){0};
        poner(&t, "1 0 0 rg\n");
        for (int k = 0; k < (i == 2 ? 6 : FORMAS); k++) {
            if (i == 0) poner(&t, "/F%d Do\n", k);                               /* todos distintos, del tamaño de la página */
            else if (i == 1) poner(&t, "q 1 0 0 1 %d %d cm /G Do Q\n", 5 * k, 4 * k); /* el mismo, mucho mayor que ella */
            else poner(&t, "q 1 0 0 1 %d 0 cm /A Do Q\n", 60 * k);              /* uno que se llama a sí mismo, bajo un recorte */
        }
        pdf_contenido(&p, t.b);
        free(t.b);
    }
    t = (texto){0};
    poner(&t, "<< /XObject << /G %d 0 R /A %d 0 R", 4 + 2 * PAGINAS + FORMAS, 5 + 2 * PAGINAS + FORMAS);
    for (int k = 0; k < FORMAS; k++) poner(&t, " /F%d %d 0 R", k, 4 + 2 * PAGINAS + k);
    poner(&t, " >> >>");
    pdf_objeto(&p, "%s", t.b);
    free(t.b);
    for (int k = 0; k < FORMAS; k++) {
        t = (texto){0};
        poner(&t, "20 %d 560 4 re f", 5 + 5 * k);
        pdf_flujo(&p, t.b, strlen(t.b), "/Type /XObject /Subtype /Form /BBox [0 0 %d %d]", ANCHO, ALTO);
        free(t.b);
    }
    static const char g[] = "10 10 30 30 re f", a[] = "10 10 30 30 re f q 0 0 400 300 re 0 0 300 400 re W n .9 0 0 .9 9 30 cm /A Do Q";
    pdf_flujo(&p, g, sizeof(g) - 1, "/Type /XObject /Subtype /Form /BBox [-99999 -99999 99999 99999] /Group << /S /Transparency /I true >>");
    pdf_flujo(&p, a, sizeof(a) - 1, "/Type /XObject /Subtype /Form /BBox [-99999 -99999 99999 99999] /Resources %d 0 R", 3 + 2 * PAGINAS);
    pdf_acabar(&p);
    static const int hilos[] = {1, 2, 4, 8};
    for (int k = 0; k < PAGINAS; k++) {
        bp_doc *d = pdf_abrir(&p);
        for (int j = 0; j < 4; j++) {
            uint8_t *b = j ? varios : uno;
            dibujar(d, k, W, H, hilos[j], b);
            int mal = 0;
            for (int i = 0; j && i < W * H; i++) mal += memcmp(uno + 4 * i, varios + 4 * i, 4) != 0;
            COMPROBAR(mal == 0, "página %d: con %d hilos, %d píxeles distintos", k + 1, hilos[j], mal);
            for (int f = 0; k == 0 && f < FORMAS; f++) {
                const uint8_t *q = b + 4 * ((size_t)(H - 1 - (5 + 5 * f + 2) * H / ALTO) * W + W / 2);
                COMPROBAR(q[0] > 250 && q[1] < 5 && q[2] < 5, "con %d hilos, el formulario %d no sale rojo: (%d, %d, %d)", hilos[j], f, q[0], q[1], q[2]);
            }
        }
        bp_close(d);
    }
    pdf_liberar(&p);
    rellenos_y_grupos(true);
    rellenos_y_grupos(false);
    maximo_apuntadas();
    return resultado("color_heredado");
}
