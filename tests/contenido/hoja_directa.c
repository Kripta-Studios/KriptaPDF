/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los trazos de menos de dos píxeles y de las hojas giradas (Kripta Studios; bp_trazo_recta_fina, bp_trazo_fino_por_area y
 * bp_form_hoja_directa). Una recta, y en las hojas cualquier trazo, cubre la parte de cada píxel que ocupa su área, no un píxel
 * entero más claro; y un formulario que no dibuja otros, girado, sale como a más tamaño, promediado. Sale con 0 si va bien. */
#include <math.h>

#include "prueba.h"

enum { LADO = 200, V = 8 };
static uint8_t A[LADO * LADO * 4], B[LADO * LADO * 4], G[LADO * V * LADO * V * 4];

static bp_doc *pagina(pdf *p, const char *contenido, const char *hoja, const char *dic) {
    pdf_arbol(p, 1, 3, 1);
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /XObject << /H 5 0 R >>"
               " /ExtGState << /T << /CA 0.5 >> /U << /ca 0.4 >> /M << /SMask << /S /Luminosity /G 6 0 R >> >> /N << /SMask /None >> >>"
               " /Shading << /S 7 0 R >> >> >>",
               LADO, LADO);
    pdf_contenido(p, contenido);
    pdf_flujo(p, hoja, strlen(hoja), "/Type /XObject /Subtype /Form %s %s%s",
              strstr(dic, "/BBox") ? "" : "/BBox [0 0 100 60]", dic,
              strstr(dic, "/Resources") || strstr(hoja, "/S sh") ? "" : " /Resources << >>");
    pdf_flujo(p, "1 g 0 0 100 100 re f", 20, "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Group << /S /Transparency /CS /DeviceGray >>"
              " /Resources << >>");
    pdf_flujo(p, "\0\0\0\xff\0\0\0\xff\x20\0\xff\0\0\x60\xff\0\0\xff", 18, "/ShadingType 4 /ColorSpace /DeviceRGB /BitsPerCoordinate 8"
              " /BitsPerComponent 8 /BitsPerFlag 8 /Decode [0 100 0 60 0 1 0 1 0 1]");
    pdf_acabar(p);
    return pdf_abrir(p);
}

/* La página en px con 1 y 8 hilos, que han de dar lo mismo, y en m, si no es NULL, la de V veces el lado, promediada. */
static void pintar(const char *contenido, const char *hoja, const char *dic, uint8_t *px, uint8_t *m) {
    pdf p = {0};
    bp_doc *d = pagina(&p, contenido, hoja, dic);
    dibujar_igual(d, 0, LADO, px);
    if (m) {
        dibujar(d, 0, LADO * V, LADO * V, 8, G);
        for (int i = 0; i < LADO * LADO * 4; i++) {
            const int x = i / 4 % LADO, y = i / 4 / LADO;
            int s = 0;
            for (int k = 0; k < V * V; k++) s += G[((y * V + k / V) * LADO * V + x * V + k % V) * 4 + i % 4];
            m[i] = (uint8_t)((s + V * V / 2) / (V * V));
        }
    }
    bp_close(d);
    pdf_liberar(&p);
}

static int peor(const uint8_t *a, const uint8_t *b, double *media) {
    int p = 0, n = 0;
    long s = 0;
    for (int i = 0; i < LADO * LADO * 4; i++) {
        const int d = abs(a[i] - b[i]);
        if (d > p) p = d;
        if (a[i] != 255 || b[i] != 255) n++, s += d;
    }
    *media = n ? (double)s / n : 0.0;
    COMPROBAR(n > 100, "solo %d muestras pintadas", n);
    return p;
}

