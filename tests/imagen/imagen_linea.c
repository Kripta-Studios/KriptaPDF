/* SPDX-License-Identifier: AGPL-3.0-only */
/* Imágenes en línea (Kripta Studios; ISO 32000-1, 8.9.7). Con una clave entera y abreviada a la vez vale la abreviada, vaya
 * antes o después (ISO 32000-2, 8.9.7). EI puede ir pegado al fin de los datos con filtro, y en ASCII85 un «EI» de los
 * datos no lo es. Lo que va detrás de EI puede llevar bytes que no son texto dentro de cadenas, nombres y comentarios (7.2 y 7.3); un « EI »
 * dentro de lo que el filtro da por datos no los acaba, pero si el filtro
 * dice ocupar más de lo que hay, sí; y con una /L que no llega a EI se busca. Buscar el fin de miles de imágenes no cuesta mirar cada vez
 * todo lo que sigue. */
#include "coste.h"
#include "pares.h"

#define DATOS " ID FF0000 00FF00 0000FF 204060>\nEI Q"
#define PON "q 100 0 0 100 0 0 cm BI "
#define DOS PON "/W 2 /H 2 /BPC 8 /CS /RGB "
#define LUEGO "EI Q 0 0 1 rg 0 0 30 30 re f"
#define GRIS PON "/W 8 /H 1 /BPC 8 /CS /G "
#define OCHO GRIS "ID \xe1 EI Q\xf0\x91\nEI Q "
#define AZUL " 0 0 1 rg 0 0 30 30 re f"
#define RESTO(x) GRIS "/F /RL ID \x07\xe1 EI Q\xf0\x91\x80\n" x AZUL
#define L257 PON "/W 257 /H 1 /BPC 8 /CS /G "
#define D64 "\xe1 EI Q BT /F1 9 Tf ET q Q n W q Q EI Q 1 0 0 rg 9 9 9 re f q Q z"
#define D257 D64 D64 D64 D64 "k"
#define L78 PON "/W 78 /H 1 /BPC 8 /CS /G "
#define D70 "I q Q 1 0 0 rg 9 9 9 re f q Q q Q q Q q Q q Q q Q q Q q Q q Q q Q q Q " /* 70 es la E */
#define TAPA " 0 0 1 rg 0 0 100 100 re f"
#define BIEN PON "/W 2 /H 2 /BPC 8 /CS /RGB /F /AHx" DATOS

typedef enum encadenado { FLATE, DCT } encadenado;

enum { LADO = 60 };

/* El PDF de una página con ese contenido, que se libera. */
static pdf con_contenido(texto t) {
    pdf p = {0};
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&p, "<< /Type /Pages /Count 1 /Kids [3 0 R] >>");
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R >>");
    pdf_flujo(&p, t.b, t.n, "%s", "");
    pdf_acabar(&p);
    free(t.b);
    return p;
}

/* Segundos de CPU, los mejores de tres, de dibujar abierta una página con ese contenido, que se libera. */
static double lo_que_cuesta(texto t) {
    static uint8_t px[LADO * LADO * 4];
    pdf p = con_contenido(t);
    double mejor = 1e9;
    for (int vez = 0; vez < 3; vez++) {
        bp_doc *d = pdf_abrir(&p);
        const double t0 = cpu_s();
        dibujar(d, 0, LADO, LADO, 1, px);
        const double dt = cpu_s() - t0;
        if (dt < mejor) mejor = dt;
        bp_close(d);
    }
    pdf_liberar(&p);
    return mejor;
}

/* n imágenes sin acabar de 9 x 9 en el filtro `fin`, cuyo primer tramo dice llegar justo a la cola, de `veces` tramos vacíos. Sin
 * `encajan`, el tramo no es de ese filtro y no hay nada que seguir. */
static texto encadenadas(encadenado fin, int n, int veces, bool encajan) {
    static const char flate[] = "BI /W 9 /H 9 /BPC 8 /CS /G /F /Fl ID \x78\x01\0", dct[] = "BI /W 9 /H 9 /BPC 8 /CS /G /F /DCT ID \xff\xd8\xff\xe0";
    const char *const cab = fin == FLATE ? flate : dct, *const vacio = fin == FLATE ? "\0\0\0\xff\xff" : "\xff\xe0\0\2";
    const size_t lc = fin == FLATE ? sizeof(flate) - 1 : sizeof(dct) - 1, lv = fin == FLATE ? 5 : 4, una = lc + (fin == FLATE ? 4 : 2) + 4;
    texto t = {0};
    hacer_sitio(&t, (size_t)n * una + (size_t)veces * lv);
    for (int i = 0; i < n; i++) {
        const unsigned l = (unsigned)((size_t)(n - 1 - i) * una + 4 + (fin == FLATE ? 0 : 2)), no = encajan ? ~l : l;
        const char largo[4] = {(char)l, (char)(l >> 8), (char)no, (char)(no >> 8)}, seg[2] = {(char)(encajan ? l >> 8 : 0), (char)(encajan ? l : 0)};
        memcpy(t.b + t.n, cab, lc);
        memcpy(t.b + t.n + lc, fin == FLATE ? largo : seg, una - lc - 4);
        memcpy(t.b + t.n + una - 4, "\nEI ", 4);
        t.n += una;
    }
    for (int i = 0; i < veces; i++, t.n += lv) memcpy(t.b + t.n, vacio, lv);
    return t;
}

