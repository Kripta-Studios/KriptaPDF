/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los perfiles de ICCBased (Kripta Studios; ISO 32000-1, 8.6.5.5). Con los primarios de sRGB cambiados de sitio
 * y su curva, el color sale con los canales cambiados igual; con los suyos, tal cual; y un gris lineal pasa por la curva
 * de sRGB. En rellenos y trazos, una imagen, un sombreado de cada familia, una paleta, el alternativo de una Separation,
 * DefaultRGB, un patrón incoloro y un contenido largo. Las curvas, escritas de cada manera. El perfil manda sobre
 * /Alternate. Los de tablas, igual, en sus tres formatos y con sus dos espacios de conexión. Uno cortado, de otro número de
 * componentes o con etiquetas fuera no cuenta: vale el del dispositivo. Una imagen grande con uno de tablas, reducida poco o mucho, con
 * máscara y sin ella, sale como con el mismo perfil en curvas y matriz, también si sus colores coinciden en los bits bajos.
 * Los de cuatro tintas, igual, en los mismos sitios y con DefaultCMYK: el color es el de su tabla colorimétrica, con el negro
 * que imprime el perfil llevado al negro. */
#include <math.h>
#include "pares.h"

#define CUADRO "10 10 60 60 re f"
#define LINEA "8 w 10 85 m 90 85 l S"

typedef struct { uint8_t b[16384]; size_t n; } bytes;

static void be(bytes *p, uint32_t v, int n) {
    for (int i = n - 1; i >= 0; i--) p->b[p->n++] = (uint8_t)(v >> (8 * i));
}
static void tag(bytes *p, const char *s) { for (int i = 0; i < 4; i++) p->b[p->n++] = (uint8_t)s[i]; }
static void fijo(bytes *p, double v) { be(p, (uint32_t)(int32_t)lround(v * 65536.0), 4); }

enum { PARA, TABLA, GAMMA1, LINEAL }; /* las dos primeras, la curva de sRGB; las otras, la recta */

static double srgb_lineal(double x) { return x > 0.04045 ? pow((x + 0.055) / 1.055, 2.4) : x / 12.92; }

/* El perfil, en hexadecimal. orden: qué primario de sRGB es cada canal, o NULL si es de gris. corta: bytes que se dejan. */
static char *perfil(const int *orden, int curva, const char *espacio, size_t corta) {
    static const double prim[3][3] = {{0.4360747, 0.2225045, 0.0139322}, {0.3850649, 0.7168786, 0.0971045}, {0.1430804, 0.0606169, 0.7141733}};
    static const char *const nombre[6] = {"rXYZ", "gXYZ", "bXYZ", "rTRC", "gTRC", "bTRC"};
    bytes c = {{0}, 0}, p = {{0}, 0};
    if (curva == PARA) {
        tag(&c, "para"); be(&c, 0, 4); be(&c, 3, 2); be(&c, 0, 2);
        fijo(&c, 2.4); fijo(&c, 1 / 1.055); fijo(&c, 0.055 / 1.055); fijo(&c, 1 / 12.92); fijo(&c, 0.04045);
    } else {
        const int n = curva == TABLA ? 1024 : curva == GAMMA1 ? 1 : 0;
        tag(&c, "curv"); be(&c, 0, 4); be(&c, (uint32_t)n, 4);
        for (int i = 0; i < n; i++) be(&c, n == 1 ? 256u : (uint32_t)lround(65535.0 * srgb_lineal(i / 1023.0)), 2);
        if (n == 1) be(&c, 0, 2);
    }
    const int nt = orden ? 6 : 1;
    const size_t xyz = 132 + 12 * (size_t)nt, trc = xyz + (orden ? 60 : 0);
    be(&p, (uint32_t)(trc + c.n), 4);
    p.n = 12; tag(&p, "mntr"); tag(&p, espacio); tag(&p, "XYZ ");
    p.n = 36; tag(&p, "acsp");
    p.n = 128; be(&p, (uint32_t)nt, 4);
    for (int i = 0; i < nt; i++) {
        tag(&p, orden ? nombre[i] : "kTRC");
        be(&p, (uint32_t)(orden && i < 3 ? xyz + 20 * (size_t)i : trc), 4);
        be(&p, (uint32_t)(orden && i < 3 ? 20 : c.n), 4);
    }
    for (int i = 0; orden && i < 3; i++) {
        tag(&p, "XYZ "); be(&p, 0, 4);
        for (int k = 0; k < 3; k++) fijo(&p, prim[orden[i]][k]);
    }
    memcpy(p.b + p.n, c.b, c.n);
    p.n += c.n;
    if (corta) p.n = corta;
    texto t = {0};
    for (size_t i = 0; i < p.n; i++) poner(&t, "%02x", p.b[i]);
    poner(&t, ">");
    return t.b;
}