/* Rectas sueltas, oblicuas y de ejes, contra su área calculada aquí con 32 x 32 puntos por píxel. */
static void rectas(double grosor, bool medio, bool redondo) {
    static const double r[][4] = {{20.3, 30.7, 180.2, 61.4},   {25.6, 90.1, 60.9, 185.5}, {90.2, 80.8, 175.7, 178.3},
                                  {15.5, 10.25, 185.5, 12.75}, {5.3, 20.6, 5.3, 180.2},   {30.2, 4.4, 170.7, 4.4}};
    enum { N = sizeof r / sizeof r[0] };
    char c[1024];
    int l = snprintf(c, sizeof c, "%s %d J %g w ", medio ? "/T gs" : "", redondo, grosor);
    for (int i = 0; i < N; i++) l += snprintf(c + l, sizeof c - (size_t)l, "%g %g m %g %g l S ", r[i][0], r[i][1], r[i][2], r[i][3]);
    pintar(c, "n", "", A, NULL);
    for (int y = 0; y < LADO; y++) {
        for (int x = 0; x < LADO; x++) {
            int dentro = 0;
            for (int i = 0; i < N; i++) { /* no se tocan */
                const double dx = r[i][2] - r[i][0], dy = r[i][3] - r[i][1], largo = hypot(dx, dy);
                for (int k = 0; k < 1024; k++) {
                    const double px = x + (k % 32 + 0.5) / 32 - r[i][0], py = LADO - y - (k / 32 + 0.5) / 32 - r[i][1];
                    const double t = (px * dx + py * dy) / largo, fuera = t < 0 ? t : t > largo ? t - largo : 0.0;
                    dentro += (redondo || fuera == 0.0) && hypot(fuera, (px * dy - py * dx) / largo) <= 0.5 * grosor;
                }
            }
            const int v = (int)lround(255.0 * (1.0 - (medio ? 0.5 : 1.0) * dentro / 1024.0));
            for (int j = 0; j < 4; j++) B[(y * LADO + x) * 4 + j] = j == 3 ? 255 : (uint8_t)v;
        }
    }
    double media;
    const int p = peor(A, B, &media);
    COMPROBAR(p <= 12 && media < 2.0, "rectas de %g px%s%s: la peor por %d niveles, %.2f de media", grosor, medio ? " a medias" : "",
              redondo ? ", redondas" : "", p, media);
}

int main(void) {
    static const double grosores[] = {0.2, 0.6, 1.0, 1.7};
    double media;
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < 4; j++) {
            if (j < 2 || grosores[i] <= 1.0) rectas(grosores[i], j & 1, j > 1);
        }
        /* En una hoja, con picos, curvas y cierres, contra lo mismo a ocho veces el tamaño. */
        char c[512];
        snprintf(c, sizeof c, "%g w 20 20 m 60 90 l 75 22 l 90 95 l S 110 30 m 190 40 l 150 90 l s 20 110 m 60 200 110 60 185 185 c S"
                 " 20 185 m 90 150 l 95 180 l S", grosores[i]);
        pintar("0.9962 0.0872 -0.0872 0.9962 12 -10 cm /H Do", c, "/BBox [0 0 200 200]", A, B);
        const int p = peor(A, B, &media);
        COMPROBAR(p <= 60 && media < 4.0, "trazo de %g px: el peor por %d niveles, %.2f de media", grosores[i], p, media);
    }
    /* Muchos trazos, que se guardan y se pintan por bandas: sus picos llegan a las de al lado. */
    static char muchos[65536];
    int l = snprintf(muchos, sizeof muchos, "0.8 w [0.02 0.02] 0 d 10 5 m 190 9 l 185 3 l S [] 0 d "); /* la primera, con guiones que no se distinguen */
    for (int i = 0; i < 900; i++) {
        const int x = i % 30 * 6 + 8, y = i / 30 * 6 + 8;
        l += snprintf(muchos + l, sizeof muchos - (size_t)l, i % 3 ? "%d %d m %d.5 %d.2 l S " : "%d %d m %d.5 %d.2 l %d.2 %d l S ", x, y,
                      x + 1, y + 5, x + 1, y);
    }
    pintar(muchos, "n", "", A, NULL);

    /* Hojas giradas, con y sin grupo: como a más tamaño, y el marco pegado a la caja, sin contar dos veces su borde. */
