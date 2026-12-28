/* SPDX-License-Identifier: AGPL-3.0-only */
/* Las imágenes que salen varias veces se descodifican una y se guardan (kripta_imagen_guardada.inc). Cada página ha de salir igual en
 * un documento recién abierto que después de otras, con las imágenes ya guardadas, también las que se cambian al pintarlas (/Matte,
 * JPEG de menos componentes que su /ColorSpace), con 1 y 8 hilos, y tras quitar unas para guardar otras. */
#include "prueba.h"
#include "bp_internal.h"

enum { LADO = 240, W = 160, H = 120, CLASES = 7, PAGINAS = 2 * CLASES };

/* JPEG liso de 8 x 8, de tres componentes (jpeg_espacios.c). */
static const char jpeg_hex[] = "FFD8FFDB0043000101010101010101010101010101010101010101010101010101010101010101010101010101010101010101010101"
    "0101010101010101010101010101010101FFDB0043010101010101010101010101010101010101010101010101010101010101010101"
    "0101010101010101010101010101010101010101010101010101010101010101FFC00011080008000803011100021101031101FFC400"
    "1400010000000000000000000000000000000AFFC40014100100000000000000000000000000000000FFC40015010101000000000000"
    "0000000000000000090AFFC40014110100000000000000000000000000000000FFDA000C03010002110311003F004809DF19EFFFD9";

static void crear(pdf *p, int repite) {
    static const char *const clases[CLASES] = {
        "/BitsPerComponent 8 /ColorSpace /DeviceRGB",
        "/BitsPerComponent 8 /ColorSpace /DeviceRGB /SMask 5 0 R",
        "/BitsPerComponent 8 /ColorSpace /DeviceRGB /SMask 6 0 R",
        "/BitsPerComponent 8 /ColorSpace /DeviceRGB /Mask [0 90 0 255 0 255]",
        "/BitsPerComponent 8 /ColorSpace [/Indexed /DeviceRGB 255 7 0 R]",
        "/BitsPerComponent 8 /ColorSpace /DeviceRGB",
        "/BitsPerComponent 8 /ColorSpace /DeviceCMYK",
    };
    static char d[W * H * 3], a[W * H];
    uint8_t jpg[1024];
    const size_t nj = de_hex(jpeg_hex, jpg, sizeof(jpg));
    for (size_t i = 0; i < sizeof(d); i++) d[i] = (char)((i * 2654435769u) >> 21);
    for (size_t i = 0; i < sizeof(a); i++) a[i] = (char)(i / 7);
    pdf_arbol(p, PAGINAS, 8 + CLASES, 2);
    pdf_objeto(p, "%s", "<< /Type /ExtGState >>"); /* 3 y 4: no se usan */
    pdf_objeto(p, "%s", "<< /Type /ExtGState >>");
    texto z = zlib_sin_comprimir(a, sizeof(a));
    pdf_flujo(p, z.b, z.n, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 /ColorSpace /DeviceGray"
              " /Filter /FlateDecode", W, H);
    pdf_flujo(p, z.b, z.n, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 /ColorSpace /DeviceGray"
              " /Filter /FlateDecode /Matte [0.2 0.4 0.6]", W, H);
    pdf_flujo(p, d, 768, "%s", "");
    free(z.b);
    z = zlib_sin_comprimir(d, sizeof(d));
    for (int c = 0; c < CLASES; c++) {
        if (c < 5) pdf_flujo(p, z.b, z.n, "/Type /XObject /Subtype /Image /Width %d /Height %d %s /Filter /FlateDecode", W, H, clases[c]);
        else pdf_flujo(p, jpg, nj, "/Type /XObject /Subtype /Image /Width 8 /Height 8 %s /Filter /DCTDecode", clases[c]);
    }
    free(z.b);
    for (int i = 0; i < PAGINAS; i++) {
        char o[400];
        int n = 0;
        for (int v = 0; v < repite; v++)
            n += snprintf(o + n, sizeof(o) - (size_t)n, "q %d 0 0 %d %d %d cm /I Do Q /J Do\n", 230 - 90 * v, 200 - 80 * v, 5 + 40 * v, 7 + 30 * v);
        pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << /XObject << /I %d 0 R"
                      " /J %d 0 R >> >> >>", LADO, LADO, 9 + CLASES + 2 * i, 8 + i % CLASES, 8 + (i + 1) % CLASES);
        pdf_flujo(p, o, (size_t)n, "%s", "");
    }
    pdf_acabar(p);
}

int main(void) {
    static uint8_t sola[PAGINAS][LADO * LADO * 4], otra[LADO * LADO * 4];
    /* con sitio para todas; para una o dos, que se quitan unas a otras; y para ninguna */
    static const size_t memorias[3] = {(size_t)((uint64_t)8 << (sizeof(size_t) > 4u ? 30 : 28)), (size_t)64 * W * H * 5, (size_t)64 * 100};
    for (int caso = 0; caso < 9; caso++) {
        const int repite = 1 + caso / 3, memoria = caso % 3;
        pdf p = {0};
        crear(&p, repite);
        for (int i = 0; i < PAGINAS; i++) { /* con la misma memoria: con muy poca, el motor ya pinta por bandas */
            bp_doc *doc = pdf_abrir(&p);
            doc->mem_budget_bytes = memorias[memoria];
            dibujar(doc, i, LADO, LADO, 1, sola[i]);
            bool hay = false;
            for (size_t j = 0; j < sizeof(sola[i]) && !hay; j++) hay = sola[i][j] != 255;
            COMPROBAR(hay, "página %d: en blanco", i);
            COMPROBAR(repite == 1 || memoria > 0 || doc->ig_aciertos > 0, "página %d, %d veces en la misma página: se descodifica cada vez",
                      i, repite);
            bp_close(doc);
        }
        for (int hilos = 1; hilos <= 8; hilos += 7) {
            bp_doc *doc = pdf_abrir(&p);
            doc->mem_budget_bytes = memorias[memoria];
            for (int vuelta = 0; vuelta < 2; vuelta++) {
                for (int i = 0; i < PAGINAS; i++) {
                    dibujar(doc, i, LADO, LADO, hilos, otra);
                    int mal = 0;
                    for (size_t j = 0; j < sizeof(otra); j++) mal += otra[j] != sola[i][j];
                    COMPROBAR(mal == 0, "página %d, vuelta %d, %d veces, memoria %d, %d hilos: %d bytes distintos", i, vuelta, repite,
                              memoria, hilos, mal);
                    COMPROBAR(doc->ig_bytes <= memorias[memoria] / 64, "pasa del tope: %zu bytes", doc->ig_bytes);
                }
            }
            /* con sitio para una y una vez por página, cada una echa a la anterior antes de volver a salir */
            COMPROBAR(memoria == 2 ? doc->ig_bytes == 0 : (memoria == 1 && repite == 1) || doc->ig_aciertos > 0,
                      "memoria %d, %d veces: %llu aciertos, %zu bytes", memoria, repite, (unsigned long long)doc->ig_aciertos, doc->ig_bytes);
            bp_trim_caches(doc);
            COMPROBAR(doc->ig_bytes == 0, "bp_trim_caches no las suelta");
            bp_close(doc);
        }
        pdf_liberar(&p);
    }
    return resultado("imagen_guardada");
}
