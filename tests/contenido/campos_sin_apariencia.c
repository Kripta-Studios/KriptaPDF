/* SPDX-License-Identifier: AGPL-3.0-only */
/* Los campos de formulario y las FreeText sin apariencia (Kripta Studios; ISO 32000-1, 12.5.6.6, 12.7.3.3 y 12.7.4): el valor, la marca o el
 * rótulo que pinta kripta_anot_campos.inc, cada uno contra lo mismo puesto a mano en el contenido de la página. Sale con
 * 0 si va bien. */
#include <time.h>
#include "prueba.h"
#include "../../src/contenido/kripta_anot_letras.inc"

#define PAPEL "1 1 0.8 rg 0 0 200 100 re f "
#define CAJA " /Rect [20 30 180 70] "
#define RECORTE "20 30 160 40 re W n "
#define W "/Subtype /Widget "
#define CODIGOS "/Encoding << /Differences [65 /lslash /aogonek /Lslash 69 /Alpha /theta /etatonos /nu /alpha /afii10021 /afii10065 /afii10066 /afii10093] >>"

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
    {"/DA separado con saltos de página", W "/FT /Tx /V (abc) /DA (\\f/Helv\\f20\\fTf\\f.5\\fg\\f) /Q 0" CAJA, RECORTE "BT /Fh 20 Tf .5 g 22 43 Td (abc) Tj ET"},
    {"contraseña", W "/FT /Tx /Ff 8192 /V (abc) /DA (/Helv 20 Tf 0 g) /Q 0" CAJA, RECORTE "BT /Fh 20 Tf 0 g 22 43 Td (***) Tj ET"},
    {"polaco", W "/FT /Tx /V <FEFF005A0061014201050063007A006E0069006B> /DA (/Helv 20 Tf 0 g) /Q 0" CAJA,
     RECORTE "BT /Fh 20 Tf 0 g 22 43 Td (Za) Tj /Fhl 20 Tf (AB) Tj /Fh 20 Tf (cznik) Tj ET"},
    {"polaco en PDFDocEncoding, centrado", W "/FT /Tx /V (\\225\\363d) /DA (/Helv 10 Tf 0 g) /Q 1" CAJA,
     RECORTE "BT /Fhl 10 Tf 0 g 91.66 46.5 Td (C) Tj /Fh 10 Tf (\\363d) Tj ET"},
    {"griego en UTF-8 y a la derecha", W "/FT /Tx /V <EFBBBFCE91CEB8CEAECEBDCEB1> /DA (/TiRo 20 Tf 0 0 1 rg) /Q 2" CAJA,
     RECORTE "BT /Ftl 20 Tf 0 0 1 rg 124 43 Td (EFGHI) Tj ET"},
    {"cirílico en varias líneas", W "/FT /Tx /Ff 4096 /V <FEFF0414043000200431044B> /DA (/Cour 10 Tf 0 g) /Q 0 /Rect [20 30 44 70]",
     "20 30 24 40 re W n BT /Fcl 10 Tf 0 g 1 0 0 1 22 58 Tm (JK) Tj 1 0 0 1 22 46.5 Tm (LM) Tj ET"},
    {"una sola letra que no está en ninguna fuente: no se escribe el campo", W "/FT /Tx /V <FEFF004100F120AC4E2D> /DA (/Helv 20 Tf 0 g) /Q 0" CAJA, ""},
    {"un emoji: solo el fondo", W "/FT /Tx /V <FEFF0041D83DDE00> /DA (/Helv 20 Tf 0 g) /Q 0 /MK << /BG [0.8 1 0.8] >>" CAJA, "0.8 1 0.8 rg 20 30 160 40 re f"},
    {"en una FreeText, un recuadro en su sitio", "/Subtype /FreeText /Contents <FEFF004100F120AC4E2D> /DA (/Helv 10 Tf 0 g) /BS << /W 0 >>" CAJA,
     RECORTE "BT /Fh 10 Tf 0 g 0 G 1 0 0 1 22 58 Tm (A\\361\\200) Tj /Fz 10 Tf 1 Tr 0.6 w (n) Tj ET"},
    {"una FreeText en Courier, centrada y en color, con un emoji de dos mitades y su selector", "/Subtype /FreeText /Contents <FEFF0041D83DDE00FE0F0042> /DA (/Cour 10 Tf 1 0 0 rg) /Q 1 /BS << /W 0 >>" CAJA,
     RECORTE "BT /Fc 10 Tf 1 0 0 rg 1 0 0 RG 1 0 0 1 90.195 58 Tm (A) Tj /Fz 10 Tf 1 Tr 0.6 w (n) Tj 0 Tr /Fc 10 Tf (B) Tj ET"},
    {"una contraseña con letras que faltan", W "/FT /Tx /Ff 8192 /V <FEFF00414E2DD83DDE00> /DA (/Helv 20 Tf 0 g) /Q 0" CAJA, RECORTE "BT /Fh 20 Tf 0 g 22 43 Td (***) Tj ET"},
    {"un pulsador con un adorno que falta", W "/FT /Btn /Ff 65536 /MK << /CA <FEFF004F004B002025B6> >> /DA (/Helv 12 Tf 0 0 1 rg)" CAJA,
     RECORTE "BT /Fh 12 Tf 0 0 1 rg 0 0 1 RG 85.096 45.8 Td (OK ) Tj /Fz 12 Tf 1 Tr 0.72 w (n) Tj ET"},
    {"guion duro y espacio fino", W "/FT /Tx /V <FEFF004120110031202F0032> /DA (/Helv 20 Tf 0 g) /Q 0" CAJA, RECORTE "BT /Fh 20 Tf 0 g 22 43 Td (A-1 2) Tj ET"},
    {"árabe con puntuación: no quedan los signos sueltos", W "/FT /Tx /V <FEFF06450631062D06280627002C00200028064606350029002E> /DA (/Helv 20 Tf 0 g) /Q 0" CAJA, ""},
    {"árabe en UTF-8 y con fondo: solo el fondo", W "/FT /Tx /V <EFBBBFD985D8B1D8ADD8A8D8A72E2E2E> /DA (/Helv 20 Tf 0 g) /Q 0 /MK << /BG [0.8 1 0.8] >>" CAJA,
     "0.8 1 0.8 rg 20 30 160 40 re f"},
    {"marcas de dirección y espacios raros: no son letras que falten", W "/FT /Tx /V <FEFF200E200E200F0041200F2003> /DA (/Helv 20 Tf 0 g) /Q 0" CAJA,
     RECORTE "BT /Fh 20 Tf 0 g 22 43 Td (A) Tj ET"},
    {"un octeto nulo no es una letra", W "/FT /Tx /V (A\\000B\\000) /DA (/Helv 20 Tf 0 g) /Q 0" CAJA, RECORTE "BT /Fh 20 Tf 0 g 22 43 Td (AB) Tj ET"},
    {"FreeText en árabe, con borde: un recuadro por letra", "/Subtype /FreeText /Contents <FEFF0645063106620021002E002E> /DA (/Helv 10 Tf 0 g) /BS << /W 2 >>" CAJA,
     "0 G 2 w 21 31 158 38 re S 22 32 156 36 re W n BT /Fz 10 Tf 0 g 0 G 1 0 0 1 24 56 Tm 1 Tr 0.6 w (nnn) Tj 0 Tr /Fh 10 Tf (!..) Tj ET"},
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
    {"girado 90 grados: de abajo arriba", W "/FT /Tx /V (Hola) /DA (/Helv 20 Tf 0 g) /Q 0 /MK << /R 90 >> /Rect [80 10 120 90]",
     "0 1 -1 0 120 10 cm 0 0 80 40 re W n BT /Fh 20 Tf 0 g 2 13 Td (Hola) Tj ET"},
    {"girado 180, con fondo y borde, a la derecha", W "/FT /Tx /V (abc) /DA (/Cour 10 Tf 0 g) /Q 2 /MK << /R 180 /BG [0.8 1 0.8] /BC [1 0 0] >> /BS << /W 2 >>" CAJA,
     "0.8 1 0.8 rg 20 30 160 40 re f 1 0 0 RG 2 w 21 31 158 38 re S -1 0 0 -1 180 70 cm 2 2 156 36 re W n BT /Fc 10 Tf 0 g 138 16.5 Td (abc) Tj ET"},
    {"girado 270, en varias líneas", W "/FT /Tx /Ff 4096 /V (uno dos tres) /DA (/Helv 10 Tf 0 g) /Q 0 /MK << /R 270 >> /Rect [80 20 120 70]",
     "0 -1 1 0 80 70 cm 0 0 50 40 re W n BT /Fh 10 Tf 0 g 1 0 0 1 2 28 Tm (uno dos) Tj 1 0 0 1 2 16.5 Tm (tres) Tj ET"},
    {"girado -90, que es 270, con el cuerpo automático: cuenta la caja girada", W "/FT /Tx /V (Hi) /Q 0 /MK << /R -90 >> /Rect [80 10 120 90]",
     "0 -1 1 0 80 90 cm 0 0 80 40 re W n BT /Ft 26.6666667 Tf 0 0.5 0 rg 2 10.6666667 Td (Hi) Tj ET"},
    {"peine girado 90 grados", W "/FT /Tx /Ff 16777216 /MaxLen 2 /V (AB) /DA (/Helv 20 Tf 0 g) /Q 0 /MK << /R 90 >> /Rect [80 10 120 90]",
     "0 1 -1 0 120 10 cm 0 0 80 40 re W n BT /Fh 20 Tf 0 g 1 0 0 1 13.33 13 Tm (A) Tj 1 0 0 1 53.33 13 Tm (B) Tj ET"},
    {"casilla marcada y girada 90 grados", W "/FT /Btn /AS /Si /MK << /CA (8) /R 90 >> /DA (/ZaDb 0 Tf 0 g) /Rect [80 30 120 70]",
     "0 1 -1 0 120 30 cm BT /Fz 32 Tf 0 g 7.2 8.8 Td (8) Tj ET"},
    {"pulsador girado 450 grados, que son 90", W "/FT /Btn /Ff 65536 /MK << /CA (OK) /R 450 >> /DA (/Helv 12 Tf 0 g) /Rect [80 10 120 90]",
     "0 1 -1 0 120 10 cm 0 0 80 40 re W n BT /Fh 12 Tf 0 g 31.33 15.8 Td (OK) Tj ET"},
    {"/R que no es de 90 en 90: sin girar", W "/FT /Tx /V (Hola) /DA (/Helv 20 Tf 0 g) /Q 0 /MK << /R 45 >>" CAJA, RECORTE "BT /Fh 20 Tf 0 g 22 43 Td (Hola) Tj ET"},
    {"girado y vacío: solo el fondo", W "/FT /Tx /DA (/Helv 20 Tf 0 g) /MK << /R 90 /BG [0.8 1 0.8] >>" CAJA, "0.8 1 0.8 rg 20 30 160 40 re f"},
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