/* n imágenes RunLength de un solo dato que dicen ser de lado x lado, y detrás ceros. */
static texto de_un_dato(int n, int lado, size_t ceros) {
    texto t = {0};
    for (int i = 0; i < n; i++) {
        poner(&t, "BI /W %04d /H %04d /BPC 8 /CS /G /F /RL ID ?a\nEI\n", lado, lado);
        t.b[t.n - 6] = 0;
    }
    hacer_sitio(&t, ceros);
    memset(t.b + t.n, 0, ceros);
    t.n += ceros;
    return t;
}

/* Imágenes que dicen ocupar más de lo que ocupan, y detrás algo por donde seguir sus tramos: contra otras iguales que dicen la verdad.
 * Mirando desde cada una todo lo que sigue, el coste es el producto; y con un tope para cada una, sigue siendo muchas veces el de leerlas. */
static void sin_mirar_de_mas(void) {
    const double rl[2] = {lo_que_cuesta(de_un_dato(8000, 1, 500000)), lo_que_cuesta(de_un_dato(8000, 8000, 500000))};
    const double fl[2] = {lo_que_cuesta(encadenadas(FLATE, 1300, 200000, false)), lo_que_cuesta(encadenadas(FLATE, 1300, 200000, true))};
    const double dct[2] = {lo_que_cuesta(encadenadas(DCT, 1300, 250000, false)), lo_que_cuesta(encadenadas(DCT, 1300, 250000, true))};
    const double mil[2] = {lo_que_cuesta(de_un_dato(100000, 1, 0)), lo_que_cuesta(de_un_dato(100000, 8000, 0))};
    COMPROBAR(ANALIZADOR || rl[1] < 4.0 * rl[0] + 0.1, "RunLength que dice ocupar más: %.3f s, y %.3f si no", rl[1], rl[0]);
    COMPROBAR(ANALIZADOR || mil[1] < 4.0 * mil[0] + 0.05, "100.000 RunLength que dicen ocupar más: %.3f s, y %.3f si no", mil[1], mil[0]);
    COMPROBAR(ANALIZADOR || fl[1] < 4.0 * fl[0] + 0.1, "Flate encadenado: %.3f s, y %.3f si no", fl[1], fl[0]);
    COMPROBAR(ANALIZADOR || dct[1] < 4.0 * dct[0] + 0.1, "DCT encadenado: %.3f s, y %.3f si no", dct[1], dct[0]);
    printf("sin_mirar_de_mas: RunLength %.3f y %.3f s, 100.000 %.3f y %.3f, Flate %.3f y %.3f, DCT %.3f y %.3f\n", rl[0], rl[1], mil[0], mil[1], fl[0], fl[1], dct[0], dct[1]);
}

/* Una imagen RunLength buena de lado x lado con todos los tramos que caben, literales de un byte, o uno de cada dos una pareja, y en medio
 * uno con un EI que parece el fin; detrás, un cuadro. Con /L, los mismos datos dicen lo que ocupan. Delante, si no es 0, otra buena de
 * delante x delante. */
static texto tramos_cortos(int lado, bool parejas, bool con_largo, int delante) {
    static const char medio[] = "\x91 EI Q q 1 0 0 1 0 0 cm 1 0 0 1 0 0 cm 1 0 0 1 0 0 cm \x92";
    const int tam = lado * lado, lm = (int)sizeof(medio) - 1;
    texto d = {0}, t = {0};
    bool puesto = false;
    for (int n = 0, k = 0; n < tam; k++) {
        const uint8_t suelto[2] = {0, (uint8_t)(40 + k * 7 % 200)}, pareja[2] = {255, (uint8_t)(30 + k * 13 % 200)};
        if (!puesto && n >= tam / 2) {
            anadir(&d, &(uint8_t){(uint8_t)(lm - 1)}, 1);
            anadir(&d, medio, (size_t)lm);
            n += lm;
            puesto = true;
        } else if (parejas && (k & 1) && tam - n > 1) {
            anadir(&d, pareja, 2);
            n += 2;
        } else {
            anadir(&d, suelto, 2);
            n++;
        }
    }
    anadir(&d, "\x80", 1);
    if (delante) {
        poner(&t, "q 9 0 0 9 90 90 cm BI /W %d /H %d /BPC 8 /CS /G /F /RL ID ", delante, delante);
        for (int n = delante * delante; n > 0; n--) anadir(&t, "\0\x99", 2);
        poner(&t, "\x80\nEI Q ");
    }
    poner(&t, "q 100 0 0 100 0 0 cm BI /W %d /H %d /BPC 8 /CS /G /F /RL ", lado, lado);
    if (con_largo) poner(&t, "/L %d ", (int)d.n);
    poner(&t, "ID ");
    anadir(&t, d.b, d.n);
    poner(&t, "\nEI Q 0 0 1 rg 0 0 30 30 re f");
    free(d.b);
    return t;
}

