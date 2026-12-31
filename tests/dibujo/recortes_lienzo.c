/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los recortes rectangulares en el lienzo diferido (Kripta Studios; src/dibujo/kripta_lienzo_recortes.inc, ISO 32000-1, 8.5.4).
 * Páginas al azar con recortes anidados, en el mismo nivel de q o en otro, con lados en cualquier sitio del píxel, sobre el borde
 * de la página o fuera de ella; dentro, rellenos, rectángulos, polígonos de un píxel, trazos, texto y formularios, y de vez en
 * cuando algo que obliga a hacer las máscaras a medias (un recorte con una curva, una imagen girada). También imágenes de varias
 * clases, y trazos con curvas, guiones, uniones y remates, que van a la lista del lienzo. Con 1 hilo no hay lienzo diferido
 * y cada recorte tiene su máscara: con más tiene que salir lo mismo, byte a byte. Las FIJAS son casos que salieron mal.
 * Una de cada ocho páginas tiene un modo de fusión en sus /Resources, y una de cada cinco, una anotación.
 * En las de CURVAS, además, muchos recortes no son un rectángulo recto, y el lienzo espera a que se quiten: con curvas, girados, con
 * un agujero, sin área o de la página entera. */
#include <time.h>
#include "prueba.h"

/* Con uno, lo liberado se queda en cuarentena o cada byte lleva los suyos, y el pico no dice nada. */
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define CON_ANALIZADOR 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#define CON_ANALIZADOR 1
#endif
#endif
#ifndef CON_ANALIZADOR
#define CON_ANALIZADOR 0
#endif

#if defined(__unix__) || defined(__APPLE__)
#include <sys/resource.h>
#endif

enum { AZAR = 60, CURVAS = 40, FIJAS = 20, PAGINAS = AZAR + CURVAS + FIJAS, ANCHO = 700, ALTO = 640, PASOS = 70, GRANDE = 3 };

static uint32_t semilla = 20261225u;
static uint32_t azar(uint32_t n) {
    semilla = semilla * 1664525u + 1013904223u;
    return (semilla >> 8) % n;
}
/* Una coordenada de [a, b), entera, a medias o cualquiera. */
static double sitio(double a, double b) {
    const double x = a + (b - a) * azar(100000) / 100000.0;
    switch (azar(4)) {
    case 0: return (double)(int)x;
    case 1: return (double)(int)x + 0.5;
    default: return x;
    }
}

static void color(texto *t) {
    static const char *const v[] = {"0", ".5", "1", ".25", ".8"};
    poner(t, "%s %s %s rg %s %s %s RG\n", v[azar(5)], v[azar(5)], v[azar(5)], v[azar(5)], v[azar(5)], v[azar(5)]);
}

static void rect(texto *t, bool como_trayecto) {
    double x = sitio(-40, ANCHO), y = sitio(-40, ALTO), w = sitio(1, 500), h = sitio(1, 450);
    if (azar(5) == 0) { x = 0; y = 0; w = ANCHO; h = ALTO; } /* la página entera, o casi */
    if (azar(12) == 0) { x = 0; y = 0; w = ANCHO - 0.3; h = ALTO - 0.6; }
    if (azar(25) == 0) x = ANCHO + 50; /* fuera */
    if (como_trayecto) poner(t, "%.3f %.3f m %.3f %.3f l %.3f %.3f l %.3f %.3f l h\n", x, y, x + w, y, x + w, y + h, x, y + h);
    else poner(t, "%.3f %.3f %.3f %.3f re\n", x, y, w, h);
}

static bool con_curvas;

/* Un trayecto que no es un rectángulo recto, para recortar. */
static void curvo(texto *t) {
    const double x = sitio(-40, ANCHO), y = sitio(-40, ALTO), a = sitio(5, 300), b = sitio(5, 250);
    switch (azar(8)) {
    case 0: case 1: /* un óvalo */
        poner(t, "%.3f %.3f m %.3f %.3f %.3f %.3f %.3f %.3f c %.3f %.3f %.3f %.3f %.3f %.3f c h\n", x - a, y, x - a, y - b, x + a, y - b, x + a, y,
              x + a, y + b, x - a, y + b, x - a, y);
        break;
    case 2: poner(t, "%.3f %.3f m %.3f %.3f l %.3f %.3f l %.3f %.3f l h\n", x, y, x + a, y + 0.2 * b, x + 0.8 * a, y + b, x - 0.2 * a, y + 0.8 * b); break;
    case 3: poner(t, "%.3f %.3f m %.3f %.3f l %.3f %.3f l h\n", x, y, x + a, y + 10, x + 0.3 * a, y + b); break;
    case 4: rect(t, false); rect(t, azar(2) == 0); break; /* dos: con W*, un agujero */
    case 5: poner(t, azar(2) ? "%.3f %.3f m %.3f %.3f l\n" : "%.3f %.3f m %.3f %.3f l h\n", x, y, x + a, azar(2) ? y : y + b); break; /* sin área */
    case 6: poner(t, "0 0 m %d 0 l %d %d l %d %d l 0 %d l h\n", ANCHO, ANCHO, ALTO, ANCHO / 2, ALTO + 40, ALTO); break; /* todo, o casi */
    default: poner(t, "%.3f %.3f m %.3f %.3f l %.3f %.3f l %.3f %.3f l %.3f %.3f l %.3f %.3f l h\n", x, y, x + a, y, x + a, y + 0.5 * b, x + 0.5 * a, y + 0.5 * b,
                   x + 0.5 * a, y + b, x, y + b); break; /* una ele */
    }
}

static void recorte(texto *t) {
    if (con_curvas && azar(2)) curvo(t);
    else rect(t, azar(3) == 0);
    poner(t, azar(2) ? "W n\n" : "W* n\n");
}

/* n triángulos en un solo relleno. */
static void triangulos(texto *t, int n, double x, double y) {
    for (int i = 0; i < n; i++) {
        const double a = x + 6 * (i % 40), b = y + 5 * (i / 40);
        poner(t, "%.2f %.2f m %.2f %.2f l %.2f %.2f l h\n", a, b, a + 4, b, a + 2, b + 4);
    }
    poner(t, "f\n");
}