/* Una /Opt larga que comparten varios campos: cada uno enseña lo mismo que con una corta que solo lleva lo suyo. Y con miles de campos y
 * decenas de miles de opciones, sin recorrerlas en cada campo. */
static void listas_largas(void) {
    static const struct { const char *largo, *corto; } pares[] = {
        {"/V (v777)", "/V (a) /Opt [[(a) (texto 777)]]"},                /* una del final */
        {"/V (v3)", "/V (a) /Opt [[(a) (texto 3)]]"},
        {"/V (doble)", "/V (a) /Opt [[(a) (texto 100)]]"},               /* repetida: la primera */
        {"/V (doble) /I [600]", "/V (a) /Opt [[(a) (texto 600)]]"},      /* y la señalada */
        {"/V (doble) /I [5]", "/V (a) /Opt [[(a) (texto 100)]]"},        /* señala otra */
        {"/V (doble) /I [90000]", "/V (a) /Opt [[(a) (texto 100)]]"},
        {"/V (ninguna)", "/V (ninguna) /Opt [(a)]"},
        {"/V (suelta)", "/V (suelta) /Opt [(a)]"},                       /* una opción que no es un par */
    };
    enum { PARES = sizeof(pares) / sizeof(pares[0]), OPCIONES = 60000, CAMPOS = 3000 };
    pdf o = {0};
    texto opt = {0};
    pdf_arbol(&o, 2, 3, 1);
    for (int p = 0; p < 2; p++) {
        texto t = {0};
        for (int i = 0; i < PARES; i++)
            poner(&t, "<< /Type /Annot /Subtype /Widget /FT /Ch /Rect [10 %d 190 %d] /DA (/Helv 9 Tf 0 g) %s %s >>", 180 - 20 * i, 196 - 20 * i,
                  p ? pares[i].corto : pares[i].largo, p ? "" : "/Opt 5 0 R");
        pdf_objeto(&o, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Annots [%s] >>", t.b);
        free(t.b);
    }
    for (int i = 0; i < 800; i++) {
        if (i == 100 || i == 400 || i == 600) poner(&opt, "[(doble) (texto %d)]", i);
        else if (i == 50) poner(&opt, "(suelta)");
        else poner(&opt, "[(v%d) (texto %d)]", i, i);
    }
    pdf_objeto(&o, "[%s]", opt.b);
    pdf_acabar(&o);
    bp_doc *d = pdf_abrir(&o);
    static uint8_t a[400 * 400 * 4], b[400 * 400 * 4];
    dibujar(d, 0, 400, 400, 1, a);
    dibujar(d, 1, 400, 400, 1, b);
    COMPROBAR(memcmp(a, b, sizeof(a)) == 0, "una /Opt larga no enseña lo mismo que una corta");
    for (int i = 0; i < PARES; i++) {
        int tinta = 0;
        for (int j = (8 + 40 * i) * 400 * 4; j < (40 + 40 * i) * 400 * 4; j++) tinta += b[j] != 255;
        COMPROBAR(tinta > 20, "listas largas, campo %d: no se ve", i);
    }
    bp_close(d);
    pdf_liberar(&o);
    opt.n = 0;
    for (int i = 0; i < OPCIONES; i++) poner(&opt, "[(v%d) (t%d)]", i, i);
    double cpu[2];
    for (int k = 0; k < 2; k++) { /* con su texto en /V y sin opciones, y buscándolo en la lista: sale lo mismo */
        pdf q = {0};
        texto t = {0};
        for (int i = 0; i < CAMPOS; i++)
            poner(&t, "<< /Type /Annot /Subtype /Widget /FT /Ch /Rect [%d %d %d %d] /DA (/Helv 5 Tf 0 g) /V (%c%d) %s >>",
                  i % 30 * 20, i / 30 * 8, i % 30 * 20 + 19, i / 30 * 8 + 7, k ? 'v' : 't', OPCIONES - 1 - i, k ? "/Opt 4 0 R" : "");
        pdf_arbol(&q, 1, 3, 1);
        pdf_objeto(&q, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 600 800] /Annots [%s] >>", t.b);
        pdf_objeto(&q, "[%s]", opt.b);
        pdf_acabar(&q);
        d = pdf_abrir(&q);
        const clock_t c0 = clock();
        dibujar(d, 0, 300, 400, 1, k ? b : a);
        cpu[k] = (double)(clock() - c0) / CLOCKS_PER_SEC;
        bp_close(d);
        pdf_liberar(&q);
        free(t.b);
    }
    COMPROBAR(memcmp(a, b, 300 * 400 * 4) == 0, "%d campos con %d opciones: no enseñan su texto", CAMPOS, OPCIONES);
    COMPROBAR(cpu[1] < 5.0 * cpu[0] + 0.4, "%d campos con %d opciones: %.2f s de procesador, y sin ellas, %.2f", CAMPOS, OPCIONES, cpu[1], cpu[0]);
    free(opt.b);
}

/* Ocho listas de 65.536 referencias a dos opciones con el valor largo e igual hasta el último byte, menos la última, que es la que buscan
 * los 200 campos. El fichero no llega a 5 MB, y leer el valor en cada referencia son 2 GB; hacerlo en cada campo, 50. Sale lo mismo que
 * con el texto puesto en /V, y no cuesta mucho más que con un valor corto. */
static void opciones_repetidas(void) {
    enum { LISTAS = 8, REFERENCIAS = 65536, CAMPOS = 200 };
    static uint8_t px[3][300 * 400 * 4];
    double cpu[3];
    texto refs = {0};
    for (int i = 1; i < REFERENCIAS; i++) poner(&refs, "%d 0 R ", 4 + (i & 1));
    for (int k = 0; k < 3; k++) { /* sin opciones, con un valor corto y con uno largo */
        pdf o = {0};
        texto t = {0};
        char valor[4096];
        const int largo = k == 2 ? 4095 : 10;
        memset(valor, 'z', sizeof(valor));
        valor[largo] = 0;
        for (int i = 0; i < CAMPOS; i++) {
            poner(&t, "<< /Type /Annot /Subtype /Widget /FT /Ch /Rect [%d %d %d %d] /DA (/Helv 9 Tf 0 g) ", i % 10 * 60, i / 10 * 40, i % 10 * 60 + 58,
                  i / 10 * 40 + 38);
            if (k) poner(&t, "/V (%sc) /Opt %d 0 R >>", valor, 6 + i % LISTAS);
            else poner(&t, "/V (lista %d) >>", i % LISTAS);
        }
        pdf_arbol(&o, 1, 3, 1);
        pdf_objeto(&o, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 600 800] /Annots [%s] >>", t.b);
        for (int i = 0; i < 2; i++) pdf_objeto(&o, "[(%s%c) (x)]", valor, 'a' + i);
        for (int i = 0; i < LISTAS; i++) pdf_objeto(&o, "[%s[(%sc) (lista %d)]]", refs.b, valor, i);
        pdf_acabar(&o);
        bp_doc *d = pdf_abrir(&o);
        const clock_t c0 = clock();
        dibujar(d, 0, 300, 400, 1, px[k]);
        cpu[k] = (double)(clock() - c0) / CLOCKS_PER_SEC;
        bp_close(d);
        pdf_liberar(&o);
        free(t.b);
        COMPROBAR(memcmp(px[k], px[0], sizeof(px[0])) == 0, "opciones repetidas, valor de %d bytes: no se ve el texto de su opción", largo + 1);
    }
    COMPROBAR(cpu[2] < 8.0 * cpu[1] + 0.3, "%d listas con dos opciones repetidas: %.2f s de procesador, y con un valor corto, %.2f", LISTAS, cpu[2],
              cpu[1]);
    free(refs.b);
}

/* 4.000 campos con el mismo /V, de medio millón de letras árabes: no se escribe ninguna, y no se lee entero en cada uno. */
static void valor_compartido(void) {
    enum { CAMPOS = 4000, CORTO = 8000, LETRAS = 500000 }; /* CORTO, algo menos de lo que se mira */
    static uint8_t px[2][300 * 400 * 4];
    double cpu[2];
    for (int k = 0; k < 2; k++) {
        pdf o = {0};
        texto t = {0}, v = {0};
        for (int i = 0; i < CAMPOS; i++)
            poner(&t, "<< /Type /Annot /Subtype /Widget /FT /Tx /Rect [%d %d %d %d] /DA (/Helv 5 Tf 0 g) /V 4 0 R >>", i % 40 * 15, i / 40 * 8, i % 40 * 15 + 14,
                  i / 40 * 8 + 7);
        for (int i = 0; i < (k ? LETRAS : CORTO); i++) anadir(&v, "0645", 4);
        pdf_arbol(&o, 1, 3, 1);
        pdf_objeto(&o, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 600 800] /Annots [%s] >>", t.b);
        pdf_objeto(&o, "<FEFF%s>", v.b);
        pdf_acabar(&o);
        bp_doc *d = pdf_abrir(&o);
        const clock_t c0 = clock();
        dibujar(d, 0, 300, 400, 1, px[k]);
        cpu[k] = (double)(clock() - c0) / CLOCKS_PER_SEC;
        bp_close(d);
        pdf_liberar(&o);
        free(t.b);
        free(v.b);
    }
    COMPROBAR(memcmp(px[0], px[1], sizeof(px[0])) == 0, "un valor largo en árabe pinta algo");
    COMPROBAR(cpu[1] < 4.0 * cpu[0] + 0.3, "%d campos con un valor de %d letras: %.2f s de procesador, y con %d, %.2f", CAMPOS, LETRAS, cpu[1], CORTO, cpu[0]);
    if (getenv("PRUEBA_VER")) printf("valor compartido: %.2f s, y corto, %.2f\n", cpu[1], cpu[0]);
}

/* Cada letra de kripta_anot_letras.inc, sola en un campo: se ve en las tres fuentes. */
static void todas_las_letras(void) {
    enum { LETRAS = sizeof(bp_campo_letras) / sizeof(bp_campo_letras[0]) };
    static const char *const fuentes[] = {"Helv", "TiRo", "Cour"};
    static uint8_t px[400 * 400 * 4];
    pdf o = {0};
    pdf_arbol(&o, 3, 3, 1);
    for (int p = 0; p < 3; p++) {
        texto t = {0};
        for (int i = 0; i < LETRAS; i++)
            poner(&t, "<< /Type /Annot /Subtype /Widget /FT /Tx /Rect [%d %d %d %d] /DA (/%s 12 Tf 0 g) /V <FEFF%04X> >>", i % 20 * 20, i / 20 * 20, i % 20 * 20 + 20,
                  i / 20 * 20 + 20, fuentes[p], (unsigned)bp_campo_letras[i].u);
        pdf_objeto(&o, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 400 400] /Annots [%s] >>", t.b);
        free(t.b);
    }
    pdf_acabar(&o);
    bp_doc *d = pdf_abrir(&o);
    for (int p = 0; d && p < 3; p++) {
        dibujar(d, p, 400, 400, 1, px);
        for (int i = 0; i < LETRAS; i++) {
            int tinta = 0;
            for (int y = 380 - i / 20 * 20; y < 400 - i / 20 * 20; y++)
                for (int x = i % 20 * 20; x < i % 20 * 20 + 20; x++) tinta += px[(y * 400 + x) * 4] < 200;
            COMPROBAR(tinta > 0, "U+%04X en %s: no se ve", (unsigned)bp_campo_letras[i].u, fuentes[p]);
        }
    }
    COMPROBAR(d != NULL, "todas las letras: el documento no abre");
    if (d) bp_close(d);
    pdf_liberar(&o);
}

/* bp_hide_field_values: con 0 no cambia nada; con 1 salen el fondo, el borde, los rótulos, las FreeText y los campos con apariencia, y no los
 * valores ni las marcas; y se puede cambiar con el documento abierto. La última anotación (de 220 filas para abajo) es una apariencia sin
 * /Resources que usa un nombre de fuente que pone el motor para los valores: no se queda con la textura del otro modo. */
static void sin_valores(void) {
#define CAMPO(caja, resto) "<< /Type /Annot /Subtype /Widget /Rect [" caja "] /DA (/TiRo 12 Tf 0 g) " resto " >> "
#define FONDO " /MK << /BG [0.8 1 0.8] /BC [1 0 0] >>"
    static const char *const valores[] = {"/V (Hola)", "/V (dos)", "/AS /Si", "/AS /Si"}, *const nada[] = {"", "", "/AS /Off", "/AS /Off"};
    pdf o = {0};
    pdf_arbol(&o, 2, 3, 1);
    for (int p = 0; p < 2; p++) {
        const char *const *v = p ? nada : valores;
        pdf_objeto(&o, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Annots [" CAMPO("10 170 90 190", "/FT /Tx %s" FONDO) CAMPO("110 170 190 190", "/FT /Ch %s")
                       CAMPO("10 140 30 160", "/FT /Btn %s" FONDO) CAMPO("40 140 60 160", "/FT /Btn /Ff 32768 %s")
                       "<< /Type /Annot /Subtype /Widget /FT /Btn /Ff 65536 /Rect [110 140 190 160] /DA (/Helv 12 Tf 0 g) /MK << /CA (OK) /BG [0.8 0.8 1] >> >> "
                       "<< /Type /Annot /Subtype /FreeText /Rect [10 100 90 130] /Contents (nota) /DA (/Cour 12 Tf 0 g) >> "
                       CAMPO("110 100 190 130", "/FT /Tx /V (Hola) /AP << /N 5 0 R >>") CAMPO("10 10 190 90", "/FT /Tx /V (x) /AP << /N %d 0 R >>") "] >>",
                   v[0], v[1], v[2], v[3], 6 + p);
    }
    pdf_flujo(&o, "0 0 1 rg 0 0 1 1 re f", 21, "/Type /XObject /Subtype /Form /BBox [0 0 1 1] /Resources << >>");
    static const char usa[] = "1 0 0 rg 0 0 40 40 re f BT /KFt 40 Tf 0 g 50 10 Td (AB) Tj ET", solo[] = "1 0 0 rg 0 0 40 40 re f";
    pdf_flujo(&o, usa, sizeof(usa) - 1, "/Type /XObject /Subtype /Form /BBox [0 0 180 80]");
    pdf_flujo(&o, solo, sizeof(solo) - 1, "/Type /XObject /Subtype /Form /BBox [0 0 180 80]");
    pdf_acabar(&o);
    static uint8_t con[400 * 400 * 4], sin[400 * 400 * 4], limpia[400 * 400 * 4], px[400 * 400 * 4];
    bp_doc *d = pdf_abrir(&o);
    bp_hide_field_values(d, 7); /* encendida antes de dibujar nada */
    dibujar(d, 0, 400, 400, 1, limpia);
    bp_close(d);
    d = pdf_abrir(&o);
    dibujar(d, 0, 400, 400, 1, con);
    dibujar(d, 1, 400, 400, 1, sin);
    COMPROBAR(memcmp(limpia, sin, 220 * 400 * 4) == 0, "sin valores: no sale lo mismo que en unos campos vacíos");
    int distintos = 0;
    for (int i = 0; i < 220 * 400 * 4; i++) distintos += con[i] != sin[i];
    COMPROBAR(distintos > 300, "sin valores: la página con ellos y la que no los tiene son casi iguales (%d)", distintos);
    for (int hilos = 1; hilos <= 8; hilos += 7) {
        for (int vez = 0; vez < 3; vez++) {
            bp_hide_field_values(d, 1);
            dibujar(d, 0, 400, 400, hilos, px);
            COMPROBAR(memcmp(px, limpia, sizeof(px)) == 0, "sin valores, vez %d, %d hilos: no sale lo mismo que en un documento recién abierto", vez, hilos);
            bp_hide_field_values(d, 0);
            dibujar(d, 0, 400, 400, hilos, px);
            COMPROBAR(memcmp(px, con, sizeof(px)) == 0, "con valores otra vez, vez %d, %d hilos: no sale lo mismo que al principio", vez, hilos);
        }
    }
    bp_close(d);
    bp_hide_field_values(NULL, 1);
    pdf_liberar(&o);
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
                   " /Fhl << /Type /Font /Subtype /Type1 /BaseFont /Helvetica " CODIGOS " >> /Fcl << /Type /Font /Subtype /Type1 /BaseFont /Courier " CODIGOS " >>"
                   " /Ftl << /Type /Font /Subtype /Type1 /BaseFont /Times-Roman " CODIGOS " >>"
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
    todas_las_letras();
    sin_valores();
    hostiles();
    listas_largas();
    opciones_repetidas();
    valor_compartido();
    return resultado("campos_sin_apariencia");
}
