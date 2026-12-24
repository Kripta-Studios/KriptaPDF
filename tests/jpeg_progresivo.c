/* SPDX-License-Identifier: AGPL-3.0-only */
/* DCTDecode progresivo (Kripta Studios; ISO 32000-1, 7.4.8; ITU-T T.81, anexo G). JPEG gris de una fila de bloques de 8 × 8
 * con barridos de pocos bytes: el marcador que sigue a cada barrido se ve al leer por adelantado, cuando aún quedan bloques
 * por descodificar con los bits ya leídos. Cada barrido lleva todos los bloques del componente (T.81, A.2.2 y E.2.3). */
#include <math.h>

#include "prueba.h"

enum { ALTO = 8, MAX_BLOQUES = 4, CUANTO = 8 };

/* Los bits de un segmento con codificación entrópica, escritos con ceros y unos (los espacios no cuentan): el último byte
 * se completa con unos y detrás de un byte FF va un 00 (T.81, B.1.1.5 y F.1.2.3). */
static void poner_bits(texto *j, const char *bits) {
    unsigned acum = 0;
    int n = 0;
    for (;;) {
        while (*bits == ' ') bits++;
        if (!*bits && n == 0) break;
        acum = acum << 1 | (*bits ? (unsigned)(*bits++ - '0') : 1u);
        if (++n < 8) continue;
        const uint8_t b[2] = {(uint8_t)acum, 0};
        anadir(j, b, acum == 0xff ? 2 : 1);
        acum = 0;
        n = 0;
    }
}

/* Un barrido del único componente: su tabla de Huffman (clase 0, DC, o 1, AC; ninguna con clase < 0), con un código de un bit,
 * «0», para simbolos[0] y, si hay dos símbolos, otro de dos bits, «10», para simbolos[1]; la cabecera con la banda [ss, se] y
 * la aproximación sucesiva (ah, al), y los intervalos, entre los que va un marcador RSTn. */
static void barrido(texto *j, int clase, int cuantos, const uint8_t simbolos[2], int ss, int se, int ah, int al,
                    const char *const *intervalos, int n) {
    if (clase >= 0) {
        uint8_t dht[21] = {0xff, 0xc4, 0, (uint8_t)(19 + cuantos), (uint8_t)(clase << 4), 1, (uint8_t)(cuantos - 1)};
        anadir(j, dht, sizeof(dht));
        anadir(j, simbolos, (size_t)cuantos);
    }
    const uint8_t sos[10] = {0xff, 0xda, 0, 8, 1, 1, 0, (uint8_t)ss, (uint8_t)se, (uint8_t)(ah << 4 | al)};
    anadir(j, sos, sizeof(sos));
    for (int i = 0; i < n; i++) {
        const uint8_t rst[2] = {0xff, (uint8_t)(0xd0 + (i - 1) % 8)};
        if (i > 0) anadir(j, rst, sizeof(rst));
        poner_bits(j, intervalos[i]);
    }
}

static void empezar(texto *j, int bloques, int reinicio) {
    uint8_t dqt[7 + 64] = {0xff, 0xd8, 0xff, 0xdb, 0, 67, 0};
    memset(dqt + 7, CUANTO, 64);
    anadir(j, dqt, sizeof(dqt));
    const uint8_t sof2[13] = {0xff, 0xc2, 0, 11, 8, 0, ALTO, 0, (uint8_t)(8 * bloques), 1, 1, 0x11, 0};
    anadir(j, sof2, sizeof(sof2));
    const uint8_t dri[6] = {0xff, 0xdd, 0, 4, 0, (uint8_t)reinicio};
    if (reinicio) anadir(j, dri, sizeof(dri));
}

/* Dibuja el JPEG a un píxel por muestra y compara cada bloque, del que hace `desde` en adelante, con dc[b] + ac[b] · (el
 * primer coseno horizontal), los coeficientes ya sin cuantizar que le tocan (T.81, A.3.3). */
static void comprobar(const char *nombre, texto *j, int bloques, int desde, const int *dc, const int *ac, int tol) {
    anadir(j, "\xff\xd9", 2);
    const int ancho = 8 * bloques;
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Resources << /XObject << /I 5 0 R >> >>"
                   " /Contents 4 0 R >>", ancho, ALTO);
    texto c = {0};
    poner(&c, "%d 0 0 %d 0 0 cm /I Do", ancho, ALTO);
    pdf_contenido(&p, c.b);
    pdf_flujo(&p, j->b, j->n, "/Type /XObject /Subtype /Image /ColorSpace /DeviceGray /Width %d /Height %d"
              " /BitsPerComponent 8 /Filter /DCTDecode", ancho, ALTO);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    uint8_t px[8 * MAX_BLOQUES * ALTO * 4];
    memset(px, 0, sizeof(px));
    dibujar(d, 0, ancho, ALTO, 1, px);
    const double pi = 3.14159265358979323846;
    for (int b = desde; b < bloques; b++) {
        int malos = 0, sale = 0, esperado = 0;
        for (int y = 0; y < ALTO; y++) {
            for (int x = 0; x < 8; x++) {
                const double v = 128.0 + CUANTO * (dc[b] / 8.0 + ac[b] * cos((2 * x + 1) * pi / 16.0) / (4.0 * sqrt(2.0)));
                const int e = (int)floor(v + 0.5);
                const uint8_t *q = px + ((size_t)y * (size_t)ancho + (size_t)(8 * b + x)) * 4u;
                if (abs(q[0] - e) <= tol && q[1] == q[0] && q[2] == q[0]) continue;
                if (!malos++) { sale = q[0]; esperado = e; }
            }
        }
        COMPROBAR(malos == 0, "%s: bloque %d de %d, %d píxeles mal; el primero vale %d y se esperaba %d", nombre, b + 1,
                  bloques, malos, sale, esperado);
    }
    bp_close(d);
    pdf_liberar(&p);
    free(c.b);
    free(j->b);
    *j = (texto){0};
}