static void fija(texto *t, int k) {
    switch (k) {
    /* C1 no los quiere y cierra su lote: el rectángulo rojo va con la máscara */
    case 0: poner(t, "q -10 50.3 300 200.4 re W n 0 g 0 100 m .9 100 l .5 110 l f 1 0 0 rg 0 0 400 400 re f Q\n"); break;
    case 1: poner(t, "q 100.3 50.3 300 200.4 re W n 0 g 699.1 100 m 699.9 100 l 699.5 110 l f 1 0 0 rg 0 0 500 400 re f Q\n"); break;
    case 2: case 3:
        poner(t, "q 100.3 50.3 300 200.4 re W n 0 g\n");
        triangulos(t, 1100, k == 2 ? 120 : 420, 100);
        poner(t, "1 0 0 rg 0 0 500 400 re f Q\n");
        break;
    /* más estrecho que un píxel, con el centro dentro */
    case 4: poner(t, "q 10.4 50 .2 100 re W n 0 g 10.05 60.1 m 10.95 60.1 l 10.5 60.9 l h f Q\n"); break;
    /* rectas que se tocan y cruzan el borde: K0 las pinta en una sola serie, también con la de antes, que queda dentro */
    case 7: poner(t, "q 177.4 270 498 443.4 re W n 1.3 w 616 332.467 m 816 332.467 l S 3.3 w 616 335.467 m 816 335.467 l S Q\n"); break;
    case 8:
        poner(t, "q 177.4 270.2 498 243.4 re W n .5 0 0 RG 1.4 w\n");
        for (int i = 0; i < 60; i++) poner(t, "%d %.2f m %d %.2f l S\n", 200 + 9 * i, 300 + 1.3 * i, 500 + 9 * i, 300 + 1.3 * i);
        poner(t, "Q\n");
        break;
    /* un relleno que el recorte tapa: C1 pinta al llegar a él lo que las filas tienen pendiente */
    case 9:
        poner(t, "118.5 27.5 198.648 161.942 re W n 0 0 699.7 639.4 re f .5 .333 .333 rg 0 0 699.7 639.4 re f\n"
                 "664.5 126 m 400 300 l 511 392.674 l f .333 0 .25 rg 11.608 -29.637 395.832 284.01 re f\n");
        break;
    /* un recorte que no corta nada, y varios rectángulos seguidos: K0 los mezcla con su máscara, llena */
    case 18: poner(t, "0 0 700 640 re W n q 10 10 50 50 re W n Q .25 .5 .25 rg 113 581 9 244 re 0 0 699.7 639.4 re f\n"); break;
    /* con la máscara a 255, una cobertura por .7 en el empate: como sin máscara */
    case 19: poner(t, "q 0 0 699.7 639.4 re W* n /A gs 629.019 89.5 361 125 re 1 w S Q\n"); break;
    /* más recortes anidados de los que se apuntan, y una junta */
    case 5: case 6:
        for (int i = 0; i < (k == 5 ? 17 : 16); i++) poner(t, "q 50.3 50.3 600 500 re W n\n");
        poner(t, "0 g 200 200 m 300 230 l 280 300 l 180 270 l f 1 0 0 rg 300 230 m 400 260 l 380 330 l 280 300 l f\n");
        for (int i = 0; i < (k == 5 ? 17 : 16); i++) poner(t, "Q\n");
        break;
    /* lo que se pinta en sus filas sin pasar por la lista: imágenes giradas que comparten lados con el recorte, y tras un formulario,
     * un relleno con un recorte que no corta nada */
    case 10: poner(t, "0 0 700 640 re W n q 386.19 12 -9 32.48 609.20 45.50 cm /M Do Q\n"); break;
    case 11: poner(t, "0 0 699.7 639.4 re W n q 371.50 12 -9 104.04 469.50 -17.50 cm /J Do Q\n"); break;
    /* lo pintado a mano, encima de un mosaico opaco que tapa la página, y debajo de un fondo que no llega al borde */
    case 13: poner(t, "/Pattern cs /O scn 0 0 700 640 re f /S sh\n"); break;
    case 14: poner(t, "/S sh .9 1 .9 rg 0 0 699.7 640 re f\n"); break;
    /* de un píxel: dentro, en el borde y fuera del recorte; y uno con más de 1000 trozos, que la lista no guarda */
    /* un relleno que el recorte tapa, un recorte que obliga a hacer las máscaras, y texto: K0 cuenta los rellenos de su lote */
    case 17:
        poner(t, "411.681 605.286 151 301.736 re W* n 335 307.834 179.5 235.284 re f 0 0 m 700 0 l 700 640 l 350 680 l 0 640 l h W n\n"
                 "0 0 700 640 re f BT 2 Tr /T 22 Tf 516 295.776 Td (Recorte 614) Tj 9 -20 Td (de prueba) Tj ET\n");
        break;
    case 15:
        poner(t, "/A gs q 50.4 60.6 400.2 300 re W* n .5 g 40 40 300 300 re f 0 g\n");
        for (int i = 0; i < 40; i++) poner(t, "%.2f %.2f .9 %.2f re f*\n", 46 + 0.31 * i, 58.2 + 0.17 * i, 0.03 * i);
        poner(t, "Q 1 0 0 rg 60 60 300 5 re f*\n");
        triangulos(t, 1200, 45, 50);
        poner(t, "0 0 1 rg 70 58 9 90 re f* 100.2 70.3 .5 .5 re f*\n");
        break;
    /* puntos de menos de un píxel que se pisan: se compone su unión, no uno sobre otro */
    case 16: poner(t, "1 J .6 w 100 100 m 100 100 l S 100.3 100.2 m 100.3 100.2 l S .5 w 1 0 0 RG 200 100 m 200 100 l s 200.3 100.2 m 200.3 100.2 l s\n"); break;
    case 12:
        poner(t, "131 598.5 327.77 303.819 re 492.947 248 m 123 127 l 426.223 154.061 l f 0 0 700 640 re W* n\n"
                 "q .44 0 0 .44 466.7 527.08 cm /W Do Q 0 0 699.7 639.4 re f\n");
        break;
    }
}

/* Una de las imágenes, ampliada o casi a su tamaño, a veces del revés o girada. */
static void imagen(texto *t) {
    const double x = sitio(-60, ANCHO), y = sitio(-60, ALTO), w = azar(6) ? sitio(20, 500) : sitio(2, 40), h = azar(6) ? sitio(20, 400) : sitio(2, 40);
    const char *n = &"I\0J\0K\0L\0M\0N"[2 * azar(6)];
    switch (azar(12)) {
    case 0: poner(t, "q %.2f 0 0 %.2f %.2f %.2f cm /%s Do Q\n", -w, h, x + w, y, n); break;
    case 1: poner(t, "q 0 %.2f %.2f 0 %.2f %.2f cm /%s Do Q\n", w, h, x, y, n); break;
    case 2: poner(t, "q %.2f 12 -9 %.2f %.2f %.2f cm /%s Do Q\n", w, h, x, y, n); break;
    case 3: poner(t, "q %.2f 0 0 %.2f %.2f %.2f cm BI /W 2 /H 2 /BPC 8 /CS /G ID \x10\xE0\x90\x50 EI Q\n", w, h, x, y); break;
    default: poner(t, "q %.2f 0 0 %.2f %.2f %.2f cm /%s Do Q\n", w, azar(2) ? h : -h, x, azar(2) ? y : y + h, n); break;
    }
}

static void trazo(texto *t) {
    poner(t, "q %.2f w %d J %d j %d M ", azar(3) ? sitio(1, 14) : sitio(0, 2), (int)azar(3), (int)azar(3), 2 + (int)azar(10));
    if (azar(3) == 0) poner(t, "[%d %d] %d d ", 1 + (int)azar(20), (int)azar(15), (int)azar(9));
    for (int i = 0, n = 1 + (int)azar(3); i < n; i++) {
        const double x = sitio(-30, ANCHO), y = sitio(-30, ALTO);
        switch (azar(5)) {
        case 0: poner(t, "%.2f %.2f m %.2f %.2f %.2f %.2f %.2f %.2f c ", x, y, sitio(0, ANCHO), sitio(0, ALTO), sitio(0, ANCHO), sitio(0, ALTO), sitio(0, ANCHO), sitio(0, ALTO)); break;
        case 1: poner(t, "%.2f %.2f m %.2f %.2f l %.2f %.2f l h ", x, y, sitio(0, ANCHO), sitio(0, ALTO), sitio(0, ANCHO), sitio(0, ALTO)); break;
        case 2: poner(t, "%.2f %.2f m %.2f %.2f l %.2f %.2f l %.2f %.2f l ", x, y, sitio(0, ANCHO), y, sitio(0, ANCHO), sitio(0, ALTO), x + 5, y + 5); break;
        case 3: poner(t, "%.2f %.2f %.2f %.2f re ", x, y, sitio(1, 300), sitio(1, 300)); break;
        default: poner(t, "%.2f %.2f m %.2f %.2f l ", x, y, azar(2) ? x : sitio(0, ANCHO), sitio(0, ALTO)); break;
        }
    }
    poner(t, "%s Q\n", azar(3) ? "S" : &"s\0\0B\0\0B*\0b\0\0b*"[3 * azar(5)]);
}

/* Uno de los formularios: grupo, grupo knockout, con imagen y recorte curvo, y con más de 64 KiB de contenido. */
static void formulario(texto *t) {
    const double x = sitio(-60, ANCHO), y = sitio(-60, ALTO), e = azar(4) ? sitio(5, 60) / 100 : 1.0;
    const char *n = &"P\0U\0V\0W\0F"[2 * azar(5)];
    poner(t, "q %s", azar(3) ? "" : azar(2) ? "/A gs " : "/B gs ");
    if (azar(6) == 0) poner(t, "%.3f %.3f %.3f %.3f %.2f %.2f cm ", e, 0.1 * e, -0.1 * e, e, x, y);
    else if (e < 1.0) poner(t, "%.3f 0 0 %.3f %.2f %.2f cm ", e, azar(2) ? e : -e, x, y);
    poner(t, "/%s Do Q\n", n);
}

