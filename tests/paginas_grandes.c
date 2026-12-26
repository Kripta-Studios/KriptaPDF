/* SPDX-License-Identifier: AGPL-3.0-only */
/* Una página grande se dibuja igual en un aparato corriente que en uno con memoria de sobra (Kripta Studios): los grupos que pasan de un
 * cuarto del presupuesto y las imágenes reducidas con máscara, cuyas celdas pasan de un octavo, van por tramos de filas. */
#include "prueba.h"

static void presupuesto(const char *mib) {
#ifdef _WIN32
    _putenv_s("KRET_PDF_MEM_MB", mib);
#else
    setenv("KRET_PDF_MEM_MB", mib, 1);
#endif
}

enum { LADO = 800, PAGINAS = 5, MUESTRAS = 1700, MASCARA = 1300, LADO_REP = 1000, REPETIDAS = 40, GRUPOS = 5 };
static const char *const que[PAGINAS] = {"grupo no aislado", "grupo knockout", "grupo no aislado y knockout", "imagen con su máscara",
                                         "imagen con otra máscara"};

/* Curvas y rectas en coordenadas que no caen en píxeles enteros. */
static void dibujo(texto *t, int n) {
    for (int i = 0; i < n; i++) {
        const double x = 7.3 + (i * 37) % 170, y = 5.9 + (i * 53) % 172;
        poner(t, "%.2f %.2f %.2f rg %.3f %.3f m %.3f %.3f %.3f %.3f %.3f %.3f c %.3f %.3f l h f\n", (i % 5) / 5.0, (i % 7) / 7.0,
              (i % 3) / 3.0, x, y, x + 9.1, y + 1.7, x + 15.3, y + 8.2, x + 11.9, y + 17.4, x + 1.1, y + 12.6);
        poner(t, "%.2f w %.3f %.3f m %.3f %.3f l S\n", 0.3 + (i % 4) * 0.4, x, y + 3.3, x + 21.7, y + 6.1);
    }
}

static void imagen(pdf *p, int lado, int comps, const char *mas) {
    const size_t n = (size_t)lado * (size_t)lado * (size_t)comps;
    char *px = (char *)malloc(n);
    for (size_t i = 0; i < n; i++) px[i] = (char)((i * 7u + i / (size_t)lado * 13u) >> 3);
    pdf_flujo(p, px, n, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 /ColorSpace /Device%s %s", lado, lado,
              comps == 3 ? "RGB" : "Gray", mas);
    free(px);
}

static void hacer(pdf *p) {
    static const char *const pagina[PAGINAS] = {"/E gs /X13 Do", "/X14 Do", "/X15 Do", "181.3 0 0 183.7 8.1 7.9 cm /X16 Do",
                                                "181.3 0 0 183.7 8.1 7.9 cm /X17 Do"};
    texto f = {0};
    poner(&f, "/M gs\n");
    dibujo(&f, 60);
    pdf_arbol(p, PAGINAS, 3, 2);
    for (int i = 0; i < PAGINAS; i++) {
        pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Contents %d 0 R /Resources << /XObject << /X13 13 0 R /X14 14 0 R"
                      " /X15 15 0 R /X16 16 0 R /X17 17 0 R >> /ExtGState << /E << /ca 0.8 >> >> >> >>", 4 + 2 * i);
        texto c = {0};
        poner(&c, "1 0.9 0.7 rg 0 60 200 80 re f\n%s\n", pagina[i]);
        pdf_contenido(p, c.b);
        free(c.b);
    }
    for (int i = 0; i < 3; i++) {
        pdf_flujo(p, f.b, f.n, "/Type /XObject /Subtype /Form /BBox [0 0 200 200] /Resources << /ExtGState << /M << /BM /Multiply /ca 0.7 >> >> >>"
                               " /Group << /S /Transparency /I %s /K %s >>", i == 1 ? "true" : "false", i ? "true" : "false");
    }
    imagen(p, MUESTRAS, 3, "/SMask 18 0 R");
    imagen(p, MUESTRAS, 3, "/SMask 19 0 R");
    imagen(p, MUESTRAS, 1, "");
    imagen(p, MASCARA, 1, "");
    pdf_acabar(p);
    free(f.b);
}

/* Dentro de un grupo que va por tramos, un formulario del tamaño de la página que se repite un poco movido va directo o por su textura como si
 * el grupo se dibujara entero: hasta 60 niveles si se decide con el tamaño del tramo. Con 170 MB caben las mismas texturas que con 8.000. Y si
 * es un grupo que agota el presupuesto de la página, se agota en el mismo en todos los tramos. */
