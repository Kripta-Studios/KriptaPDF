/* SPDX-License-Identifier: AGPL-3.0-only */
/* El mismo contenido con otro envoltorio (Kripta Studios): dentro de uno o de varios formularios, con /Matrix, en un grupo de
 * transparencia aislado, debajo de cientos de q, partido en miles de flujos o con otros filtros. Da el mismo dibujo que
 * escrito en la página, y cuesta más o menos lo mismo. En un grupo a media opacidad, el dibujo es la mitad del de la
 * página y la mitad blanco. Sale con 0 si todo va bien. */
#include <math.h>
#include <time.h>

#include "prueba.h"

#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define __SANITIZE_ADDRESS__ 1
#endif
#endif
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
enum { LENTO = 10 }; /* con un analizador, cada dibujo cuesta varias veces más */
#else
enum { LENTO = 1 };
#endif
enum { LADO = 400, BYTES = LADO * LADO * 4 };
enum { SOLO, FLATE, FORMULARIO, TRES, MATRIZ, GRUPO, HONDO, PARTIDO, HEXADECIMAL, DOBLE, VACIOS, MEDIO, ENVOLTORIOS };
static const char *const NOMBRE[] = {"en la página", "en Flate", "en un formulario", "en tres formularios", "en uno con /Matrix",
                                     "en un grupo aislado", "con 1100 q", "en miles de flujos", "en hexadecimal", "con dos Flate",
                                     "entre flujos vacíos", "a media opacidad"};
#define HOJA "/BBox [0 0 1000 1000]"
#define FORMULARIO_DE "/Type /XObject /Subtype /Form "

/* Círculos que recortan cada vez más, cada uno con un color que llena la página: en serie, cada recorte es una máscara. */
static texto anillos(int n) {
    texto t = {0};
    for (int i = 0; i < n; i++) {
        if (i % 500 == 0) poner(&t, "%sq\n", i ? "Q\n" : "");
        const double a = 2.399963 * (i / 500), v = 6.283185307 * i / 250.0, r = 470.0 - 420.0 * (i / 500) * 500 / n, h = 0.5522847 * r;
        const double x = 500 + 30 * cos(a) + 12 * cos(v), y = 500 + 30 * sin(a) + 12 * sin(v);
        poner(&t, "%.3f %.3f m %.3f %.3f %.3f %.3f %.3f %.3f c %.3f %.3f %.3f %.3f %.3f %.3f c ", x + r, y, x + r, y + h, x + h, y + r,
              x, y + r, x - h, y + r, x - r, y + h, x - r, y);
        poner(&t, "%.3f %.3f %.3f %.3f %.3f %.3f c %.3f %.3f %.3f %.3f %.3f %.3f c W n %.3f %.3f %.3f rg 0 0 1000 1000 re f\n",
              x - r, y - h, x - h, y - r, x, y - r, x + h, y - r, x + r, y - h, x + r, y, 0.5 + 0.5 * cos(v), 0.5 + 0.5 * sin(v),
              0.5 + 0.5 * cos(a));
    }
    poner(&t, "Q\n");
    return t;
}

/* Muchas cajas y, en medio, un formulario pequeño que se funde con ellas en modo Difference. */
static texto cajas_fundidas(int n) {
    texto t = {0};
    for (int i = 0; i < n; i++) {
        poner(&t, "%.3f %.3f %.3f rg %d %d 70 70 re f\n", (i % 11) / 10.0, (i % 7) / 6.0, (i % 5) / 4.0, i * 37 % 930, i * 61 % 930);
        if (i % (n / 5) == n / 10) poner(&t, "q 1 0 0 1 %d 90 cm /D Do Q\n", 100 + i * 600 / n);
    }
    return t;
}