static void pintar(texto *t) {
    const double x = sitio(0, ANCHO), y = sitio(0, ALTO);
    switch (azar(20)) {
    case 13: case 14: imagen(t); break;
    case 18: case 19: formulario(t); break;
    case 15: case 16: trazo(t); break;
    case 0: case 1: rect(t, false); poner(t, "f\n"); break;
    case 11: /* pegado al borde de la página, por dentro o por fuera */
        if (azar(2)) poner(t, "%.2f %.2f m %.2f %.2f l %.2f %.2f l f\n", azar(2) ? 0.1 : 699.1, y, azar(2) ? 0.9 : 699.8, y + 1, azar(2) ? 0.5 : 699.5, y + 12);
        else triangulos(t, 1000 + (int)azar(100), x, y);
        break;
    case 12: /* dos cuadriláteros oblicuos con un lado común */
        poner(t, "%.2f %.2f m %.2f %.2f l %.2f %.2f l %.2f %.2f l f ", x, y, x + 100, y + 30, x + 80, y + 100, x - 20, y + 70);
        color(t);
        poner(t, "%.2f %.2f m %.2f %.2f l %.2f %.2f l %.2f %.2f l f\n", x + 100, y + 30, x + 200, y + 60, x + 180, y + 130, x + 80, y + 100);
        break;
    case 2: rect(t, false); rect(t, false); poner(t, "f\n"); break;
    case 3: poner(t, "%.3f %.3f m %.3f %.3f l %.3f %.3f l f\n", x, y, sitio(0, ANCHO), sitio(0, ALTO), sitio(0, ANCHO), sitio(0, ALTO)); break;
    case 4: /* de un píxel, en un polígono o en un rectángulo como las esquinas de una tabla de Word */
        if (azar(2)) poner(t, "%.3f %.3f m %.3f %.3f l %.3f %.3f l h f\n", x, y, x + 0.9, y + 0.1, x + 0.4, y + 0.8 + azar(2));
        else for (int i = 0; i < 6; i++) poner(t, "%.3f %.3f %.2f %.2f re f*\n", x + 40 * i, y + 0.3 * i, sitio(0, 1.3), sitio(0, 1.3));
        break;
    case 5: rect(t, false); poner(t, "%d w S\n", (int)azar(4)); break;
    case 6: for (int i = 0; i < 4; i++) poner(t, "%.2f w %.3f %.3f m %.3f %.3f l S\n", 0.3 + azar(5), x, y + 3 * i, x + 200, y + 3 * i); break;
    case 7: poner(t, "%.2f w %.3f %.3f m %.3f %.3f l %.3f %.3f l S\n", 0.5 + azar(4), x, y, sitio(0, ANCHO), y, sitio(0, ANCHO), sitio(0, ALTO)); break;
    case 8: case 9: case 10:
        if (azar(4) == 0) poner(t, "%d w ", 1 + (int)azar(6));
        poner(t, "BT %d Tr /T %d Tf %.3f %.3f Td (Recorte %d) Tj 9 -20 Td (de prueba) Tj ET\n", azar(5) == 0 ? 1 + (int)azar(2) : 0, 8 + (int)azar(60), x - 60, y, (int)azar(1000));
        break;
    case 17: poner(t, "/Pattern cs /%c scn ", "QRO"[azar(3)]); rect(t, false); poner(t, "f 0 g\n"); break;
    default: poner(t, "%.3f %.3f %.3f %.3f re f*\n", x, y, sitio(0, 3), sitio(0, 300)); break;
    }
}

static void pagina(texto *t, int raras) {
    int nivel = 0;
    if (azar(2)) poner(t, "1 0 0 -1 0 %d cm\n", ALTO); /* el eje y al revés, como lo escriben muchos programas */
    for (int k = 0; k < PASOS; k++) {
        switch (azar(9)) {
        case 0: case 1:
            while (nivel > (int)azar(5)) { poner(t, "Q\n"); nivel--; }
            poner(t, "q\n");
            nivel++;
            if (azar(3)) recorte(t);
            break;
        case 2: if (nivel > 0) { poner(t, "Q\n"); nivel--; } break;
        case 3: if (nivel > 0) recorte(t); break;
        case 4: color(t); break;
        case 5: if (azar(4) == 0) poner(t, azar(3) ? "/A gs\n" : "/B gs\n"); break;
        default: pintar(t); break;
        }
        if (raras && azar(40) == 0) {
            switch (azar(5)) {
            case 0: poner(t, "q %.2f %.2f m 600 100 650 500 300 600 c h W n\n", sitio(0, 300), sitio(0, 300)); nivel++; break;
            case 1: poner(t, "q %.2f 0 0 %.2f %.2f %.2f cm /I Do Q\n", sitio(20, 400), sitio(20, 400), sitio(0, 300), sitio(0, 300)); break;
            case 2: poner(t, "/F Do\n"); break;
            case 3: poner(t, "q %.2f %.2f %.2f %.2f re W n /S sh Q\n", sitio(-20, 500), sitio(-20, 500), sitio(5, 300), sitio(5, 300)); break;
            default: rect(t, false); poner(t, "W f\n"); break;
            }
        }
    }
    while (nivel-- > 0 && (!con_curvas || azar(6))) poner(t, "Q\n");
}

/* Los trazos de muchos rectángulos que no caben en la lista, detrás de un grupo que casi la llena: se vacía, y se pintan con la
 * máscara que se acaba de hacer. */
static void sin_sitio(void) {
    enum { L = 4096, A = 4095 };
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /ExtGState << /A << /ca .5 >> >> "
                   "/XObject << /G 5 0 R >> >> >>", L, A);
    texto t = {0};
    poner(&t, "q /A gs /G Do Q q 1000.4 1000.4 500.2 500.2 re W n 0 G 2 w\n");
    for (int i = 0; i < 9000; i++) poner(&t, "%d %d 5 5 re\n", 900 + 8 * (i % 95), 900 + 8 * (i / 95));
    poner(&t, "S Q\n");
    pdf_contenido(&p, t.b);
    free(t.b);
    const char *g = "0 .5 1 rg 10 10 4000 4000 re f";
    pdf_flujo(&p, g, strlen(g), "/Type /XObject /Subtype /Form /BBox [0 0 4096 4095] /Group << /S /Transparency >>");
    pdf_acabar(&p);
    uint8_t *v[2] = {malloc((size_t)L * A * 4), malloc((size_t)L * A * 4)};
    for (int k = 0; k < 2 && v[0] && v[1]; k++) {
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, 0, L, A, k ? 4 : 1, v[k]);
        bp_close(d);
    }
    COMPROBAR(v[0] && v[1] && memcmp(v[0], v[1], (size_t)L * A * 4) == 0, "trazos que no caben en la lista: distintos con 4 hilos");
    free(v[0]);
    free(v[1]);
    pdf_liberar(&p);
}

#if (defined(__unix__) || defined(__APPLE__)) && !defined(__SANITIZE_ADDRESS__)
static double pico_mb(void) {
    struct rusage r;
    getrusage(RUSAGE_SELF, &r);
#if defined(__APPLE__)
    return (double)r.ru_maxrss / 1048576.0;
#else
    return (double)r.ru_maxrss / 1024.0;
#endif
}
#else
static double pico_mb(void) { return 0.0; }
#endif

/* Miles de imágenes pequeñas en CalGray, cada una con sus tablas: lo que se guarda para pintarlo por franjas tiene un tope. La
 * primera, que el pico es del proceso. */