/* Un perfil de tablas (ICC.1:2010, 10.10 a 10.12), en hexadecimal. Los dos primeros son el espacio girado, con XYZ: curvas
 * de sRGB y, en una tabla de dos nodos por lado, la suma de los primarios; llevan además una A2B0 sin girar, que no es la
 * que se usa. Los otros, con Lab: la claridad es la primera componente, y sin color. */
enum { LUT16, MAB, LUT16_LAB, LUT8_LAB, LUT16_CORTO };

static void etiqueta_de_tablas(bytes *p, int tipo, const int *orden) {
    static const double prim[3][3] = {{0.4360747, 0.2225045, 0.0139322}, {0.3850649, 0.7168786, 0.0971045}, {0.1430804, 0.0606169, 0.7141733}};
    const size_t inicio = p->n;
    const bool lab = tipo == LUT16_LAB || tipo == LUT8_LAB;
    const int ancho = tipo == LUT8_LAB ? 1 : 2, entradas = 256;
    const double tope = ancho == 1 ? 255.0 : 65535.0;
    tag(p, tipo == MAB ? "mAB " : ancho == 1 ? "mft1" : "mft2");
    be(p, 0, 4); be(p, 3, 1); be(p, 3, 1); be(p, tipo == MAB ? 0 : 2, 1); be(p, 0, 1);
    if (tipo == MAB) { /* curvas B en 32, tabla en 68 y curvas A detrás */
        be(p, 32, 4); be(p, 0, 4); be(p, 0, 4); be(p, 68, 4); be(p, 68 + 20 + 48, 4);
        for (int i = 0; i < 3; i++) { tag(p, "curv"); be(p, 0, 4); be(p, 0, 4); }
        for (int i = 0; i < 16; i++) be(p, i < 3 ? 2 : 0, 1);
        be(p, 2, 1); be(p, 0, 3);
    } else {
        for (int i = 0; i < 9; i++) fijo(p, i % 4 == 0);
        if (ancho == 2) { be(p, (uint32_t)entradas, 2); be(p, 2, 2); }
        for (int k = 0; k < 3; k++)
            for (int i = 0; i < entradas; i++) be(p, (uint32_t)lround(tope * (lab ? i / 255.0 : srgb_lineal(i / 255.0))), ancho);
    }
    for (int i = 0; i < 8; i++) {
        const int en[3] = {i >> 2, i >> 1 & 1, i & 1};
        for (int q = 0; q < 3; q++) {
            double v = 0.0;
            for (int k = 0; k < 3; k++) v += en[k] * prim[orden[k]][q];
            if (lab) be(p, q == 0 ? (en[0] ? (ancho == 1 ? 0xFFu : 0xFF00u) : 0u) : ancho == 1 ? 0x80u : 0x8000u, ancho);
            else be(p, (uint32_t)lround(v * 32768.0), 2);
        }
    }
    if (tipo == MAB) {
        for (int k = 0; k < 3; k++) {
            tag(p, "curv"); be(p, 0, 4); be(p, (uint32_t)entradas, 4);
            for (int i = 0; i < entradas; i++) be(p, (uint32_t)lround(65535.0 * srgb_lineal(i / 255.0)), 2);
        }
    } else {
        const int sale = ancho == 1 ? 256 : 2;
        for (int k = 0; k < 3; k++)
            for (int i = 0; i < sale; i++) be(p, (uint32_t)lround(tope * i / (sale - 1)), ancho);
    }
    while ((p->n - inicio) & 3u) be(p, 0, 1);
}

static char *perfil_tablas(int tipo, const int *orden) {
    static const int suyo[3] = {0, 1, 2};
    bytes a = {{0}, 0}, b = {{0}, 0}, p = {{0}, 0};
    etiqueta_de_tablas(&a, tipo == LUT16_CORTO ? LUT16 : tipo, orden);
    etiqueta_de_tablas(&b, tipo == LUT16_CORTO ? LUT16 : tipo, suyo);
    if (tipo == LUT16_CORTO) a.n -= 32;
    be(&p, (uint32_t)(132 + 24 + a.n + b.n), 4);
    p.n = 12; tag(&p, "prtr"); tag(&p, "RGB "); tag(&p, tipo == LUT16_LAB || tipo == LUT8_LAB ? "Lab " : "XYZ ");
    p.n = 36; tag(&p, "acsp");
    p.n = 128; be(&p, 2, 4);
    tag(&p, "A2B0"); be(&p, (uint32_t)(156 + a.n), 4); be(&p, (uint32_t)b.n, 4);
    tag(&p, "A2B1"); be(&p, 156, 4); be(&p, (uint32_t)a.n, 4);
    memcpy(p.b + p.n, a.b, a.n); p.n += a.n;
    memcpy(p.b + p.n, b.b, b.n); p.n += b.n;
    texto t = {0};
    for (size_t i = 0; i < p.n; i++) poner(&t, "%02x", p.b[i]);
    poner(&t, ">");
    return t.b;
}

