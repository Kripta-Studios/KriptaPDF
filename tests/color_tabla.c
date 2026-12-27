/* SPDX-License-Identifier: AGPL-3.0-only */
/* El color de las muestras de una imagen, por tablas y sin repetir las que son iguales que la anterior (Kripta Studios). Una muestra
 * de 8 bits con valor v y una de 16 con 257 v dicen lo mismo (ISO 32000-1, 8.9.5.2: v / 255 = 257 v / 65535), así que la imagen en
 * 8 y en 16 bits, que no usa las tablas, tiene que dar los mismos bytes. DeviceCMYK, CalRGB, Lab y tintas, con /Decode y sin él, con
 * trozos lisos y con ruido, a la que le faltan datos, ampliada y reducida, derecha y girada. Y una imagen entera, que usa las tablas, sale igual que
 * la misma en tiras pequeñas, que hacen la cuenta, también con un /Decode en el que una muestra cae justo entre dos float. */
#include "prueba.h"

enum { LADO = 200, ANCHO = 90, ALTO = 80, COLORES = 6, SITIOS = 4, IMAGEN = 96 };

/* La imagen, de un punto por muestra, en tiras de ese alto. Con menos de 1024 muestras no hay tabla. */
static void a_tiras(const char *espacio, int comps, const char *decode, int alto, uint8_t *px) {
    texto c = {0};
    pdf p = {0};
    uint32_t azar = 12345;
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
        static uint8_t m[IMAGEN * IMAGEN * 4];
        const int n = IMAGEN * alto * comps;
        for (int k = 0; k < n; k++) {
            azar = azar * 1664525u + 1013904223u;
            m[k] = (uint8_t)(azar >> 24);
        }
        if (i == 0) memcpy(m, "\xad\x0f\xac\xe3", (size_t)comps); /* con el último /Decode de tiras, cae entre dos float */
        pdf_flujo(&p, m, (size_t)n, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 /ColorSpace %s %s",
                  IMAGEN, alto, espacio, decode);
    }
    pdf_acabar(&p);
    bp_doc *doc = pdf_abrir(&p);
    dibujar_igual(doc, 0, IMAGEN, px);
    bp_close(doc);
    pdf_liberar(&p);
    free(c.b);
}

static void tiras(void) {
    static const char *const decodes[] = {
        "", "1 0 1 0 1 0 1 0", "0.1 0.8 0 1 1.3 -0.2 0 0.5", "0 1 0.5 0.4991 1e30 0 1 1e-30",
        "0.5 1.2815816708035388 -1 32.380885034799576 0.5 0.99878845270723104 0.5 0.8423127744879042"};
    static uint8_t a[IMAGEN * IMAGEN * 4], b[IMAGEN * IMAGEN * 4];
    for (int i = 0; i < 10; i++) {
        const int comps = i & 1 ? 3 : 4;
        const char *espacio = i & 1 ? "[/CalRGB << /WhitePoint [0.9505 1 1.089] /Gamma [1.8 2.2 0.7] >>]" : "/DeviceCMYK";
        char decode[200] = "", numeros[160];
        snprintf(numeros, sizeof(numeros), "%s", decodes[i / 2]);
        if (comps == 3 && numeros[0]) { /* sin los dos últimos */
            *strrchr(numeros, ' ') = 0;
            *strrchr(numeros, ' ') = 0;
        }
        if (numeros[0]) snprintf(decode, sizeof(decode), "/Decode [%s]", numeros);
        a_tiras(espacio, comps, decode, IMAGEN, a);
        a_tiras(espacio, comps, decode, IMAGEN / 12, b);
        COMPROBAR(memcmp(a, b, sizeof(a)) == 0, "%d componentes, %s: entera y a tiras no salen igual", comps, decode);
    }
}

