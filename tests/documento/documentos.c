/* SPDX-License-Identifier: AGPL-3.0-only */
/* Casos que traen los documentos de otros programas (Kripta Studios): resaltados en formularios sin /Group, paletas de
 * tintas, un separador CR LF tras ID, capas ocultas con q y Q cruzados y subconjuntos TrueType sin cmap. */
#include "pares.h"

static void u16(texto *t, unsigned v) {
    const uint8_t b[2] = {(uint8_t)(v >> 8), (uint8_t)v};
    anadir(t, b, sizeof(b));
}

static void u32(texto *t, uint32_t v) {
    u16(t, v >> 16);
    u16(t, v & 0xFFFFu);
}

/* Un glifo cuadrado de (0, 0) a (lado, lado), en 36 bytes. */
static void glifo(texto *t, unsigned lado) {
    const unsigned cabecera[] = {1, 0, 0, lado, lado, 3, 0}, pasos[] = {0, lado, 0, 0u - lado, 0, 0, lado, 0};
    for (int i = 0; i < 7; i++) u16(t, cabecera[i]);
    anadir(t, "\1\1\1\1", 4);
    for (int i = 0; i < 8; i++) u16(t, pasos[i] & 0xFFFFu);
    u16(t, 0);
}

/* .notdef vacío, A de 1000 y B de 500 unidades de 1000, sin cmap: los nombres son los estándar de 'post'. En glyf, la B va
 * antes que la A, así que en loca el final de la A queda antes de su principio. */
static texto fuente(void) {
    static const char *const nombre[] = {"glyf", "head", "hhea", "hmtx", "loca", "maxp", "post"};
    enum { TABLAS = 7 };
    texto t[TABLAS] = {{0}}, f = {0};
    glifo(&t[0], 500);
    glifo(&t[0], 1000);
    const uint32_t cab[] = {0x00010000, 0, 0, 0x5F0F3CF5};
    for (int i = 0; i < 4; i++) u32(&t[1], cab[i]);
    const unsigned head[] = {0, 1000, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1000, 1000, 0, 8, 2, 1, 0};
    for (int i = 0; i < 19; i++) u16(&t[1], head[i]);
    const unsigned hhea[] = {1, 0, 1000, 0, 0, 1000, 0, 0, 1000, 1, 0, 0, 0, 0, 0, 0, 0, 3};
    for (int i = 0; i < 18; i++) u16(&t[2], hhea[i]);
    for (int i = 0; i < 3; i++) u32(&t[3], 1000u << 16);
    const uint32_t loca[] = {36, 36, 0, 36};
    for (int i = 0; i < 4; i++) u32(&t[4], loca[i]);
    const unsigned maxp[] = {1, 0, 3, 4, 1, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0};
    for (int i = 0; i < 16; i++) u16(&t[5], maxp[i]);
    u32(&t[6], 0x00020000);
    for (int i = 0; i < 7; i++) u32(&t[6], 0);
    const unsigned orden[] = {3, 0, 36, 37};
    for (int i = 0; i < 4; i++) u16(&t[6], orden[i]);
    u32(&f, 0x00010000);
    const unsigned dir[] = {TABLAS, 64, 2, 48};
    for (int i = 0; i < 4; i++) u16(&f, dir[i]);
    uint32_t donde = 12 + 16 * TABLAS;
    for (int i = 0; i < TABLAS; i++) {
        anadir(&f, nombre[i], 4);
        u32(&f, 0);
        u32(&f, donde);
        u32(&f, (uint32_t)t[i].n);
        while (t[i].n % 4) anadir(&t[i], "", 1);
        donde += (uint32_t)t[i].n;
    }
    for (int i = 0; i < TABLAS; i++) {
        anadir(&f, t[i].b, t[i].n);
        free(t[i].b);
    }
    return f;
}