/* El Lab de cuatro tintas a 0 o 1: con la negra, claridad 20 y sin color. */
static void lab_de_tintas(const int t[4], double lab[3]) {
    lab[0] = t[3] ? 20.0 : 100.0 - 20.0 * t[0] - 40.0 * t[1] - 20.0 * t[2];
    lab[1] = t[3] ? 0.0 : 40.0 * t[1] - 30.0 * t[0];
    lab[2] = t[3] ? 0.0 : 50.0 * t[2] - 30.0 * t[0];
}

/* Una etiqueta lut8 o lut16 de dos nodos por lado: de cuatro tintas a Lab (girada, con la primera tinta y la última cambiadas), o
 * de Lab a tintas, la negra donde no hay claridad. */
static void etiqueta_de_tintas(bytes *p, int ancho, bool a_tintas, bool girada) {
    const int ni = a_tintas ? 3 : 4, no = a_tintas ? 4 : 3, n = ancho == 1 ? 256 : 2;
    const uint32_t tope = ancho == 1 ? 255u : 65535u;
    tag(p, ancho == 1 ? "mft1" : "mft2");
    be(p, 0, 4); be(p, (uint32_t)ni, 1); be(p, (uint32_t)no, 1); be(p, 2, 1); be(p, 0, 1);
    for (int i = 0; i < 9; i++) fijo(p, i % 4 == 0);
    if (ancho == 2) { be(p, (uint32_t)n, 2); be(p, (uint32_t)n, 2); }
    for (int k = 0; k < ni; k++)
        for (int i = 0; i < n; i++) be(p, tope * (uint32_t)i / (uint32_t)(n - 1), ancho);
    for (int i = 0; i < 1 << ni; i++) {
        if (a_tintas) {
            for (int q = 0; q < 4; q++) be(p, q == 3 && i < 4 ? tope : 0u, ancho);
            continue;
        }
        const int c = i >> 3, k = i & 1, t[4] = {girada ? k : c, i >> 2 & 1, i >> 1 & 1, girada ? c : k};
        double lab[3];
        lab_de_tintas(t, lab);
        be(p, (uint32_t)lround(lab[0] * (ancho == 1 ? 2.55 : 652.8)), ancho);
        for (int q = 1; q < 3; q++) be(p, (uint32_t)lround((lab[q] + 128.0) * (ancho == 1 ? 1.0 : 256.0)), ancho);
    }
    for (int k = 0; k < no; k++)
        for (int i = 0; i < n; i++) be(p, tope * (uint32_t)i / (uint32_t)(n - 1), ancho);
    while (p->n & 3u) be(p, 0, 1);
}

/* El perfil: la A2B0, girada, no es la que se usa. Sin negro, sin B2A0: el negro son las cuatro tintas. */
static char *perfil_tintas(int ancho, bool negro, size_t corta) {
    bytes e[3] = {{{0}, 0}, {{0}, 0}, {{0}, 0}}, p = {{0}, 0};
    static const char *const nombre[3] = {"A2B0", "A2B1", "B2A0"};
    const int nt = negro ? 3 : 2;
    size_t de = 132 + 12 * (size_t)nt;
    for (int i = 0; i < nt; i++) etiqueta_de_tintas(&e[i], ancho, i == 2, i == 0);
    p.n = 12; tag(&p, "prtr"); tag(&p, "CMYK"); tag(&p, "Lab ");
    p.n = 36; tag(&p, "acsp");
    p.n = 128; be(&p, (uint32_t)nt, 4);
    for (int i = 0; i < nt; i++) {
        tag(&p, nombre[i]); be(&p, (uint32_t)de, 4); be(&p, (uint32_t)e[i].n, 4);
        de += e[i].n;
    }
    for (int i = 0; i < nt; i++) { memcpy(p.b + p.n, e[i].b, e[i].n); p.n += e[i].n; }
    if (corta) p.n = corta;
    texto t = {0};
    for (size_t i = 0; i < p.n; i++) poner(&t, "%02x", p.b[i]);
    poner(&t, ">");
    return t.b;
}