/* Dentro de un recorte curvo, un formulario grande: su borde es el del recorte. */
static texto recortado(void) {
    texto t = {0};
    poner(&t, "q 0 .3 .6 rg 748 890 m 570 127 2 708 461 49 c 1000 627 235 504 804 479 c 708 8 801 571 355 411 c W f\n"
              "q 4.5 0 0 4.5 -150 -60 cm /D Do Q Q\n.8 .1 0 rg 20 20 90 60 re f\n");
    return t;
}

static texto en_hexadecimal(const char *c, size_t n) {
    texto t = {0};
    hacer_sitio(&t, 2 * n + 2);
    for (size_t i = 0; i < n; i++) {
        t.b[t.n++] = "0123456789abcdef"[(uint8_t)c[i] >> 4];
        t.b[t.n++] = "0123456789abcdef"[(uint8_t)c[i] & 15];
    }
    anadir(&t, ">", 1);
    return t;
}

/* La página es el objeto 3 y su /Contents, los n que siguen al 5, el formulario que se funde (4, con su estado gráfico, 5). */
static void principio(pdf *p, int n, const char *mas) {
    texto k = {0};
    for (int i = 0; i < n; i++) poner(&k, "%d 0 R ", 6 + i);
    pdf_arbol(p, 1, 3, 1);
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 1000 1000] /Contents [%s] /Resources << /XObject << /D 4 0 R %s >>"
               " /ExtGState << /M << /ca 0.5 >> >> >> >>", k.b, mas);
    free(k.b);
    static const char funde[] = "/N gs 1 1 1 rg 0 0 250 250 re f 1 .5 0 rg 60 60 250 100 re f";
    pdf_flujo(p, funde, sizeof(funde) - 1,
              FORMULARIO_DE "/BBox [0 0 310 250] /Resources << /ExtGState << /N 5 0 R >> >>");
    pdf_objeto(p, "<< /BM /Difference >>");
}

/* El PDF que pinta c con ese envoltorio. */
static pdf envolver(const texto *c, int envoltorio) {
#define RECURSOS "/Resources << /XObject << /D 4 0 R /F %d 0 R >> >> "
    pdf p = {0};
    texto z = {0}, y = {0};
    switch (envoltorio) {
    case FLATE:
    case DOBLE:
        z = zlib_sin_comprimir(c->b, c->n);
        if (envoltorio == DOBLE) y = zlib_sin_comprimir(z.b, z.n);
        principio(&p, 1, "");
        if (envoltorio == DOBLE) pdf_flujo(&p, y.b, y.n, "/Filter [/FlateDecode /FlateDecode]");
        else pdf_flujo(&p, z.b, z.n, "/Filter /FlateDecode");
        break;
    case FORMULARIO:
        principio(&p, 1, "/F 7 0 R");
        pdf_contenido(&p, "/F Do");
        pdf_flujo(&p, c->b, c->n, FORMULARIO_DE HOJA RECURSOS, 7);
        break;
    case TRES:
        principio(&p, 1, "/F 7 0 R");
        pdf_contenido(&p, "/F Do");
        for (int i = 0; i < 2; i++) pdf_flujo(&p, "/F Do", 5, FORMULARIO_DE HOJA RECURSOS, 8 + i);
        pdf_flujo(&p, c->b, c->n, FORMULARIO_DE HOJA RECURSOS, 7);
        break;
    case MATRIZ:
        principio(&p, 1, "/F 7 0 R");
        pdf_contenido(&p, "2 0 0 2 -100 60 cm /F Do");
        pdf_flujo(&p, c->b, c->n, FORMULARIO_DE HOJA "/Matrix [.5 0 0 .5 50 -30]" RECURSOS, 7);
        break;
    case GRUPO:
    case MEDIO:
        principio(&p, 1, "/F 7 0 R");
        pdf_contenido(&p, envoltorio == MEDIO ? "/M gs /F Do" : "/F Do");
        pdf_flujo(&p, c->b, c->n, FORMULARIO_DE HOJA "/Group << /S /Transparency /I true >> " RECURSOS, 7);
        break;
    case HONDO:
        for (int i = 0; i < 1100; i++) poner(&z, "q ");
        anadir(&z, c->b, c->n);
        for (int i = 0; i < 1100; i++) poner(&z, "Q ");
        principio(&p, 1, "");
        pdf_flujo(&p, z.b, z.n, "%s", "");
        break;
    case PARTIDO: { /* se corta entre dos operadores, y unos van en Flate y otros no */
        enum { FLUJOS = 3000 };
        principio(&p, FLUJOS, "");
        size_t de = 0;
        for (int i = 0; i < FLUJOS; i++) {
            size_t a = (size_t)((uint64_t)c->n * (uint64_t)(i + 1) / FLUJOS);
            while (a > 0 && a < c->n && c->b[a - 1] != '\n') a++;
            if (a < de) a = de;
            if (i % 3 == 0) {
                pdf_flujo(&p, c->b + de, a - de, "%s", "");
            } else {
                texto f = zlib_sin_comprimir(c->b + de, a - de);
                pdf_flujo(&p, f.b, f.n, "/Filter /FlateDecode");
                free(f.b);
            }
            de = a;
        }
        break;
    }
    case HEXADECIMAL:
        z = en_hexadecimal(c->b, c->n);
        principio(&p, 1, "");
        pdf_flujo(&p, z.b, z.n, "/Filter /ASCIIHexDecode");
        break;
    case VACIOS:
        principio(&p, 401, "");
        for (int i = 0; i < 401; i++) {
            if (i == 200) pdf_flujo(&p, c->b, c->n, "%s", "");
            else pdf_contenido(&p, i & 1 ? "" : "\n");
        }
        break;
    default:
        principio(&p, 1, "");
        pdf_flujo(&p, c->b, c->n, "%s", "");
    }
    free(z.b);
    free(y.b);
    pdf_acabar(&p);
    return p;
#undef RECURSOS
}