/* Una capa apagada abierta tras dos q y cerrada tras sus dos Q, y la fuente. */
static void capas_y_fuente(void) {
    pdf p = {0};
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R /OCProperties << /OCGs [3 0 R] /D << /OFF [3 0 R] >> >> >>");
    pdf_objeto(&p, "<< /Type /Pages /Count 3 /MediaBox [0 0 100 100] /Kids [7 0 R 9 0 R 11 0 R] /Resources "
                   "<< /Properties << /P 3 0 R >> /Font << /F 4 0 R >> >> >>");
    pdf_objeto(&p, "<< /Type /OCG /Name (Apagada) >>");
    pdf_objeto(&p, "<< /Type /Font /Subtype /TrueType /BaseFont /ABCDEF+Cuadros /Encoding /WinAnsiEncoding /FirstChar 65 "
                   "/LastChar 66 /Widths [1000 1000] /FontDescriptor 5 0 R >>");
    pdf_objeto(&p, "<< /Type /FontDescriptor /FontName /ABCDEF+Cuadros /Flags 32 /FontBBox [0 0 1000 1000] /ItalicAngle 0 "
                   "/Ascent 1000 /Descent 0 /CapHeight 1000 /StemV 80 /FontFile2 6 0 R >>");
    texto f = fuente();
    pdf_flujo(&p, f.b, f.n, "/Length1 %zu", f.n);
    free(f.b);
    static const char *const paginas[] = {
        "0 0 1 rg q q /OC /P BDC Q 1 0 0 rg 0 0 100 100 re f Q 0 0 100 50 re f EMC 10 10 30 30 re f",
        "0 0 1 rg /OC /P BDC Q Q 1 0 0 rg 0 0 100 100 re f EMC 0 0 1 rg 10 10 30 30 re f",
        "BT 0 0 1 rg /F 40 Tf 10 10 Td (AB) Tj ET"};
    for (int i = 0; i < 3; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /Contents %d 0 R >>", 8 + 2 * i);
        pdf_contenido(&p, paginas[i]);
    }
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    static const uint8_t azul[3] = {0, 0, 255}, blanco[3] = {255, 255, 255};
    uint8_t px[100 * 100 * 4];
    for (int i = 0; i < 3; i++) {
        dibujar_igual(d, i, 100, px);
        comprobar_punto(px, 100, i, 20, 20, azul, 0);
        comprobar_punto(px, 100, i, 60, i == 2 ? 40 : 20, blanco, 0);
        comprobar_punto(px, 100, i, 80, 80, blanco, 0);
    }
    comprobar_punto(px, 100, 2, 45, 45, azul, 0);  /* la A llega hasta (50, 50) */
    comprobar_punto(px, 100, 2, 60, 20, azul, 0);  /* y la B, hasta (70, 30) */
    bp_close(d);
    pdf_liberar(&p);
}

/* Una /CropBox que se sale de la /MediaBox; fuentes con nombres de setenta letras, dos de ellos iguales salvo la última,
 * y un glifo Type3 que tras d1 pide un color que no le toca. */
static void caja_y_nombres(void) {
    static const char largo[] = "NombreDeFuenteDeSetentaLetrasQueNoCabeEnElEstadoGraficoPorqueSeGuardan63";
    pdf p = {0};
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&p, "<< /Type /Pages /Count 1 /Kids [3 0 R] >>");
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /CropBox [-50 -20 100 300] /Contents 4 0 R "
                   "/Resources << /Font << /%s 5 0 R /Otro%sZ 10 0 R /Otro%s 7 0 R >> >> >>", largo, largo, largo);
    texto c = {0};
    poner(&c, "0 0 1 rg BT /%s 40 Tf 10 10 Td (A) Tj /Otro%s 20 Tf 0 50 Td (A) Tj ET", largo, largo);
    pdf_contenido(&p, c.b);
    free(c.b);
    pdf_objeto(&p, "<< /Type /Font /Subtype /Type3 /FontBBox [0 0 1000 1000] /FontMatrix [0.001 0 0 0.001 0 0] /FirstChar 65 "
                   "/LastChar 65 /Widths [1000] /Encoding << /Differences [65 /a] >> /CharProcs << /a 6 0 R >> "
                   "/Resources << >> >>");
    pdf_contenido(&p, "1000 0 0 0 1000 1000 d1 1 0 0 rg 0 0 1000 1000 re f");
    pdf_objeto(&p, "<< /Type /Font /Subtype /TrueType /BaseFont /Cuadros /Encoding /WinAnsiEncoding /FontDescriptor 8 0 R >>");
    pdf_objeto(&p, "<< /Type /FontDescriptor /FontName /Cuadros /Flags 32 /FontFile2 9 0 R >>");
    texto f = fuente();
    pdf_flujo(&p, f.b, f.n, "/Length1 %zu", f.n);
    free(f.b);
    pdf_objeto(&p, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    uint8_t px[100 * 100 * 4];
    dibujar_igual(d, 0, 100, px);
    static const uint8_t azul[3] = {0, 0, 255}, blanco[3] = {255, 255, 255};
    comprobar_punto(px, 100, 0, 30, 30, azul, 0);
    comprobar_punto(px, 100, 0, 48, 48, azul, 0);
    comprobar_punto(px, 100, 0, 52, 52, blanco, 0);
    comprobar_punto(px, 100, 0, 12, 78, azul, 0);
    comprobar_punto(px, 100, 0, 35, 70, blanco, 0);
    bp_close(d);
    pdf_liberar(&p);
}

/* Dos formularios con los mismos /Resources, con más estados de los que se miran sin /Group: el que no lo lleva se ve
 * igual antes y después de dibujar el otro. Y un formulario sin /Group con patrones dentro de patrones. */