/* El RGB, de 0 a 1, de un Lab con blanco D50, con la claridad 20 llevada al negro. */
static void rgb_de_lab(const double lab[3], double rgb[3]) {
    static const double m[3][3] = {{3.1338561, -1.6168667, -0.4906146}, {-0.9787684, 1.9161415, 0.0334540}, {0.0719453, -0.2289914, 1.4052427}};
    const double y = (lab[0] + 16.0) / 116.0, f[3] = {y + lab[1] / 500.0, y, y - lab[2] / 200.0}, d50[3] = {0.9642, 1.0, 0.8249};
    const double negro = pow(36.0 / 116.0, 3.0);
    double x[3];
    for (int i = 0; i < 3; i++) x[i] = d50[i] * (pow(f[i], 3.0) - negro) / (1.0 - negro);
    for (int i = 0; i < 3; i++) {
        const double v = fmin(fmax(m[i][0] * x[0] + m[i][1] * x[1] + m[i][2] * x[2], 0.0), 1.0);
        rgb[i] = v > 0.0031308 ? 1.055 * pow(v, 1.0 / 2.4) - 0.055 : 12.92 * v;
    }
}

/* Una imagen de lado x lado con tintas a 0 o 1, en tintas o en el RGB que les toca. */
static char *muestras_de_tintas(int lado, bool en_rgb) {
    texto s = {0};
    uint32_t azar = 11;
    for (int i = 0; i < lado * lado; i++) {
        azar = azar * 1664525u + 1013904223u;
        const int t[4] = {azar >> 27 & 1, azar >> 28 & 1, azar >> 29 & 1, azar >> 30 & 1};
        double lab[3], rgb[3];
        lab_de_tintas(t, lab);
        rgb_de_lab(lab, rgb);
        for (int c = 0; c < (en_rgb ? 3 : 4); c++) poner(&s, "%02X", en_rgb ? (int)lround(255.0 * rgb[c]) : 255 * t[c]);
    }
    poner(&s, ">");
    return s.b;
}

/* Una imagen de 96 x 96 en hexadecimal, bastante grande para que el motor prepare tablas por muestra; girada, con los canales (c, a, b) */
static char *muchas_muestras(int girada, bool iguales_abajo) {
    static const char *const sueltos[5] = {"00", "33", "66", "CC", "FF"}, *const iguales[5] = {"00", "20", "60", "A0", "E0"};
    const char *const *nivel = iguales_abajo ? iguales : sueltos;
    texto t = {0};
    uint32_t azar = 7;
    for (int i = 0; i < 96 * 96; i++) {
        const char *v[3];
        for (int c = 0; c < 3; c++) {
            azar = azar * 1664525u + 1013904223u;
            v[c] = nivel[(azar >> 24) % 5];
        }
        poner(&t, "%s%s%s", v[girada ? 2 : 0], v[girada ? 0 : 1], v[girada ? 1 : 2]);
    }
    poner(&t, ">");
    return t.b;
}