#define HOJA "0.7 w 0 0 1 RG 10 10 m 90 50 l 50 8 l S 0.9 0.4 0.1 rg 20 30 30 20 re f"
    static const char *const giros[] = {"0.9553 0.2955 -0.2955 0.9553 60 20", "0.5 -0.35 0.35 0.5 20 170", "0.7 0.7 -0.7 0.7 120 100"};
    static const char *const dics[] = {"", "/Group << /S /Transparency /I true >>"};
    for (int g = 0; g < 2; g++) {
        for (int marco = 0; marco < 2; marco++) {
            const char *hoja = marco ? "1 w 0.5 0.5 99 59 re S" : HOJA;
            char uno[1024] = "";
            for (int i = 0; i < 3; i++) {
                snprintf(uno + strlen(uno), sizeof uno - strlen(uno), "q %s cm /H Do Q ", giros[i]);
            }
            pintar(uno, hoja, dics[g], A, B);
            const int p = peor(A, B, &media);
            COMPROBAR(p <= 48 && media < 0.8, "hoja girada%s%s: la peor por %d niveles, %.2f de media", marco ? ", marco" : "",
                      g ? ", grupo" : "", p, media);
        }
    }
    /* Una sola con grupo y máscara, que se intenta grabar antes de pintarla: la máscara es otro formulario. */
    pintar("/M gs 0.9 0.4 -0.4 0.9 60 20 cm /H Do", HOJA, dics[1], A, B);
    for (int y = 0; y < LADO; y++) { /* la máscara llega a 100 x 100, y su borde no se compara */
        for (int x = 0; x < LADO; x++) {
            if (x > 97 || y < LADO - 97) memset(A + (y * LADO + x) * 4, 255, 4), memset(B + (y * LADO + x) * 4, 255, 4);
        }
    }
    const int con_mascara = peor(A, B, &media);
    COMPROBAR(con_mascara <= 24, "hoja con máscara: la peor por %d niveles", con_mascara);

    /* Una malla puede ser enorme: con ella no va directa, tampoco si es de la página y el formulario no trae recursos. */
    for (int i = 0; i < 2; i++) {
        pintar("0.9553 0.2955 -0.2955 0.9553 60 20 cm /H Do", "/S sh", i ? "/Resources << /Shading << /S 7 0 R >> >>" : "", i ? B : A, NULL);
    }
    peor(A, B, &media);
    COMPROBAR(memcmp(A, B, sizeof A) == 0, "la malla de la página no sale como la propia");

    /* Lo que hereda una opacidad y se sale de la caja: como el relleno de la caja. */
    pintar("/U gs 0.9553 0.2955 -0.2955 0.9553 60 20 cm /H Do", "0 0.2 0.7 rg -50 -50 300 300 re f", "", A, NULL);
    pintar("/U gs 0.9553 0.2955 -0.2955 0.9553 60 20 cm 0 0.2 0.7 rg 0 0 100 60 re f", "n", "", B, NULL);
    const int borde = peor(A, B, &media);
    COMPROBAR(borde <= 24, "hoja a medias mayor que su caja: la peor por %d niveles", borde);

    /* El área exacta parte la fila en cada cruce: una hoja con miles va por su textura, como la que lleva algo más (BX EX, que no
     * pinta). Un trazo de curvas que no se cruzan va directo, también con el mismo número de tramos. No se esquiva con nombres entre
     * los operandos, que para el motor cuentan, ni con guiones de la página, que parten cada recta en miles de trazos. */
    for (int caso = 0; caso < 4; caso++) {
        const bool cruzadas = caso == 1 || caso == 2;
        static char hoja[8192], otra[8200];
        l = snprintf(hoja, sizeof hoja, "0.4 w 2 2 m ");
        uint32_t s = 7;
        for (int i = 0; i < 90; i++) {
            int q[6];
            for (int k = 0; k < 6; k++) s = s * 1103515245u + 12345u, q[k] = (int)(s >> 16) % (k & 1 ? 60 : 100);
            if (!cruzadas) q[0] = q[2] = i + 2, q[1] = i & 1 ? 40 : 10, q[3] = i & 1 ? 20 : 30, q[4] = i + 3, q[5] = i & 1 ? 5 : 55;
            l += caso == 2 ? snprintf(hoja + l, sizeof hoja - (size_t)l, "%d %d /a l ", q[0], q[1])
                 : caso == 3 ? snprintf(hoja + l, sizeof hoja - (size_t)l, "%d 5 m %d 55 l ", i + 3, i + 3)
                 : snprintf(hoja + l, sizeof hoja - (size_t)l, "%d %d %d %d %d %d c ", q[0], q[1], q[2], q[3], q[4], q[5]);
        }
        snprintf(hoja + l, sizeof hoja - (size_t)l, "S");
        snprintf(otra, sizeof otra, "BX EX %s", hoja);
        const char *copia = caso == 3 ? "[0.5 0.5] 0 d 1 J 1.5 0.3 -0.3 1.5 25 10 cm /H Do" : "1.5 0.3 -0.3 1.5 25 10 cm /H Do";
        pintar(copia, hoja, "", A, NULL);
        pintar(copia, otra, "", B, NULL);
        peor(A, B, &media);
        COMPROBAR((memcmp(A, B, sizeof A) == 0) == (caso > 0), "hoja %s: %s por su textura",
                  caso == 0 ? "de curvas sueltas" : caso == 1 ? "de curvas cruzadas" : caso == 2 ? "con nombres" : "con guiones",
                  caso ? "no va" : "va");
    }

    /* Más hojas de las que van directas, con una máscara suave que obliga a repetir la primera: igual con 1 y con 8 hilos, y por
     * ventanas, igual que en la página entera. */
    l = snprintf(muchos, sizeof muchos, "q /M gs 1.7 0.3 -0.3 1.7 25 5 cm /H Do Q ");
    for (int i = 0; i < 700; i++) {
        l += snprintf(muchos + l, sizeof muchos - (size_t)l, "q 0.5 0.1 -0.1 0.5 %d %d cm /H Do Q ", 8 + i * 37 % 140, 2 + i * 53 % 150);
    }
    pdf p = {0};
    bp_doc *d = pagina(&p, muchos, HOJA, "");
    enum { G2 = 640 };
    static uint8_t E[G2 * G2 * 4], W2[G2 * G2 * 4], W[G2 * (G2 / 2) * 4];
    dibujar_igual(d, 0, G2, E);
    pdf p1 = {0}; /* grande, con grupo y máscara: la máscara no gasta la decisión de la hoja */
    bp_doc *d1 = pagina(&p1, "/M gs 0.9553 0.2955 -0.2955 0.9553 40 3 cm /H Do", HOJA, dics[1]);
    dibujar_igual(d1, 0, G2, W2);
    bp_close(d1);
    pdf_liberar(&p1);
    for (int v = 0; v < 2; v++) {
        bp_render_opts o;
        memset(&o, 0, sizeof o);
        o.num_threads = 4;
        o.use_viewport = 1;
        o.vx1 = 1.0;
        o.vy0 = 0.5 * v;
        o.vy1 = o.vy0 + 0.5;
        COMPROBAR(bp_render_page(d, 0, G2, G2 / 2, &o, W) == 0, "ventana %d", v);
        int n = 0;
        for (int i = 0; i < G2 * (G2 / 2) * 4; i++) n += abs(W[i] - E[v * G2 * (G2 / 2) * 4 + i]) > 2;
        COMPROBAR(n == 0, "ventana %d: %d muestras distintas de la página entera", v, n);
    }
    bp_close(d);
    pdf_liberar(&p);
    return resultado("hoja_directa");
}
