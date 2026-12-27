/* SPDX-License-Identifier: AGPL-3.0-only */
/* Las tablas de color que ahorran cuentas dan lo mismo que las cuentas, y no se hacen de más (Kripta Studios).
 * Un sombreado axial que ocupa pocas filas solo calcula los colores que puede necesitar: pintado a trozos sale igual que de
 * una vez, y miles de sombreados de dos píxeles con una función larga no cuestan una tabla entera cada uno. Los que calcula son
 * los que se leen aunque quien pinta redondee de otra forma, también con matrices casi singulares. Una imagen CMYK de
 * 8 bits saca de una tabla el sitio de cada tinta: sale igual que la misma imagen en tiras pequeñas, que hacen la cuenta. */
#include <math.h>
#include <time.h>

#include "bp_internal.h"
#include "prueba.h"

#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define CON_SANEADOR 1
#endif
#endif
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__) || defined(CON_SANEADOR)
#define TOPE 20.0 /* segundos de CPU */
#define MUCHOS 600 /* con ASan o TSan, la función de tinta va entre 10 y 30 veces más despacio */
#else
#define TOPE 2.0
#define MUCHOS 6000
#endif

enum { LADO = 320, TIRA = 11, IMAGEN = 96 };

/* La función de tinta: 160 veces la mitad más la mitad, y el tono pasa a CMYK. */
static void tinta(pdf *p) {
    texto f = {0};
    poner(&f, "{ ");
    for (int i = 0; i < 160; i++) poner(&f, "dup 0.5 mul exch 0.5 mul add ");
    poner(&f, "dup 1 exch sub exch dup dup mul exch 0.3 mul 0.1 }");
    pdf_flujo(p, f.b, f.n, "/FunctionType 4 /Domain [0 1] /Range [0 1 0 1 0 1 0 1]");
    free(f.b);
}

static bp_doc *con_sombreado(pdf *p, const char *tipo, const texto *contenido) {
    pdf_arbol(p, 1, 3, 1);
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /Shading << /S 5 0 R /B 7 0 R >> >> >>",
               LADO, LADO);
    pdf_flujo(p, contenido->b, contenido->n, "%s", "");
    pdf_objeto(p, "<< %s /ColorSpace [/Separation /Oro /DeviceCMYK 6 0 R]"
                  " /Function << /FunctionType 2 /Domain [0 1] /C0 [0] /C1 [1] /N 1.7 >> >>", tipo);
    tinta(p);
    pdf_objeto(p, "<< %s /ColorSpace [/Separation /Oro /DeviceCMYK 6 0 R]"
                  " /Function << /FunctionType 2 /Domain [0 1] /C0 [1] /C1 [0] /N 0.6 >> >>", tipo);
    pdf_acabar(p);
    return pdf_abrir(p);
}

/* Debajo va siempre otro con los colores al revés: si falta una entrada de la tabla, sale la suya y se nota. */
static void a_trozos(const char *tipo, int ancho) {
    static uint8_t entero[LADO * LADO * 4], tiras[LADO * LADO * 4];
    texto c = {0};
    poner(&c, "q 0 1 %d %d re W n /B sh /S sh Q", LADO, LADO - 1);
    pdf p = {0};
    bp_doc *doc = con_sombreado(&p, tipo, &c);
    dibujar_igual(doc, 0, LADO, entero);
    bp_close(doc);
    pdf_liberar(&p);
    c.n = 0;
    for (int y = 1; y < LADO; y += TIRA)
        for (int x = 0; x < LADO; x += ancho)
            poner(&c, "q %d %d %d %d re W n /B sh /S sh Q\n", x, y, ancho, y + TIRA < LADO ? TIRA : LADO - y);
    p = (pdf){0};
    doc = con_sombreado(&p, tipo, &c);
    dibujar_igual(doc, 0, LADO, tiras);
    bp_close(doc);
    pdf_liberar(&p);
    free(c.b);
    int distintos = 0, colores = 0;
    for (int i = 0; i < LADO * LADO; i++) {
        distintos += memcmp(entero + 4 * i, tiras + 4 * i, 4) != 0;
        colores += i > 0 && memcmp(entero + 4 * i, entero + 4 * i - 4, 4) != 0;
    }
    COMPROBAR(distintos == 0, "%.40s: a trozos de %d cambian %d puntos", tipo, ancho, distintos);
    COMPROBAR(colores > 1, "%.40s: no se ve el degradado", tipo);
}