static void memoria(void) {
    enum { VECES = 9000 };
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /XObject << /I 5 0 R >> >> >>", ANCHO, ALTO);
    texto t = {0};
    for (int i = 0; i < VECES; i++) poner(&t, "q 60 0 0 60 %d %d cm /I Do Q\n", 7 * (i % 90), 5 * (i / 90));
    pdf_contenido(&p, t.b);
    free(t.b);
    static char gris[65 * 64];
    for (size_t i = 0; i < sizeof(gris); i++) gris[i] = (char)(i * 7);
    pdf_flujo(&p, gris, sizeof(gris), "/Type /XObject /Subtype /Image /Width 65 /Height 64 /BitsPerComponent 8 /ColorSpace [/CalGray << /WhitePoint [1 1 1] /Gamma 1.8 >>]");
    pdf_acabar(&p);
    static uint8_t px[ANCHO * ALTO * 4];
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, ANCHO, ALTO, 4, px);
    bp_close(d);
    pdf_liberar(&p);
    COMPROBAR(CON_ANALIZADOR || pico_mb() < 450.0, "%d imágenes pequeñas ocupan %.0f MB", VECES, pico_mb());
}

/* Un formulario con miles de rellenos, usado muchas veces en una página con fusión: su lista también cuenta en ese tope. */
static void memoria_listas(void) {
    enum { VECES = 200, RELLENOS = 20000 };
    const double antes = pico_mb();
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /XObject << /F 5 0 R >> "
                   "/ExtGState << /A << /ca .5 >> /M << /BM /Multiply >> >> >> >>", ANCHO, ALTO);
    texto t = {0};
    for (int i = 0; i < VECES; i++) poner(&t, "q /%s gs 1.2 0 0 1 -50 %.1f cm /F Do Q\n", i % 2 ? "M" : "A", 3.1 * i);
    pdf_contenido(&p, t.b);
    free(t.b);
    texto f = {0};
    for (int i = 0; i < RELLENOS; i++) poner(&f, "%d .%d 7 .2 re f\n", i * 7 % (ANCHO - 9), 3 + i % 3);
    pdf_flujo(&p, f.b, f.n, "/Type /XObject /Subtype /Form /BBox [0 0 %d 2] /Group << /S /Transparency >> /Resources << >>", ANCHO);
    free(f.b);
    pdf_acabar(&p);
    static uint8_t px[2][ANCHO * ALTO * 4];
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, ANCHO, ALTO, 4, px[1]);
    const double sube = pico_mb() - antes;
    dibujar(d, 0, ANCHO, ALTO, 1, px[0]);
    bp_close(d);
    pdf_liberar(&p);
    COMPROBAR(CON_ANALIZADOR || sube < 450.0, "%d formularios de %d rellenos ocupan %.0f MB más", VECES, RELLENOS, sube);
    COMPROBAR(memcmp(px[0], px[1], sizeof(px[0])) == 0, "%d formularios de %d rellenos: distinto con 4 hilos", VECES, RELLENOS);
}

static void formularios(pdf *p, int extra) {
    char dic[4][240];
    static const char *const grupo[4] = {"/Group << /S /Transparency >>", "/Group << /S /Transparency /K true /I true >>", "",
                                         "/Group << /S /Transparency >>"};
    static const char *const dentro[4] = {
        "0 0 1 rg 20 20 300 200 re f 1 1 0 rg 100 100 m 400 120 l 250 380 l f BT /T 40 Tf 60 260 Td (Grupo) Tj ET",
        "/A gs 1 0 0 rg 10 10 300 300 re f 0 1 0 rg 150 150 300 200 re f 3 w 0 0 m 500 400 l S",
        "q 250 200 m 450 200 450 390 250 390 c 50 390 50 200 250 200 c W n 480 0 0 380 10 10 cm /M Do Q 5 w 20 20 m 480 380 l S",
        "q 30.3 40.7 300.2 250.6 re W n .2 .5 0 rg 0 0 700 640 re f 1 0 0 rg 100 20 m 500 30 l 300 400 l f 0 g 10 90 330 9 re f Q\n"
        "q 330.5 40.7 300.2 250.6 re W n .2 .5 1 rg 300 0 m 700 0 l 600 640 l f Q\n"};
    for (int k = 0; k < 4; k++) {
        snprintf(dic[k], sizeof(dic[k]), "/Type /XObject /Subtype /Form /BBox [0 0 %s] %s /Resources << /Font << /T %d 0 R >> /ExtGState << /A << /ca .5 >> >> "
                 "/XObject << /M %d 0 R >> >>", k == 3 ? "700 640" : "500.5 400.2", grupo[k], extra, extra + 6);
        texto t = {0};
        poner(&t, "%s\n", dentro[k]);
        for (int i = 0; k == 3 && i < 1100; i++) poner(&t, "%% relleno: con 64 KiB, un formulario se pinta como una página\n");
        pdf_flujo(p, t.b, strlen(t.b), "%s", dic[k]);
        free(t.b);
    }
}

/* Una página con /F, un formulario con tantas líneas de comentario delante (con más de 64 KiB se pinta como una página, en su sitio o en un
 * lienzo propio), /G, uno estrecho, y /H, uno ancho. Con 4 hilos sale lo mismo que con uno. */
static void con_formulario(int lineas, const char *pagina, const char *caja, const char *dentro, int escala, const char *que) {
    static const char fusion[] = "/Resources << /ExtGState << /M << /BM /Multiply >> >> >>";
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /ExtGState << /A << /ca .5 /CA .5 >> "
                   "/B << /SMask << /Type /Mask /S /Luminosity /BC [.3] /G 5 0 R >> >> %s >> "
                   "/Font << /T 6 0 R >> /XObject << /F 5 0 R /G 7 0 R /H 8 0 R /I 9 0 R >> >> >>", ANCHO, ALTO, strstr(dentro, "/M gs") ? "/M << /BM /Multiply >>" : "");
    pdf_contenido(&p, pagina);
    char dic[200];
    snprintf(dic, sizeof(dic), "/Type /XObject /Subtype /Form /BBox %s %s", caja, strstr(dentro, "/M gs") ? fusion : "");
    texto t = {0};
    for (int i = 0; i < lineas; i++) poner(&t, "%% relleno: con 64 KiB, un formulario se pinta como una página\n");
    poner(&t, "%s", dentro);
    pdf_flujo(&p, t.b, strlen(t.b), "%s", dic);
    free(t.b);
    pdf_objeto(&p, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
    for (int k = 0; k < 2; k++) { /* /G y /H: uno estrecho y otro ancho, con dos rectángulos y un recorte que no los corta */
        t = (texto){0};
        poner(&t, "0 0 %d 600 re W n %s rg 5 5 %d 590 re 30 30 20 20 re f", k ? 600 : 80, k ? "0 .5 0" : "1 0 0", k ? 590 : 70);
        pdf_flujo(&p, t.b, strlen(t.b), "/Type /XObject /Subtype /Form /BBox [0 0 %d 600]", k ? 600 : 80);
        free(t.b);
    }
    static const char finos[] = "4.011 w 375.724 572.954 m 575.724 572.954 l S 375.724 575.954 m 575.724 575.954 l S"; /* /I */
    pdf_flujo(&p, finos, strlen(finos), "/Type /XObject /Subtype /Form /BBox [-3.3 2.4 699.6 640.7] /Group << /S /Transparency /I true >>");
    pdf_acabar(&p);
    const size_t n = (size_t)ANCHO * escala * ALTO * escala * 4;
    uint8_t *v[2] = {malloc(n), malloc(n)};
    for (int k = 0; k < 2 && v[0] && v[1]; k++) {
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, 0, ANCHO * escala, ALTO * escala, k ? 4 : 1, v[k]);
        bp_close(d);
    }
    COMPROBAR(v[0] && v[1] && memcmp(v[0], v[1], n) == 0, "%s: distinto con 4 hilos", que);
    free(v[0]);
    free(v[1]);
    pdf_liberar(&p);
}

/* Con más de 64 KiB: se pinta como una página, en su sitio o en un lienzo propio. */
static void pesado(const char *pagina, const char *caja, const char *dentro, int escala, const char *que) {
    con_formulario(1100, pagina, caja, dentro, escala, que);
}

