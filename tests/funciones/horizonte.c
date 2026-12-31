/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los puntos cuya cuenta depende del redondeo (Kripta Studios): un sombreado de función tipo 4 con z -> z^2 + c junto al
 * borde del conjunto de Mandelbrot. Cada píxel se pinta con la función en su centro, una vez y sin promediar: aquí se calcula
 * aparte, con los mismos redondeos (el centro se lleva a la página y de ahí al sombreado, sh1_en_eje en bp_ps.c), y el color tiene
 * que ser el suyo en todos, también en los que cambiarían de cuenta con la entrada movida en su última cifra. Con la matriz recta,
 * girada un cuarto de vuelta y con la página a una escala que no cabe en un doble. A media opacidad, lo mismo mezclado una vez
 * con el fondo. Un programa de 10000 vueltas pinta blancos los puntos que escapan siempre, y una entrada exacta (u = -2, constante
 * o recortada por el dominio) no se mueve. Y todo, igual con 1 y con 8 hilos, también con un desplazamiento enorme que se deshace. Sale con 0 si va bien. */
#include "prueba.h"

#include <math.h>

enum { LADO = 192, VUELTAS = 1000 };

/* Cada operación, redondeada: sin fundir ni reordenar. */
static double por(double a, double b) { volatile double r = a * b; return r; }
static double mas(double a, double b) { volatile double r = a + b; return r; }
static double entre(double a, double b) { volatile double r = a / b; return r; }

static int cuenta(double u, double v) {
    double x = 0, y = 0;
    int n = 0;
    while (n < VUELTAS) {
        const double xx = por(x, x), yy = por(y, y);
        if (!(mas(xx, yy) < 4)) break;
        y = mas(por(por(x, y), 2), v);
        x = mas(mas(xx, -yy), u);
        n++;
    }
    return n;
}

static double onda(int n, int k) {
    static const double paso[3] = {37, 53, 71}; /* grados por vuelta */
    return 0.5 + 0.5 * sin(fmod(n * paso[k], 360) * (3.14159265358979323846 / 180));
}

static double canal(int n, int k) { return n == VUELTAS ? 0 : onda(n, k); }

/* La vista mide 1e-5 de lado. En la página, puntos puntos; escala, los puntos por unidad; de (u, v) = (0, 0) a (e, f). */
typedef struct escena {
    int puntos;
    bool girada, velo;
    double escala, e, f;
} escena;

static pdf hacer(const escena *c) {
    texto f = {0};
    poner(&f, "{ 0 0 0\n");
    for (int i = 0; i < VUELTAS; i++)
        poner(&f, "2 copy dup mul exch dup mul add 4 lt { 2 copy mul 2 mul 3 1 roll dup mul exch dup mul exch sub 4 index add"
                  " exch 3 index add 3 2 roll 1 add 3 1 roll } if\n");
    poner(&f, "pop pop 3 1 roll pop pop dup %d eq { pop 0 0 0 } { dup 37 mul sin 0.5 mul 0.5 add exch dup 53 mul sin 0.5 mul"
              " 0.5 add exch 71 mul sin 0.5 mul 0.5 add } ifelse }", VUELTAS);
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R"
                   " /Resources << /Shading << /S1 5 0 R >> /ExtGState << /V << /ca 0.5 >> >> >> >>", c->puntos, c->puntos);
    pdf_contenido(&p, c->velo ? "0.2 0.6 1 rg 0 0 1000 1000 re f /V gs /S1 sh" : "/S1 sh");
    char matriz[200];
    if (c->girada) snprintf(matriz, sizeof(matriz), "0 %.0f %.0f 0 %.4f %.4f", c->escala, -c->escala, c->e, c->f);
    else snprintf(matriz, sizeof(matriz), "%.0f 0 0 %.0f %.4f %.4f", c->escala, c->escala, c->e, c->f);
    pdf_objeto(&p, "<< /ShadingType 1 /ColorSpace /DeviceRGB /Domain [-1 0 0 1] /Matrix [%s] /Function 6 0 R >>", matriz);
    pdf_flujo(&p, f.b, f.n, "/FunctionType 4 /Domain [-3 3 -3 3] /Range [0 1 0 1 0 1]");
    pdf_acabar(&p);
    free(f.b);
    return p;
}