int main(void) {
    static const int girado[3] = {1, 2, 0}, suyo[3] = {0, 1, 2}; /* (a, b, c) con girado es el RGB (c, a, b) */
    char *const datos[] = {
        perfil(girado, PARA, "RGB ", 0), perfil(girado, TABLA, "RGB ", 0), perfil(suyo, PARA, "RGB ", 0),
        perfil(NULL, LINEAL, "GRAY", 0), perfil(NULL, GAMMA1, "GRAY", 0), perfil(girado, PARA, "RGB ", 200),
        perfil(girado, PARA, "CMYK", 0), perfil(girado, PARA, "RGB ", 280),
        perfil_tablas(LUT16, girado), perfil_tablas(MAB, girado), perfil_tablas(LUT16_LAB, girado), perfil_tablas(LUT8_LAB, girado),
        perfil_tablas(LUT16_CORTO, girado), muchas_muestras(0, false), muchas_muestras(1, false),
        muchas_muestras(0, true), muchas_muestras(0, false),
        perfil_tintas(2, true, 0), perfil_tintas(1, true, 0), perfil_tintas(1, false, 0), perfil_tintas(2, true, 280),
        muestras_de_tintas(2, false), muestras_de_tintas(2, true), muestras_de_tintas(96, false), muestras_de_tintas(96, true),
    };
#define HEX "/Filter /ASCIIHexDecode "
#define F2 "/FunctionType 2 /Domain [0 1] /N 1 "
#define A_B "/Function << " F2 "/C0 [0.2 0.4 0.8] /C1 [0.6 0.1 0.3] >>"  /* en el espacio girado */
#define A_BR "/Function << " F2 "/C0 [0.8 0.2 0.4] /C1 [0.3 0.6 0.1] >>" /* lo mismo en RGB */
#define PUNTOS4 "00 0000 0000 334CCC 00 FFFF 0000 991A4C 00 0000 FFFF 334CCC 01 FFFF FFFF 991A4C >"
#define PUNTOS4R "00 0000 0000 CC334C 00 FFFF 0000 4C991A 00 0000 FFFF CC334C 01 FFFF FFFF 4C991A >"
#define MALLA4 "/ShadingType 4 /BitsPerCoordinate 16 /BitsPerComponent 8 /BitsPerFlag 8 /Decode [0 100 0 100 0 1 0 1 0 1] " HEX
#define IMAGEN "/Type /XObject /Subtype /Image /Width 2 /Height 2 /BitsPerComponent 8 " HEX "/ColorSpace "
#define GRANDE "/Type /XObject /Subtype /Image /Width 96 /Height 96 /BitsPerComponent 8 " HEX "/ColorSpace "
    const par_objeto objetos[] = {
        /*  3 */ {HEX "/N 3 /Alternate /DeviceRGB", datos[0]},
        /*  4 */ {HEX "/N 3", datos[1]},
        /*  5 */ {HEX "/N 3", datos[2]},
        /*  6 */ {HEX "/N 1 /Alternate /DeviceGray", datos[3]},
        /*  7 */ {HEX "/N 1", datos[4]},
        /*  8 */ {HEX "/N 3", datos[5]},
        /*  9 */ {HEX "/N 3", datos[6]},
        /* 10 */ {HEX "/N 3", datos[7]},
        /* 11 */ {IMAGEN "[/ICCBased 3 0 R]", "3366CC FF0000 00FF00 0000FF >"},
        /* 12 */ {IMAGEN "/DeviceRGB", "CC3366 00FF00 0000FF FF0000 >"},
        /* 13 */ {MALLA4 "/ColorSpace [/ICCBased 3 0 R]", PUNTOS4},
        /* 14 */ {MALLA4 "/ColorSpace /DeviceRGB", PUNTOS4R},
        /* 15 */ {"/FunctionType 4 /Domain [0 1 0 1] /Range [0 1 0 1 0 1]", "{ pop 0.4 0.8 }"},
        /* 16 */ {"/FunctionType 4 /Domain [0 1 0 1] /Range [0 1 0 1 0 1]", "{ pop 0.8 exch 0.4 }"},
        /* 17 */ {"/Type /Pattern /PatternType 1 /PaintType 2 /TilingType 1 /BBox [0 0 20 20] /XStep 20 /YStep 20 /Resources << >>", "2 2 12 12 re f"},
        /* 18 */ {"/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << /ColorSpace << /DefaultRGB [/ICCBased 3 0 R] >> >>", "0.2 0.4 0.8 rg " CUADRO},
        /* 19 */ {IMAGEN "[/ICCBased 6 0 R]", "33 66 CC FF >"},
        /* 20 */ {IMAGEN "/DeviceGray", "7C AA E7 FF >"},
        /* 21 */ {HEX "/N 3 /Alternate /DeviceRGB", datos[8]},
        /* 22 */ {HEX "/N 3", datos[9]},
        /* 23 */ {HEX "/N 3", datos[10]},
        /* 24 */ {HEX "/N 3", datos[11]},
        /* 25 */ {HEX "/N 3", datos[12]},
        /* 26 */ {IMAGEN "[/ICCBased 21 0 R]", "3366CC FF0000 00FF00 0000FF >"},
        /* 27 */ {GRANDE "[/ICCBased 21 0 R]", datos[13]},
        /* 28 */ {GRANDE "[/ICCBased 22 0 R]", datos[13]},
        /* 29 */ {GRANDE "[/ICCBased 3 0 R]", datos[13]},
        /* 30 */ {GRANDE "/DeviceRGB", datos[14]},
        /* 31 */ {GRANDE "[/ICCBased 21 0 R]", datos[15]},
        /* 32 */ {GRANDE "[/ICCBased 3 0 R]", datos[15]},
        /* 33 */ {GRANDE "[/ICCBased 22 0 R] /SMask 35 0 R", datos[15]},
        /* 34 */ {GRANDE "[/ICCBased 3 0 R] /SMask 35 0 R", datos[15]},
        /* 35 */ {"/Type /XObject /Subtype /Image /Width 96 /Height 96 /BitsPerComponent 8 " HEX "/ColorSpace /DeviceGray", datos[16]},
        /* 36 */ {HEX "/N 4 /Alternate /DeviceCMYK", datos[17]},
        /* 37 */ {HEX "/N 4", datos[18]},
        /* 38 */ {HEX "/N 4", datos[19]},
        /* 39 */ {HEX "/N 4 /Alternate /DeviceCMYK", datos[20]},
        /* 40 */ {IMAGEN "[/ICCBased 36 0 R]", datos[21]},
        /* 41 */ {IMAGEN "/DeviceRGB", datos[22]},
        /* 42 */ {GRANDE "[/ICCBased 36 0 R]", datos[23]},
        /* 43 */ {GRANDE "/DeviceRGB", datos[24]},
        /* 44 */ {GRANDE "/DeviceCMYK", datos[23]},
        /* 45 */ {"/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << /ColorSpace << /DefaultCMYK [/ICCBased 36 0 R] >> /XObject << /I 44 0 R >> >>",
                  "0 1 0 0 k 0 1 0 0 K " CUADRO " " LINEA " q 100 0 0 9 0 0 cm /I Do Q"},
        /* 46 */ {"/FunctionType 4 /Domain [0 1 0 1] /Range [0 1 0 1 0 1 0 1]", "{ pop pop 0 1 0 0 }"},
        /* 47 */ {"/ShadingType 4 /BitsPerCoordinate 16 /BitsPerComponent 8 /BitsPerFlag 8 /Decode [0 100 0 100 0 1 0 1 0 1 0 1] " HEX "/ColorSpace [/ICCBased 36 0 R]",
                  "00 0000 0000 00FF0000 00 FFFF 0000 00FF0000 00 0000 FFFF 00FF0000 01 FFFF FFFF 00FF0000 >"},
        /* 48 */ {GRANDE "[/ICCBased 36 0 R] /SMask 35 0 R", datos[23]},
        /* 49 */ {GRANDE "/DeviceRGB /SMask 35 0 R", datos[24]},
    };
    /* El color de la segunda tinta sola, y el gris de un 70 % de negra. */
    static const int segunda[4] = {0, 1, 0, 0};
    double lab[3], una[3], media[3];
    lab_de_tintas(segunda, lab);
    rgb_de_lab(lab, una);
    rgb_de_lab((const double[3]){44.0, 0.0, 0.0}, media);
    texto tinta = {0}, trazo = {0}, plano = {0}, gris = {0}, defecto = {0}, incoloro = {0};
    poner(&tinta, "%.6f %.6f %.6f rg " CUADRO, una[0], una[1], una[2]);
    poner(&trazo, "%.6f %.6f %.6f RG %s " LINEA, una[0], una[1], una[2], tinta.b);
    poner(&plano, "%.6f %.6f %.6f rg 0 0 100 100 re f", una[0], una[1], una[2]);
    poner(&gris, "%.6f g %.6f G " CUADRO " " LINEA, media[1], media[1]);
    poner(&defecto, "%s q 100 0 0 9 0 0 cm /h Do Q", trazo.b);
    poner(&incoloro, "/Q cs %.6f %.6f %.6f /X scn 0 0 100 100 re f", una[0], una[1], una[2]);
    static const char recursos[] =
        "/ColorSpace << /G [/ICCBased 3 0 R] /T [/ICCBased 4 0 R] /S [/ICCBased 5 0 R] /L [/ICCBased 6 0 R] /U [/ICCBased 7 0 R]"
        " /C [/ICCBased 8 0 R] /K [/ICCBased 9 0 R] /F [/ICCBased 10 0 R] /TA [/ICCBased 21 0 R]"
        " /TB [/ICCBased 22 0 R] /TC [/ICCBased 23 0 R] /TD [/ICCBased 24 0 R] /TE [/ICCBased 25 0 R] /I [/Indexed [/ICCBased 3 0 R] 1 <0000003366CC>]"
        " /A [/Separation /Tinta [/ICCBased 3 0 R] << " F2 "/C0 [1 1 1] /C1 [0.2 0.4 0.8] >>] /P [/Pattern [/ICCBased 3 0 R]] /Q [/Pattern /DeviceRGB]"
        " /CA [/ICCBased 36 0 R] /CB [/ICCBased 37 0 R] /CC [/ICCBased 38 0 R] /CD [/ICCBased 39 0 R] /CP [/Pattern [/ICCBased 36 0 R]]"
        " /CI [/Indexed [/ICCBased 36 0 R] 1 <0000000000FF0000>] /CS [/Separation /Tinta [/ICCBased 36 0 R] << " F2 "/C0 [0 0 0 0] /C1 [0 1 0 0] >>] >>"
        " /XObject << /I 11 0 R /R 12 0 R /D 18 0 R /M 19 0 R /N 20 0 R /O 26 0 R /V 27 0 R /W 28 0 R /Y 29 0 R /Z 30 0 R /a 31 0 R /b 32 0 R /c 33 0 R /d 34 0 R /e 40 0 R /f 41 0 R /g 42 0 R /h 43 0 R /i 45 0 R /j 48 0 R /k 49 0 R >> /Pattern << /X 17 0 R >>"
        " /Shading << /A << /ShadingType 2 /ColorSpace [/ICCBased 3 0 R] /Coords [0 0 100 0] " A_B " >> /B << /ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 100 0] " A_BR " >>"
        " /C << /ShadingType 3 /ColorSpace [/ICCBased 3 0 R] /Coords [50 50 0 50 50 80] " A_B " >> /D << /ShadingType 3 /ColorSpace /DeviceRGB /Coords [50 50 0 50 50 80] " A_BR " >>"
        " /E 13 0 R /F 14 0 R /G << /ShadingType 1 /ColorSpace [/ICCBased 3 0 R] /Matrix [100 0 0 100 0 0] /Function 15 0 R >>"
        " /H << /ShadingType 1 /ColorSpace /DeviceRGB /Matrix [100 0 0 100 0 0] /Function 16 0 R >>"
        " /I << /ShadingType 2 /ColorSpace [/ICCBased 36 0 R] /Coords [0 0 100 0] /Function << " F2 "/C0 [0 1 0 0] /C1 [0 1 0 0] >> >>"
        " /J << /ShadingType 3 /ColorSpace [/ICCBased 36 0 R] /Coords [50 50 0 50 50 80] /Function << " F2 "/C0 [0 1 0 0] /C1 [0 1 0 0] >> >>"
        " /K 47 0 R /L << /ShadingType 1 /ColorSpace [/ICCBased 36 0 R] /Matrix [100 0 0 100 0 0] /Function 46 0 R >> >>";
    texto largo = {0};
    for (int i = 0; i < 150000; i++) poner(&largo, "/G cs 0.2 0.4 0.8 scn %d %d 1 1 re f\n", i % 100, i / 100 % 100);
#define RGB "0.8 0.2 0.4 rg 0.8 0.2 0.4 RG " CUADRO " " LINEA
#define TAL "0.2 0.4 0.8 rg 0.2 0.4 0.8 RG " CUADRO " " LINEA
#define CON(e) "/" e " cs 0.2 0.4 0.8 scn /" e " CS 0.2 0.4 0.8 SCN " CUADRO " " LINEA
#define REDUCIDA(i) "0.9 0.8 0.3 rg 0 0 100 100 re f q 20 0 0 20 5 5 cm /" i " Do Q q 30 0 0 11 40 40 cm /" i " Do Q q 2.5 0 0 2.5 80 80 cm /" i " Do Q"
    const par pares[] = {
        {"girado", RGB, CON("G"), 200, 1},
        {"girado, con la curva en tabla", RGB, CON("T"), 200, 1},
        {"el de sRGB", TAL, CON("S"), 200, 0},
        {"gris lineal", "0.484529 g 0.484529 G " CUADRO " " LINEA, "/L cs 0.2 sc /L CS 0.2 SC " CUADRO " " LINEA, 200, 1},
        {"gris de gamma 1", "0.484529 g " CUADRO, "/U cs 0.2 sc " CUADRO, 200, 1},
        {"cortado por la tabla de etiquetas", TAL, CON("C"), 200, 0},
        {"de otro espacio", TAL, CON("K"), 200, 0},
        {"con las etiquetas fuera", TAL, CON("F"), 200, 0},
        {"de tablas, lut16", RGB, CON("TA"), 200, 1},
        {"de tablas, mAB", RGB, CON("TB"), 200, 1},
        {"de tablas a Lab, lut16", "0.267995 g 0.267995 G " CUADRO " " LINEA, "/TC cs 0.29 0.4 0.8 sc /TC CS 0.29 0 1 SC " CUADRO " " LINEA, 200, 1},
        {"de tablas a Lab, lut8", "0.267995 g 0.267995 G " CUADRO " " LINEA, "/TD cs 0.29 0.4 0.8 sc /TD CS 0.29 0 1 SC " CUADRO " " LINEA, 200, 1},
        {"de tablas que no caben", TAL, CON("TE"), 200, 0},
        {"imagen con un perfil de tablas", "q 100 0 0 100 0 0 cm /R Do Q", "q 100 0 0 100 0 0 cm /O Do Q", 200, 1},
        {"imagen grande con un perfil de tablas, lut16", "q 100 0 0 100 0 0 cm /Z Do Q", "q 100 0 0 100 0 0 cm /V Do Q", 200, 1},
        {"imagen grande con un perfil de tablas, mAB", "q 100 0 0 100 0 0 cm /Z Do Q", "q 100 0 0 100 0 0 cm /W Do Q", 200, 1},
        {"imagen reducida con un perfil de tablas", REDUCIDA("b"), REDUCIDA("a"), 200, 1},
        {"imagen reducida con un perfil de tablas y máscara", REDUCIDA("d"), REDUCIDA("c"), 200, 1},
        {"imagen grande", "q 100 0 0 100 0 0 cm /Z Do Q", "q 100 0 0 100 0 0 cm /Y Do Q", 200, 1},
        {"imagen", "q 100 0 0 100 0 0 cm /R Do Q", "q 100 0 0 100 0 0 cm /I Do Q", 200, 1},
        {"imagen de gris", "q 100 0 0 100 0 0 cm /N Do Q", "q 100 0 0 100 0 0 cm /M Do Q", 200, 1},
        {"sombreado axial", "/B sh", "/A sh", 200, 1},
        {"sombreado radial", "/D sh", "/C sh", 200, 1},
        {"malla", "/F sh", "/E sh", 200, 1},
        {"sombreado de función", "/H sh", "/G sh", 200, 1},
        {"paleta", "0.8 0.2 0.4 rg " CUADRO, "/I cs 1 sc " CUADRO, 200, 1},
        {"alternativo de una Separation", "0.8 0.2 0.4 rg " CUADRO, "/A cs 1 scn " CUADRO, 200, 1},
        {"DefaultRGB", "0.8 0.2 0.4 rg " CUADRO, "/D Do", 200, 1},
        {"patrón incoloro", "/Q cs 0.8 0.2 0.4 /X scn 0 0 100 100 re f", "/P cs 0.2 0.4 0.8 /X scn 0 0 100 100 re f", 200, 1},
        {"cuatro tintas, lut16", trazo.b, "/CA cs 0 1 0 0 scn /CA CS 0 1 0 0 SCN " CUADRO " " LINEA, 200, 1},
        {"cuatro tintas, lut8", trazo.b, "/CB cs 0 1 0 0 scn /CB CS 0 1 0 0 SCN " CUADRO " " LINEA, 200, 1},
        {"cuatro tintas, 70 % de negra", gris.b, "/CA cs 0 0 0 0.7 sc /CA CS 0 0 0 0.7 SC " CUADRO " " LINEA, 200, 1},
        {"cuatro tintas, sin la tabla del negro", gris.b, "/CC cs 0 0 0 0.7 sc /CC CS 0 0 0 0.7 SC " CUADRO " " LINEA, 200, 1},
        {"cuatro tintas, el negro", "0 g " CUADRO, "/CA cs 0 0 0 1 sc " CUADRO, 200, 0},
        {"cuatro tintas, perfil cortado", "0 1 0 0 k " CUADRO, "/CD cs 0 1 0 0 sc " CUADRO, 200, 0},
        {"cuatro tintas, imagen", "q 100 0 0 100 0 0 cm /f Do Q", "q 100 0 0 100 0 0 cm /e Do Q", 200, 1},
        {"cuatro tintas, imagen grande", "q 100 0 0 100 0 0 cm /h Do Q", "q 100 0 0 100 0 0 cm /g Do Q", 200, 1},
        {"cuatro tintas, imagen reducida", REDUCIDA("h"), REDUCIDA("g"), 200, 1},
        {"cuatro tintas, imagen girada", "q 0 100 -100 0 100 0 cm /h Do Q", "q 0 100 -100 0 100 0 cm /g Do Q", 60, 1},
        {"cuatro tintas, imagen inclinada", "q 60 20 -20 60 30 5 cm /h Do Q", "q 60 20 -20 60 30 5 cm /g Do Q", 60, 1},
        {"cuatro tintas, imagen con máscara", REDUCIDA("k"), REDUCIDA("j"), 200, 1},
        {"cuatro tintas, DefaultCMYK", defecto.b, "/i Do", 200, 1},
        {"cuatro tintas, sombreado axial", plano.b, "/I sh", 200, 1},
        {"cuatro tintas, sombreado radial", plano.b, "/J sh", 200, 1},
        {"cuatro tintas, malla", plano.b, "/K sh", 200, 1},
        {"cuatro tintas, sombreado de función", plano.b, "/L sh", 200, 1},
        {"cuatro tintas, paleta", tinta.b, "/CI cs 1 sc " CUADRO, 200, 1},
        {"cuatro tintas, alternativo de una Separation", tinta.b, "/CS cs 1 scn " CUADRO, 200, 1},
        {"cuatro tintas, patrón incoloro", incoloro.b, "/CP cs 0 1 0 0 /X scn 0 0 100 100 re f", 200, 1},
        {"contenido largo", "0.8 0.2 0.4 rg 0 0 100 100 re f", largo.b, 100, 1},
    };
    pares_correr("perfil_icc", recursos, objetos, (int)(sizeof(objetos) / sizeof(objetos[0])), pares, (int)(sizeof(pares) / sizeof(pares[0])));
    free(largo.b);
    free(tinta.b); free(trazo.b); free(plano.b); free(gris.b); free(defecto.b); free(incoloro.b);
    for (size_t i = 0; i < sizeof(datos) / sizeof(datos[0]); i++) free(datos[i]);
    return fallos != 0;
}