/* Del tamaño de la página, la segunda vez va por una textura; si tiene bordes de recortes, sin guardarla en 8 bits. El verde cae
 * entre dos valores de 8 bits: por la textura, lo que lo tapa a medias sale con un nivel de diferencia. */
static void a_su_tamano(void) {
    static const char dentro[] = ".2 .7 .3 rg 0 0 700 640 re f q 211 65 m 211 73 205 80 197 80 c 189 80 182 73 182 65 c "
                                 "182 57 189 51 197 51 c 205 51 211 57 211 65 c h W n 1 0 0 rg 0 0 700 640 re f Q";
    con_formulario(0, "q .5 .05 -.05 .5 130.2 21.2 cm /F Do Q /F Do 0 .8 .8 rg -32.5 139.5 302.5 386.7 re f", "[0 0 700 640]", dentro, 1,
                   "un formulario con bordes, del tamaño de la página, por segunda vez");
    con_formulario(0, "q .5 .05 -.05 .5 130.2 21.2 cm /F Do Q q /B gs /F Do Q 0 .8 .8 rg -32.5 139.5 302.5 386.7 re f",
                   "[0 0 700 640] /Group << /S /Transparency /CS /DeviceGray >>", dentro, 1, "y con una máscara suave");
    con_formulario(0, "q 1 0 0 1 5 20 cm /G Do Q q 1 0 0 1 90 20 cm /F Do Q", "[0 0 600 600]",
                   "0 0 600 600 re W n 0 .5 0 rg 5 5 590 590 re 30 30 20 20 re f", 1, "dos formularios de distinto ancho en las mismas filas");
}

/* Máscaras suaves con un grupo knockout dentro de un formulario pequeño, cada una dos veces, y al final otro grupo knockout que solo se
 * dibuja como tal si queda presupuesto. La segunda vez se descarta lo grabado, pero el formulario pequeño ya está en la caché: lo que
 * gastó no se devuelve. Con un hilo el presupuesto se acaba justo antes del último. */
static void lo_guardado_cuenta(int veces, int lado) {
    enum { UNO = 5 }; /* el primer objeto de los que se repiten */
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    texto t = {0}, r = {0};
    for (int i = 0; i < veces; i++) poner(&r, "/G%d %d 0 R ", i, UNO + 5 * i + 3);
    poner(&r, ">> /XObject << /F %d 0 R ", UNO + 5 * veces);
    for (int i = 0; i < veces; i++) poner(&r, "/X%d %d 0 R ", i, UNO + 5 * i + 4);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /ExtGState << %s>> >> >>", ANCHO, ALTO, r.b);
    poner(&t, "1 .9 .8 rg 0 0 700 640 re f\n");
    for (int i = 0; i < 2 * veces; i++) poner(&t, "q /G%d gs /X%d Do Q\n", i % veces, i % veces);
    poner(&t, "/F Do\n");
    pdf_contenido(&p, t.b);
#define FORMULARIO "/Type /XObject /Subtype /Form /BBox [0 0 %d %d] "
#define KNOCKOUT "/Group << /S /Transparency /K true >> /Resources << /ExtGState << /M << /ca .5 >> >> >>"
    char c[200];
    for (int i = 0; i < veces; i++) {
        snprintf(c, sizeof(c), ".9 .%d .4 rg 10 10 200 200 re f /M gs .3 .8 .%d rg 60 60 200 200 re f", i % 9 + 1, i % 9 + 1);
        pdf_flujo(&p, c, strlen(c), FORMULARIO KNOCKOUT, lado, lado);
        snprintf(c, sizeof(c), ".5 .9 .7 rg 0 0 150 300 re f /K Do");
        pdf_flujo(&p, c, strlen(c), FORMULARIO "/Resources << /XObject << /K %d 0 R >> >>", lado, lado, UNO + 5 * i);
        snprintf(c, sizeof(c), "1 g 0 0 700 640 re f q 1 0 0 1 %d 20 cm /A Do Q", 20 + i);
        pdf_flujo(&p, c, strlen(c), FORMULARIO "/Group << /S /Transparency /CS /DeviceGray >> /Resources << /XObject << /A %d 0 R >> >>",
                  ANCHO, ALTO, UNO + 5 * i + 1);
        pdf_objeto(&p, "<< /SMask << /S /Luminosity /G %d 0 R /BC [0] >> >>", UNO + 5 * i + 2);
        snprintf(c, sizeof(c), "q 20.4 20.4 600 580 re W n .2 .4 .%d rg 30.3 30.3 500 500 re f Q", i % 9 + 1);
        pdf_flujo(&p, c, strlen(c), FORMULARIO, ANCHO, ALTO);
    }
    snprintf(c, sizeof(c), "/M gs .5 .5 .9 rg 100 100 500 450 re f .9 .5 .5 rg 200 200 450 400 re f");
    pdf_flujo(&p, c, strlen(c), FORMULARIO KNOCKOUT, ANCHO, ALTO);
#undef FORMULARIO
#undef KNOCKOUT
    pdf_acabar(&p);
    enum { W = 1000, H = 914 };
    uint8_t *v[2] = {malloc((size_t)W * H * 4), malloc((size_t)W * H * 4)};
    for (int k = 0; k < 2 && v[0] && v[1]; k++) {
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, 0, W, H, k ? 4 : 1, v[k]);
        bp_close(d);
    }
    COMPROBAR(v[0] && v[1] && memcmp(v[0], v[1], (size_t)W * H * 4) == 0, "%d máscaras con un formulario de %d en la caché: distinto con 4 hilos",
              veces, lado);
    free(v[0]);
    free(v[1]);
    free(t.b);
    free(r.b);
    pdf_liberar(&p);
}

/* La misma máscara suave tres veces, con dos formularios pequeños que llevan un grupo knockout, y al final quinientos de esos grupos: dónde
 * se acaba el presupuesto dice cuánto se ha gastado antes. La caja de la máscara no es la de la página. */
static void mascara_con_caja(const char *caja, int lado) {
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    texto t = {0};
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /XObject << /Z 5 0 R /X 6 0 R >> /ExtGState << "
                   "/G << /SMask << /S /Luminosity /BC [0] /G 11 0 R >> >> >> >> >>", ANCHO, ALTO);
    poner(&t, "1 .9 .8 rg 0 0 700 640 re f q /G gs /X Do Q q /G gs /X Do Q q /G gs /X Do Q\n");
    for (int i = 0; i < 500; i++) poner(&t, "q 1 0 0 1 %d %d cm /Z Do Q\n", 3 + i * 23 % 560, 3 + i * 61 % 500);
    pdf_contenido(&p, t.b);
#define FORMULARIO "/Type /XObject /Subtype /Form /BBox [0 0 %d %d] "
#define KNOCKOUT "/Group << /S /Transparency /K true >> /Resources << /ExtGState << /M << /ca .5 >> >> >>"
    char c[240];
    snprintf(c, sizeof(c), "/M gs 1 0 0 rg 0 0 90 90 re f 0 .6 1 rg 40 40 90 90 re f");
    pdf_flujo(&p, c, strlen(c), FORMULARIO KNOCKOUT, 130, 130);
    snprintf(c, sizeof(c), "q 20.4 20.4 600 580 re W n .2 .4 .6 rg 30.3 30.3 500 500 re f Q");
    pdf_flujo(&p, c, strlen(c), FORMULARIO, ANCHO, ALTO);
    for (int i = 0; i < 2; i++) {
        const int l = lado + 7 * i;
        snprintf(c, sizeof(c), "/M gs .9 .%d .4 rg 0 0 %d %d re f .3 .8 .%d rg %d %d %d %d re f", i + 1, l * 2 / 3, l * 2 / 3, i + 1, l / 3, l / 3, l, l);
        pdf_flujo(&p, c, strlen(c), FORMULARIO KNOCKOUT, l, l);
        snprintf(c, sizeof(c), ".5 .9 .%d rg 0 0 %d %d re f /K Do", i + 1, l / 2, l);
        pdf_flujo(&p, c, strlen(c), FORMULARIO "/Resources << /XObject << /K %d 0 R >> >>", l, l, 7 + 2 * i);
    }