int main(void) {
    static const int nada[MAX_BLOQUES] = {0};
    static const uint8_t dc5[2] = {0, 5}, dc6[2] = {0, 6}, ac4[2] = {4, 0}, eob2[1] = {0x10};
    texto j = {0};

    /* El DC entero en un barrido de once bits: la diferencia del primer bloque es 40 y las demás, cero. */
    {
        static const char *const bits[] = {"10 101000  0  0  0"};
        static const int dc[MAX_BLOQUES] = {40, 40, 40, 40};
        empezar(&j, 4, 0);
        barrido(&j, 0, 2, dc6, 0, 0, 0, 0, bits, 1);
        comprobar("DC", &j, 4, 0, dc, nada, 1);
    }
    /* El DC sin su último bit y un barrido que lo añade: un bit por bloque, sin tabla (G.1.2.1). */
    {
        static const char *const bits[] = {"10 10100  0  0  0"}, *const mas[] = {"1 0 1 1"};
        static const int dc[MAX_BLOQUES] = {41, 40, 41, 41};
        empezar(&j, 4, 0);
        barrido(&j, 0, 2, dc5, 0, 0, 0, 1, bits, 1);
        barrido(&j, -1, 0, NULL, 0, 0, 1, 0, mas, 1);
        comprobar("DC en dos barridos", &j, 4, 0, dc, nada, 1);
    }
    /* Un AC por bloque (8 y 12, sin su último bit, cada uno con su EOB) y el barrido que lo afina: una carrera de EOB de
     * dos bloques y detrás un bit de corrección por cada coeficiente que ya se conocía (G.1.2.2 y G.1.2.3). */
    {
        static const char *const cero[] = {"0 0"}, *const bits[] = {"0 1000 10  0 1100 10"}, *const mas[] = {"0 0  1  1"};
        static const int ac[MAX_BLOQUES] = {17, 25};
        empezar(&j, 2, 0);
        barrido(&j, 0, 1, dc5, 0, 0, 0, 0, cero, 1);
        barrido(&j, 1, 2, ac4, 1, 63, 0, 1, bits, 1);
        barrido(&j, 1, 1, eob2, 1, 63, 1, 0, mas, 1);
        comprobar("AC en dos barridos", &j, 2, 0, nada, ac, 2);
    }
    /* Intervalos de reinicio de dos bloques: el marcador RST0 también llega antes de acabar el primero (E.2.4). */
    {
        static const char *const bits[] = {"10 10100  0", "10 10100  0"};
        static const int dc[MAX_BLOQUES] = {20, 20, 20, 20};
        empezar(&j, 4, 2);
        barrido(&j, 0, 2, dc5, 0, 0, 0, 0, bits, 2);
        comprobar("DC con reinicio", &j, 4, 0, dc, nada, 1);
    }
    /* Un barrido cortado: solo trae el primer bloque, y el bit de relleno no llega a ser otro. Los que faltan se quedan
     * como estaban y la imagen se dibuja. */
    {
        static const char *const bits[] = {"10 10100"};
        static const int dc[MAX_BLOQUES] = {20, 0, 0, 0};
        empezar(&j, 4, 0);
        barrido(&j, 0, 2, dc5, 0, 0, 0, 0, bits, 1);
        comprobar("barrido cortado", &j, 4, 0, dc, nada, 1);
    }
    /* Y uno cortado a medio bloque: el primero trae trece coeficientes AC (cada uno, el código «0» y su bit) y ni fin de
     * bloque ni nada más. Ese bloque se queda a medias, pero la imagen se dibuja con lo que traía el barrido del DC. */
    {
        static const uint8_t ac1[1] = {0x01};
        static const char *const bits[] = {"10 10100  0"}, *const corto[] = {"01 01 01 01 01 01 01 01 01 01 01 01 01"};
        static const int dc[MAX_BLOQUES] = {20, 20};
        empezar(&j, 2, 0);
        barrido(&j, 0, 2, dc5, 0, 0, 0, 0, bits, 1);
        barrido(&j, 1, 1, ac1, 1, 63, 0, 0, corto, 1);
        comprobar("bloque a medias", &j, 2, 1, dc, nada, 1);
    }
    return resultado("jpeg_progresivo");
}
