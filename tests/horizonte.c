/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los puntos cuya cuenta depende del redondeo (Kripta Studios; kp3_horizonte): un sombreado de función tipo 4 con
 * z -> z^2 + c junto al borde del conjunto de Mandelbrot. Aquí se calcula aparte cada píxel MUESTRAS veces, moviendo el punto
 * de partida en su última cifra. Donde todas dan la misma cuenta, el color tiene que ser el suyo; donde se llevan tres
 * vueltas como mucho, el de una de ellas, no una mezcla. En los demás, lo que se dibuja tiene que quedar bastante más cerca
 * de la media que un cálculo suelto, y también que la media de dos. A media opacidad sobre un fondo, lo mismo mezclado una
 * sola vez, aunque esos puntos se pinten dos veces. Con otra paleta, blanco fuera y negro dentro, los
 * puntos que escapan siempre salen blancos aunque su cuenta baile; también con un programa más largo que el tope de la
 * repetición. Una entrada exacta (u = -2, constante o recortada por el dominio) no se mueve: la cuenta es la de siempre.
 * Y todo, igual con 1 y con 8 hilos. Sale con 0 si va bien. */
#include "prueba.h"

#include <math.h>

enum { LADO = 192, VUELTAS = 1000, MUESTRAS = 48 };

static const double X0 = -0.7436447860, Y0 = 0.1318252536, ESCALA = 1e-5 / LADO;

static int cuenta(double u, double v) {
    double x = 0, y = 0;
    int n = 0;
    while (n < VUELTAS && x * x + y * y < 4) {
        const double t = 2 * x * y;
        x = x * x - y * y + u;
        y = t + v;
        n++;
    }
    return n;
}

static double onda(int n, int k) {
    static const double paso[3] = {37, 53, 71}; /* grados por vuelta */
    return 0.5 + 0.5 * sin(fmod(n * paso[k], 360) * (3.14159265358979323846 / 180));
}

static double canal(int n, int k) { return n == VUELTAS ? 0 : onda(n, k); }