static void repetidos(void) {
    static uint8_t una[LADO_REP * LADO_REP * 4], otra[LADO_REP * LADO_REP * 4];
    static const char *const cual[3] = {"en un grupo no aislado", "en un grupo knockout", "que es un grupo, en otro"};
    for (int k = 0; k < 3; k++) {
        pdf p = {0};
        texto c = {0}, f = {0};
        poner(&c, "/M gs 0.3 0.6 0.9 rg 20 20 160 160 re f\n/N gs\n");
        for (int i = 0; i < REPETIDAS; i++) poner(&c, "q 1 0 0 1 %.2f %.2f cm /F Do Q\n", i * 0.123, i * 0.062);
        poner(&f, "%s0 .3 .1 rg 10 10.4 m 186.7 20 l 100 190 l h f .8 0 0 RG .43 w 6.7 166.7 m 193.3 30 l S\n", k == 2 ? "/M gs " : "");
        pdf_arbol(&p, 1, 3, 1);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Contents 4 0 R /Resources << /XObject << /G 5 0 R >> >> >>");
        pdf_contenido(&p, "1 0.9 0.7 rg 0 60 200 80 re f\n/G Do\n");
        pdf_flujo(&p, c.b, c.n, "/Type /XObject /Subtype /Form /BBox [0 0 200 200] /Resources << /XObject << /F 6 0 R >> /ExtGState << /M << /BM"
                                " /Multiply /ca 0.7 >> /N << /BM /Normal /ca 0.6 >> >> >> /Group << /S /Transparency /I %s /K %s >>", k == 1 ? "true" : "false",
                  k == 1 ? "true" : "false");
        pdf_flujo(&p, f.b, f.n, "/Type /XObject /Subtype /Form /BBox [0 0 200 200] /Resources << /ExtGState << /M << /BM /Multiply /ca 0.7 >> >> >> %s",
                  k == 2 ? "/Group << /S /Transparency /I false /K false >>" : "");
        pdf_acabar(&p);
        for (int m = 0; m < 2; m++) {
            presupuesto(m ? "170" : "8000");
            bp_doc *d = pdf_abrir(&p);
            dibujar(d, 0, LADO_REP, LADO_REP, 1, m ? otra : una);
            bp_close(d);
        }
        int mayor = 0;
        for (size_t j = 0; j < sizeof(una); j++) {
            const int dif = abs((int)una[j] - (int)otra[j]);
            if (dif > mayor) mayor = dif;
        }
        COMPROBAR(mayor <= 1, "formulario repetido, %s: hasta %d niveles", cual[k], mayor);
        pdf_liberar(&p);
        free(c.b);
        free(f.b);
    }
}

/* Varios grupos por tramos, con otros dentro solo arriba, que agotan entre todos el presupuesto de la página: los de dentro quedan cobrados
 * aunque el último tramo no los vea, y se agota en el mismo grupo que sin tramos. */
static void agotados(void) {
    static uint8_t una[LADO_REP * LADO_REP * 4], otra[LADO_REP * LADO_REP * 4];
    pdf p = {0};
    texto c = {0}, f = {0}, g = {0};
    poner(&c, "1 0.9 0.7 rg 0 60 200 80 re f\n");
    for (int i = 0; i < GRUPOS; i++) poner(&c, "q 1 0 0 1 %.1f 0 cm /G Do Q\n", i * 0.23);
    poner(&g, "/M gs 0.3 0.6 0.9 rg 20 20 160 160 re f\n");
    for (int i = 0; i < REPETIDAS; i++) poner(&g, "q 1 0 0 1 %.2f 0 cm /F Do Q\n", i * 0.1);
    poner(&f, "/M gs\n");
    dibujo(&f, 30);
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Contents 4 0 R /Resources << /XObject << /G 5 0 R >> >> >>");
    pdf_contenido(&p, c.b);
    pdf_flujo(&p, g.b, g.n, "/Type /XObject /Subtype /Form /BBox [0 0 200 200] /Resources << /XObject << /F 6 0 R >> /ExtGState << /M << /BM /Multiply"
                            " /ca 0.7 >> >> >> /Group << /S /Transparency /I false /K false >>");
    pdf_flujo(&p, f.b, f.n, "/Type /XObject /Subtype /Form /BBox [0 127 200 200] /Resources << /ExtGState << /M << /BM /Multiply /ca 0.7 >> >> >>"
                            " /Group << /S /Transparency /I false /K false >>");
    pdf_acabar(&p);
    for (int m = 0; m < 2; m++) {
        presupuesto(m ? "170" : "8000");
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, 0, LADO_REP, LADO_REP, 1, m ? otra : una);
        bp_close(d);
    }
    int malos = 0, mayor = 0;
    for (size_t j = 0; j < sizeof(una); j++) {
        const int dif = abs((int)una[j] - (int)otra[j]);
        malos += dif > 1;
        if (dif > mayor) mayor = dif;
    }
    COMPROBAR(malos == 0, "grupos que agotan el presupuesto: %d canales a mas de un nivel, hasta %d", malos, mayor);
    pdf_liberar(&p);
    free(c.b);
    free(f.b);
    free(g.b);
}

int main(void) {
    static uint8_t bien[PAGINAS][LADO * LADO * 4], im[LADO * LADO * 4];
    pdf p = {0};
    hacer(&p);
    for (int k = 0; k < 2; k++) {
        presupuesto(k ? "100" : "8000"); /* 800 x 800 a 100 MB es como 5.000 x 5.000 a 4 GB */
        for (int hilos = 1; hilos <= 4; hilos += 3) {
            bp_doc *d = pdf_abrir(&p);
            for (int i = 0; i < PAGINAS; i++) {
                uint8_t *px = k == 0 && hilos == 1 ? bien[i] : im;
                dibujar(d, i, LADO, LADO, hilos, px);
                if (px != im) continue;
                size_t distintos = 0;
                int mayor = 0;
                for (size_t j = 0; j < sizeof(im); j++) {
                    const int dif = abs((int)im[j] - (int)bien[i][j]);
                    distintos += dif > 0;
                    if (dif > mayor) mayor = dif;
                }
                /* Las coordenadas se redondean desde el origen de cada tramo: algún canal suelto puede salir a un nivel. */
                COMPROBAR(mayor <= 1 && distintos <= 40, "%s, %s MB y %d hilos: %zu canales distintos, hasta %d niveles", que[i],
                          k ? "100" : "8000", hilos, distintos, mayor);
            }
            bp_close(d);
        }
    }
    pdf_liberar(&p);
    repetidos();
    agotados();
    return resultado("paginas_grandes");
}
