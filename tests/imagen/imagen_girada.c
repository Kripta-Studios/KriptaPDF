/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las imágenes giradas o inclinadas sin reducir, que se pintan por filas desde una tabla de sus muestras (Kripta Studios).
 * Cada una, girada un cuarto de vuelta, contra otra recta que ya trae las muestras giradas; inclinada una milmillonésima, contra la
 * recta; e inclinada tres grados, con 1, 2 y 8 hilos, igual. RGB, de paleta y de gris con máscara de su medida, opacas y con alfa y
 * modo de fusión, enteras y con la página cortada por una ventana. Con 1, 2 y 4 bits por muestra, recta e inclinada, igual que la misma
 * con 8. Y una de más de cuatro millones de muestras: también igual que con 8, y a un nivel como mucho de la misma en cuatro trozos.
 * Se guardan para el lienzo diferido, y sus filas, pintadas a trozos, dejan los mismos float que pintarlas enteras; en la página,
 * con las que la tapan por mucho o por poco, o casi, sale lo mismo con más hilos, y en su orden. Sale con 0 si todo va bien. */
#include "bp_internal.h"
#include "prueba.h"

enum { LADO = 120, IW = 37, IH = 26, NT = 3, NL = 3 };
typedef enum forma { RECTA, CASI, CUARTO, YA_GIRADA, INCLINADA, NF } forma;

static uint8_t muestra(int tipo, int x, int y, int c) {
    unsigned s = (unsigned)(x / 3 * 7919 + y / 2 * 104729 + c * 31 + tipo * 17 + 5) * 1103515245u + 12345u;
    return tipo == 1 ? (uint8_t)((s >> 20) & 3u) : (uint8_t)(s >> 16);
}

/* Las muestras, de comps componentes, tal cual o con el cuarto de vuelta ya dado. */
static size_t llenar(uint8_t *o, int tipo, int comps, bool girada) {
    const int w = girada ? IH : IW, h = girada ? IW : IH;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            for (int c = 0; c < comps; c++) o[(y * w + x) * comps + c] = girada ? muestra(tipo, IW - 1 - y, x, c) : muestra(tipo, x, y, c);
    return (size_t)w * (size_t)h * (size_t)comps;
}

/* Una página por tipo de imagen y forma, y otra vez con alfa y Multiply. */
static bp_doc *documento(pdf *p) {
    static uint8_t d[IW * IH * 3];
    static const char *const en[NF] = {
        "91.3 0 0 67.9 9.37 14.21 cm", "91.3 0.000000001 0 67.9 9.37 14.21 cm", "0 91.3 -67.9 0 81.27 14.21 cm",
        "67.9 0 0 91.3 13.37 14.21 cm", "91.174880 4.778277 -3.553609 67.806946 15.37 14.21 cm"};
    pdf_arbol(p, NT * NF * 2, 3, 4);
    for (int k = 0; k < NT * NF * 2; k++) {
        const int tipo = k % NT, f = k / NT % NF;
        const bool mezcla = k >= NT * NF, girada = f == YA_GIRADA;
        pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << /XObject << /I %d 0 R >>"
                      " /ExtGState << /G << /ca 0.6 /BM /Multiply >> >> >> >>", LADO, LADO, 4 + 4 * k, 5 + 4 * k);
        char c[200];
        const int n = snprintf(c, sizeof(c), "0.8 0.9 1 rg 0 0 120 120 re f %s %s /I Do", mezcla ? "/G gs" : "", en[f]);
        pdf_flujo(p, c, (size_t)n, "%s", "");
        const size_t bytes = llenar(d, tipo, tipo == 0 ? 3 : 1, girada);
        char mas[40] = "";
        if (tipo == 2) snprintf(mas, sizeof(mas), "/SMask %d 0 R", 6 + 4 * k);
        pdf_flujo(p, d, bytes, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 /Interpolate true /ColorSpace %s %s",
                  girada ? IH : IW, girada ? IW : IH,
                  tipo == 0 ? "/DeviceRGB" : tipo == 1 ? "[/Indexed /DeviceRGB 3 <10C04060209FF0E015803090>]" : "/DeviceGray", mas);
        const size_t mascara = llenar(d, 3, 1, girada);
        pdf_flujo(p, d, mascara, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 /Interpolate true"
                  " /ColorSpace /DeviceGray", girada ? IH : IW, girada ? IW : IH);
    }
    pdf_acabar(p);
    return pdf_abrir(p);
}