#undef FORMULARIO
#undef KNOCKOUT
    snprintf(c, sizeof(c), "1 g 0 0 700 640 re f q /A Do Q q 1 0 0 1 37 53 cm /B Do Q");
    pdf_flujo(&p, c, strlen(c), "/Type /XObject /Subtype /Form /BBox %s /Group << /S /Transparency /CS /DeviceGray >> "
                                "/Resources << /XObject << /A 8 0 R /B 10 0 R >> >>", caja);
    pdf_acabar(&p);
    const size_t n = (size_t)ANCHO * ALTO * 4;
    uint8_t *v[2] = {malloc(n), malloc(n)};
    for (int k = 0; k < 2 && v[0] && v[1]; k++) {
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, 0, ANCHO, ALTO, k ? 4 : 1, v[k]);
        bp_close(d);
    }
    COMPROBAR(v[0] && v[1] && memcmp(v[0], v[1], n) == 0, "una máscara de caja %s con formularios de %d: distinto con 4 hilos", caja, lado);
    free(v[0]);
    free(v[1]);
    free(t.b);
    pdf_liberar(&p);
}

/* Rellenos que tapan la página o filas enteras y, sin nada en medio, otro recorte: con un hilo el relleno sigue pendiente y ese recorte lo
 * reparte por áreas. Con 4, igual, y también la segunda vez que se dibuja. */
static void pendiente(int ancho, int alto, int w, int h, const char *contenido, const char *que) {
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R >>", ancho, alto);
    pdf_contenido(&p, contenido);
    pdf_acabar(&p);
    const size_t n = (size_t)w * h * 4;
    uint8_t *v[2] = {malloc(n), malloc(n)};
    bp_doc *d = pdf_abrir(&p);
    if (v[0] && v[1]) {
        dibujar(d, 0, w, h, 1, v[0]);
        dibujar(d, 0, w, h, 4, v[1]);
    }
    COMPROBAR(v[0] && v[1] && memcmp(v[0], v[1], n) == 0, "%s: distinto con 4 hilos", que);
    bp_close(d);
    free(v[0]);
    free(v[1]);
    pdf_liberar(&p);
}

static void pendientes(void) {
    pendiente(564, 588, 846, 882, "0 0 564 588 re W* n 0 0 564 588 re f 331.351 552.956 m 75.5 43.056 l 48.247 421 l W* n .5 g 0 0 564 588 re f",
              "la página de un color y un triángulo");
    pendiente(300, 260, 701, 607, "0 0 300 260 re W n .5 g -9 -9 400 400 re f 338.94 232.96 m 92.99 47.65 l 326.67 88.30 l W* n "
              "0.997 0.787 0.461 rg -20 148 400 149 re f .25 .5 .75 rg -50 -50 m 400 -50 l 400 400 l f*", "un triángulo y dos rellenos más");
    pendiente(300, 260, 701, 607, "0 0 300 260 re W n 1 g -5 9.20 400 118.78 re f* .8 .2 .1 rg 0 0 300 260 re f* 45 50 218 87 re W* n",
              "una banda, la página y otro rectángulo");
    pendiente(300, 260, 701, 607, "0 0 300 260 re W* n 0.150 0.549 0.245 rg -50 -50 m 400 -50 l 400 400 l -50 400 l f .8 .2 .1 rg "
              "-5 83.45 400 181.95 re f* 53.34 313.51 l 49.62 9.20 l W n", "un recorte vacío");
    pendiente(300, 260, 701, 607, "0 0 300 260 re W* n 0 0 m 300 0 l 300 260 l 0 260 l f* 308.56 312.30 l 30.51 68.03 l 240.70 206.80 l W n "
              ".5 g 0 61 300 77 re f*", "una ruta que tapa la página");
}

/* Con la página pendiente de un color, rellenos sueltos hasta que uno no cabe en la lista (aquí, con un tope pequeño): ése entra en el
 * lote de recortes, detrás de los demás. */
extern size_t bp_ld_copias_max;
static void no_cabe(uint32_t s) {
    semilla = s;
    const int ancho = 500 + 100 * (int)azar(3), k = 10 + (int)azar(50), h = 600 / k, n = 3 + (int)azar(16000 / (uint32_t)k);
    const bool rectos = azar(3) == 0;
    texto t = {0};
    poner(&t, "0 0 %d 640 re W n 1 g 0 0 %d 640 re f .5 g 0 0 %d 640 re f\n", ancho, ancho, ancho);
    for (int i = 0; i < k; i++) {
        poner(&t, ".%d .4 .%d rg\n", 1 + azar(9), 1 + azar(9));
        if (azar(5) == 0) {
            poner(&t, "0 0 %d 640 re f\n", ancho);
            continue;
        }
        for (int j = 0; j < n; j++) {
            const int x = 20 + (int)azar(440), y = 5 + i * h + (int)azar((uint32_t)h);
            if (rectos) poner(&t, "%d %d 7.5 5.5 re\n", x, y);
            else poner(&t, "%d %d %c\n", x, y, j ? 'l' : 'm');
        }
        poner(&t, "f\n");
    }
    if (azar(2)) poner(&t, "30.3 30.3 400.5 500.5 re W n .9 g 0 0 700 640 re f\n");
    char que[60];
    snprintf(que, sizeof(que), "un relleno que no cabe en la lista, %u", (unsigned)s);
    const size_t antes = bp_ld_copias_max;
    bp_ld_copias_max = (size_t)256u * 1024u;
    pendiente(ANCHO, ALTO, ANCHO, ALTO, t.b, que);
    bp_ld_copias_max = antes;
    free(t.b);
}

/* Dos recortes que se alternan, uno dentro de otros catorce, y en cada uno algo que llega de arriba abajo: un formulario, que se pinta
 * a mano, o un trazo o una imagen, que van a la lista. Con 4 hilos no se rehace la máscara de la página en cada uno. Un texto largo
 * vuelve a abrir el lienzo. */
static void alternos(const char *que, const char *dentro, const char *fuera) {
    enum { L = 1400, A = 1280 };
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /Font << /T 7 0 R >> "
                   "/XObject << /X 5 0 R /Y 6 0 R /I 8 0 R >> >> >>", ANCHO, ALTO);
    texto t = {0};
    for (int v = 0; v < 6; v++) {
        poner(&t, "BT /T 3 Tf 1 0 0 1 5 5 Tm (");
        for (int i = 0; i < 50; i++) poner(&t, "sg");
        poner(&t, ") Tj ET q\n");
        for (int i = 0; i < 14; i++) poner(&t, "%.1f %.1f %.1f %.1f re W n ", 1.3 + 2 * i, 1.3 + 2 * i, 697.4 - 4 * i, 637.4 - 4 * i);
        for (int i = 0; i < 60; i++) poner(&t, "q 50.2 50.2 9 9 re W n %s Q %s\n", dentro, fuera);
        poner(&t, "Q\n");
    }
    pdf_contenido(&p, t.b);
    free(t.b);
    pdf_flujo(&p, "0 g 300 300 1 1 re f", 20, "/Type /XObject /Subtype /Form /BBox [300 0 301 640]");
    pdf_flujo(&p, "0 g 51 51 1 1 re f", 18, "/Type /XObject /Subtype /Form /BBox [51 51 52 52]");
    pdf_objeto(&p, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
    pdf_flujo(&p, "\x10\x80\xF0\x40", 4, "/Type /XObject /Subtype /Image /Width 2 /Height 2 /BitsPerComponent 8 /ColorSpace /DeviceGray");
    pdf_acabar(&p);
    uint8_t *v[2] = {malloc((size_t)L * A * 4), malloc((size_t)L * A * 4)};
    double cpu[2] = {0.0, 0.0};
    for (int k = 0; k < 2 && v[0] && v[1]; k++) {
        bp_doc *d = pdf_abrir(&p);
        const clock_t t0 = clock();
        dibujar(d, 0, L, A, k ? 4 : 1, v[k]);
        cpu[k] = (double)(clock() - t0) / CLOCKS_PER_SEC;
        bp_close(d);
    }
    COMPROBAR(v[0] && v[1] && memcmp(v[0], v[1], (size_t)L * A * 4) == 0, "dos recortes que se alternan, %s: distinto con 4 hilos", que);
    COMPROBAR(cpu[1] <= 4 * cpu[0] + 0.3, "dos recortes que se alternan, %s: %.2f s de CPU con 4 hilos y %.2f con uno", que, cpu[1], cpu[0]);
    free(v[0]);
    free(v[1]);
    pdf_liberar(&p);
}