static void muchos_pequenos(void) {
    static uint8_t px[LADO * LADO * 4];
    texto c = {0};
    for (int i = 0; i < MUCHOS; i++)
        poner(&c, "q %d %d 2 2 re W n /S sh Q\n", 4 * (i % (LADO / 4)), 4 * (i / (LADO / 4)));
    pdf p = {0};
    bp_doc *doc = con_sombreado(&p, "/ShadingType 2 /Coords [0 0 320 0] /Extend [true true]", &c);
    const clock_t antes = clock();
    dibujar(doc, 0, LADO, LADO, 1, px);
    const double t = (double)(clock() - antes) / CLOCKS_PER_SEC;
    COMPROBAR(t < TOPE, "%d sombreados pequeños: %.2f s de CPU", MUCHOS, t);
    bp_close(doc);
    pdf_liberar(&p);
    free(c.b);
}

static uint64_t semilla;

static double azar(void) { /* de 0 a 1 */
    semilla ^= semilla << 13;
    semilla ^= semilla >> 7;
    semilla ^= semilla << 17;
    return (double)(semilla >> 11) * 0x1p-53;
}

static double azar10(double cifras) { return (2.0 * azar() - 1.0) * pow(10.0, cifras * azar()); }

/* a b + c d, según qué producto se redondee: lo que puede hacer cada compilador. */
static double suma(double a, double b, double c, double d, bool primero) {
    return primero ? fma(c, d, a * b) : fma(a, b, c * d);
}

static bool inversa(bp_mat m, bp_mat *v, bool primero) {
    const double det = suma(m.a, m.d, -m.b, m.c, primero);
    if (!(fabs(det) >= 1e-300)) return false;
    v->a = m.d / det;
    v->b = -m.b / det;
    v->c = -m.c / det;
    v->d = m.a / det;
    v->e = -suma(v->a, m.e, v->c, m.f, primero);
    v->f = -suma(v->b, m.e, v->d, m.f, primero);
    return isfinite(v->e) && isfinite(v->f);
}

/* Matrices al azar, muchas casi singulares, enormes o con un desplazamiento enorme: cada entrada que se lee, redondeando de
 * las dos formas, tiene que estar marcada. */
static void entradas_marcadas(void) {
    enum { N = 1024 };
    static bool usa[N + 1];
    int a_partes = 0, sin_marcar = 0;
    for (int i = 0; i < 20000; i++) {
        semilla = 0x9E3779B97F4A7C15u * (uint64_t)(i + 1);
        for (int k = 0; k < 4; k++) azar();
        const int w = 1 + (int)(400.0 * azar()), y0 = (int)(300.0 * azar()), y1 = y0 + 1 + (int)(12.0 * azar());
        bp_mat m = {azar10(3), azar10(3), azar10(3), azar10(3), azar10(i & 2 ? 14 : 3), azar10(i & 2 ? 14 : 3)}, v;
        if (i & 1) {
            const double q = azar10(1), cerca = pow(10.0, -15.0 * azar());
            m.c = m.a * q * (1.0 + cerca * azar10(1));
            m.d = m.b * q * (1.0 + cerca * azar10(1));
        }
        const bool en_nodos = i % 8 == 0; /* cada columna, justo en una entrada: solo el margen da también la de antes */
        if (en_nodos) {
            m.c = -m.b;
            m.d = m.a;
        }
        if (i & 4) { /* con el coeficiente mayor en un millón */
            const double g = 1e6 / fmax(fmax(fabs(m.a), fabs(m.b)), fmax(fabs(m.c), fabs(m.d)));
            m.a *= g;
            m.b *= g;
            m.c *= g;
            m.d *= g;
        }
        if (!inversa(m, &v, false)) continue;
        /* el centro de un punto que se ve, dentro del degradado */
        const double x = floor(w * azar()) + 0.5, y = floor(y0 + (y1 - y0) * azar()) + 0.5;
        const double cifras = i & 8 ? -9.0 * azar() : 6.0 * azar() - 2.0; /* la mitad de los ejes, diminutos */
        const double largo = (fabs(v.a) + fabs(v.b) + fabs(v.c) + fabs(v.d)) * pow(10.0, cifras);
        double dx = largo * azar10(1), dy = largo * azar10(1);
        double x0 = v.a * x + v.c * y + v.e - dx * azar(), y0_c = v.b * x + v.d * y + v.f - dy * azar();
        if (en_nodos) {
            const double columnas = (double)(N - 1) / (1 + i / 8 % 9);
            x0 = v.a * 0.5 + v.c * (y0 + 0.5) + v.e;
            y0_c = v.b * 0.5 + v.d * (y0 + 0.5) + v.f;
            dx = v.a * columnas;
            dy = v.b * columnas;
        }
        const double coords[4] = {x0, y0_c, x0 + dx, y0_c + dy};
        if (!kripta_axial_entradas(coords, m, NULL, w, y0, y1, N, usa)) continue;
        a_partes++;
        for (int forma = 0; forma < 2; forma++) {
            if (!inversa(m, &v, forma != 0)) continue;
            const double ex = coords[2] - coords[0], ey = coords[3] - coords[1], den = suma(ex, ex, ey, ey, forma != 0);
            const double por_x = suma(v.a, ex, v.b, ey, forma != 0) / den, por_y = suma(v.c, ex, v.d, ey, forma != 0) / den;
            const double base = suma(v.e - x0, ex, v.f - y0_c, ey, forma != 0) / den;
            for (int py = y0; py < y1; py++) {
                for (int px = 0; px < w; px++) {
                    const double t = fmin(fmax(base + (px + 0.5) * por_x + (py + 0.5) * por_y, 0.0), 1.0);
                    const int k = (int)(float)(t * (N - 1));
                    sin_marcar += !usa[k] || (k < N - 1 && !usa[k + 1]);
                }
            }
        }
    }
    COMPROBAR(sin_marcar == 0, "%d lecturas de colores sin calcular en %d degradados", sin_marcar, a_partes);
    COMPROBAR(a_partes > 1000, "solo %d degradados a partes", a_partes);
}

