/* SPDX-License-Identifier: AGPL-3.0-only */
/* Los campos de formulario y las FreeText sin apariencia (Kripta Studios; ISO 32000-1, 12.5.6.6, 12.7.3.3 y 12.7.4): el valor, la marca o el
 * rótulo que pinta kripta_anot_campos.inc, cada uno contra lo mismo puesto a mano en el contenido de la página. Sale con
 * 0 si va bien. */
#include "prueba.h"

#define PAPEL "1 1 0.8 rg 0 0 200 100 re f "
#define CAJA " /Rect [20 30 180 70] "
#define RECORTE "20 30 160 40 re W n "
#define W "/Subtype /Widget "

static const struct caso {
    const char *nombre, *anot, *dibujo; /* el campo y lo que tiene que salir */
} casos[] = {
    {"texto a la izquierda", W "/FT /Tx /V (Hola) /DA (/Helv 20 Tf 0 0 1 rg) /Q 0" CAJA,
     RECORTE "BT /Fh 20 Tf 0 0 1 rg 22 43 Td (Hola) Tj ET"},
    {"centrado, con fondo y borde", W "/FT /Tx /V (HOLA) /DA (/Helv 10 Tf 0 g) /Q 1 /MK << /BG [0.8 1 0.8] /BC [1 0 0] >> /BS << /W 2 >>" CAJA,
     "0.8 1 0.8 rg 20 30 160 40 re f 1 0 0 RG 2 w 21 31 158 38 re S 22 32 156 36 re W n BT /Fh 10 Tf 0 g 86.385 46.5 Td (HOLA) Tj ET"},
    {"a la derecha, heredado del padre", W "/Parent 4 0 R" CAJA, RECORTE "BT /Fc 10 Tf 1 0 0 rg 160 46.5 Td (abc) Tj ET"},
    {"cuerpo automático y /DA del formulario", W "/FT /Tx /V (Hi) /Q 0" CAJA,
     RECORTE "BT /Ft 26.6666667 Tf 0 0.5 0 rg 22 40.6666667 Td (Hi) Tj ET"},
    {"peine", W "/FT /Tx /Ff 16777216 /MaxLen 4 /V (AB) /DA (/Helv 20 Tf 0 g) /Q 0" CAJA,
     RECORTE "BT /Fh 20 Tf 0 g 1 0 0 1 33.33 43 Tm (A) Tj 1 0 0 1 73.33 43 Tm (B) Tj ET"},
    {"varias líneas con salto", W "/FT /Tx /Ff 4096 /V (uno dos\\ntres) /DA (/Helv 10 Tf 0 g) /Q 0" CAJA,
     RECORTE "BT /Fh 10 Tf 0 g 1 0 0 1 22 58 Tm (uno dos) Tj 1 0 0 1 22 46.5 Tm (tres) Tj ET"},
    {"varias líneas partidas por el ancho", W "/FT /Tx /Ff 4096 /V (uno dos tres) /DA (/Helv 10 Tf 0 g) /Q 0 /Rect [20 30 70 70]",
     "20 30 50 40 re W n BT /Fh 10 Tf 0 g 1 0 0 1 22 58 Tm (uno dos) Tj 1 0 0 1 22 46.5 Tm (tres) Tj ET"},
    {"contraseña", W "/FT /Tx /Ff 8192 /V (abc) /DA (/Helv 20 Tf 0 g) /Q 0" CAJA, RECORTE "BT /Fh 20 Tf 0 g 22 43 Td (***) Tj ET"},
    {"UTF-16 con letras de fuera de WinAnsi", W "/FT /Tx /V <FEFF004100F120AC4E2D> /DA (/Helv 20 Tf 0 g) /Q 0" CAJA,
     RECORTE "BT /Fh 20 Tf 0 g 22 43 Td (A\\361\\200) Tj ET"},
    {"casilla marcada", W "/FT /Btn /AS /Si /MK << /CA (8) >> /DA (/ZaDb 0 Tf 0 g) /Rect [80 30 120 70]",
     "BT /Fz 32 Tf 0 g 87.2 38.8 Td (8) Tj ET"},
    {"casilla sin marcar", W "/FT /Btn /AS /Off /MK << /CA (8) >> /DA (/ZaDb 0 Tf 0 g) /Rect [80 30 120 70]", ""},
    {"pulsador", W "/FT /Btn /Ff 65536 /MK << /CA (OK) /BG [0.8 0.8 1] >> /DA (/Helv 12 Tf 0 g)" CAJA,
     "0.8 0.8 1 rg 20 30 160 40 re f " RECORTE "BT /Fh 12 Tf 0 g 91.33 45.8 Td (OK) Tj ET"},
    {"elección", W "/FT /Ch /V (dos) /Opt [(uno) (dos)] /DA (/Helv 12 Tf 0 g) /Q 0" CAJA, RECORTE "BT /Fh 12 Tf 0 g 22 45.8 Td (dos) Tj ET"},
    {"elección con pares en /Opt: se ve el segundo texto", W "/FT /Ch /Ff 131072 /V (200) /Opt [[(100) (Opcion A)] [(200) (Opcion B)]] /DA (/Helv 12 Tf 0 g) /Q 0" CAJA,
     RECORTE "BT /Fh 12 Tf 0 g 22 45.8 Td (Opcion B) Tj ET"},
    {"elección con valores repetidos: manda /I", W "/FT /Ch /V (x) /I [2] /Opt [[(x) (uno)] [(y) (dos)] [(x) (tres)]] /DA (/Helv 12 Tf 0 g) /Q 0" CAJA,
     RECORTE "BT /Fh 12 Tf 0 g 22 45.8 Td (tres) Tj ET"},
    {"el espacio duro (U+00A0; en PDFDocEncoding ese código es el euro) mide como el espacio", W "/FT /Tx /V <FEFF004100A00042> /DA (/Helv 10 Tf 0 g) /Q 1" CAJA,
     RECORTE "BT /Fh 10 Tf 0 g 91.94 46.5 Td (A\\240B) Tj ET"},
    {"espacios duros que caben en una línea", W "/FT /Tx /Ff 4096 /V <FEFF004100A000A000A000A000A000A000A000A000A000200042> /DA (/Helv 9 Tf 0 g) /Q 0 /Rect [20 30 63 70]",
     "20 30 43 40 re W n BT /Fh 9 Tf 0 g 1 0 0 1 22 59 Tm (A\\240\\240\\240\\240\\240\\240\\240\\240\\240 B) Tj ET"},
    {"campo vacío", W "/FT /Tx /DA (/Helv 12 Tf 0 g)" CAJA, ""},
    {"oculto", W "/FT /Tx /F 2 /V (Hola) /DA (/Helv 20 Tf 0 g)" CAJA, ""},
    {"FreeText con fondo y borde", "/Subtype /FreeText /Contents (uno dos) /DA (/Helv 10 Tf 1 0 0 rg) /C [1 1 0.6] /BS << /W 2 >>" CAJA,
     "1 1 0.6 rg 20 30 160 40 re f 0 G 2 w 21 31 158 38 re S 22 32 156 36 re W n BT /Fh 10 Tf 1 0 0 rg 1 0 0 1 24 56 Tm (uno dos) Tj ET"},
    {"FreeText de máquina de escribir, centrada", "/Subtype /FreeText /IT /FreeTextTypeWriter /Contents (HOLA) /DA (/Cour 10 Tf 0 g) /Q 1 /BS << /W 0 >>" CAJA,
     RECORTE "BT /Fc 10 Tf 0 g 1 0 0 1 88 58 Tm (HOLA) Tj ET"},
    {"FreeText vacía y sin color", "/Subtype /FreeText /DA (/Helv 10 Tf 0 g) /BS << /W 0 >>" CAJA, ""},
    {"con su apariencia", W "/FT /Tx /V (Hola) /DA (/Helv 20 Tf 0 g) /AP << /N 3 0 R >>" CAJA, "0 0 1 rg 20 30 160 40 re f"},
};