static void profundidades(void) {
    enum { PW = 203, PH = 141, PL = 500, NB = 4, FORMAS = 3 };
    static const int bits[NB] = {8, 4, 2, 1};
    static const char *const en[FORMAS] = {"109.93 0 0 95.94 5 9 cm", "-109.93 0 0 95.94 115.2 -11.7 cm", "109.93 3.84 -3.35 95.94 7 9 cm"};
    static uint8_t d[PW * PH], a[PL * PL * 4], b[PL * PL * 4];
    pdf p = {0};
    pdf_arbol(&p, NB * FORMAS, 3, 3);
    for (int k = 0; k < NB * FORMAS; k++) {
        const int bpc = bits[k % NB];
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 120 120] /Contents %d 0 R /Resources << /XObject << /I %d 0 R >> >> >>",
                   4 + 3 * k, 5 + 3 * k);
        char c[200];
        const int m = snprintf(c, sizeof(c), "0.8 0.9 1 rg 0 0 120 120 re f %s /I Do", en[k / NB]);
        pdf_flujo(&p, c, (size_t)m, "%s", "");
        const size_t fila = ((size_t)PW * (size_t)bpc + 7u) / 8u;
        memset(d, 0, sizeof(d));
        for (int y = 0; y < PH; y++)
            for (int x = 0; x < PW; x++)
                d[(size_t)y * fila + (size_t)x * (size_t)bpc / 8u] |= (uint8_t)((muestra(1, x, y, 0) & 1u) << (8 - bpc - x * bpc % 8));
        pdf_flujo(&p, d, fila * PH, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent %d /Interpolate true"
                  " /ColorSpace [/Indexed /DeviceRGB 1 <10C040F0E015>]", PW, PH, bpc);
    }
    pdf_acabar(&p);
    bp_doc *doc = pdf_abrir(&p);
    for (int k = 0; k < NB * FORMAS; k++) {
        for (int h = 1; h <= 8; h *= 8) {
            dibujar(doc, k, PL, PL, h, k % NB || h > 1 ? b : a);
            COMPROBAR((k % NB == 0 && h == 1) || memcmp(a, b, sizeof(a)) == 0, "de %d bits, forma %d, con %d hilos: no sale como la de 8",
                      bits[k % NB], k / NB, h);
        }
    }
    bp_close(doc);
    pdf_liberar(&p);
}

/* Una página por profundidad, y otra vez en cuatro trozos: la imagen, de 4,6 millones de muestras, inclinada. */
enum { GW = 2304, GH = 2000, GL = 1700, NB = 4 };
static void grandes(void) {
    static uint8_t d[GW * GH], a[GL * GL * 4], b[GL * GL * 4];
    static const int bits[NB] = {8, 4, 2, 1};
    const size_t n = sizeof(a);
    pdf p = {0};
    pdf_arbol(&p, NB * 2, 3, 3);
    for (int k = 0; k < NB * 2; k++) {
        const int bpc = bits[k % NB];
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 120 120] /Contents %d 0 R /Resources << /XObject << /I %d 0 R >> >> >>",
                   4 + 3 * k, 5 + 3 * k);
        const char *im = "109.93 3.84 -3.35 95.94 7 9 cm /I Do Q";
        char c[600];
        const int m = k < NB ? snprintf(c, sizeof(c), "0.8 0.9 1 rg 0 0 120 120 re f q %s", im)
                             : snprintf(c, sizeof(c), "0.8 0.9 1 rg 0 0 120 120 re f q 0 0 60 60 re W n %s q 60 0 60 60 re W n %s"
                                        " q 0 60 60 60 re W n %s q 60 60 60 60 re W n %s", im, im, im, im);
        pdf_flujo(&p, c, (size_t)m, "%s", "");
        const size_t fila = (size_t)GW * (size_t)bpc / 8u;
        memset(d, 0, sizeof(d));
        for (int y = 0; y < GH; y++)
            for (int x = 0; x < GW; x++)
                d[(size_t)y * fila + (size_t)x * (size_t)bpc / 8u] |= (uint8_t)((muestra(1, x, y, 0) & 1u) << (8 - bpc - x * bpc % 8));
        pdf_flujo(&p, d, fila * GH, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent %d /Interpolate true"
                  " /ColorSpace [/Indexed /DeviceRGB 1 <10C040F0E015>]", GW, GH, bpc);
    }
    pdf_acabar(&p);
    bp_doc *doc = pdf_abrir(&p);
    dibujar(doc, 0, GL, GL, 1, a);
    for (int k = 0; k < NB * 2; k++) {
        for (int h = 1; h <= 8; h *= 8) {
            dibujar(doc, k, GL, GL, h, b);
            int peor = 0;
            for (size_t i = 0; i < n; i++) {
                const int dif = abs((int)a[i] - (int)b[i]);
                if (dif > peor) peor = dif;
            }
            COMPROBAR(peor <= (k < NB ? 0 : 1), "la grande de %d bits%s, con %d hilos: a %d niveles", bits[k % NB], k < NB ? "" : ", a trozos", h, peor);
        }
    }
    bp_close(doc);
    pdf_liberar(&p);
}