/* Los segundos de procesador que cuesta dibujarlo con esos hilos: lo mejor de dos veces. */
static double pintar(const pdf *p, int hilos, uint8_t *px) {
    double mejor = 1e9;
    for (int i = 0; i < 2; i++) {
        bp_doc *d = pdf_abrir(p);
        const clock_t t0 = clock();
        dibujar(d, 0, LADO, LADO, hilos, px);
        const double t = (double)(clock() - t0) / CLOCKS_PER_SEC;
        if (t < mejor) mejor = t;
        bp_close(d);
    }
    return mejor;
}

/* c con todos los envoltorios que no estén en `sin`. El primero, desde, es el que da el dibujo y el coste. */
static void probar(const char *que, texto c, int desde, unsigned sin) {
    static uint8_t bien[BYTES], px[BYTES];
    double coste[2] = {0};
    for (int e = desde; e < ENVOLTORIOS; e++) {
        if (sin >> e & 1u) continue;
        pdf p = envolver(&c, e);
        for (int k = 0; k < 2; k++) {
            const int hilos = k ? 8 : 1;
            const double t = pintar(&p, hilos, px);
            if (e == desde && k == 0) memcpy(bien, px, BYTES);
            if (e == desde) coste[k] = t;
            int peor = 0;
            for (int i = 0; i < BYTES; i++) {
                const int esperado = e == MEDIO && (i & 3) != 3 ? (bien[i] + 255) / 2 : bien[i];
                const int d = abs(px[i] - esperado);
                if (d > peor) peor = d;
            }
            COMPROBAR(peor <= (e == MEDIO || e == MATRIZ ? 1 : 0), "%s %s, %d hilos: diferencia de %d", que, NOMBRE[e], hilos, peor);
            COMPROBAR(t <= 4.0 * coste[k] + 0.25 * LENTO, "%s %s, %d hilos: %.2f s de procesador, y %s %.2f", que, NOMBRE[e], hilos, t,
                      NOMBRE[desde], coste[k]);
            if (getenv("VER")) printf("%s %s, %d hilos: %.3f s, diferencia %d\n", que, NOMBRE[e], hilos, t, peor);
        }
        pdf_liberar(&p);
    }
    free(c.b);
}