/* Entradas raras o enormes en campos y FreeText sin apariencia: no tienen que pintar nada concreto, solo no romper nada ni
 * estropear el resto de la página. Con ASan y UBSan, además, que no se salgan de su sitio. */
static void hostiles(void) {
    texto largo = {0}, hex = {0}, basura = {0};
    for (int i = 0; i < 20000; i++) poner(&largo, "%s", i % 97 == 96 ? "\\n" : "palabra ");
    for (int i = 0; i < 30000; i++) poner(&hex, "%s", i % 5 == 0 ? "D83D" : i % 7 == 0 ? "0028" : "00E1");
    for (int i = 0; i < 3000; i++)
        poner(&basura, "%s", i % 11 == 0 ? "Tf " : i % 13 == 0 ? "rg " : i % 17 == 0 ? "/NombreLarguisimoDeFuenteQueNoCabeEnUnaFichaDeCuarentaLetras " : "1e400 ");
    texto c[13] = {{0}};
    poner(&c[0], "/Subtype /Widget /FT /Tx /V (%s) /DA (/Helv 0 Tf 0 g) /Rect [20 30 180 70]", largo.b);
    poner(&c[1], "/Subtype /Widget /FT /Tx /Ff 4096 /V (%s) /DA (/Helv 0 Tf 0 g) /Rect [20 30 180 70]", largo.b);
    poner(&c[2], "/Subtype /Widget /FT /Tx /Ff 16777216 /MaxLen 99999999 /V <FEFF%s> /DA (/Helv 12 Tf 0 g) /Rect [20 30 180 70]", hex.b);
    poner(&c[3], "/Subtype /Widget /FT /Tx /Ff -1 /MaxLen -5 /Q 999 /V <EFBBBFE282F09FC3> /DA (%s) /Rect [20 30 180 70]", basura.b);
    poner(&c[4], "/Subtype /Widget /FT /Tx /V (x) /DA (/Helv 1e30 Tf 2 3 4 rg) /Rect [0 0 0.6 0.6]");
    poner(&c[5], "/Subtype /Widget /FT /Tx /V (x) /DA (Tf) /Rect [-1e9 -1e9 1e9 1e9]");
    poner(&c[6], "/Subtype /Widget /Parent 3 0 R /V (ciclo) /Rect [20 30 180 70]");
    poner(&c[7], "/Subtype /Widget /FT /Ch /V [[(a)] 5] /DA 7 /MK << /BG [1 2 3 4 5 6 7] /BC [1e300 0 0] /CA 12 >> /BS << /W 1e9 >>"
                 " /Rect [20 30 180 70]");
    poner(&c[8], "/Subtype /Widget /FT /Btn /AS /Si /MK << /CA <FEFF> /BG 3 >> /DA (/ZaDb -5 Tf) /Rect [80 30 120 70]");
    poner(&c[9], "/Subtype /Widget /FT /Btn /Ff 65536 /MK << /CA (%s) >> /Rect [20 30 180 70]", largo.b);
    poner(&c[10], "/Subtype /FreeText /Contents <%s> /DA (%s) /Q -3 /C [0.5] /BS << /W 30 >> /Rect [20 30 60 50]", hex.b, basura.b);
    poner(&c[11], "/Subtype /FreeText /Contents 5 /Rect [20 30 180 70]");
    poner(&c[12], "/Subtype /Widget /FT /Tx /V 4 0 R /DA (/Helv 12 Tf) /Rect [20 30 180 70]");
    const int n = (int)(sizeof(c) / sizeof(c[0]));
    pdf o = {0};
    texto hijas = {0};
    for (int i = 0; i < n; i++) poner(&hijas, " %d 0 R", 5 + 2 * i);
    pdf_objeto(&o, "<< /Type /Catalog /Pages 2 0 R /AcroForm << /DA 5 /Q (x) /NeedAppearances true >> >>");
    pdf_objeto(&o, "<< /Type /Pages /Count %d /MediaBox [0 0 200 100] /Kids [%s ] >>", n, hijas.b);
    free(hijas.b);
    pdf_objeto(&o, "<< /Parent 4 0 R >>");
    pdf_objeto(&o, "<< /Parent 3 0 R >>");
    for (int i = 0; i < n; i++) {
        pdf_objeto(&o, "<< /Type /Page /Parent 2 0 R /Contents %d 0 R /Annots [<< /Type /Annot %s >>] >>", 6 + 2 * i, c[i].b);
        pdf_contenido(&o, PAPEL);
        free(c[i].b);
    }
    pdf_acabar(&o);
    bp_doc *d = pdf_abrir(&o);
    static uint8_t a[200 * 100 * 4];
    for (int i = 0; d && i < n; i++) {
        memset(a, 0, sizeof(a));
        dibujar(d, i, 200, 100, 1, a);
        COMPROBAR(a[0] == 255 && a[1] == 255 && a[2] == 204, "hostil %d: el papel de la esquina sale %d %d %d", i, a[0], a[1], a[2]);
    }
    COMPROBAR(d != NULL, "hostiles: el documento no abre");
    if (d) bp_close(d);
    pdf_liberar(&o);
    free(largo.b);
    free(hex.b);
    free(basura.b);
}