/* Una imagen de w x h, de comps componentes, y las matrices de m, en una página cada una, con algo debajo y algo encima. */
enum { GRANDES = 4, TAPAN = 6 };
static const struct { int w, h, comps; const char *resto; } fotos[GRANDES] = {
    {200, 170, 3, "/ColorSpace /DeviceRGB"},
    {190, 210, 1, "/ColorSpace /DeviceGray /Interpolate true"},
    {180, 150, 4, "/ColorSpace /DeviceCMYK"},
    {200, 170, 3, "/ColorSpace /DeviceRGB /SMask"}, /* de otra medida */
};
/* Tapan la página con lo que sobra por cada lado, en puntos; la última, sin llegar por una esquina. */
static const double sobra[TAPAN] = {40.0, 5.0, 1.6, 0.4, 0.0, -1.2};

static bp_mat tapa(double lado, double giro, double mas) {
    const double c = cos(giro), s = sin(giro), l = lado * (fabs(c) + fabs(s)) + 2.0 * mas;
    return (bp_mat){l * c, l * s, -l * s, l * c, 0.5 * (lado - l * (c - s)), 0.5 * (lado - l * (s + c))};
}

static void en_lista(void) {
    enum { PX = 520, FILAS = 16 }; /* el lienzo diferido pide 2^18 píxeles */
    static float base[PX * PX * 4], entera[PX * PX * 4], trozos[PX * PX * 4];
    static uint8_t a[PX * PX * 4], b[PX * PX * 4], d[210 * 210 * 4];
    static const double giros[] = {0.0104, -0.31, 0.7, 1.5707963267948966, -1.55, 0.0002};
    static const float negro[3] = {0.0f, 0.0f, 0.0f};
    enum { GIROS = sizeof(giros) / sizeof(giros[0]), HOJAS = GRANDES * TAPAN };
    pdf p = {0};
    pdf_arbol(&p, HOJAS, 3, 2);
    const int primera = 3 + 2 * HOJAS;
    for (int k = 0; k < HOJAS; k++) {
        const bp_mat m = tapa(120.0, giros[k % GIROS], sobra[k / GRANDES]);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 120 120] /Contents %d 0 R /Resources << /XObject << /I %d 0 R >>"
                       " /ExtGState << /G << /ca 0.6 %s >> >> >> >>", 4 + 2 * k, primera + k % GRANDES, k % 10 == 9 ? "/BM /Multiply" : "");
        char c[400];
        snprintf(c, sizeof(c), "0.8 0.9 1 rg 0 0 120 120 re f q %s %.6f %.6f %.6f %.6f %.6f %.6f cm /I Do Q 1 0 0 rg 20 20 50 30 re f 3 w 0 0 m 90 110 l S",
                 k % 5 == 4 ? "/G gs" : "", m.a, m.b, m.c, m.d, m.e, m.f);
        pdf_contenido(&p, c);
    }
    for (int k = 0; k <= GRANDES; k++) {
        const int w = k < GRANDES ? fotos[k].w : 50, h = k < GRANDES ? fotos[k].h : 40, n = k < GRANDES ? fotos[k].comps : 1;
        for (int i = 0; i < w * h * n; i++) d[i] = (uint8_t)(muestra(2, i / n % w, i / n / w, i % n) / 2 + i / n % w % 128);
        char de[24] = "";
        if (k == GRANDES - 1) snprintf(de, sizeof(de), " %d 0 R", primera + GRANDES);
        pdf_flujo(&p, d, (size_t)(w * h * n), "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 %s%s", w, h,
                  k < GRANDES ? fotos[k].resto : "/ColorSpace /DeviceGray /Interpolate true", de);
    }
    pdf_acabar(&p);
    bp_doc *doc = pdf_abrir(&p);
    for (int k = 0; k < HOJAS; k++) {
        for (int h = 1; h <= 8; h *= 2) {
            dibujar(doc, k, PX, PX, h, h > 1 ? b : a);
            COMPROBAR(h == 1 || memcmp(a, b, sizeof(a)) == 0, "tapa, hoja %d: con %d hilos sale otra cosa", k, h);
        }
        COMPROBAR(a[(PX * (PX - 100) + 100) * 4] == 255 && a[(PX * (PX - 100) + 100) * 4 + 1] == 0, "tapa, hoja %d: lo de encima no se ve", k);
    }
    if (BP_SUMA4_ORDEN == 0) { /* clang en x86-64: estas imágenes no van por cuadros ni se guardan */
        bp_close(doc);
        pdf_liberar(&p);
        return;
    }
    bp_arena arena;
    bp_arena_init(&arena, 4096);
    for (int i = 0; i < PX * PX; i++) base[4 * i] = (float)(i % 17) / 16.0f, base[4 * i + 1] = 0.25f, base[4 * i + 2] = (float)(i % 29) / 28.0f, base[4 * i + 3] = i % 7 ? 1.0f : 0.5f;
    for (int v = 0; v < GRANDES * GIROS; v++) {
        const int k = v % GRANDES;
        const bp_mat m = v % 3 ? tapa(PX, giros[v / GRANDES], v % 5 * 7.0) : tapa(PX, giros[v / GRANDES], -61.3);
        const float alfa = v % 4 == 3 ? 0.4f : 1.0f;
        const bp_blend_mode modo = v % 7 == 5 ? BP_BM_MULTIPLY : BP_BM_NORMAL;
        const bp_val *im = bp_load_obj(doc, &arena, primera + k);
        bp_surface s = {PX, PX, trozos, false, NULL, 0.0f};
        bp_mascara_imagen mascara;
        bool cabe = false;
        memcpy(trozos, base, sizeof(base));
        bp_imagen_plan *q = bp_imagen_diferir(doc, &arena, im, m, alfa, modo, &s, 4, negro, &mascara, NULL, (size_t)1 << 30, false, &cabe);
        COMPROBAR(q && cabe, "girada %d: no se guarda", v);
        if (!q) continue;
        float *mem = (float *)malloc(bp_imagen_plan_memoria(q) * sizeof(float));
        if (!mem) exit(2);
        for (int y = PX; y > 0; y -= FILAS) bp_imagen_plan_filas(q, &s, mem, y - FILAS, y);
        free(mem);
        bp_imagen_plan_liberar(q);
        memcpy(entera, base, sizeof(base));
        s.rgba = entera;
        COMPROBAR(bp_render_image_xobject_fill(doc, &arena, im, m, alfa, modo, &s, 1, negro, &mascara, NULL, NULL) == 0, "girada %d: no se pinta", v);
        COMPROBAR(memcmp(entera, base, sizeof(base)) != 0, "girada %d: no se ve", v);
        COMPROBAR(memcmp(entera, trozos, sizeof(base)) == 0, "girada %d: a trozos sale otra cosa", v);
    }
    bp_arena_free(&arena);
    bp_close(doc);
    pdf_liberar(&p);
}