/* A un formulario le falta el ET de un texto que recorta: no recorta el texto del siguiente. */
static void texto_sin_cerrar(void) {
#define LETRA "/Resources << /Font << /H << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> >> >>"
    static const char suelto[] = "BT /H 90 Tf 7 Tr 9 9 Td (x) Tj";
    static const char normal[] = "BT /H 90 Tf 60 700 Td (Kripta) Tj ET 1 .6 .3 rg 0 0 900 600 re f";
    static uint8_t px[2][BYTES];
    for (int hilos = 1; hilos <= 8; hilos += 7) {
        for (int k = 0; k < 2; k++) {
            pdf p = {0};
            principio(&p, 1, "/A 7 0 R /B 8 0 R");
            pdf_contenido(&p, k ? "/A Do /B Do" : "/B Do");
            pdf_flujo(&p, suelto, sizeof(suelto) - 1, FORMULARIO_DE HOJA "/Group << /S /Transparency /I true >> " LETRA);
            pdf_flujo(&p, normal, sizeof(normal) - 1, FORMULARIO_DE HOJA LETRA);
            pdf_acabar(&p);
            pintar(&p, hilos, px[k]);
            pdf_liberar(&p);
        }
        COMPROBAR(memcmp(px[0], px[1], BYTES) == 0, "un texto sin ET, %d hilos: recorta el formulario siguiente", hilos);
    }
#undef LETRA
}

/* Un formulario pesado (se pinta en su sitio) cuya /BBox acaba a mitad de un píxel: la orilla es la del ligero, que va por su lienzo. */
static void orilla(const char *cm) {
    enum { LADO_O = 200 };
    static uint8_t ligero[LADO_O * LADO_O * 4], pesado[LADO_O * LADO_O * 4];
    for (int k = 0; k < 2; k++) {
        texto c = {0};
        poner(&c, "0 0.2 0.4 rg -50 -50 400 400 re f\n");
        for (int i = 0; k && i < 9000; i++) poner(&c, "%d %d m n\n", i, i);
        pdf p = {0};
        pdf_arbol(&p, 1, 3, 1);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /XObject << /F 5 0 R >> >> >>", LADO_O, LADO_O);
        pdf_contenido(&p, cm);
        pdf_flujo(&p, c.b, c.n, FORMULARIO_DE "/BBox [40.7 30.65 120.3 110.35]");
        pdf_acabar(&p);
        bp_doc *d = pdf_abrir(&p);
        dibujar_hilos(d, 0, LADO_O, k ? pesado : ligero);
        bp_close(d);
        pdf_liberar(&p);
        free(c.b);
    }
    int peor = 0;
    for (int i = 0; i < LADO_O * LADO_O * 4; i++) peor = abs(ligero[i] - pesado[i]) > peor ? abs(ligero[i] - pesado[i]) : peor;
    COMPROBAR(peor <= 1, "orilla de un formulario pesado (%s): se va %d niveles de la del ligero", cm, peor);
}

int main(void) {
    orilla("/F Do");
    orilla("0.9 0.3 -0.3 0.9 40 0 cm /F Do");
    setvbuf(stdout, NULL, _IOLBF, 0);
    probar("anillos", anillos(3000), SOLO, 0);
    probar("cajas", cajas_fundidas(4000), SOLO, 1u << MEDIO); /* a media opacidad, Difference no es lo mismo */
    probar("curva", recortado(), SOLO, 1u << MEDIO);
    texto_sin_cerrar();
    /* Más de 4 MiB: se leen con varios hilos. */
    probar("muchos anillos", anillos(18000), FLATE, 0);
    return resultado("envoltorios");
}