/* Todos los píxeles de la escena, uno a uno. */
static void comprobar_escena(const char *que, const escena *c) {
    static uint8_t px[LADO * LADO * 4];
    pdf p = hacer(c);
    bp_doc *d = pdf_abrir(&p);
    dibujar_igual(d, 0, LADO, px);
    bp_close(d);
    pdf_liberar(&p);
    int m = LADO, n = c->puntos; /* la escala de la página, m / n, en sus términos más pequeños */
    for (int k = 2; k <= n; k++) while (m % k == 0 && n % k == 0) m /= k, n /= k;
    static const double fondo[3] = {51, 153, 255};
    int mal = 0, dudosos = 0;
    for (int j = 0; j < LADO; j++) {
        for (int i = 0; i < LADO; i++) {
            const double x = mas(entre(por(i + 0.5, n), m), -c->e), y = mas(mas(c->puntos, entre(por(j + 0.5, n), -m)), -c->f);
            const double u = c->girada ? por(y, entre(1, c->escala)) : por(x, entre(1, c->escala));
            const double v = c->girada ? por(x, entre(1, -c->escala)) : por(y, entre(1, c->escala));
            const int suya = cuenta(u, v);
            dudosos += cuenta(u * (1 + 0x1p-52), v) != suya || cuenta(u, v * (1 + 0x1p-52)) != suya;
            bool igual = true;
            for (int q = 0; q < 3; q++) {
                const double color = 255 * canal(suya, q);
                igual = igual && fabs(px[(j * LADO + i) * 4 + q] - (c->velo ? (color + fondo[q]) / 2 : color)) <= 1.01;
            }
            mal += !igual;
        }
    }
    printf("%s: %d píxeles dudosos, %d de %d con otro color\n", que, dudosos, mal, LADO * LADO);
    COMPROBAR(dudosos > LADO * LADO / 200, "%s: la escena no sirve", que);
    COMPROBAR(mal == 0, "%s: %d píxeles no son la función en su centro", que, mal);
}

/* El color es lo que queda de u y de v por debajo de 2^-51: cada píxel enseña los últimos bits de su posición. Con la página a 96 / 125 no da
 * lo mismo dividir por la escala que multiplicar por su inverso. */
static void ultimos_bits(void) {
    enum { PUNTOS = 250 };
    static const char f[] = "{ 2251799813685248.0 mul dup truncate sub exch 2251799813685248.0 mul dup truncate sub exch dup }";
    static uint8_t px[LADO * LADO * 4];
    for (int girada = 0; girada < 2; girada++) {
        pdf p = {0};
        pdf_arbol(&p, 1, 3, 1);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /Shading << /S1 5 0 R >> >> >>", PUNTOS, PUNTOS);
        pdf_contenido(&p, "/S1 sh");
        pdf_objeto(&p, "<< /ShadingType 1 /ColorSpace /DeviceRGB /Domain [0 1 0 1] /Matrix [%s -3 -7] /Function 6 0 R >>", girada ? "0 300 300 0" : "300 0 0 300");
        pdf_flujo(&p, f, sizeof(f) - 1, "/FunctionType 4 /Domain [0 1 0 1] /Range [0 1 0 1 0 1]");
        pdf_acabar(&p);
        bp_doc *d = pdf_abrir(&p);
        dibujar_igual(d, 0, LADO, px);
        bp_close(d);
        pdf_liberar(&p);
        int mal = 0, inverso = 0;
        for (int j = 0; j < LADO; j++) {
            for (int i = 0; i < LADO; i++) {
                const double x = por(mas(entre(por(i + 0.5, 125), 96), 3), entre(1, 300)), y = por(mas(mas(PUNTOS, entre(por(j + 0.5, 125), -96)), 7), entre(1, 300));
                const double otra = por(mas(por(por(i + 0.5, 125), entre(1, 96)), 3), entre(1, 300));
                const double u = (girada ? y : x) * 0x1p51, v = (girada ? x : y) * 0x1p51;
                const uint8_t *q = px + (j * LADO + i) * 4;
                mal += fabs(q[0] - 255 * (u - floor(u))) > 1.01 || fabs(q[1] - 255 * (v - floor(v))) > 1.01;
                inverso += otra != x;
            }
        }
        printf("últimos bits%s: %d de %d mal; con el inverso cambiarían %d\n", girada ? ", girada" : "", mal, LADO * LADO, inverso);
        COMPROBAR(inverso > LADO * LADO / 100 && mal == 0, "últimos bits%s: %d píxeles con otra posición", girada ? ", girada" : "", mal);
    }
}