int main(void) {
    const int n = (int)(sizeof(casos) / sizeof(casos[0]));
    pdf o = {0};
    texto hijas = {0};
    for (int i = 0; i < 2 * n; i++) poner(&hijas, " %d 0 R", 5 + 2 * i);
    pdf_objeto(&o, "<< /Type /Catalog /Pages 2 0 R /AcroForm << /Fields [] /NeedAppearances true /DA (/TiRo 0 Tf 0 0.5 0 rg) /Q 0 >> >>");
    pdf_objeto(&o, "<< /Type /Pages /Count %d /MediaBox [0 0 200 100] /Resources << /Font <<"
                   " /Fh << /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>"
                   " /Fc << /Type /Font /Subtype /Type1 /BaseFont /Courier /Encoding /WinAnsiEncoding >>"
                   " /Ft << /Type /Font /Subtype /Type1 /BaseFont /Times-Roman /Encoding /WinAnsiEncoding >>"
                   " /Fz << /Type /Font /Subtype /Type1 /BaseFont /ZapfDingbats >> >> >> /Kids [%s ] >>", 2 * n, hijas.b);
    free(hijas.b);
    pdf_flujo(&o, "0 0 1 rg 0 0 1 1 re f", 21, "/Type /XObject /Subtype /Form /BBox [0 0 1 1]");
    pdf_objeto(&o, "<< /FT /Tx /T (padre) /V (abc) /DA (/Cour 10 Tf 1 0 0 rg) /Q 2 >>");
    for (int i = 0; i < 2 * n; i++) {
        const struct caso *c = &casos[i / 2];
        char cont[1024];
        snprintf(cont, sizeof(cont), PAPEL "q %s Q", i & 1 ? c->dibujo : "");
        pdf_objeto(&o, "<< /Type /Page /Parent 2 0 R /Contents %d 0 R %s%s%s >>", 6 + 2 * i,
                   i & 1 ? "" : "/Annots [<< /Type /Annot ", i & 1 ? "" : c->anot, i & 1 ? "" : " >>]");
        pdf_contenido(&o, cont);
    }
    pdf_acabar(&o);
    bp_doc *d = pdf_abrir(&o);
    static uint8_t a[400 * 200 * 4], b[400 * 200 * 4];
    for (int i = 0; i < n; i++) {
        dibujar(d, 2 * i, 400, 200, 1, a);
        dibujar(d, 2 * i + 1, 400, 200, 1, b);
        int peor = 0;
        size_t tinta = 0;
        for (size_t j = 0; j < sizeof(a); j++) {
            const int e = abs((int)a[j] - (int)b[j]);
            if (e > peor) peor = e;
        }
        for (size_t j = 0; j < sizeof(b); j += 4) tinta += b[j] != 255 || b[j + 1] != 255 || b[j + 2] != 204;
        COMPROBAR(peor <= 2, "%s: diferencia máxima %d", casos[i].nombre, peor);
        /* que lo puesto a mano pinta algo cuando tiene que pintar: si no, la comparación no diría nada */
        COMPROBAR((tinta > 20) == (casos[i].dibujo[0] != '\0'), "%s: %zu píxeles con tinta en el dibujo a mano", casos[i].nombre, tinta);
    }
    bp_close(d);
    pdf_liberar(&o);
    hostiles();
    return resultado("campos_sin_apariencia");
}