/* Muchos recortes grandes y distintos, dentro de otros diez, y en cada uno algo pequeño que cruza su borde. Con un hilo, cada recorte
 * escribe la máscara de toda la página; con cuatro, solo las franjas de lo que se pinta, por muchos que sean. */
static void muchos_recortes(void) {
    enum { L = 2800, A = 2560, CUANTOS = 600 };
    pdf p = {0};
    texto t = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << >> >>", ANCHO, ALTO);
    for (int i = 0; i < 10; i++) poner(&t, "%.1f %.1f %.1f %.1f re W n ", 1.3 + i, 1.3 + i, 697.4 - 2 * i, 637.4 - 2 * i);
    for (int i = 0; i < CUANTOS; i++) {
        const double x = 15.2 + i % 40, y = 20 + i % 580;
        poner(&t, "q %.2f %.2f 640 600 re W n .%d 0 .5 RG %.2f %.2f m %.2f %.2f l S Q\n", x, 15.4 + i % 7, i % 9 + 1, x - 5, y, x + 5, y + 3);
    }
    pdf_contenido(&p, t.b);
    free(t.b);
    pdf_acabar(&p);
    uint8_t *v[2] = {malloc((size_t)L * A * 4), malloc((size_t)L * A * 4)};
    double cpu[2] = {0.0, 0.0};
    for (int k = 0; k < 2 && v[0] && v[1]; k++) {
        bp_doc *d = pdf_abrir(&p);
        const clock_t t0 = clock();
        dibujar(d, 0, L, A, k ? 4 : 1, v[k]);
        cpu[k] = (double)(clock() - t0) / CLOCKS_PER_SEC;
        bp_close(d);
    }
    COMPROBAR(v[0] && v[1] && memcmp(v[0], v[1], (size_t)L * A * 4) == 0, "%d recortes grandes: distinto con 4 hilos", CUANTOS);
    COMPROBAR(cpu[1] <= 0.5 * cpu[0], "%d recortes grandes: %.2f s de CPU con 4 hilos y %.2f con uno", CUANTOS, cpu[1], cpu[0]);
    if (getenv("MEDIDA")) fprintf(stderr, "muchos %.3f %.3f\n", cpu[0], cpu[1]);
    free(v[0]);
    free(v[1]);
    pdf_liberar(&p);
}

static void pesados(void) {
    static const char grupo[] = "[40 30 650 603] /Group << /S /Transparency >>";
    static const char relleno[] = "q 100.3 100.3 200 200 re W n 1 0 0 rg 50 50 m 400 100 l 200 500 l f Q";
    pesado("0 .5 1 rg 90 90 500 300 re f q /A gs /F Do Q 1 0 0 rg 10 10 50 50 re f", grupo, relleno, 1, "un relleno que cruza el recorte, en un grupo");
    pesado("0 .5 1 rg 90 90 500 300 re f q /A gs /F Do Q 1 0 0 rg 10 10 50 50 re f", grupo, relleno, GRANDE, "y con el grupo grande");
    pesado("/F Do 0 0 1 rg 500 500 50 50 re f", "[0 0 700 640]", "100 100 200 200 re W n 1 0 0 rg 50 50 400 100 re f", 1,
           "un formulario que acaba sin quitar su recorte");
    pesado("q 80 80 300 300 re W n /F Do 0 0 1 rg 60 60 500 50 re f Q 0 g 0 0 90 90 re f", "[0 0 700 640]",
           "q 100 100 200 200 re W n 1 0 0 rg 50 50 400 100 re f 0 1 0 rg 90 90 100 300 re f", 1, "y dentro de otro recorte");
    pesado("q 1 0 0 1 5 20 cm /G Do Q q 1 0 0 1 90 20 cm /H Do Q", "[0 0 9 9]", "0 0 1 1 re f", 1, "dos formularios de distinta anchura, cada uno con su recorte");
    pesado("/I Do", "[0 0 9 9]", "0 0 1 1 re f", 1, "dos trazos que se pisan, en un grupo que no se puede guardar");
    /* si hay algo pintado debajo decide por dónde va el grupo, y con el lienzo pendiente hay que mirarlo */
    static const char aislado[] = "[0 0 300 300] /Group << /S /Transparency /I true >>";
    static const char funde[] = ".2 .6 .9 rg 10.3 10.2 m 250.7 40.1 l 120.5 280.9 l f /M gs .8 .3 .1 rg 60.2 20.4 m 280.3 200.6 l 20.1 180.8 l f 1 w 0 G 5 5 m 290 291 l S";
    pesado("0 0 1 rg 500 500 100 100 re f q 1 0 0 1 50.3 60.7 cm /F Do Q 1 0 0 rg 20 20 90 90 re f", aislado, funde, 1, "un grupo que funde, sin nada debajo");
    pesado("0 0 1 rg 150 150 100 100 re f q .37 .1 -.1 .4 150.3 60.7 cm /F Do Q 1 0 0 rg 20 20 90 90 re f", aislado, funde, 1, "y con algo debajo");
    /* y dentro de un recorte, que no deja ver todas las filas que mira: sin nada debajo de ellas, y con algo que no se ve */
    static const char *const recortes[] = {"120 70 m 330 70 l 350 90 350 140 330 160 c 120 160 l h W n", "120.5 70.5 200 90 re W n"};
    for (int i = 0; i < 4; i++) {
        texto t = {0};
        poner(&t, "0 0 1 rg %s re f q %s q .8 0 0 .8 100.3 60.7 cm /F Do Q Q 1 0 0 rg 20 20 90 90 re f",
              i / 2 ? "150 250 100 40" : "500 500 100 100", recortes[i % 2]);
        pesado(t.b, aislado, funde, 1, i % 2 ? "un grupo que funde dentro de un recorte recto" : "un grupo que funde dentro de un recorte curvo");
        free(t.b);
    }
    /* los guiones finos tienen un cupo por página, que se gasta una vez */
    texto t = {0};
    poner(&t, "0 0 1 RG 0 g ");
    for (int k = 0; k < 77; k++) {
        poner(&t, k < 76 ? "BT /T 3 Tf 3 TL 20 630 Td " : "1 0 0 RG ");
        for (int i = 0; i < 2 && k < 76; i++) { /* cada cadena, de más de BP_LD_REABRIR_PTS puntos */
            poner(&t, "(");
            for (int j = 0; j < 4; j++) poner(&t, "El veloz murcielago hindu comia feliz cardillo ");
            poner(&t, ") Tj T* ");
        }
        poner(&t, k < 76 ? "ET [1.5 .7] 0 d .5 w " : "[1.5 .7] 0 d .5 w ");
        for (int i = 0; i < 30; i++) poner(&t, "0 %d m 700 %d l ", (k < 76 ? 10 : 300) + 3 * i, (k < 76 ? 10 : 300) + 3 * i);
        poner(&t, "S\n");
    }
    pesado(t.b, "[0 0 9 9]", "0 0 1 1 re f", 1, "muchos guiones finos");
    free(t.b);
    /* también por los que tapa un recorte, en trazos y en texto */
    for (int texto_ = 0; texto_ < 2; texto_++) {
        t = (texto){0};
        poner(&t, "0 0 1 RG q 100 500 20 20 re W n [1.5 .7] 0 d .5 w ");
        for (int k = 0; k < 150 && !texto_; k++) {
            for (int i = 0; i < 30; i++) poner(&t, "0 %d m 700 %d l ", 10 + 3 * i, 10 + 3 * i);
            poner(&t, "S\n");
        }
        if (texto_) poner(&t, "BT 1 Tr /T 60 Tf 1 0 0 1 5 20 Tm ");
        for (int k = 0; k < 900 && texto_; k++) poner(&t, "(MWMWMWMWMWMW) Tj 0 %d Td ", k % 2 ? 90 : -90);
        poner(&t, "%s Q 1 0 0 RG [1.5 .7] 0 d .5 w 0 300 m 700 300 l 0 303 m 700 303 l 0 306 m 700 306 l S\n", texto_ ? "ET" : "");
        pesado(t.b, "[0 0 9 9]", "0 0 1 1 re f", 1, texto_ ? "guiones finos de un texto tapado" : "guiones finos tapados");
        free(t.b);
    }
}