/* Lo que se cuenta como mirado en vano no puede dejar sin leer una imagen buena. */
static void buenas_de_tramos_cortos(void) {
    static const int lados[] = {60, 90, 200, 300, 60}, delante[] = {0, 0, 0, 0, 700}; /* los datos de 700 x 700 no se ven enteros */
    for (int i = 0; i < 10; i++) {
        static uint8_t px[2][LADO * LADO * 4];
        for (int k = 0; k < 2; k++) {
            pdf p = con_contenido(tramos_cortos(lados[i / 2], i & 1, k == 1, delante[i / 2]));
            bp_doc *d = pdf_abrir(&p);
            dibujar(d, 0, LADO, LADO, 1, px[k]);
            bp_close(d);
            pdf_liberar(&p);
        }
        const uint8_t *const c = px[0] + ((LADO - 5) * LADO + 5) * 4;
        COMPROBAR(c[2] == 255 && c[0] == 0 && memcmp(px[0], px[1], sizeof(px[0])) == 0, "RunLength de %d x %d%s%s: cortada en un EI de sus datos",
                  lados[i / 2], lados[i / 2], i & 1 ? " con parejas" : "", delante[i / 2] ? ", detrás de una grande" : "");
    }
}

int main(void) {
    static const par pares[] = {
        {"nombres enteros", BIEN, PON "/Width 2 /Height 2 /BitsPerComponent 8 /ColorSpace /DeviceRGB /Filter /ASCIIHexDecode" DATOS, 100, 0},
        {"abreviadas después", BIEN, PON "/Width 1 /Height 4 /BitsPerComponent 1 /ColorSpace /DeviceGray /Filter /DCTDecode"
                                         " /W 2 /H 2 /BPC 8 /CS /RGB /F /AHx" DATOS, 100, 0},
        {"abreviadas antes", BIEN, PON "/W 2 /H 2 /BPC 8 /CS /RGB /F /AHx"
                                       " /Width 1 /Height 4 /BitsPerComponent 1 /ColorSpace /DeviceGray /Filter /DCTDecode" DATOS, 100, 0},
        {"una sí y otra no", BIEN, PON "/W 2 /Height 2 /Width 1 /BPC 8 /D [0 1 0 1 0 1] /Decode [1 0 1 0 1 0] /CS /RGB /F /AHx" DATOS, 100, 0},
        {"la última repetida", BIEN, PON "/W 5 /W 2 /H 2 /BPC 8 /CS /G /CS /RGB /F /AHx" DATOS, 100, 0},
        {"hexadecimal pegado", DOS "/F /AHx ID FF000000FF000000FF204060>\n" LUEGO, DOS "/F /AHx ID FF000000FF000000FF204060>" LUEGO, 100, 0},
        {"ASCII85 pegado", DOS "/F /A85 ID s8W-!EI(!!5sdq,~>\n" LUEGO, DOS "/F [/A85] ID s8W-!EI(!!5sdq,~>" LUEGO, 100, 0},
        {"EI( en ASCII85", DOS "/F /A85 ID s8W-!EI(!!5sdq,~>\n" LUEGO, DOS "/F /A85 ID s8W-!\nEI(!!5sdq,\n~>\n" LUEGO, 100, 0},
        {"ASCII85 sin fin", DOS "/F /A85 ID s8W-!EI(!!5sdq,~>\n" LUEGO, DOS "/F /A85 ID s8W-!EI(!!5sdq,\n" LUEGO, 100, 0},
        {"RunLength pegado", DOS "/F /RL ID \x0b" "a EIxghij!~l\x80\n" LUEGO, DOS "/F /RL ID \x0b" "a EIxghij!~l\x80" LUEGO, 100, 0},
        {"EI en RunLength", OCHO AZUL, RESTO("EI Q"), 100, 0},
        {"cadena detrás", OCHO AZUL, RESTO("EI Q BT (\200\201\376) Tj ET"), 100, 0},
        {"EI en RunLength, sin fin", OCHO AZUL, GRIS "/F /RL ID \x07\xe1 EI Q\xf0\x91\nEI Q BT (\200) Tj ET" AZUL, 100, 0},
        {"cadena tras LZW", GRIS "/F /LZW ID \x80\x0b\x60\x50\x22\x0c\x0d\x8f\nEI Q" AZUL, GRIS "/F /LZW ID \x80\x0b\x60\x50\x22\x0c\x0d\x8f\nEI Q BT (\200\201\376) Tj ET" AZUL, 100, 0},
        {"comentario tras LZW", GRIS "/F /LZW ID \x80\x0b\x60\x50\x22\x0c\x0d\x8f\nEI Q" AZUL, GRIS "/F /LZW ID \x80\x0b\x60\x50\x22\x0c\x0d\x8f\nEI Q %\342\343\317\323\n" AZUL, 100, 0},
        {"nombre tras LZW", GRIS "/F /LZW ID \x80\x0b\x60\x50\x22\x0c\x0d\x8f\nEI Q" AZUL, GRIS "/F /LZW ID \x80\x0b\x60\x50\x22\x0c\x0d\x8f\nEI Q /Cap\351 BMC EMC" AZUL, 100, 0},
        {"otra tras LZW", GRIS "/F /LZW ID \x80\x0b\x60\x50\x22\x0c\x0d\x8f\nEI Q q 9 0 0 9 50 50 cm BI /W 1 /H 1 /IM true /BPC 1 ID \x01\nEI Q" AZUL,
         GRIS "/F /LZW ID \x80\x0b\x60\x50\x22\x0c\x0d\x8f\nEI Q q 9 0 0 9 50 50 cm BI/W 1/H 1/IM true ID \x01\nEI Q" AZUL, 100, 0},
        {"Flate sin comprimir", L257 "ID " D257 "\nEI Q" AZUL, L257 "/F /Fl ID \x78\x01\x01\x01\x01\xfe\xfe" D257 "\xbc\xf1\x3e\xe4\nEI Q" AZUL, 100, 0},
        {"RunLength cortada", "q Q" TAPA, GRIS "/F /RL ID \x07\xe1\xf0\x91\nEI Q" TAPA, 100, 0},
        {"RunLength cortada, delante de otra", "q Q" TAPA, GRIS "/F /RL ID \x07\xe1\xf0\x91\nEI Q" TAPA " " GRIS "/F /RL ID \x07\xe1\xf0\x91\nEI Q" TAPA, 100, 0},
        {"Flate sin comprimir, cortada", "q Q" TAPA, L257 "/F /Fl ID \x78\x01\x01\x01\x01\xfe\xfe\xe1\xf0\x91\nEI Q" TAPA, 100, 0},
        {"Flate sin comprimir, sin su suma", L257 "ID " D257 "\nEI Q" AZUL, L257 "/F /Fl ID \x78\x01\x01\x01\x01\xfe\xfe" D257 "\nEI Q" AZUL, 100, 0},
        {"RunLength, tramo de 70 tras un blanco", L78 "ID abcdefg " D70 "\nEI Q" AZUL, L78 "/F /RL ID \x07" "abcdefg E" D70 "\x80\nEI Q" AZUL, 100, 0},
        {"DCT cortada", "q Q" TAPA, GRIS "/F /DCT ID \xff\xd8\xff\xe0\x01\x90JFIF\nEI Q" TAPA, 100, 0},
        {"/L corta", RESTO("EI Q"), GRIS "/L 4 /F /RL ID \x07\xe1 EI Q\xf0\x91\x80\nEI Q" AZUL, 100, 0},
        {"/L larga", RESTO("EI Q"), GRIS "/L 90 /F /RL ID \x07\xe1 EI Q\xf0\x91\x80\nEI Q" AZUL, 100, 0},
        {"/L corta, hexadecimal", DOS "/F /AHx ID FF000000FF000000FF204060>\n" LUEGO, DOS "/L 9 /F /AHx ID FF000000FF000000FF204060>\n" LUEGO, 100, 0},
        {"/L larga, ASCII85", DOS "/F /A85 ID s8W-!EI(!!5sdq,~>\n" LUEGO, DOS "/L 40 /F /A85 ID s8W-!EI(!!5sdq,~>\n" LUEGO, 100, 0},
    };
    pares_correr("imagen_linea", "", NULL, 0, pares, (int)(sizeof(pares) / sizeof(pares[0])));
    buenas_de_tramos_cortos();
    sin_mirar_de_mas();
    return fallos != 0;
}