/* La matriz del sombreado lo lleva a 2^e puntos y el cm de la página lo trae de vuelta: por ejes, la resta pierde el píxel. El
 * dibujo no puede depender de los hilos ni, mientras quepa en un doble, de la ventana. */
static void desplazado(void) {
    enum { PUNTOS = 250, L = 333, VW = 61, VH = 43 };
    static const char *const fn[] = {"{ 2 copy mul }", "{ 0 lt { 1 } { 0 } ifelse exch 0 lt { 1 } { 0 } ifelse 0 }",
                                     "{ 9 mul dup floor sub exch 9 mul dup floor sub exch 0 }"};
    static uint8_t px[L * L * 4], otra[L * L * 4], trozo[VW * VH * 4];
    int hilos = 0, ventanas = 0;
    for (int e = 36; e <= 56; e += 4) {
        for (int caso = 0; caso < 6; caso++) {
            const double t = ldexp(1.0, e), c = t + PUNTOS / 2;
            char pinta[120], matriz[160];
            snprintf(pinta, sizeof(pinta), "1 0 0 1 %.0f %.0f cm /S1 sh", -t, -t);
            if (caso & 1) snprintf(matriz, sizeof(matriz), "0 250 250 0 %.0f %.0f", c, c);
            else snprintf(matriz, sizeof(matriz), "83 0 0 83 %.0f %.0f", c, c);
            pdf p = {0};
            pdf_arbol(&p, 1, 3, 1);
            pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /Shading << /S1 5 0 R >> >> >>", PUNTOS, PUNTOS);
            pdf_contenido(&p, pinta);
            pdf_objeto(&p, "<< /ShadingType 1 /ColorSpace /DeviceRGB /Domain [-9 9 -9 9] /Matrix [%s] /Function 6 0 R >>", matriz);
            pdf_flujo(&p, fn[caso / 2], strlen(fn[caso / 2]), "/FunctionType 4 /Domain [-9 9 -9 9] /Range [0 1 0 1 0 1]");
            pdf_acabar(&p);
            bp_doc *d = pdf_abrir(&p);
            dibujar(d, 0, L, L, 1, px);
            for (int h = 2; h <= 8; h *= 2) {
                dibujar(d, 0, L, L, h, otra);
                hilos += memcmp(px, otra, sizeof(px)) != 0;
            }
            for (int k = 0; e <= 52 && k < 16; k++) {
                const int x0 = 5 + k % 4 * 67, y0 = 7 + k / 4 * 70;
                bp_render_opts o = {0};
                o.num_threads = 1;
                o.use_viewport = 1;
                o.vx0 = (double)x0 / L, o.vx1 = (double)(x0 + VW) / L;
                o.vy0 = (double)y0 / L, o.vy1 = (double)(y0 + VH) / L;
                COMPROBAR(bp_render_page(d, 0, VW, VH, &o, trozo) == 0, "no dibuja la ventana %d, %d", x0, y0);
                int mal = 0;
                for (int j = 0; j < VH; j++) mal |= memcmp(trozo + j * VW * 4, px + ((y0 + j) * L + x0) * 4, VW * 4);
                ventanas += mal != 0;
            }
            bp_close(d);
            pdf_liberar(&p);
        }
    }
    printf("desplazado: %d dibujos cambian con los hilos y %d ventanas no son la página\n", hilos, ventanas);
    COMPROBAR(hilos == 0 && ventanas == 0, "desplazado: %d dibujos cambian con los hilos y %d ventanas no son la página", hilos, ventanas);
}