static pdf hacer(bool dos_colores, bool velo) {
    texto f = {0};
    poner(&f, "{ 0 0 0\n");
    for (int i = 0; i < VUELTAS; i++)
        poner(&f, "2 copy dup mul exch dup mul add 4 lt { 2 copy mul 2 mul 3 1 roll dup mul exch dup mul exch sub 4 index add"
                  " exch 3 index add 3 2 roll 1 add 3 1 roll } if\n");
    if (dos_colores) poner(&f, "pop pop 3 1 roll pop pop %d eq { 0 0 0 } { 1 1 1 } ifelse }", VUELTAS);
    else poner(&f, "pop pop 3 1 roll pop pop dup %d eq { pop 0 0 0 } { dup 37 mul sin 0.5 mul 0.5 add exch dup 53 mul sin 0.5 mul"
              " 0.5 add exch 71 mul sin 0.5 mul 0.5 add } ifelse }", VUELTAS);
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R"
                   " /Resources << /Shading << /S1 5 0 R >> /ExtGState << /V << /ca 0.5 >> >> >> >>", LADO, LADO);
    pdf_contenido(&p, velo ? "0.2 0.6 1 rg 0 0 1000 1000 re f /V gs /S1 sh" : "/S1 sh");
    pdf_objeto(&p, "<< /ShadingType 1 /ColorSpace /DeviceRGB /Domain [-0.75 -0.74 0.13 0.14]"
                   " /Matrix [%.12f 0 0 %.12f %.12f %.12f] /Function 6 0 R >>", 1 / ESCALA, 1 / ESCALA, -X0 / ESCALA, -Y0 / ESCALA);
    pdf_flujo(&p, f.b, f.n, "/FunctionType 4 /Domain [-3 3 -3 3] /Range [0 1 0 1 0 1]");
    pdf_acabar(&p);
    free(f.b);
    return p;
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
    uint8_t *px = (uint8_t *)malloc((size_t)LADO * LADO * 4);
    uint8_t *bn = (uint8_t *)malloc((size_t)LADO * LADO * 4);
    uint8_t *ve = (uint8_t *)malloc((size_t)LADO * LADO * 4);
    if (!px || !bn || !ve) return 1;
    for (int k = 0; k < 3; k++) {
        pdf p = hacer(k == 1, k == 2);
        bp_doc *d = pdf_abrir(&p);
        dibujar_igual(d, 0, LADO, k == 0 ? px : k == 1 ? bn : ve);
        bp_close(d);
        pdf_liberar(&p);
    }

    int sin_velo = 0;
    for (int i = 0; i < LADO * LADO * 4; i++) {
        static const double fondo[4] = {51, 153, 255, 255};
        sin_velo += fabs(ve[i] - (px[i] + fondo[i % 4]) / 2) > 1.01;
    }
    COMPROBAR(sin_velo == 0, "a media opacidad, %d valores no son la mezcla con el fondo", sin_velo);

    int firmes = 0, mal = 0, dudosos = 0, fuera = 0, manchados = 0, cerca = 0, mezclas = 0;
    double suelto = 0, pareja = 0, dibujado = 0;
    for (int j = 0; j < LADO; j++) {
        for (int i = 0; i < LADO; i++) {
            const double u = X0 + (i + 0.5) * ESCALA, v = Y0 + (LADO - j - 0.5) * ESCALA;
            const uint8_t *c = px + ((size_t)j * LADO + (size_t)i) * 4;
            int n[MUESTRAS];
            bool igual = true, escapa = true;
            int menor = VUELTAS, mayor = 0;
            for (int k = 0; k < MUESTRAS; k++) {
                n[k] = cuenta(u * (1 + (k % 7 - 3) * 0x1p-52), v * (1 + (k / 7 - 3) * 0x1p-52));
                igual = igual && n[k] == n[0];
                escapa = escapa && n[k] < VUELTAS;
                if (n[k] < menor) menor = n[k];
                if (n[k] > mayor) mayor = n[k];
            }
            double media[3] = {0}, e = 0;
            for (int q = 0; q < 3; q++) {
                for (int k = 0; k < MUESTRAS; k++) media[q] += 255 * canal(n[k], q) / MUESTRAS;
                e = fmax(e, fabs(c[q] - media[q]));
            }
            if (igual) {
                firmes++;
                mal += e > 1.01;
                continue;
            }
            dudosos++;
            fuera += escapa;
            manchados += escapa && bn[((size_t)j * LADO + (size_t)i) * 4] != 255;
            if (mayor - menor <= 3) {
                bool una = false;
                for (int m = menor; m <= mayor; m++)
                    una = una || (fabs(c[0] - 255 * canal(m, 0)) < 1.01 && fabs(c[1] - 255 * canal(m, 1)) < 1.01 &&
                                  fabs(c[2] - 255 * canal(m, 2)) < 1.01);
                cerca++;
                mezclas += !una;
                continue;
            }
            for (int q = 0; q < 3; q++) {
                dibujado += fabs(c[q] - media[q]);
                for (int k = 0; k < MUESTRAS; k++) {
                    const double x = 255 * canal(n[k], q), y = 255 * canal(n[(k + MUESTRAS / 2) % MUESTRAS], q);
                    suelto += fabs(x - media[q]) / MUESTRAS;
                    pareja += fabs((x + y) / 2 - media[q]) / MUESTRAS;
                }
            }
        }
    }
    const int lejos = dudosos - cerca;
    printf("firmes %d (mal %d), dudosos %d, lejos %d: a la media, dibujado %.2f, la media de dos %.2f, un cálculo suelto %.2f\n",
           firmes, mal, dudosos, lejos, dibujado / (3 * lejos + 1), pareja / (3 * lejos + 1), suelto / (3 * lejos + 1));
    COMPROBAR(firmes > LADO * LADO / 2 && dudosos > LADO * LADO / 100, "la escena no sirve");
    COMPROBAR(mal * 500 <= firmes, "%d de %d píxeles firmes con otro color", mal, firmes);
    COMPROBAR(dibujado < 0.8 * suelto, "donde la cuenta depende del redondeo, tan lejos de la media como un cálculo suelto");
    printf("en blanco y negro: %d dudosos que siempre escapan, %d sin su blanco\n", fuera, manchados);
    COMPROBAR(fuera > 100 && manchados * 50 <= fuera, "%d de %d que siempre escapan, sin su blanco", manchados, fuera);
    printf("con cuentas a tres vueltas o menos: %d, %d con un color que no es de ninguna\n", cerca, mezclas);
    COMPROBAR(cerca > 20 && mezclas * 50 <= cerca, "%d de %d mezclan cuentas casi iguales", mezclas, cerca);
    COMPROBAR(dibujado < 0.7 * pareja, "con el repaso, no bastante mejor que la media de dos");
    free(px);
    free(bn);
    free(ve);
    programa_largo();
    entrada_exacta();
    return resultado("horizonte");
}