/* La imagen, de un punto por muestra, en tiras de ese alto; a la última le faltan esos bytes. Con menos de 1024 muestras no hay
 * tabla: se hace la cuenta. */
static void imagen(int alto, const char *decode, int faltan, uint8_t *px) {
    texto c = {0};
    pdf p = {0};
    uint32_t s = 12345;
    const int tiras = IMAGEN / alto;
    pdf_arbol(&p, 1, 3, 1);
    pdf_abrir_objeto(&p);
    poner(&p.t, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /XObject <<", IMAGEN, IMAGEN);
    for (int i = 0; i < tiras; i++) {
        poner(&p.t, " /I%d %d 0 R", i, 5 + i);
        poner(&c, "q %d 0 0 %d 0 %d cm /I%d Do Q\n", IMAGEN, alto, IMAGEN - alto * (i + 1), i);
    }
    poner(&p.t, " >> >> >>\nendobj\n");
    pdf_flujo(&p, c.b, c.n, "%s", "");
    for (int i = 0; i < tiras; i++) {
        texto d = {0};
        for (int k = 0; k < IMAGEN * alto * 4; k++) {
            s = s * 1664525u + 1013904223u;
            const char v = (char)(s >> 24);
            anadir(&d, &v, 1);
        }
        if (i == 0) memcpy(d.b, "\xad\x0f\xac\xe3", 4); /* con el último /Decode de main, cae entre dos float */
        if (i == tiras - 1) d.n -= (size_t)faltan;
        pdf_flujo(&p, d.b, d.n, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 /ColorSpace /DeviceCMYK %s",
                  IMAGEN, alto, decode);
        free(d.b);
    }
    pdf_acabar(&p);
    bp_doc *doc = pdf_abrir(&p);
    dibujar_igual(doc, 0, IMAGEN, px);
    bp_close(doc);
    pdf_liberar(&p);
    free(c.b);
}

int main(void) {
    static const char *const tipos[] = {
        "/ShadingType 2 /Coords [30 20 280 300] /Extend [true true]",
        "/ShadingType 2 /Coords [30 20 280 300] /Domain [0.2 0.7] /BBox [10 10 300 310]",
        "/ShadingType 2 /Coords [170 0 150 0] /Extend [true true]",
        "/ShadingType 2 /Coords [0 160.25 0 161.5] /Extend [true false]",
        "/ShadingType 3 /Coords [160 160 0 160 160 150] /Extend [true true]",
        "/ShadingType 3 /Coords [120 160 10 200 170 140] /Extend [false true]"};
    for (size_t i = 0; i < sizeof(tipos) / sizeof(tipos[0]); i++) {
        a_trozos(tipos[i], LADO);
        if (i < 4) a_trozos(tipos[i], 8); /* los radiales hacen siempre la tabla entera */
    }
    muchos_pequenos();
    entradas_marcadas();
    static const char *const decodes[] = {"", "/Decode [1 0 1 0 1 0 1 0]", "/Decode [0.1 0.8 0 1 1.3 -0.2 0 0.5]",
                                          "/Decode [0 1 0.5 0.4991 1e30 0 1 1e-30]", "/Decode [-200 200 0 1 90 -7 0 1]",
                                          "/Decode [0.5 1.2815816708035388 -1 32.380885034799576 0.5 0.99878845270723104 0.5 0.8423127744879042]"};
    static uint8_t a[IMAGEN * IMAGEN * 4], b[IMAGEN * IMAGEN * 4];
    for (int i = 0; i < 12; i++) {
        const int faltan = i % 2 ? 4 * IMAGEN + 4 * 30 + 2 : 0; /* una fila y parte de otra, hasta media muestra */
        imagen(IMAGEN, decodes[i / 2], faltan, a);
        imagen(IMAGEN / 12, decodes[i / 2], faltan, b);
        COMPROBAR(memcmp(a, b, sizeof(a)) == 0, "CMYK con %s, sin %d bytes: entera y a tiras no salen igual", decodes[i / 2], faltan);
    }
    return resultado("tablas_color");
}
