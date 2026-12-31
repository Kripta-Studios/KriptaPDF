/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las máscaras de otras medidas que su imagen, que se leen por filas (Kripta Studios): cada caso recto contra el mismo con una
 * inclinación de una milmillonésima, que va píxel a píxel por bp_mask_fina. Tres imágenes (RGB, de paleta y plantilla de gris de 1
 * bit), máscaras de 1, 4, 8 y 16 bits, plantillas, con /Decode y con /Interpolate, de más y de menos muestras que la imagen, ampliadas,
 * algo reducidas y muy reducidas, lisas a trozos, con un recorte encima, y reflejadas. Con 1, 2 y 8 hilos, igual. Sale con 0 si todo va bien. */
#include "prueba.h"

enum { LADO = 150, IW = 24, IH = 20 };

typedef struct masc { int w, h, bpc; const char *mas; } masc;
static const masc M[] = {
    {61, 47, 8, "/ColorSpace /DeviceGray"},       {61, 47, 1, "/ColorSpace /DeviceGray"},
    {130, 111, 4, "/ColorSpace /DeviceGray"},     {130, 111, 1, "/ImageMask true"},
    {133, 104, 1, "/ImageMask true /Decode [1 0]"}, {61, 47, 8, "/ColorSpace /DeviceGray /Interpolate true /Decode [0.9 0.1]"},
    {61, 47, 16, "/ColorSpace /DeviceGray"},      {7, 5, 8, "/ColorSpace /DeviceGray"},
    {7, 5, 1, "/ImageMask true"},                 {7, 5, 2, "/ColorSpace /DeviceGray /Interpolate true"},
    {400, 330, 1, "/ImageMask true"},             {400, 330, 8, "/ColorSpace /DeviceGray"},
    /* las NLISAS últimas, lisas a trozos */
    {400, 330, 8, "/ColorSpace /DeviceGray"}, {400, 330, 8, "/ColorSpace /DeviceGray /Decode [1 0]"},
    {1300, 700, 8, "/ColorSpace /DeviceGray"}, {700, 1300, 8, "/ColorSpace /DeviceGray /Decode [1 0]"},
};
enum { NM = sizeof(M) / sizeof(M[0]), NI = 3, NL = 3, NLISAS = 4, NPAG = NM * NI };

static void bytes(uint8_t *o, size_t n, unsigned s) {
    for (size_t i = 0; i < n; i++) {
        s = s * 1103515245u + 12345u;
        o[i] = (uint8_t)(s >> 16);
        if ((s >> 28) < 5u && i > 0) o[i] = o[i - 1]; /* con trozos lisos */
    }
}

/* caso: 1, con un recorte; 2, reflejada, y de un ancho que a 400 px deja tres píxeles en el último bloque de 32 */
/* Bloques de 37 x 29 muestras: opacos, transparentes, a medias y, los demás, como estén. */
static void lisos(uint8_t *o, int w, int h) {
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const int k = (x / 37 + 3 * (y / 29)) % 7;
            if (k < 5) o[(size_t)y * (size_t)w + (size_t)x] = k < 2 ? 255 : k < 4 ? 0 : 128;
        }
}

static bp_doc *documento(pdf *p, bool torcida, int caso) {
    static uint8_t d[1300 * 700];
    pdf_arbol(p, NPAG, 3, 4);
    for (int k = 0; k < NPAG; k++) {
        const masc *m = &M[k % NM];
        const int tipo = k / NM;
        pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R"
                      " /Resources << /XObject << /I %d 0 R >> >> >>", LADO, LADO, 4 + 4 * k, 5 + 4 * k);
        char c[300];
        const int n = snprintf(c, sizeof(c), "0.8 0.9 1 rg 0 0 150 150 re f %s %s %s 0 117.9 %s 14.21 cm /I Do",
                               caso == 1 ? "75 5 m 145 75 l 75 145 l 5 75 l h W n" : "", caso == 2 ? "-121.1" : "131.3",
                               torcida ? "0.000000001" : "0", caso == 2 ? "133.6" : "9.37");
        pdf_flujo(p, c, (size_t)n, "%s", "");
        const char *cs = tipo == 0 ? "/DeviceRGB /BitsPerComponent 8" : tipo == 1
            ? "[/Indexed /DeviceRGB 3 <10C04060209FF0E015803090>] /BitsPerComponent 2" : "/DeviceGray /BitsPerComponent 1";
        const size_t fila = tipo == 0 ? IW * 3u : tipo == 1 ? IW / 4u : IW / 8u;
        bytes(d, fila * IH, 7u + (unsigned)tipo);
        pdf_flujo(p, d, fila * IH, "/Type /XObject /Subtype /Image /Width %d /Height %d /ColorSpace %s /%s %d 0 R", IW, IH, cs,
                  strstr(m->mas, "ImageMask") ? "Mask" : "SMask", 6 + 4 * k);
        const size_t total = ((size_t)m->w * (size_t)m->bpc + 7u) / 8u * (size_t)m->h;
        bytes(d, total, 99u + (unsigned)k);
        if (k % NM >= NM - NLISAS) lisos(d, m->w, m->h);
        pdf_flujo(p, d, total, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent %d %s", m->w, m->h, m->bpc, m->mas);
    }
    pdf_acabar(p);
    return pdf_abrir(p);
}

int main(void) {
    static uint8_t a[400 * 400 * 4], b[400 * 400 * 4];
    static const int lado[NL] = {400, 150, 67};
    for (int caso = 0; caso < 3; caso++) {
        pdf p = {0}, q = {0};
        bp_doc *recta = documento(&p, false, caso), *torcida = documento(&q, true, caso);
        for (int k = 0; k < NPAG; k++) {
            for (int l = 0; l < NL; l++) {
                const int w = lado[l];
                const size_t n = (size_t)w * (size_t)w * 4u;
                dibujar(recta, k, w, w, 1, a);
                for (int h = 2; h <= 8; h *= 4) {
                    dibujar(recta, k, w, w, h, b);
                    COMPROBAR(memcmp(a, b, n) == 0, "página %d a %d px: con %d hilos sale otra cosa", k, w, h);
                }
                dibujar(torcida, k, w, w, 1, b);
                int peor = 0;
                for (size_t i = 0; i < n; i++) {
                    const int dif = abs((int)a[i] - (int)b[i]);
                    if (dif > peor) peor = dif;
                }
                COMPROBAR(peor <= 1, "página %d a %d px%s: a %d niveles de la cuenta píxel a píxel", k, w,
                          caso == 1 ? ", con recorte" : caso == 2 ? ", reflejada" : "", peor);
            }
        }
        bp_close(recta);
        bp_close(torcida);
        pdf_liberar(&p);
        pdf_liberar(&q);
    }
    return resultado("mascara_filas");
}