/* /Domain empieza y acaba en centros de píxel, y el cm de la página deshace la /Matrix del sombreado: esas dos columnas también se pintan. */
static void borde_desplazado(void) {
    enum { L = 192 };
    static const int col[][2] = {{0, 191}, {3, 40}, {17, 18}, {50, 133}};
    static uint8_t px[L * L * 4];
    int mal = 0;
    for (int caso = 0; caso < 96; caso++) {
        const int escala = 10 << caso % 3, *c = col[caso / 3 % 4];
        const double lejos = pow(10.0, caso / 12);
        char pinta[120], dominio[120], sombreado[320], funcion[200];
        snprintf(pinta, sizeof(pinta), "%d 0 0 1 %.0f 0 cm /S1 sh", escala, escala * lejos);
        snprintf(dominio, sizeof(dominio), "%.10g %.10g 0 192", (c[0] + 0.5) / escala, (c[1] + 0.5) / escala);
        snprintf(sombreado, sizeof(sombreado), "<< /ShadingType 1 /ColorSpace /DeviceGray /Domain [%s] /Matrix [1 0 0 1 %.0f 0] /Function 6 0 R >>", dominio, -lejos);
        snprintf(funcion, sizeof(funcion), "/FunctionType 4 /Domain [%s] /Range [0 1]", dominio);
        pdf p = {0};
        pdf_arbol(&p, 1, 3, 1);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 192 192] /Contents 4 0 R /Resources << /Shading << /S1 5 0 R >> >> >>");
        pdf_contenido(&p, pinta);
        pdf_objeto(&p, "%s", sombreado);
        pdf_flujo(&p, "{ pop pop 0 }", 13, "%s", funcion);
        pdf_acabar(&p);
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, 0, L, L, 1, px);
        int distintas = 0;
        for (int x = 0; x < L; x++) distintas += (px[(96 * L + x) * 4] < 128) != (x >= c[0] && x <= c[1]);
        mal += distintas != 0;
        bp_close(d);
        pdf_liberar(&p);
    }
    printf("borde desplazado: %d de 96 dibujos sin sus columnas\n", mal);
    COMPROBAR(mal == 0, "borde desplazado: %d de 96 dibujos sin sus columnas", mal);
}

/* Sombreado de lado x lado puntos con z -> z^2 + c, de vueltas vueltas y radio^2 dado. */
static bp_doc *abrir_caso(pdf *p, int lado, int vueltas, int radio2, const char *ini, const char *cola, const char *matriz,
                          const char *dominio) {
    texto f = {0};
    poner(&f, "{ %s\n", ini);
    for (int i = 0; i < vueltas; i++)
        poner(&f, "2 copy dup mul exch dup mul add %d lt { 2 copy mul 2 mul 3 1 roll dup mul exch dup mul exch sub 4 index add"
                  " exch 3 index add 3 2 roll 1 add 3 1 roll } if\n", radio2);
    poner(&f, "pop pop 3 1 roll pop pop %s }", cola);
    pdf_arbol(p, 1, 3, 1);
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R"
                  " /Resources << /Shading << /S1 5 0 R >> >> >>", lado, lado);
    pdf_contenido(p, "/S1 sh");
    pdf_objeto(p, "<< /ShadingType 1 /ColorSpace /DeviceRGB /Domain [-4 4 -4 4] /Matrix [%s] /Function 6 0 R >>", matriz);
    texto d = {0};
    poner(&d, "/FunctionType 4 /Domain [%s] /Range [0 1 0 1 0 1]", dominio);
    pdf_flujo(p, f.b, f.n, "%s", d.b);
    pdf_acabar(p);
    free(f.b);
    free(d.b);
    return pdf_abrir(p);
}