static void recursos_compartidos(void) {
    enum { ESTADOS = 600, PATRONES = 20, PRIMERO = 12 };
    pdf p = {0};
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&p, "<< /Type /Pages /Count 3 /MediaBox [0 0 100 100] /Kids [3 0 R 4 0 R 5 0 R] /Resources "
                   "<< /XObject << /S 9 0 R /G 10 0 R /N 11 0 R >> >> >>");
    for (int i = 0; i < 3; i++) pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /Contents %d 0 R >>", 6 + i);
    pdf_contenido(&p, "1 0 0 rg 0 0 100 100 re f /S Do");
    pdf_contenido(&p, "1 0 0 rg 0 0 100 100 re f /G Do");
    pdf_contenido(&p, "/N Do");
    static const char *const forma = "/Type /XObject /Subtype /Form /BBox [0 0 100 100]",
                      *const pinta = "/M gs 1 1 0 rg 10 10 80 60 re f";
    pdf_flujo(&p, pinta, strlen(pinta), "%s /Resources %d 0 R", forma, PRIMERO + PATRONES);
    pdf_flujo(&p, pinta, strlen(pinta), "%s /Resources %d 0 R /Group << /S /Transparency >>", forma, PRIMERO + PATRONES);
    static const char *const mosaico = "/Pattern cs /P scn 0 0 100 100 re f";
    pdf_flujo(&p, mosaico, strlen(mosaico), "%s /Resources << /Pattern << /P %d 0 R >> >>", forma, PRIMERO);
    for (int i = 1; i <= PATRONES; i++) {
        const char *c = i < PATRONES ? mosaico : "0 0 1 rg 0 0 100 100 re f";
        pdf_flujo(&p, c, strlen(c), "/PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 100 100] /XStep 100 /YStep 100 "
                  "/Resources << /Pattern << /P %d 0 R >> >>", PRIMERO + (i < PATRONES ? i : 0));
    }
    texto r = {0};
    for (int i = 0; i < ESTADOS; i++) poner(&r, "/E%d << /CA 1 >> ", i);
    pdf_objeto(&p, "<< /ExtGState << %s /M << /BM /Multiply >> >> >>", r.b);
    free(r.b);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    uint8_t antes[100 * 100 * 4], px[100 * 100 * 4];
    dibujar_igual(d, 0, 100, antes);
    dibujar_igual(d, 1, 100, px);
    dibujar_igual(d, 0, 100, px);
    COMPROBAR(memcmp(antes, px, sizeof(px)) == 0, "el formulario sin /Group cambia tras dibujar el otro");
    dibujar_igual(d, 2, 100, px);
    static const uint8_t azul[3] = {0, 0, 255};
    comprobar_punto(px, 100, 2, 50, 50, azul, 0);
    bp_close(d);
    pdf_liberar(&p);
}

int main(void) {
    const char *recursos = "/XObject << /R 3 0 R /T 4 0 R /U 5 0 R >> /ExtGState << /M << /BM /Multiply >> >> "
                           "/ColorSpace << /P [/Indexed [/Separation /Parda /DeviceGray 7 0 R] 1 <00C0>] >>";
    static const par_objeto objetos[] = {
        {"/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << /ExtGState << /M << /BM /Multiply >> >> >>",
         "/M gs 1 1 0 rg 10 10 80 60 re f"},
        {"/Type /XObject /Subtype /Image /Width 2 /Height 2 /BitsPerComponent 8 "
         "/ColorSpace [/Indexed [/DeviceN [/Una /None /None /None] /DeviceRGB 6 0 R] 3 "
         "<FF102030 00405060 80708090 01A0B0C0>]", "\1\2\3\1"},
        {"/Type /XObject /Subtype /Image /Width 2 /Height 2 /BitsPerComponent 8 "
         "/ColorSpace [/Indexed /DeviceRGB 3 <102030 405060 708090 A0B0C0>]", "\1\2\3\1"},
        {"/FunctionType 4 /Domain [0 1 0 1 0 1 0 1] /Range [0 1 0 1 0 1]", "{ 4 3 roll pop }"},
        {"/FunctionType 2 /Domain [0 1] /C0 [1] /C1 [0] /N 1", NULL},
    };
    static const par pares[] = {
        {"resaltado sin grupo", "30 0 20 100 re f /R Do", "30 0 20 100 re f q /M gs 1 1 0 rg 10 10 80 60 re f Q", 300, 0},
        {"paleta de varias tintas", "100 0 0 100 0 0 cm /T Do", "100 0 0 100 0 0 cm /U Do", 300, 0},
        {"relleno con paleta de una tinta", "/P cs 1 sc 10 10 80 60 re f 0 sc 0 0 20 20 re f",
         "0.24705882 g 10 10 80 60 re f 1 g 0 0 20 20 re f", 300, 0},
        {"CR LF tras ID", "90 0 0 90 5 5 cm BI /W 2 /H 2 /BPC 8 /CS /G /F [/RL] ID\r\n\3\x20\xa0\xe0\x40\x80\r\nEI",
         "90 0 0 90 5 5 cm BI /W 2 /H 2 /BPC 8 /CS /G /F /AHx ID 20a0e040> EI", 300, 0},
    };
    pares_correr("documentos", recursos, objetos, (int)(sizeof(objetos) / sizeof(objetos[0])), pares,
                 (int)(sizeof(pares) / sizeof(pares[0])));
    capas_y_fuente();
    caja_y_nombres();
    recursos_compartidos();
    return resultado("documentos: capas, cajas, fuentes y recursos");
}