int main(void) {
    static uint8_t a[700 * 700 * 4], b[700 * 700 * 4];
    static const int lado[NL] = {700, 120, 59};
    pdf p = {0};
    bp_doc *doc = documento(&p);
    for (int k = 0; k < NT * NF * 2; k++) {
        const int tipo = k % NT, f = k / NT % NF, base = k - f * NT;
        for (int l = 0; l < NL; l++) {
            const int w = lado[l];
            const size_t n = (size_t)w * (size_t)w * 4u;
            dibujar(doc, k, w, w, 1, a);
            for (int h = 2; h <= 8; h *= 4) {
                dibujar(doc, k, w, w, h, b);
                COMPROBAR(memcmp(a, b, n) == 0, "página %d a %d px: con %d hilos sale otra cosa", k, w, h);
            }
            if (f != CASI && f != CUARTO) continue;
            dibujar(doc, base + NT * (f == CASI ? RECTA : YA_GIRADA), w, w, 1, b);
            int peor = 0;
            for (size_t i = 0; i < n; i++) {
                const int dif = abs((int)a[i] - (int)b[i]);
                if (dif > peor) peor = dif;
            }
            COMPROBAR(peor <= 1, "imagen %d, %s, a %d px: a %d niveles de la recta", tipo, f == CASI ? "casi recta" : "un cuarto de vuelta", w, peor);
        }
    }
    bp_close(doc);
    pdf_liberar(&p);
    profundidades();
    grandes();
    en_lista();
    return resultado("imagen_girada");
}