/* 10000 vueltas, blanco fuera y negro dentro, en una ventana donde casi todo escapa entre las 1400 y las 10000. */
static void programa_largo(void) {
    enum { L = 48, V = 10000 };
    const double x0 = 0.16311158324960906, y0 = 0.56982304005084261, e = 1e-13 / L;
    static uint8_t px[L * L * 4];
    char matriz[200];
    snprintf(matriz, sizeof(matriz), "%.17g 0 0 %.17g %.17g %.17g", 1 / e, 1 / e, -x0 / e, -y0 / e);
    char cola[64];
    snprintf(cola, sizeof(cola), "%d eq { 0 0 0 } { 1 1 1 } ifelse", V);
    pdf p = {0};
    bp_doc *d = abrir_caso(&p, L, V, 4, "0 0 0", cola, matriz, "-4 4 -4 4");
    dibujar_igual(d, 0, L, px);
    bp_close(d);
    pdf_liberar(&p);
    int siempre = 0, sin_blanco = 0;
    for (int j = 0; j < L; j++) {
        for (int i = 0; i < L; i++) {
            const double u = x0 + (i + 0.5) * e, v = y0 + (L - j - 0.5) * e;
            bool escapa = true;
            for (int k = 0; k < 9 && escapa; k++) {
                const double cu = u * (1 + (k % 3 - 1) * 0x1p-52), cv = v * (1 + (k / 3 - 1) * 0x1p-52);
                double x = 0, y = 0;
                int n = 0;
                for (; n < V && x * x + y * y < 4; n++) {
                    const double t = 2 * x * y;
                    x = x * x - y * y + cu;
                    y = t + cv;
                }
                escapa = n < V;
            }
            siempre += escapa;
            sin_blanco += escapa && px[(j * L + i) * 4] != 255;
        }
    }
    printf("programa largo: %d de %d escapan siempre, %d sin su blanco\n", siempre, L * L, sin_blanco);
    COMPROBAR(siempre > L * L / 2 && sin_blanco * 200 <= siempre, "%d de %d que siempre escapan, sin su blanco", sin_blanco, siempre);
}

/* u = -2 justo y v casi 0: la cuenta de cada fila es la de siempre, aunque mover u la cambiaría. */
static void entrada_exacta(void) {
    enum { L = 32, V = 200 };
    static uint8_t px[L * L * 4];
    for (int caso = 0; caso < 2; caso++) {
        char matriz[200], cola[160];
        snprintf(matriz, sizeof(matriz), "%d 0 0 %d0000000000000000000000000000000000000000 %d 0", L, L, 3 * L);
        snprintf(cola, sizeof(cola), "dup %d eq { pop 0 0 0 } { dup 37 mul sin 0.5 mul 0.5 add exch dup 53 mul sin 0.5 mul 0.5 add"
                 " exch 71 mul sin 0.5 mul 0.5 add } ifelse", V);
        pdf p = {0};
        bp_doc *d = abrir_caso(&p, L, V, 16, caso ? "0 0 0" : "exch pop -2 exch 0 0 0", cola, matriz, caso ? "-2 4 -4 4" : "-4 4 -4 4");
        dibujar_igual(d, 0, L, px);
        bp_close(d);
        pdf_liberar(&p);
        int mal = 0, lejos = 0;
        for (int j = 0; j < L; j++) {
            const double v = (L - j - 0.5) / L * 1e-40;
            double x = 0, y = 0;
            int n = 0;
            for (; n < V && x * x + y * y < 16; n++) {
                const double t = 2 * x * y;
                x = x * x - y * y - 2;
                y = t + v;
            }
            lejos += n > 60 && n < 80;
            for (int i = 0; i < L; i++)
                for (int q = 0; q < 3; q++) {
                    if (fabs(px[(j * L + i) * 4 + q] - 255 * onda(n, q)) <= 1.01) continue;
                    mal++;
                    break;
                }
        }
        printf("entrada exacta, %s: %d de %d puntos con otro color\n", caso ? "del dominio" : "constante", mal, L * L);
        COMPROBAR(lejos == L && mal == 0, "u = -2 se ha movido: %d de %d mal", mal, L * L);
    }
}

int main(void) {
    /* (-0.7436447860, 0.1318252536) en la esquina de abajo a la izquierda, o en la de abajo a la derecha si está girada */
    const escena recta = {192, false, false, 19200000, 14277979.8912, -2531044.8691};
    const escena velo = {192, false, true, 19200000, 14277979.8912, -2531044.8691};
    const escena girada = {192, true, false, 19200000, 2531236.8691, 14277979.8912};
    const escena tercios = {250, false, false, 25000000, 18591119.65, -3295631.34};
    comprobar_escena("recta", &recta);
    comprobar_escena("a media opacidad", &velo);
    comprobar_escena("girada", &girada);
    comprobar_escena("a 96 / 125", &tercios);
    ultimos_bits();
    desplazado();
    borde_desplazado();
    programa_largo();
    entrada_exacta();
    return resultado("horizonte");
}