int main(void) {
    static const struct { const char *nombre, *espacio, *decode; int comps; } color[COLORES] = {
        {"CMYK", "/DeviceCMYK", "", 4},
        {"CMYK con /Decode", "/DeviceCMYK", "/Decode [1 0 0.2 0.9 0 1.5 -0.3 1]", 4},
        {"CalRGB", "[/CalRGB << /WhitePoint [0.9505 1 1.089] /Gamma [1.8 2.2 0.7] /Matrix [0.4497 0.2446 0.0252 0.3163 0.672 0.1412"
                   " 0.1845 0.0833 0.9227] >>]", "", 3},
        {"CalRGB con /Decode", "[/CalRGB << /WhitePoint [0.9505 1 1.089] /Gamma [2.2 2.2 2.2] >>]", "/Decode [0.9 0.1 0 1 1 0]", 3},
        {"Lab", "[/Lab << /WhitePoint [0.9642 1 0.8249] /Range [-100 100 -100 100] >>]", "", 3},
        {"tintas", "[/DeviceN [/A /B] /DeviceCMYK 3 0 R]", "", 2},
    };
    static const char funcion[] = "{ 2 copy mul 3 1 roll 0.5 mul exch 0 }";
    static const char *const matriz[SITIOS] = {"190 0 0 180 5 10", "150 60 -50 130 50 5", "39 0 0 -33 5 90", "31 13 -11 27 50 5"};
    static uint8_t m8[ANCHO * ALTO * 4], m16[ANCHO * ALTO * 8], px[2][LADO * LADO * 4];
    pdf p = {0};
    pdf_arbol(&p, 2 * SITIOS * COLORES, 4, 3);
    pdf_flujo(&p, funcion, sizeof(funcion) - 1, "/FunctionType 4 /Domain [0 1 0 1] /Range [0 1 0 1 0 1 0 1]");
    for (int i = 0; i < 2 * SITIOS * COLORES; i++) {
        const int c = i / (2 * SITIOS), n = color[c].comps, dieciseis = i & 1;
        uint32_t azar = 77;
        for (int k = 0; k < ANCHO * ALTO; k++) {
            const bool liso = k % ANCHO && k / ANCHO % 16 < 8 && k % 11; /* medias bandas, a trozos de once */
            for (int j = 0; j < n; j++) {
                azar = azar * 1664525u + 1013904223u;
                /* a veces solo cambia una componente */
                const uint8_t v = liso || (k > 0 && k % 5 == 1 && j != k % n) ? m8[(k - 1) * n + j] : (uint8_t)(azar >> 24);
                m8[k * n + j] = m16[2 * (k * n + j)] = m16[2 * (k * n + j) + 1] = v;
            }
        }
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << /XObject << /I %d 0 R >> >> >>",
                   LADO, LADO, 5 + 3 * i, 6 + 3 * i);
        texto t = {0};
        poner(&t, "%s cm /I Do", matriz[i / 2 % SITIOS]);
        pdf_contenido(&p, t.b);
        free(t.b);
        const size_t bytes = (size_t)(ANCHO * (ALTO - 3) - 7) * (size_t)n; /* a la imagen le faltan tres filas y siete muestras */
        pdf_flujo(&p, dieciseis ? m16 : m8, dieciseis ? 2 * bytes : bytes,
                  "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent %d /ColorSpace %s %s", ANCHO, ALTO,
                  dieciseis ? 16 : 8, color[c].espacio, color[c].decode);
    }
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    for (int i = 0; i < 2 * SITIOS * COLORES; i++) {
        dibujar_igual(d, i, LADO, px[i & 1]);
        if (!(i & 1)) continue;
        int mal = 0, tinta = 0;
        for (int k = 0; k < LADO * LADO * 4; k++) {
            mal += px[0][k] != px[1][k];
            tinta += px[0][k] < 250;
        }
        COMPROBAR(mal == 0, "%s, %s: %d bytes distintos con 8 y con 16 bits", color[i / (2 * SITIOS)].nombre, matriz[i / 2 % SITIOS], mal);
        COMPROBAR(tinta > (i / 2 % SITIOS < 2 ? LADO * LADO : 1000), "%s: casi en blanco", color[i / (2 * SITIOS)].nombre);
    }
    bp_close(d);
    pdf_liberar(&p);
    tiras();
    return resultado("color_tabla");
}