int main(void) {
    memoria();
    memoria_listas();
    sin_sitio();
    pesados();
    a_su_tamano();
    lo_guardado_cuenta(12, 180);
    lo_guardado_cuenta(16, 150);
    mascara_con_caja("[0 0 240 240]", 180);
    mascara_con_caja("[0 0 690 630]", 180);
    mascara_con_caja("[0 0 700 640] /Matrix [.99 .05 -.05 .99 0 0]", 180);
    pendientes();
    static const uint32_t llenas[] = {111, 177, 388, 534};
    const uint32_t sigue = semilla;
    for (size_t i = 0; i < sizeof(llenas) / sizeof(llenas[0]); i++) no_cabe(llenas[i]);
    semilla = sigue;
    muchos_recortes();
    alternos("a mano", "/Y Do", "/X Do");
    alternos("trazos", "300 1 m 301 639 l S", "300 1 m 301 639 l S");
    alternos("imágenes", "q 1 0 0 638 52 1 cm /I Do Q", "q 1 0 0 638 300 1 cm /I Do Q");
    pdf p = {0};
    pdf_arbol(&p, PAGINAS, 3, 2);
    const int extra = 3 + 2 * PAGINAS;
    char anotada[40];
    snprintf(anotada, sizeof(anotada), "/Annots [%d 0 R] ", extra + 16);
    for (int i = 0; i < PAGINAS; i++) {
        texto t = {0};
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << /Font << /T %d 0 R >> "
                       "/ExtGState << /A << /ca .5 /CA .7 >> /B << %s >> >> /Shading << /S %d 0 R >> /Pattern << /Q << /PatternType 2 /Shading %d 0 R >> /R %d 0 R /O %d 0 R >> /XObject << /P %d 0 R /U %d 0 R /V %d 0 R /W %d 0 R /I %d 0 R /F %d 0 R /J %d 0 R /K %d 0 R /L %d 0 R /M %d 0 R /N %d 0 R >> >> %s>>",
                   ANCHO, ALTO, 4 + 2 * i, extra, i % 8 == 7 ? "/BM /Multiply" : "/ca .3", extra + 13, extra + 13, extra + 14, extra + 15, extra + 9, extra + 10, extra + 11, extra + 12, extra + 1, extra + 2, extra + 3, extra + 4, extra + 5, extra + 6, extra + 7, i % 5 == 4 ? anotada : "");
        con_curvas = i >= AZAR;
        if (i < AZAR + CURVAS) pagina(&t, i % 2);
        else fija(&t, i - AZAR - CURVAS);
        pdf_contenido(&p, t.b);
        free(t.b);
    }
    pdf_objeto(&p, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
    pdf_flujo(&p, "\x10\x80\xF0\x40\xC0\x20", 6, "/Type /XObject /Subtype /Image /Width 3 /Height 2 /BitsPerComponent 8 /ColorSpace /DeviceGray");
    const char *f = "q 30.3 40.7 300.2 250.6 re W n 0 .5 0 rg 0 0 700 640 re f Q 1 0 0 rg 100 100 50.5 60.5 re f";
    pdf_flujo(&p, f, strlen(f), "/Type /XObject /Subtype /Form /BBox [0 0 700 640]");
    static char rgb[60 * 44 * 3];
    for (size_t i = 0; i < sizeof(rgb); i++) rgb[i] = (char)azar(256);
    pdf_flujo(&p, "\x81\x42\x24\x18\x3C\x5A\xA5\xFF", 8, "/Type /XObject /Subtype /Image /Width 8 /Height 8 /BitsPerComponent 1 /ImageMask true");
    char k[120];
    snprintf(k, sizeof(k), "/Type /XObject /Subtype /Image /Width 8 /Height 6 /BitsPerComponent 8 /ColorSpace /DeviceRGB /SMask %d 0 R", extra + 8);
    pdf_flujo(&p, rgb, 8 * 6 * 3, "%s", k);
    pdf_flujo(&p, "\x1B\xE4\x1B\xE4", 4, "/Type /XObject /Subtype /Image /Width 4 /Height 4 /BitsPerComponent 2 /ColorSpace [/Indexed /DeviceRGB 3 <FF000000FF000000FFFFFF00>] /Mask [2 2]");
    pdf_flujo(&p, rgb, sizeof(rgb), "/Type /XObject /Subtype /Image /Width 60 /Height 44 /BitsPerComponent 8 /ColorSpace /DeviceRGB");
    pdf_flujo(&p, rgb, 30 * 20 * 4, "/Type /XObject /Subtype /Image /Width 30 /Height 20 /BitsPerComponent 8 /ColorSpace /DeviceCMYK /Decode [1 0 1 0 1 0 1 0]");
    pdf_flujo(&p, rgb + 500, 5 * 7, "/Type /XObject /Subtype /Image /Width 5 /Height 7 /BitsPerComponent 8 /ColorSpace /DeviceGray");
    formularios(&p, extra);
    pdf_objeto(&p, "<< /ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 700 640] /Extend [true true] /Function << /FunctionType 2 /Domain [0 1] /C0 [1 .2 0] /C1 [0 .4 1] /N 1 >> >>");
    pdf_flujo(&p, "1 0 0 rg 0 0 5 5 re f 0 .6 0 rg 6 6 4 4 re f", 44, "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 11 11] /XStep 11 /YStep 11 /Resources << >>");
    pdf_flujo(&p, ".2 .7 .3 rg 0 0 20 20 re f", 26, "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 20 20] /XStep 20 /YStep 20 /Resources << >>");
    pdf_objeto(&p, "<< /Type /Annot /Subtype /Stamp /Rect [200.5 150.2 500 420.7] /F 4 /AP << /N %d 0 R >> >>", extra + 2);
    pdf_acabar(&p);
    static uint8_t una[ANCHO * ALTO * 4], otra[ANCHO * ALTO * 4];
    int con_tinta = 0;
    for (int k = 0; k < PAGINAS; k++) {
        static const int hilos[] = {1, 2, 4, 8};
        for (size_t h = 0; h < sizeof(hilos) / sizeof(hilos[0]); h++) {
            bp_doc *d = pdf_abrir(&p);
            dibujar(d, k, ANCHO, ALTO, hilos[h], h ? otra : una);
            bp_close(d);
            int mal = 0, donde = -1;
            for (int i = 0; h && i < ANCHO * ALTO; i++)
                if (memcmp(una + 4 * i, otra + 4 * i, 4) != 0 && mal++ == 0) donde = i;
            COMPROBAR(mal == 0, "página %d: con %d hilos, %d píxeles distintos; el primero, (%d, %d)", k + 1, hilos[h], mal, donde % ANCHO, donde / ANCHO);
        }
        for (int i = 0; i < ANCHO * ALTO; i++)
            if (una[4 * i] != 255 || una[4 * i + 1] != 255 || una[4 * i + 2] != 255) { con_tinta++; break; }
    }
    COMPROBAR(con_tinta >= (AZAR + CURVAS) * 9 / 10, "solo %d páginas de %d tienen algo pintado", con_tinta, PAGINAS);
    pdf_liberar(&p);
    return resultado("recortes_lienzo");
}
